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

#ifndef COREAUDIO_IOENGINE_H
#define COREAUDIO_IOENGINE_H
#include "Pulse.h"
#include "Timeline.h"
#include <CoreAudio/AudioHardware.h>
#include <vector>
#include <os/workgroup.h>

struct IOConfig
{
	AudioObjectID device = kAudioObjectUnknown;
	std::string sink, source;	// PulseAudio names; empty when that direction is absent
	UInt32 outputChannels = 0, inputChannels = 0;
	pa_channel_map outputMap = {}, inputMap = {};
	double sampleRate = 48000;
	UInt32 frames = 512;		// per I/O cycle
	os_workgroup_interval_t workgroup = nullptr;	// joined by the I/O thread; may be null
};

struct IOProcEntry
{
	AudioDeviceIOProcID id;
	AudioDeviceIOProc proc;		// null for a client that only keeps the device running
	void* clientData;
	AudioDeviceIOBlock block;
	double startSample;		// not called before the cycle that contains this sample
};

struct IOStatistics
{
	uint64_t cycles, underruns, overloads, discontinuities;
};

// Runs one device's I/O cycles over PulseAudio streams.
//
// The playback stream paces the cycles; a device with only input is paced by
// its capture stream. Both directions share one sample timeline: a captured
// frame carries the sample time at which the device was playing when it was
// captured, so a recording lines up with playback without further correction.
class IOEngine : public PulseConnection
{
public:
	enum Event { Overload, StoppedAbnormally };

	// `event` runs on the I/O thread.
	IOEngine(const IOConfig& config, std::function<void(IOEngine*, Event)> event);
	~IOEngine() override;

	// Starts the thread and waits until audio can flow, or until failure.
	OSStatus open();
	OSStatus waitReady();
	// Once it returns, no removed procedure is running (unless one of them is
	// the caller). Never call it, open() or lock() with the object lock held.
	void setProcs(const std::vector<IOProcEntry>& procs);

	bool now(AudioTimeStamp* out);
	bool translate(const AudioTimeStamp* in, AudioTimeStamp* out);
	IOStatistics statistics();
	// Measured frames between a cycle and its presentation or capture.
	bool latency(bool input, UInt32* outFrames);
	const IOConfig& config() const { return m_config; }
private:
	enum State { Opening, Running, Failed };

	void ready() override;
	void disconnected() override;
	void fail(OSStatus error);
	pa_stream* makeStream(bool input);
	static void streamState(pa_stream* s, void* self);
	void outputWritable();
	void inputReadable();
	void requestTiming(pa_stream* s, double position, double* last);
	void timing(pa_stream* s);
	bool primeInput();
	void cycle();
	void popInput();
	static void fill(AudioTimeStamp* ts, double sample, const Timeline& line);

	const IOConfig m_config;
	std::function<void(IOEngine*, Event)> m_event;
	State m_state = Opening;
	OSStatus m_error = noErr;
	pa_stream *m_out = nullptr, *m_in = nullptr;

	std::vector<IOProcEntry> m_procs, m_calling;
	std::vector<float> m_outBuffer, m_mixBuffer, m_inBuffer, m_ring;
	// Positions in the capture stream: frames received, and the next to hand out.
	int64_t m_captured = 0, m_head = 0;
	double m_captureOffset = 0;	// device sample time of capture position 0
	bool m_inputPrimed = false;
	double m_outTimingAt = -INFINITY, m_inTimingAt = -INFINITY;

	double m_frame = 0;		// sample time of the next cycle
	Timeline m_outLine, m_inLine;	// m_inLine is in capture positions
	IOStatistics m_stats = {};
	os_workgroup_join_token_s m_joined = {};
	bool m_member = false;
};

#endif
