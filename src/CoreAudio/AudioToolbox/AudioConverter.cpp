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
#include <AudioToolbox/AudioConverter.h>
#include "Codec.h"
#include "PCM.h"
#include <algorithm>
#include <cmath>
#include <cstring>
#include <memory>
#include <string>
#include <vector>
extern "C" {
#include <libavutil/channel_layout.h>
#include <libavutil/mem.h>
#include <libavutil/opt.h>
#include <libswresample/swresample.h>
}

// Input packets are unpacked or decoded to double, one queue per channel, then
// channel-mapped, resampled, and packed or encoded. Stages that are not needed
// are skipped, and capacity is kept so that steady PCM conversion does not
// allocate.
namespace {

struct Fifo
{
	std::vector<std::vector<double>> channel;
	size_t head = 0;

	size_t frames() const { return channel.empty() ? 0 : channel[0].size() - head; }
	void clear()
	{
		for (auto& c : channel)
			c.clear();
		head = 0;
	}
	// Room for n more frames; the caller fills or shrinks it.
	size_t grow(size_t n)
	{
		if (head && head >= channel[0].size() - head)
		{
			for (auto& c : channel)
				c.erase(c.begin(), c.begin() + head);
			head = 0;
		}
		const size_t at = channel[0].size();
		for (auto& c : channel)
			c.resize(at + n);
		return at;
	}
	void drop(size_t n) { head += n; if (!frames()) clear(); }
	const double* data(size_t c) const { return channel[c].data() + head; }
};

struct Packet
{
	std::vector<uint8_t> bytes;
	UInt32 frames;
};

struct ABL
{
	explicit ABL(UInt32 n) : storage(sizeof(AudioBufferList) + n * sizeof(AudioBuffer)) { get()->mNumberBuffers = n; }
	AudioBufferList* get() { return reinterpret_cast<AudioBufferList*>(storage.data()); }
	std::vector<uint8_t> storage;
};

bool validRate(double r) { return std::isfinite(r) && r >= 1 && r <= 1e7; }

}

struct OpaqueAudioConverter
{
	OpaqueAudioConverter(const AudioStreamBasicDescription& in, const AudioStreamBasicDescription& out) : m_in(in), m_out(out), m_input(1) {}
	~OpaqueAudioConverter()
	{
		closeResampler();
		avcodec_free_context(&m_decoder);
		avcodec_free_context(&m_encoder);
		av_frame_free(&m_frame);
		av_packet_free(&m_packet);
	}

	OSStatus open();
	void reset();
	OSStatus fill(AudioConverterComplexInputDataProc proc, void* user, UInt32* ioPackets, AudioBufferList* out, AudioStreamPacketDescription* descriptions);
	OSStatus convertBuffer(UInt32 inSize, const void* in, UInt32* ioSize, void* out);
	OSStatus convertComplex(UInt32 frames, const AudioBufferList* in, AudioBufferList* out);
	OSStatus info(AudioConverterPropertyID id, UInt32* size, Boolean* writable) const;
	OSStatus get(AudioConverterPropertyID id, UInt32* size, void* data);
	OSStatus set(AudioConverterPropertyID id, UInt32 size, const void* data);

private:
	bool resampling() const { return m_in.mSampleRate != m_out.mSampleRate; }
	UInt32 bytesPerPacket(const AudioStreamBasicDescription& f, const PCMFormat& pcm) const { return pcm.valid ? pcm.frameBytes() : f.mBytesPerPacket; }
	UInt32 maximumOutputPacket() const;
	OSStatus openResampler();
	void closeResampler();
	OSStatus openDecoder();
	OSStatus openEncoder();
	OSStatus pull(AudioConverterComplexInputDataProc proc, void* user, size_t wantFrames);
	OSStatus decode(const uint8_t* data, size_t size);
	void mapAndResample(size_t frames, bool end);
	void push(const double* const* channels, size_t frames);
	OSStatus encode(size_t frames);
	OSStatus takeEncoded();
	void finish();
	std::vector<uint8_t> compressionCookie() const;

	AudioStreamBasicDescription m_in, m_out;
	PCMFormat m_inPCM, m_outPCM;
	std::vector<SInt32> m_map;				// for each output channel, an input channel or -1
	std::vector<double> m_silence;
	std::vector<const double*> m_mapped;
	Fifo m_source, m_ready;					// before mapping, and in the output's rate and channels
	std::vector<Packet> m_packets;			// encoded
	size_t m_packetHead = 0;
	ABL m_input;

	std::vector<SwrContext*> m_resamplers;	// one per output channel, so any channel count works
	uint64_t m_resamplerIn = 0, m_resamplerOut = 0;
	UInt32 m_quality = kAudioConverterQuality_Medium, m_complexity = kAudioConverterSampleRateConverterComplexity_Normal;
	UInt32 m_primeMethod = kConverterPrimeMethod_Normal;

	AVCodecContext *m_decoder = nullptr, *m_encoder = nullptr;
	AVFrame* m_frame = nullptr;
	AVPacket* m_packet = nullptr;
	std::vector<uint8_t> m_decoderCookie;
	std::vector<UInt8> m_inLayout, m_outLayout;
	UInt32 m_bitRate = 0;
	uint64_t m_encodedIn = 0, m_encodedOut = 0;
	bool m_ended = false;

	friend OSStatus AudioConverterFillBuffer(AudioConverterRef, AudioConverterInputDataProc, void*, UInt32*, void*);
};

OSStatus OpaqueAudioConverter::open()
{
	if (!validRate(m_in.mSampleRate) || !validRate(m_out.mSampleRate) || !m_in.mChannelsPerFrame || !m_out.mChannelsPerFrame)
		return kAudioConverterErr_FormatNotSupported;
	m_inPCM = PCMFormat(m_in);
	m_outPCM = PCMFormat(m_out);
	const CodecInfo* decoder = codecForFormat(m_in.mFormatID);
	const CodecInfo* encoder = codecForFormat(m_out.mFormatID);
	if (!m_inPCM.valid && (!decoder || !avcodec_find_decoder(decoder->id)))
		return kAudioConverterErr_FormatNotSupported;
	if (!m_outPCM.valid && (!encoder || !avcodec_find_encoder(encoder->id)))
		return kAudioConverterErr_FormatNotSupported;
	if (!m_inPCM.valid && !m_in.mFramesPerPacket)
		m_in.mFramesPerPacket = decoder->framesPerPacket;
	if (!m_inPCM.valid || !m_outPCM.valid)
	{
		m_frame = av_frame_alloc();
		m_packet = av_packet_alloc();
		if (!m_frame || !m_packet)
			return kAudio_MemFullError;
	}

	m_input = ABL(m_inPCM.valid ? m_inPCM.buffers() : 1);
	m_source.channel.resize(m_in.mChannelsPerFrame);
	m_ready.channel.resize(m_out.mChannelsPerFrame);
	m_mapped.resize(m_out.mChannelsPerFrame);
	for (UInt32 i = 0; i < m_out.mChannelsPerFrame; i++)
		m_map.push_back(i < m_in.mChannelsPerFrame ? SInt32(i) : -1);
	if (!m_outPCM.valid)
		if (const OSStatus err = openEncoder())
			return err;
	return resampling() ? openResampler() : OSStatus(noErr);
}

void OpaqueAudioConverter::closeResampler()
{
	for (SwrContext*& r : m_resamplers)
		swr_free(&r);
	m_resamplers.clear();
	m_resamplerIn = m_resamplerOut = 0;
}

OSStatus OpaqueAudioConverter::openResampler()
{
	closeResampler();
	const bool linear = m_complexity == kAudioConverterSampleRateConverterComplexity_Linear;
	const bool mastering = m_complexity == kAudioConverterSampleRateConverterComplexity_Mastering;
	const int taps = linear ? 2 : mastering || m_quality >= kAudioConverterQuality_Max ? 256
		: m_quality >= kAudioConverterQuality_High ? 128 : m_quality >= kAudioConverterQuality_Medium ? 64 : 32;
	for (UInt32 i = 0; i < m_out.mChannelsPerFrame; i++)
	{
		SwrContext* r = nullptr;
#if AT_NEW_CHANNEL_LAYOUT
		AVChannelLayout mono;
		av_channel_layout_default(&mono, 1);
		if (swr_alloc_set_opts2(&r, &mono, AV_SAMPLE_FMT_DBLP, m_out.mSampleRate, &mono, AV_SAMPLE_FMT_DBLP, m_in.mSampleRate, 0, nullptr) < 0)
			return kAudio_MemFullError;
#else
		r = swr_alloc_set_opts(nullptr, AV_CH_LAYOUT_MONO, AV_SAMPLE_FMT_DBLP, m_out.mSampleRate, AV_CH_LAYOUT_MONO, AV_SAMPLE_FMT_DBLP, m_in.mSampleRate, 0, nullptr);
		if (!r)
			return kAudio_MemFullError;
#endif
		m_resamplers.push_back(r);
		av_opt_set_int(r, "filter_size", taps, 0);
		av_opt_set_int(r, "linear_interp", 1, 0);
		av_opt_set_int(r, "exact_rational", 1, 0);
		av_opt_set_double(r, "cutoff", taps >= 128 ? 0.985 : 0.97, 0);
		if (swr_init(r) < 0)
			return kAudioConverterErr_FormatNotSupported;
	}
	return noErr;
}

void OpaqueAudioConverter::reset()
{
	m_source.clear();
	m_ready.clear();
	m_packets.clear();
	m_packetHead = 0;
	m_encodedIn = m_encodedOut = 0;
	m_ended = false;
	if (m_decoder)
		avcodec_flush_buffers(m_decoder);
	if (m_encoder)
	{
		avcodec_free_context(&m_encoder);
		openEncoder();
	}
	if (resampling())
		openResampler();
}

// Fixed-point and integer frames from libavcodec as an ordinary PCM format.
static bool pcmForFrame(const AVFrame* f, UInt32 channels, PCMFormat* out)
{
	AudioStreamBasicDescription d = { double(f->sample_rate), kAudioFormatLinearPCM, 0, 0, 1, 0, channels, 0, 0 };
	const auto format = AVSampleFormat(f->format);
	const int size = av_get_bytes_per_sample(format);
	const bool planar = av_sample_fmt_is_planar(format);
	switch (av_get_packed_sample_fmt(format))
	{
		case AV_SAMPLE_FMT_U8: break;
		case AV_SAMPLE_FMT_S16: case AV_SAMPLE_FMT_S32: d.mFormatFlags = kAudioFormatFlagIsSignedInteger; break;
		case AV_SAMPLE_FMT_FLT: case AV_SAMPLE_FMT_DBL: d.mFormatFlags = kAudioFormatFlagIsFloat; break;
		default: return false;
	}
	d.mFormatFlags |= kAudioFormatFlagIsPacked | (planar ? kAudioFormatFlagIsNonInterleaved : 0);
	d.mBitsPerChannel = size * 8;
	d.mBytesPerFrame = d.mBytesPerPacket = size * (planar ? 1 : channels);
	*out = PCMFormat(d);
	return out->valid;
}

static bool setExtradata(AVCodecContext* c, const uint8_t* data, size_t size)
{
	c->extradata = static_cast<uint8_t*>(av_mallocz(size + AV_INPUT_BUFFER_PADDING_SIZE));
	if (!c->extradata)
		return false;
	memcpy(c->extradata, data, size);
	c->extradata_size = size;
	return true;
}

OSStatus OpaqueAudioConverter::openDecoder()
{
	const AVCodec* codec = avcodec_find_decoder(codecForFormat(m_in.mFormatID)->id);
	m_decoder = avcodec_alloc_context3(codec);
	if (!m_decoder)
		return kAudio_MemFullError;
#if AT_NEW_CHANNEL_LAYOUT
	av_channel_layout_default(&m_decoder->ch_layout, m_in.mChannelsPerFrame);
#else
	m_decoder->channels = m_in.mChannelsPerFrame;
#endif
	m_decoder->sample_rate = m_in.mSampleRate;
	m_decoder->block_align = m_in.mBytesPerPacket;
	const uint8_t* data = m_decoderCookie.data();
	size_t size = m_decoderCookie.size();
	std::vector<uint8_t> alac;
	if (size && codec->id == AV_CODEC_ID_AAC)
	{
		const uint8_t* config;
		size_t configSize;
		if (configFromEsds(data, size, &config, &configSize))
			data = config, size = configSize;
	}
	else if (size && codec->id == AV_CODEC_ID_ALAC && !(size >= 36 && !memcmp(data + 4, "alac", 4)))
	{
		// The decoder wants the whole atom around the 24-byte configuration.
		alac = { 0, 0, 0, 36, 'a', 'l', 'a', 'c', 0, 0, 0, 0 };
		alac.insert(alac.end(), data, data + size);
		data = alac.data(), size = alac.size();
	}
	if (size && !setExtradata(m_decoder, data, size))
		return kAudio_MemFullError;
	if (avcodec_open2(m_decoder, codec, nullptr) < 0)
	{
		avcodec_free_context(&m_decoder);
		return kAudioConverterErr_FormatNotSupported;
	}
	return noErr;
}

OSStatus OpaqueAudioConverter::openEncoder()
{
	const AVCodec* codec = avcodec_find_encoder(codecForFormat(m_out.mFormatID)->id);
	m_encoder = avcodec_alloc_context3(codec);
	if (!m_encoder)
		return kAudio_MemFullError;
#if AT_NEW_CHANNEL_LAYOUT
	av_channel_layout_default(&m_encoder->ch_layout, m_out.mChannelsPerFrame);
#else
	m_encoder->channels = m_out.mChannelsPerFrame;
	m_encoder->channel_layout = av_get_default_channel_layout(m_out.mChannelsPerFrame);
#endif
	m_encoder->sample_rate = m_out.mSampleRate;
	m_encoder->time_base = { 1, int(m_out.mSampleRate) };
	const UInt32 bits = m_out.mFormatFlags == kAppleLosslessFormatFlag_16BitSourceData ? 16
		: m_out.mFormatFlags && m_out.mFormatFlags <= kAppleLosslessFormatFlag_32BitSourceData ? 24
		: m_inPCM.valid && (m_inPCM.isFloat || m_inPCM.bits > 16) ? 24 : 16;
	const bool lossless = codec->id == AV_CODEC_ID_ALAC || codec->id == AV_CODEC_ID_FLAC;
	const bool wide = bits > 16;
	switch (codec->id)
	{
		case AV_CODEC_ID_ALAC: m_encoder->sample_fmt = wide ? AV_SAMPLE_FMT_S32P : AV_SAMPLE_FMT_S16P; break;
		case AV_CODEC_ID_FLAC: m_encoder->sample_fmt = wide ? AV_SAMPLE_FMT_S32 : AV_SAMPLE_FMT_S16; break;
		case AV_CODEC_ID_ADPCM_IMA_QT: m_encoder->sample_fmt = AV_SAMPLE_FMT_S16P; break;
		case AV_CODEC_ID_AMR_NB: case AV_CODEC_ID_GSM_MS: case AV_CODEC_ID_MP2: m_encoder->sample_fmt = AV_SAMPLE_FMT_S16; break;
		case AV_CODEC_ID_OPUS: m_encoder->sample_fmt = AV_SAMPLE_FMT_FLT; break;
		default: m_encoder->sample_fmt = AV_SAMPLE_FMT_FLTP; break;
	}
	if (lossless && wide)
		m_encoder->bits_per_raw_sample = 24;
	m_encoder->flags |= AV_CODEC_FLAG_GLOBAL_HEADER;
	if (m_bitRate)
		m_encoder->bit_rate = m_bitRate;
	else if (codec->id == AV_CODEC_ID_GSM_MS)
		m_encoder->bit_rate = 13000;
	else if (!lossless)
		m_encoder->bit_rate = 64000 * m_out.mChannelsPerFrame;
	// The default search leaves clicks of a third of full scale in steady tones; the
	// tolerance in extaudiofile.c holds for this one.
	if (codec->id == AV_CODEC_ID_AAC)
		av_opt_set(m_encoder->priv_data, "aac_coder", "fast", 0);
	if (avcodec_open2(m_encoder, codec, nullptr) < 0)
	{
		avcodec_free_context(&m_encoder);
		return kAudioConverterErr_FormatNotSupported;
	}
	if (m_encoder->frame_size)
		m_out.mFramesPerPacket = m_encoder->frame_size;
	if (codec->id == AV_CODEC_ID_ADPCM_IMA_QT)
		m_out.mBytesPerPacket = 34 * m_out.mChannelsPerFrame;
	if (codec->id == AV_CODEC_ID_ALAC && !m_out.mFormatFlags)
		m_out.mFormatFlags = wide ? kAppleLosslessFormatFlag_24BitSourceData : kAppleLosslessFormatFlag_16BitSourceData;
	return noErr;
}

UInt32 OpaqueAudioConverter::maximumOutputPacket() const
{
	if (m_outPCM.valid)
		return m_outPCM.frameBytes();
	if (m_out.mBytesPerPacket)
		return m_out.mBytesPerPacket;
	switch (m_out.mFormatID)
	{
		case kAudioFormatMPEG4AAC: return 768 * m_out.mChannelsPerFrame;	// 6144 bits a channel
		case kAudioFormatMPEGLayer3: return 1441;
		default: return 64 + m_out.mFramesPerPacket * m_out.mChannelsPerFrame * 4;
	}
}

// Hands finished frames, already in the input's rate and channels, onwards.
void OpaqueAudioConverter::mapAndResample(size_t frames, bool end)
{
	const size_t outChannels = m_out.mChannelsPerFrame;
	if (m_silence.size() < frames)
		m_silence.resize(frames);
	for (size_t c = 0; c < outChannels; c++)
		m_mapped[c] = m_map[c] < 0 || !frames ? m_silence.data() : m_source.data(m_map[c]);
	if (!resampling())
	{
		if (frames)
		{
			const size_t at = m_ready.grow(frames);
			for (size_t c = 0; c < outChannels; c++)
				memcpy(m_ready.channel[c].data() + at, m_mapped[c], frames * sizeof(double));
		}
	}
	else if (frames || end)
	{
		const double ratio = m_out.mSampleRate / m_in.mSampleRate;
		m_resamplerIn += frames;
		const size_t room = size_t(std::ceil((frames + 1024) * ratio)) + 4096;
		const size_t at = m_ready.grow(room);
		int got = 0;
		for (size_t c = 0; c < outChannels; c++)
		{
			int n = 0;
			const auto step = [&](const double* in, int count) {
				uint8_t* out = reinterpret_cast<uint8_t*>(m_ready.channel[c].data() + at + n);
				const uint8_t* source = reinterpret_cast<const uint8_t*>(in);
				const int r = swr_convert(m_resamplers[c], &out, room - n, in ? &source : nullptr, count);
				n += std::max(0, r);
			};
			if (frames)
				step(m_mapped[c], frames);
			if (end)
				step(nullptr, 0);
			got = n;
		}
		size_t keep = got;
		if (end)
		{
			// The whole stream lasts exactly as long as it did at the input rate.
			const uint64_t total = std::llround(m_resamplerIn * ratio);
			keep = std::min<uint64_t>(total > m_resamplerOut ? total - m_resamplerOut : 0, room);
			for (size_t c = 0; c < outChannels; c++)
				if (keep > size_t(got))
					std::fill_n(m_ready.channel[c].begin() + at + got, keep - got, 0.0);
		}
		for (auto& c : m_ready.channel)
			c.resize(at + keep);
		m_resamplerOut += keep;
	}
	m_source.drop(frames);
}

OSStatus OpaqueAudioConverter::decode(const uint8_t* data, size_t size)
{
	if (!m_decoder)
		if (const OSStatus err = openDecoder())
			return err;
	if (data)
	{
		if (av_new_packet(m_packet, size) < 0)
			return kAudio_MemFullError;
		memcpy(m_packet->data, data, size);
	}
	const int sent = avcodec_send_packet(m_decoder, data ? m_packet : nullptr);
	av_packet_unref(m_packet);
	if (sent < 0 && sent != AVERROR_EOF)
		return kAudioConverterErr_UnspecifiedError;
	while (avcodec_receive_frame(m_decoder, m_frame) >= 0)
	{
		PCMFormat pcm;
		const UInt32 have = avChannels(m_decoder);
		if (pcmForFrame(m_frame, have, &pcm))
		{
			const size_t at = m_source.grow(m_frame->nb_samples);
			for (UInt32 c = 0; c < m_in.mChannelsPerFrame; c++)
			{
				double* to = m_source.channel[c].data() + at;
				if (c < have)
					pcm.read(m_frame->extended_data[pcm.interleaved ? 0 : c] + (pcm.interleaved ? c * pcm.bytes : 0), pcm.frameBytes(), to, m_frame->nb_samples);
				else
					std::fill_n(to, m_frame->nb_samples, 0.0);
			}
		}
		av_frame_unref(m_frame);
	}
	return noErr;
}

// Asks the client for input worth about `wantFrames`. A client that returns no
// packets has ended the stream; one that returns an error has only paused it.
OSStatus OpaqueAudioConverter::pull(AudioConverterComplexInputDataProc proc, void* user, size_t wantFrames)
{
	AudioBufferList* list = m_input.get();
	for (UInt32 i = 0; i < list->mNumberBuffers; i++)
		list->mBuffers[i] = { m_inPCM.valid && !m_inPCM.interleaved ? 1 : m_in.mChannelsPerFrame, 0, nullptr };
	const UInt32 perPacket = m_inPCM.valid ? 1 : std::max<UInt32>(1, m_in.mFramesPerPacket);
	UInt32 packets = std::max<size_t>(1, std::min<size_t>((wantFrames + perPacket - 1) / perPacket, 1 << 20));
	AudioStreamPacketDescription* descriptions = nullptr;
	const bool described = !m_inPCM.valid && !m_in.mBytesPerPacket;
	const OSStatus status = proc(this, &packets, list, described ? &descriptions : nullptr, user);
	if (status)
		packets = 0;
	if (!packets)
	{
		if (!status)
			finish();
		return status;
	}

	if (m_inPCM.valid)
	{
		for (UInt32 i = 0; i < list->mNumberBuffers; i++)
			if (!list->mBuffers[i].mData || uint64_t(packets) * m_inPCM.frameBytes() > list->mBuffers[i].mDataByteSize)
				return kAudioConverterErr_InvalidInputSize;
		const size_t at = m_source.grow(packets);
		for (UInt32 c = 0; c < m_in.mChannelsPerFrame; c++)
			m_inPCM.read(*list, 0, c, m_source.channel[c].data() + at, packets);
	}
	else
	{
		const auto* data = static_cast<const uint8_t*>(list->mBuffers[0].mData);
		const UInt32 size = list->mBuffers[0].mDataByteSize;
		if (!data)
			return kAudioConverterErr_InvalidInputSize;
		if (described && !descriptions)
			return kAudioConverterErr_RequiresPacketDescriptionsError;
		for (UInt32 i = 0; i < packets; i++)
		{
			const SInt64 start = described ? descriptions[i].mStartOffset : SInt64(i) * m_in.mBytesPerPacket;
			const UInt32 length = described ? descriptions[i].mDataByteSize : m_in.mBytesPerPacket;
			if (start < 0 || start > size || length > size - start)
				return kAudioConverterErr_InvalidInputSize;
			if (const OSStatus err = decode(data + start, length))
				return err;
		}
	}
	mapAndResample(m_source.frames(), false);
	return noErr;
}

OSStatus OpaqueAudioConverter::takeEncoded()
{
	while (avcodec_receive_packet(m_encoder, m_packet) >= 0)
	{
		if (!m_packet->size)	// only carries an updated stream header
		{
			av_packet_unref(m_packet);
			continue;
		}
		// The last packet's duration can be shorter, but it decodes to a whole one.
		const UInt32 frames = m_out.mFramesPerPacket ? m_out.mFramesPerPacket : m_packet->duration;
		m_packets.push_back({ { m_packet->data, m_packet->data + m_packet->size }, frames });
		m_encodedOut += frames;
		av_packet_unref(m_packet);
	}
	return noErr;
}

OSStatus OpaqueAudioConverter::encode(size_t frames)
{
	m_frame->nb_samples = frames;
	m_frame->format = m_encoder->sample_fmt;
	m_frame->sample_rate = m_encoder->sample_rate;
	m_frame->pts = m_encodedIn;
#if AT_NEW_CHANNEL_LAYOUT
	av_channel_layout_copy(&m_frame->ch_layout, &m_encoder->ch_layout);
#else
	m_frame->channels = m_encoder->channels;
	m_frame->channel_layout = m_encoder->channel_layout;
#endif
	PCMFormat pcm;
	if (av_frame_get_buffer(m_frame, 0) < 0 || !pcmForFrame(m_frame, m_out.mChannelsPerFrame, &pcm))
	{
		av_frame_unref(m_frame);
		return kAudio_MemFullError;
	}
	for (UInt32 c = 0; c < m_out.mChannelsPerFrame; c++)
		pcm.write(m_ready.data(c), m_frame->extended_data[pcm.interleaved ? 0 : c] + (pcm.interleaved ? c * pcm.bytes : 0), pcm.frameBytes(), frames);
	m_ready.drop(frames);
	m_encodedIn += frames;
	const int sent = avcodec_send_frame(m_encoder, m_frame);
	av_frame_unref(m_frame);
	return sent < 0 ? OSStatus(kAudioConverterErr_UnspecifiedError) : takeEncoded();
}

void OpaqueAudioConverter::finish()
{
	if (m_ended)
		return;
	m_ended = true;
	if (!m_inPCM.valid && m_decoder)
		decode(nullptr, 0);
	mapAndResample(m_source.frames(), true);
}

OSStatus OpaqueAudioConverter::fill(AudioConverterComplexInputDataProc proc, void* user, UInt32* ioPackets,
	AudioBufferList* out, AudioStreamPacketDescription* descriptions)
{
	if (!proc || !ioPackets || !out)
		return kAudio_ParamError;
	const UInt32 want = *ioPackets;
	*ioPackets = 0;
	const UInt32 buffers = m_outPCM.valid ? m_outPCM.buffers() : 1;
	if (out->mNumberBuffers < buffers)
		return kAudio_ParamError;
	for (UInt32 i = 0; i < buffers; i++)
		if (!out->mBuffers[i].mData || (m_outPCM.valid && uint64_t(want) * m_outPCM.frameBytes() > out->mBuffers[i].mDataByteSize))
			return kAudioConverterErr_InvalidOutputSize;

	OSStatus status = noErr;
	if (m_outPCM.valid)
	{
		UInt32 done = 0;
		const double ratio = m_in.mSampleRate / m_out.mSampleRate;
		while (done < want)
		{
			const UInt32 n = std::min<size_t>(want - done, m_ready.frames());
			if (n)
			{
				for (UInt32 c = 0; c < m_out.mChannelsPerFrame; c++)
					m_outPCM.write(m_ready.data(c), *out, done, c, n);
				m_ready.drop(n);
				done += n;
			}
			else if (m_ended || (status = pull(proc, user, std::ceil((want - done) * ratio))))
				break;
		}
		for (UInt32 i = 0; i < buffers; i++)
			out->mBuffers[i].mDataByteSize = done * m_outPCM.frameBytes();
		*ioPackets = done;
		return status;
	}

	const UInt32 capacity = out->mBuffers[0].mDataByteSize;
	const UInt32 perPacket = m_out.mFramesPerPacket ? m_out.mFramesPerPacket : 4096;
	UInt32 used = 0, done = 0;
	bool flushed = false;
	while (done < want)
	{
		if (m_packetHead < m_packets.size())
		{
			const Packet& p = m_packets[m_packetHead];
			if (p.bytes.size() > capacity - used)
			{
				if (!done)
					status = kAudioConverterErr_InvalidOutputSize;
				break;
			}
			memcpy(static_cast<uint8_t*>(out->mBuffers[0].mData) + used, p.bytes.data(), p.bytes.size());
			if (descriptions)
				descriptions[done] = { SInt64(used), m_out.mFramesPerPacket ? 0 : p.frames, UInt32(p.bytes.size()) };
			used += p.bytes.size();
			done++;
			if (++m_packetHead == m_packets.size())
				m_packets.clear(), m_packetHead = 0;
		}
		else if (m_ready.frames() >= perPacket)
		{
			if ((status = encode(perPacket)))
				break;
		}
		else if (!m_ended)
		{
			if ((status = pull(proc, user, std::ceil((perPacket - m_ready.frames()) * m_in.mSampleRate / m_out.mSampleRate))))
				break;
		}
		else if (m_ready.frames())
		{
			const bool shortLast = m_encoder->codec->capabilities & (AV_CODEC_CAP_SMALL_LAST_FRAME | AV_CODEC_CAP_VARIABLE_FRAME_SIZE);
			const size_t have = m_ready.frames();
			if (!shortLast)
				m_ready.grow(perPacket - have);	// silence
			if ((status = encode(shortLast ? have : perPacket)))
				break;
		}
		else if (!flushed)
		{
			flushed = true;
			avcodec_send_frame(m_encoder, nullptr);
			takeEncoded();
		}
		else
			break;
	}
	out->mBuffers[0].mDataByteSize = used;
	*ioPackets = done;
	return status;
}

OSStatus OpaqueAudioConverter::convertComplex(UInt32 frames, const AudioBufferList* in, AudioBufferList* out)
{
	if (!in || !out)
		return kAudio_ParamError;
	// Only conversions with no memory between calls are possible here.
	if (!m_inPCM.valid || !m_outPCM.valid || resampling())
		return kAudioConverterErr_OperationNotSupported;
	if (in->mNumberBuffers < m_inPCM.buffers() || out->mNumberBuffers < m_outPCM.buffers())
		return kAudio_ParamError;
	for (UInt32 i = 0; i < m_inPCM.buffers(); i++)
		if (!in->mBuffers[i].mData || in->mBuffers[i].mDataByteSize < uint64_t(frames) * m_inPCM.frameBytes())
			return kAudioConverterErr_InvalidInputSize;
	for (UInt32 i = 0; i < m_outPCM.buffers(); i++)
		if (!out->mBuffers[i].mData || out->mBuffers[i].mDataByteSize < uint64_t(frames) * m_outPCM.frameBytes())
			return kAudioConverterErr_InvalidOutputSize;
	if (m_silence.size() < frames)
		m_silence.resize(frames);
	Fifo& t = m_source;		// all channels are read first: `in` and `out` may be the same memory
	const size_t at = t.grow(frames);
	for (UInt32 c = 0; c < m_in.mChannelsPerFrame; c++)
		m_inPCM.read(*in, 0, c, t.channel[c].data() + at, frames);
	for (UInt32 c = 0; c < m_out.mChannelsPerFrame; c++)
		m_outPCM.write(m_map[c] < 0 ? m_silence.data() : t.channel[m_map[c]].data() + at, *out, 0, c, frames);
	for (auto& c : t.channel)
		c.resize(at);
	for (UInt32 i = 0; i < m_outPCM.buffers(); i++)
		out->mBuffers[i].mDataByteSize = frames * m_outPCM.frameBytes();
	return noErr;
}

OSStatus OpaqueAudioConverter::convertBuffer(UInt32 inSize, const void* in, UInt32* ioSize, void* out)
{
	if (!ioSize || !in || !out)
		return kAudio_ParamError;
	if (!m_inPCM.valid || !m_outPCM.valid || m_inPCM.buffers() != 1 || m_outPCM.buffers() != 1 || resampling())
		return kAudioConverterErr_OperationNotSupported;
	if (inSize % m_inPCM.frameBytes())
		return kAudioConverterErr_InvalidInputSize;
	const AudioBufferList from = { 1, { { m_in.mChannelsPerFrame, inSize, const_cast<void*>(in) } } };
	AudioBufferList to = { 1, { { m_out.mChannelsPerFrame, *ioSize, out } } };
	const OSStatus status = convertComplex(inSize / m_inPCM.frameBytes(), &from, &to);
	if (!status)
		*ioSize = to.mBuffers[0].mDataByteSize;
	return status;
}

std::vector<uint8_t> OpaqueAudioConverter::compressionCookie() const
{
	if (!m_encoder || !m_encoder->extradata_size)
		return {};
	const uint8_t* data = m_encoder->extradata;
	const size_t size = m_encoder->extradata_size;
	if (m_encoder->codec_id == AV_CODEC_ID_AAC)
	{
		std::vector<uint8_t> esds(esdsFromConfig(data, size, 0, nullptr, 0));
		esdsFromConfig(data, size, m_encoder->bit_rate, esds.data(), esds.size());
		return esds;
	}
	// The encoder supplies a whole 'alac' atom; the cookie is what follows it.
	const size_t skip = m_encoder->codec_id == AV_CODEC_ID_ALAC && size >= 36 ? 12 : 0;
	return { data + skip, data + size };
}

static const UInt32 kAACBitRates[] = { 32000, 40000, 48000, 56000, 64000, 72000, 80000, 96000, 112000, 128000, 144000, 160000, 192000, 224000, 256000, 288000, 320000 };

OSStatus OpaqueAudioConverter::info(AudioConverterPropertyID id, UInt32* size, Boolean* writable) const
{
	UInt32 n = sizeof(UInt32);
	bool canSet = false;
	switch (id)
	{
		case kAudioConverterPropertyMinimumInputBufferSize:
		case kAudioConverterPropertyMinimumOutputBufferSize:
		case kAudioConverterPropertyMaximumInputBufferSize:
		case kAudioConverterPropertyMaximumInputPacketSize:
		case kAudioConverterPropertyMaximumOutputPacketSize:
		case kAudioConverterPropertyCalculateInputBufferSize:
		case kAudioConverterPropertyCalculateOutputBufferSize:
			break;
		case kAudioConverterCurrentInputStreamDescription:
		case kAudioConverterCurrentOutputStreamDescription:
			n = sizeof(AudioStreamBasicDescription);
			break;
		case kAudioConverterSampleRateConverterQuality:
		case kAudioConverterSampleRateConverterComplexity:
			if (!resampling())
				return kAudioConverterErr_PropertyNotSupported;
			canSet = true;
			break;
		case kAudioConverterPrimeMethod:
			canSet = true;
			break;
		case kAudioConverterPrimeInfo:
			n = sizeof(AudioConverterPrimeInfo);
			break;
		case kAudioConverterChannelMap:
			n = m_map.size() * sizeof(SInt32);
			canSet = true;
			break;
		case kAudioConverterInputChannelLayout:
		case kAudioConverterOutputChannelLayout:
			n = (id == kAudioConverterInputChannelLayout ? m_inLayout : m_outLayout).size();
			canSet = true;
			break;
		case kAudioConverterDecompressionMagicCookie:
			if (m_inPCM.valid)
				return kAudioConverterErr_PropertyNotSupported;
			n = m_decoderCookie.size();
			canSet = true;
			break;
		case kAudioConverterCompressionMagicCookie:
			n = compressionCookie().size();
			if (!n)
				return kAudioConverterErr_PropertyNotSupported;
			break;
		case kAudioConverterEncodeBitRate:
			if (!m_encoder)
				return kAudioConverterErr_PropertyNotSupported;
			canSet = true;
			break;
		case kAudioConverterApplicableEncodeBitRates:
		case kAudioConverterAvailableEncodeBitRates:
			if (m_out.mFormatID != kAudioFormatMPEG4AAC)
				return kAudioConverterErr_PropertyNotSupported;
			n = sizeof(kAACBitRates) / sizeof(UInt32) * sizeof(AudioValueRange);
			break;
		default:
			return kAudioConverterErr_PropertyNotSupported;
	}
	if (size)
		*size = n;
	if (writable)
		*writable = canSet;
	return noErr;
}

OSStatus OpaqueAudioConverter::get(AudioConverterPropertyID id, UInt32* size, void* data)
{
	if (!size || !data)
		return kAudio_ParamError;
	UInt32 needed;
	if (const OSStatus err = info(id, &needed, nullptr))
		return err;
	if (*size < needed)
		return kAudioConverterErr_BadPropertySizeError;
	const auto put = [&](const void* from) { memcpy(data, from, needed); *size = needed; return OSStatus(noErr); };
	const auto number = [&](UInt32 v) { return put(&v); };

	const UInt32 inPacket = bytesPerPacket(m_in, m_inPCM), outPacket = maximumOutputPacket();
	const double inFrames = m_inPCM.valid ? 1 : std::max<UInt32>(1, m_in.mFramesPerPacket);
	const double outFrames = m_outPCM.valid ? 1 : std::max<UInt32>(1, m_out.mFramesPerPacket);
	const double ratio = m_out.mSampleRate / m_in.mSampleRate;
	switch (id)
	{
		case kAudioConverterPropertyMinimumInputBufferSize:
			return number(std::ceil(outFrames / ratio / inFrames) * std::max<UInt32>(inPacket, 1));
		case kAudioConverterPropertyMinimumOutputBufferSize:
			return number(outPacket);
		case kAudioConverterPropertyMaximumInputPacketSize:
			return number(inPacket ? inPacket : 768 * m_in.mChannelsPerFrame);
		case kAudioConverterPropertyMaximumInputBufferSize:
			return number(0xffffffff);
		case kAudioConverterPropertyMaximumOutputPacketSize:
			return number(outPacket);
		case kAudioConverterPropertyCalculateInputBufferSize:
		{
			// Given a size of output, enough input to produce it.
			const UInt32 out = *static_cast<UInt32*>(data);
			return number(std::ceil(out / outPacket * outFrames / ratio / inFrames) * (inPacket ? inPacket : 768 * m_in.mChannelsPerFrame));
		}
		case kAudioConverterPropertyCalculateOutputBufferSize:
		{
			const UInt32 in = *static_cast<UInt32*>(data);
			const double packets = inPacket ? in / inPacket : std::ceil(in / 128.0);
			return number(std::ceil(packets * inFrames * ratio / outFrames) * outPacket);
		}
		case kAudioConverterCurrentInputStreamDescription: return put(&m_in);
		case kAudioConverterCurrentOutputStreamDescription: return put(&m_out);
		case kAudioConverterSampleRateConverterQuality: return number(m_quality);
		case kAudioConverterSampleRateConverterComplexity: return number(m_complexity);
		case kAudioConverterPrimeMethod: return number(m_primeMethod);
		case kAudioConverterPrimeInfo:
		{
			AudioConverterPrimeInfo p = {};
			if (m_encoder)
			{
				p.leadingFrames = m_encoder->initial_padding;
				const uint64_t real = m_encodedIn + p.leadingFrames;
				p.trailingFrames = m_ended && m_encodedOut > real ? m_encodedOut - real : 0;
			}
			return put(&p);
		}
		case kAudioConverterChannelMap: return put(m_map.data());
		case kAudioConverterInputChannelLayout: return put(m_inLayout.data());
		case kAudioConverterOutputChannelLayout: return put(m_outLayout.data());
		case kAudioConverterDecompressionMagicCookie: return put(m_decoderCookie.data());
		case kAudioConverterCompressionMagicCookie: return put(compressionCookie().data());
		case kAudioConverterEncodeBitRate: return number(m_encoder->bit_rate);
		case kAudioConverterApplicableEncodeBitRates:
		case kAudioConverterAvailableEncodeBitRates:
			for (size_t i = 0; i < needed / sizeof(AudioValueRange); i++)
				static_cast<AudioValueRange*>(data)[i] = { double(kAACBitRates[i]), double(kAACBitRates[i]) };
			*size = needed;
			return noErr;
	}
	return kAudioConverterErr_PropertyNotSupported;
}

OSStatus OpaqueAudioConverter::set(AudioConverterPropertyID id, UInt32 size, const void* data)
{
	Boolean writable;
	UInt32 needed;
	if (const OSStatus err = info(id, &needed, &writable))
		return err;
	if (!writable)
		return kAudioConverterErr_OperationNotSupported;
	if (!data)
		return kAudio_ParamError;
	const auto* bytes = static_cast<const uint8_t*>(data);
	switch (id)
	{
		case kAudioConverterChannelMap:
		{
			if (size != needed)
				return kAudioConverterErr_BadPropertySizeError;
			const auto* map = static_cast<const SInt32*>(data);
			for (size_t i = 0; i < m_map.size(); i++)
				if (map[i] < -1 || map[i] >= SInt32(m_in.mChannelsPerFrame))
					return kAudio_ParamError;
			m_map.assign(map, map + m_map.size());
			return noErr;
		}
		case kAudioConverterInputChannelLayout: m_inLayout.assign(bytes, bytes + size); return noErr;
		case kAudioConverterOutputChannelLayout: m_outLayout.assign(bytes, bytes + size); return noErr;
		case kAudioConverterDecompressionMagicCookie:
			m_decoderCookie.assign(bytes, bytes + size);
			avcodec_free_context(&m_decoder);
			return noErr;
	}
	if (size != sizeof(UInt32))
		return kAudioConverterErr_BadPropertySizeError;
	const UInt32 value = *static_cast<const UInt32*>(data);
	switch (id)
	{
		case kAudioConverterSampleRateConverterQuality:
			m_quality = std::min<UInt32>(value, kAudioConverterQuality_Max);
			return openResampler();
		case kAudioConverterSampleRateConverterComplexity:
			m_complexity = value;
			return openResampler();
		case kAudioConverterPrimeMethod:
			if (value > kConverterPrimeMethod_None)
				return kAudio_ParamError;
			m_primeMethod = value;
			return noErr;
		case kAudioConverterEncodeBitRate:
			m_bitRate = value;
			avcodec_free_context(&m_encoder);
			return openEncoder();
	}
	return kAudioConverterErr_PropertyNotSupported;
}

OSStatus AudioConverterNew(const AudioStreamBasicDescription* source, const AudioStreamBasicDescription* destination, AudioConverterRef* out)
{
	if (!source || !destination || !out)
		return kAudio_ParamError;
	*out = nullptr;
	av_log_set_level(AV_LOG_QUIET);		// failures are status codes; the client's stderr is its own
	auto c = std::make_unique<OpaqueAudioConverter>(*source, *destination);
	const OSStatus status = c->open();
	if (!status)
		*out = c.release();
	return status;
}

// Every codec here is software, so a class restriction changes nothing.
OSStatus AudioConverterNewSpecific(const AudioStreamBasicDescription* source, const AudioStreamBasicDescription* destination, UInt32,
	const AudioClassDescription*, AudioConverterRef* out)
{
	return AudioConverterNew(source, destination, out);
}

OSStatus AudioConverterDispose(AudioConverterRef c)
{
	if (!c)
		return kAudio_ParamError;
	delete c;
	return noErr;
}

OSStatus AudioConverterReset(AudioConverterRef c)
{
	if (!c)
		return kAudio_ParamError;
	c->reset();
	return noErr;
}

OSStatus AudioConverterGetPropertyInfo(AudioConverterRef c, AudioConverterPropertyID id, UInt32* size, Boolean* writable)
{
	return c ? c->info(id, size, writable) : OSStatus(kAudio_ParamError);
}

OSStatus AudioConverterGetProperty(AudioConverterRef c, AudioConverterPropertyID id, UInt32* size, void* data)
{
	return c ? c->get(id, size, data) : OSStatus(kAudio_ParamError);
}

OSStatus AudioConverterSetProperty(AudioConverterRef c, AudioConverterPropertyID id, UInt32 size, const void* data)
{
	return c ? c->set(id, size, data) : OSStatus(kAudio_ParamError);
}

OSStatus AudioConverterFillComplexBuffer(AudioConverterRef c, AudioConverterComplexInputDataProc proc, void* user, UInt32* packets,
	AudioBufferList* out, AudioStreamPacketDescription* descriptions)
{
	return c ? c->fill(proc, user, packets, out, descriptions) : OSStatus(kAudio_ParamError);
}

OSStatus AudioConverterConvertComplexBuffer(AudioConverterRef c, UInt32 frames, const AudioBufferList* in, AudioBufferList* out)
{
	return c ? c->convertComplex(frames, in, out) : OSStatus(kAudio_ParamError);
}

OSStatus AudioConverterConvertBuffer(AudioConverterRef c, UInt32 inSize, const void* in, UInt32* ioSize, void* out)
{
	return c ? c->convertBuffer(inSize, in, ioSize, out) : OSStatus(kAudio_ParamError);
}

// The older call has no packet descriptions, so it is for constant bit rates.
OSStatus AudioConverterFillBuffer(AudioConverterRef c, AudioConverterInputDataProc proc, void* user, UInt32* ioSize, void* out)
{
	if (!c || !proc || !ioSize || !out)
		return kAudio_ParamError;
	const UInt32 inPacket = c->bytesPerPacket(c->m_in, c->m_inPCM), outPacket = c->bytesPerPacket(c->m_out, c->m_outPCM);
	if (!inPacket || !outPacket || c->m_input.get()->mNumberBuffers != 1 || (c->m_outPCM.valid && c->m_outPCM.buffers() != 1))
		return kAudioConverterErr_OperationNotSupported;
	struct Context { AudioConverterInputDataProc proc; void* user; UInt32 packet; } context = { proc, user, inPacket };
	UInt32 packets = *ioSize / outPacket;
	AudioBufferList list = { 1, { { c->m_out.mChannelsPerFrame, *ioSize, out } } };
	const OSStatus status = c->fill([](AudioConverterRef c, UInt32* packets, AudioBufferList* data, AudioStreamPacketDescription**, void* p) {
			auto* x = static_cast<Context*>(p);
			UInt32 size = *packets * x->packet;
			void* bytes = nullptr;
			const OSStatus status = x->proc(c, &size, &bytes, x->user);
			data->mBuffers[0].mData = bytes;
			data->mBuffers[0].mDataByteSize = size;
			*packets = size / x->packet;
			return status;
		}, &context, &packets, &list, nullptr);
	*ioSize = list.mBuffers[0].mDataByteSize;
	return status;
}
