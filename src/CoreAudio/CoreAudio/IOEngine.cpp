/*
 This file is part of Darling.

 Copyright (C) 2019 Lubos Dolezel

 Darling is free software: you can redistribute it and/or modify
 it under the terms of the GNU General Public License as published by
 the Free Software Foundation, either version 3 of the License, or
 (at your option) any later version.

 Darling is distributed in the hope that it will be useful,
 but WITHOUT ANY WARRANTY; without even the implied warranty of
 MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 GNU General Public License for more details.

 You should have received a copy of the GNU General Public License
 along with Darling.  If not, see <http://www.gnu.org/licenses/>.
*/

#include "IOEngine.h"
#include <CoreAudio/HostTime.h>
#include <algorithm>
#include <chrono>
#include <cstring>

// Cycles of capture that must be waiting before the first one is handed out:
// one to consume and one to absorb scheduling jitter.
static const int kPrimeCycles = 2;
static const int kRingCycles = 8;

IOEngine::IOEngine(const IOConfig& config, std::function<void(IOEngine*, Event)> event)
: m_config(config), m_event(std::move(event)),
  m_outLine(config.sampleRate, AudioGetHostClockFrequency()), m_inLine(config.sampleRate, AudioGetHostClockFrequency())
{
	// Everything a cycle touches is allocated here.
	m_outBuffer.resize(config.frames * config.outputChannels);
	m_mixBuffer.resize(m_outBuffer.size());
	m_inBuffer.resize(config.frames * config.inputChannels);
	m_ring.resize(m_inBuffer.size() * kRingCycles);
	if (m_config.workgroup)
		os_retain(m_config.workgroup);
}

IOEngine::~IOEngine()
{
	if (m_config.workgroup)
		os_release(m_config.workgroup);
}

OSStatus IOEngine::open()
{
	run();
	return waitReady();
}

OSStatus IOEngine::waitReady()
{
	auto l = lock();
	if (!m_changed.wait_for(l, std::chrono::seconds(5), [this] { return m_state != Opening; }))
		fail(kAudioHardwareNotRunningError);
	return m_state == Running ? OSStatus(noErr) : m_error;
}

void IOEngine::fail(OSStatus error)
{
	const bool wasRunning = m_state == Running;
	if (m_state == Failed)
		return;
	m_state = Failed;
	m_error = error;
	m_changed.notify_all();
	quit();
	if (wasRunning)
		m_event(this, StoppedAbnormally);
}

void IOEngine::setProcs(const std::vector<IOProcEntry>& procs)
{
	auto l = lock();
	m_procs = procs;
	m_calling.reserve(procs.size());
}

pa_stream* IOEngine::makeStream(bool input)
{
	const UInt32 channels = input ? m_config.inputChannels : m_config.outputChannels;
	const pa_sample_spec spec = { PA_SAMPLE_FLOAT32NE, uint32_t(m_config.sampleRate), uint8_t(channels) };
	const uint32_t cycleBytes = m_config.frames * channels * sizeof(float);
	pa_stream* s = pa_stream_new(m_context, input ? "CoreAudio input" : "CoreAudio output", &spec,
		input ? &m_config.inputMap : &m_config.outputMap);
	if (!s)
		return nullptr;
	pa_stream_set_state_callback(s, streamState, this);

	pa_buffer_attr attr;
	std::memset(&attr, 0xff, sizeof(attr));		// (uint32_t) -1 selects the server's default
	const auto flags = pa_stream_flags_t(PA_STREAM_ADJUST_LATENCY | PA_STREAM_DONT_MOVE
		// Device channels are positions, not speakers to be matched up by name.
		| PA_STREAM_NO_REMAP_CHANNELS | PA_STREAM_NO_REMIX_CHANNELS);
	int rv;
	if (input)
	{
		attr.fragsize = cycleBytes;
		pa_stream_set_read_callback(s, [](pa_stream*, size_t, void* self) { static_cast<IOEngine*>(self)->inputReadable(); }, this);
		rv = pa_stream_connect_record(s, m_config.source.c_str(), &attr, flags);
	}
	else
	{
		attr.tlength = cycleBytes * 2;
		attr.minreq = cycleBytes;
		attr.prebuf = 0;
		pa_stream_set_write_callback(s, [](pa_stream*, size_t, void* self) { static_cast<IOEngine*>(self)->outputWritable(); }, this);
		pa_stream_set_underflow_callback(s, [](pa_stream*, void* p) {
			auto* self = static_cast<IOEngine*>(p);
			self->m_stats.underruns++;
			self->m_event(self, Overload);	// lost output, whoever was late
		}, this);
		rv = pa_stream_connect_playback(s, m_config.sink.c_str(), &attr, flags, nullptr, nullptr);
	}
	if (rv < 0)
	{
		pa_stream_set_state_callback(s, nullptr, nullptr);
		pa_stream_unref(s);
		return nullptr;
	}
	return s;
}

void IOEngine::ready()
{
	if (m_config.workgroup && !m_member)
		m_member = os_workgroup_join(m_config.workgroup, &m_joined) == 0;
	if (m_config.inputChannels)
		m_in = makeStream(true);
	if (m_config.outputChannels)
		m_out = makeStream(false);
	if ((m_config.inputChannels && !m_in) || (m_config.outputChannels && !m_out))
		fail(kAudioDeviceUnsupportedFormatError);
}

void IOEngine::disconnected()
{
	if (m_member)
		os_workgroup_leave(m_config.workgroup, &m_joined);
	m_member = false;
	for (pa_stream** s : { &m_out, &m_in })
	{
		if (!*s)
			continue;
		pa_stream_set_state_callback(*s, nullptr, nullptr);
		pa_stream_set_write_callback(*s, nullptr, nullptr);
		pa_stream_set_read_callback(*s, nullptr, nullptr);
		pa_stream_set_underflow_callback(*s, nullptr, nullptr);
		pa_stream_disconnect(*s);
		pa_stream_unref(*s);
		*s = nullptr;
	}
	if (m_state == Opening || (m_state == Running && !quitting()))
		fail(kAudioHardwareNotRunningError);
}

void IOEngine::streamState(pa_stream* s, void* self)
{
	auto* This = static_cast<IOEngine*>(self);
	switch (pa_stream_get_state(s))
	{
		case PA_STREAM_READY:
			if ((!This->m_in || pa_stream_get_state(This->m_in) == PA_STREAM_READY)
				&& (!This->m_out || pa_stream_get_state(This->m_out) == PA_STREAM_READY)
				&& This->m_state == Opening)
			{
				This->m_state = Running;
				This->m_changed.notify_all();
			}
			break;
		case PA_STREAM_FAILED:
		case PA_STREAM_TERMINATED:
			This->fail(This->m_state == Opening ? OSStatus(kAudioDeviceUnsupportedFormatError) : OSStatus(kAudioHardwareNotRunningError));
			break;
		default:
			break;
	}
}

// Asks the server where the stream is, about twenty times a second. libpulse
// can interpolate between reports itself, but takes over a second to forget
// the bad estimates it makes while a stream is starting.
void IOEngine::requestTiming(pa_stream* s, double position, double* last)
{
	if (position - *last < m_config.sampleRate / 20)
		return;
	*last = position;
	if (pa_operation* op = pa_stream_update_timing_info(s, [](pa_stream* s, int success, void* self) {
			if (success)
				static_cast<IOEngine*>(self)->timing(s);
		}, this))
		pa_operation_unref(op);
}

void IOEngine::timing(pa_stream* s)
{
	const pa_timing_info* i = pa_stream_get_timing_info(s);
	const double perSecond = AudioGetHostClockFrequency();
	const double reported = AudioGetCurrentHostTime() - (i ? i->transport_usec : 0) * 1e-6 * perSecond;
	if (i && s == m_in && !i->write_index_corrupt)
		m_inLine.observe(double(i->write_index) / (m_config.inputChannels * sizeof(float)), reported - i->source_usec * 1e-6 * perSecond);
	else if (i && s == m_out && i->playing && !i->read_index_corrupt)
		m_outLine.observe(double(i->read_index) / (m_config.outputChannels * sizeof(float)), reported + i->sink_usec * 1e-6 * perSecond);
}

void IOEngine::inputReadable()
{
	const size_t channels = m_config.inputChannels, frameBytes = channels * sizeof(float);
	const int64_t capacity = m_ring.size() / channels;
	requestTiming(m_in, m_captured, &m_inTimingAt);

	while (pa_stream_readable_size(m_in) > 0)
	{
		const void* data;
		size_t bytes;
		if (pa_stream_peek(m_in, &data, &bytes) < 0 || !bytes)
			break;
		// A hole (null data) is silence of that length.
		for (size_t done = 0, frames = bytes / frameBytes; done < frames; )
		{
			const size_t at = m_captured % capacity, n = std::min<size_t>(frames - done, capacity - at);
			if (data)
				std::memcpy(&m_ring[at * channels], static_cast<const float*>(data) + done * channels, n * frameBytes);
			else
				std::fill_n(&m_ring[at * channels], n * channels, 0.0f);
			done += n;
			m_captured += n;
		}
		pa_stream_drop(m_in);
	}

	if (m_out)
	{
		// The reader fell behind by the whole ring: what it had not read is gone.
		if (m_inputPrimed && m_captured - m_head > capacity)
		{
			m_head = m_captured - kPrimeCycles * int64_t(m_config.frames);
			m_stats.discontinuities++;
		}
		return;
	}
	if (!m_inLine.valid())
	{
		m_head = m_captured;
		return;
	}
	if (m_captured - m_head > capacity)
	{
		m_frame += m_captured - capacity - m_head;
		m_head = m_captured - capacity;
		m_stats.discontinuities++;
	}
	while (m_state == Running && !quitting() && m_captured - m_head >= m_config.frames)
		cycle();
}

// Ties the capture stream to the output timeline once enough of it is waiting.
bool IOEngine::primeInput()
{
	const int64_t need = kPrimeCycles * int64_t(m_config.frames);
	if (m_captured < need || !m_inLine.valid() || !m_outLine.valid())
		return false;
	m_head = m_captured - need;
	m_captureOffset = std::round(m_outLine.sampleForHost(m_inLine.hostForSample(m_head))) - m_head;
	return m_inputPrimed = true;
}

void IOEngine::popInput()
{
	const size_t channels = m_config.inputChannels, frames = m_config.frames;
	const int64_t capacity = m_ring.size() / channels;
	const size_t available = std::clamp<int64_t>(m_captured - m_head, 0, frames);
	for (size_t done = 0; done < available; )
	{
		const size_t at = (m_head + done) % capacity, n = std::min(available - done, size_t(capacity) - at);
		std::memcpy(&m_inBuffer[done * channels], &m_ring[at * channels], n * channels * sizeof(float));
		done += n;
	}
	std::fill(m_inBuffer.begin() + available * channels, m_inBuffer.end(), 0.0f);
	// Frames that arrive after their cycle are skipped, which keeps the rest
	// at the right sample time. A whole missing cycle means the streams have
	// drifted apart, so they are tied together again.
	m_head += frames;
	if (available < frames)
		m_stats.underruns++;
	if (!available && m_out)
	{
		m_inputPrimed = false;
		m_stats.discontinuities++;
	}
}

void IOEngine::fill(AudioTimeStamp* ts, double sample, const Timeline& line)
{
	std::memset(ts, 0, sizeof(*ts));
	ts->mSampleTime = sample;
	ts->mFlags = kAudioTimeStampSampleTimeValid;
	if (line.valid())
	{
		ts->mRateScalar = line.rateScalar();
		ts->mFlags |= kAudioTimeStampRateScalarValid;
	}
}

void IOEngine::outputWritable()
{
	const size_t cycleBytes = m_outBuffer.size() * sizeof(float);
	while (m_out && m_state == Running && !quitting() && pa_stream_writable_size(m_out) >= cycleBytes)
	{
		requestTiming(m_out, m_frame, &m_outTimingAt);
		if (m_in && !m_inputPrimed)
			primeInput();
		// Clients see their first cycle once the clock is known and input flows.
		if (!m_stats.cycles && (!m_outLine.valid() || (m_in && !m_inputPrimed)))
		{
			std::fill(m_outBuffer.begin(), m_outBuffer.end(), 0.0f);
			m_frame += m_config.frames;
		}
		else
			cycle();
		if (!m_out || pa_stream_write(m_out, m_outBuffer.data(), cycleBytes, nullptr, 0, PA_SEEK_RELATIVE) < 0)
			break;
	}
}

void IOEngine::cycle()
{
	const double frames = m_config.frames;
	const UInt64 begin = AudioGetCurrentHostTime();
	const bool hasInput = m_in, hasOutput = m_out;

	AudioTimeStamp now, inputTime = {}, outputTime = {};
	AudioBufferList input = {}, output = {};
	if (hasInput)
	{
		if (!hasOutput)
			m_captureOffset = m_frame - m_head;
		const double position = m_head;
		fill(&inputTime, position + m_captureOffset, m_inLine);
		if (m_inLine.valid())
		{
			inputTime.mHostTime = m_inLine.hostForSample(position);
			inputTime.mFlags |= kAudioTimeStampHostTimeValid;
		}
		if (!hasOutput || m_inputPrimed)
			popInput();
		else
			std::fill(m_inBuffer.begin(), m_inBuffer.end(), 0.0f);
		input.mNumberBuffers = 1;
		input.mBuffers[0] = { m_config.inputChannels, UInt32(m_inBuffer.size() * sizeof(float)), m_inBuffer.data() };
	}
	if (hasOutput)
	{
		fill(&outputTime, m_frame, m_outLine);
		outputTime.mHostTime = m_outLine.hostForSample(m_frame);
		outputTime.mFlags |= kAudioTimeStampHostTimeValid;
		std::fill(m_outBuffer.begin(), m_outBuffer.end(), 0.0f);
	}
	const Timeline& line = hasOutput ? m_outLine : m_inLine;
	fill(&now, line.sampleForHost(begin) + (hasOutput ? 0 : m_captureOffset), line);
	now.mHostTime = begin;
	now.mFlags |= kAudioTimeStampHostTimeValid;

	const double budget = frames / m_config.sampleRate * AudioGetHostClockFrequency();
	const bool interval = m_member && os_workgroup_interval_start(m_config.workgroup, begin, begin + UInt64(budget), nullptr) == 0;

	// A procedure may start or stop itself or others, so walk a copy.
	m_calling.assign(m_procs.begin(), m_procs.end());
	for (const IOProcEntry& e : m_calling)
	{
		if ((!e.proc && !e.block) || e.startSample >= m_frame + frames)
			continue;
		if (std::none_of(m_procs.begin(), m_procs.end(), [&](const IOProcEntry& p) { return p.id == e.id; }))
			continue;
		if (hasOutput)
		{
			std::fill(m_mixBuffer.begin(), m_mixBuffer.end(), 0.0f);
			output.mNumberBuffers = 1;
			output.mBuffers[0] = { m_config.outputChannels, UInt32(m_mixBuffer.size() * sizeof(float)), m_mixBuffer.data() };
		}
		if (e.block)
			e.block(&now, &input, &inputTime, &output, &outputTime);
		else
			e.proc(m_config.device, &now, &input, &inputTime, &output, &outputTime, e.clientData);
		for (size_t i = 0; i < m_outBuffer.size(); i++)
			m_outBuffer[i] += m_mixBuffer[i];
	}

	m_frame += frames;
	m_stats.cycles++;
	if (interval)
		(void) !os_workgroup_interval_finish(m_config.workgroup, nullptr);
	if (AudioGetCurrentHostTime() - begin > budget)
	{
		m_stats.overloads++;
		m_event(this, Overload);
	}
}

bool IOEngine::now(AudioTimeStamp* out)
{
	AudioTimeStamp in = {};
	in.mHostTime = AudioGetCurrentHostTime();
	in.mFlags = kAudioTimeStampHostTimeValid;
	out->mFlags = kAudioTimeStampSampleTimeValid | kAudioTimeStampHostTimeValid | kAudioTimeStampRateScalarValid;
	return translate(&in, out);
}

bool IOEngine::translate(const AudioTimeStamp* in, AudioTimeStamp* out)
{
	auto l = lock();
	const Timeline& line = m_config.outputChannels ? m_outLine : m_inLine;
	const double offset = m_config.outputChannels ? 0 : m_captureOffset;
	if (m_state != Running || !line.valid())
		return false;
	double sample, host;
	if (in->mFlags & kAudioTimeStampSampleTimeValid)
	{
		sample = in->mSampleTime;
		host = line.hostForSample(sample - offset);
	}
	else
	{
		host = in->mHostTime;
		sample = line.sampleForHost(host) + offset;
	}
	// On entry the flags select the representations wanted.
	const UInt32 wanted = out->mFlags & (kAudioTimeStampSampleHostTimeValid | kAudioTimeStampRateScalarValid);
	std::memset(out, 0, sizeof(*out));
	if (wanted & kAudioTimeStampSampleTimeValid)
		out->mSampleTime = sample;
	if (wanted & kAudioTimeStampHostTimeValid)
		out->mHostTime = in->mFlags & kAudioTimeStampHostTimeValid ? in->mHostTime : UInt64(std::max(0.0, host));
	if (wanted & kAudioTimeStampRateScalarValid)
		out->mRateScalar = line.rateScalar();
	out->mFlags = wanted;
	return true;
}

IOStatistics IOEngine::statistics()
{
	auto l = lock();
	IOStatistics s = m_stats;
	s.discontinuities += m_outLine.discontinuities() + m_inLine.discontinuities();
	return s;
}

bool IOEngine::latency(bool input, UInt32* outFrames)
{
	auto l = lock();
	const Timeline& line = input ? m_inLine : m_outLine;
	if (m_state != Running || !line.valid())
		return false;
	const double now = AudioGetCurrentHostTime();
	const double ticks = std::max(0.0, input ? now - line.hostForSample(m_head) : line.hostForSample(m_frame) - now);
	*outFrames = ticks / AudioGetHostClockFrequency() * m_config.sampleRate;
	return true;
}
