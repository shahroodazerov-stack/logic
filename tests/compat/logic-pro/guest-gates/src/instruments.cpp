/* LINK: AudioToolbox CoreAudio CoreFoundation cxx */
/* AUSampler and DLSMusicDevice. The banks are made here, after the SoundFont 2.04 and DLS 2.2
 * specifications; expected sounds are computed from the samples that go into them. */
#include "auhelpers.h"
#include <atomic>
#include <fcntl.h>
#include <stdlib.h>
#include <string>
#include <sys/stat.h>
#include <thread>
#include <unistd.h>

static const double kRate = 48000;
static std::string directory;

/* ---------------------------------------------------------------- files */

typedef std::string Blob;
template <typename T> static Blob le(T v) { return Blob((const char*) &v, sizeof(T)); }
static Blob be(uint32_t v, int bytes) { Blob b; while (bytes--) b += char(v >> 8 * bytes); return b; }
static Blob pad(Blob b, size_t n) { b.resize(n); return b; }
static Blob chunk(const char* id, const Blob& body) { return Blob(id, 4) + le<uint32_t>(body.size()) + body + (body.size() & 1 ? Blob(1, 0) : Blob()); }
static Blob list(const char* type, const Blob& body) { return chunk("LIST", Blob(type, 4) + body); }
static Blob pcm16(const std::vector<Float32>& v) { Blob b; for (Float32 x : v) b += le<int16_t>(lrintf(x * 32768)); return b; }
static std::vector<Float32> sine(double frequency, double rate, size_t n, double amplitude = 0.5)
{
	std::vector<Float32> v(n);
	for (size_t i = 0; i < n; i++) v[i] = rint(amplitude * sin(2 * M_PI * frequency * i / rate) * 32768) / 32768;
	return v;
}
static std::string save(const std::string& name, const Blob& b)
{
	const std::string path = directory + "/" + name;
	FILE* f = fopen(path.c_str(), "w"); fwrite(b.data(), 1, b.size(), f); fclose(f);
	return path;
}
static CFURLRef url(const std::string& path) { return CFURLCreateFromFileSystemRepresentation(NULL, (const UInt8*) path.data(), path.size(), false); }
static Blob wave(const std::vector<Float32>& v, double rate, const Blob& extra = Blob())
{
	const Blob fmt = le<uint16_t>(1) + le<uint16_t>(1) + le<uint32_t>(rate) + le<uint32_t>(rate * 2) + le<uint16_t>(2) + le<uint16_t>(16);
	return chunk("fmt ", fmt) + extra + chunk("data", pcm16(v));
}
static Blob smplChunk(int key, uint32_t start, uint32_t last)
{
	Blob b(12, 0);
	b += le<uint32_t>(key) + Blob(12, 0) + le<uint32_t>(1) + Blob(4, 0);
	return chunk("smpl", b + Blob(8, 0) + le<uint32_t>(start) + le<uint32_t>(last) + Blob(8, 0));
}

/* An SF2 file: every instrument has one global zone and a zone per sample */
typedef std::vector<std::pair<int, int>> Gens;
struct SF2
{
	Blob smpl, shdr, inst, ibag, igen, phdr, pbag, pgen;
	int samples = 0;
	int sample(const std::vector<Float32>& v, double rate, int key, uint32_t loopStart = 0, uint32_t loopEnd = 0)
	{
		const uint32_t at = smpl.size() / 2;
		smpl += pcm16(v) + Blob(92, 0);
		shdr += pad("sample", 20) + le<uint32_t>(at) + le<uint32_t>(at + v.size()) + le<uint32_t>(at + loopStart) + le<uint32_t>(at + loopEnd) + le<uint32_t>(rate) + char(key) + Blob(3, 0) + le<uint16_t>(1);
		return samples++;
	}
	static void zone(Blob& bag, Blob& gen, const Gens& g)
	{
		bag += le<uint16_t>(gen.size() / 4) + le<uint16_t>(0);
		for (auto& x : g) gen += le<uint16_t>(x.first) + le<uint16_t>(x.second);
	}
	void preset(const char* name, int bank, int number, const Gens& presetGens, const std::vector<Gens>& zones)
	{
		phdr += pad(name, 20) + le<uint16_t>(number) + le<uint16_t>(bank) + le<uint16_t>(pbag.size() / 4) + Blob(12, 0);
		Gens g = presetGens;
		g.push_back({ 41, int(inst.size() / 22) });
		zone(pbag, pgen, g);
		inst += pad(name, 20) + le<uint16_t>(ibag.size() / 4);
		for (auto& z : zones) zone(ibag, igen, z);
	}
	Blob file()
	{
		SF2 c = *this;
		c.phdr = phdr + pad("EOP", 20) + le<uint16_t>(0) + le<uint16_t>(0) + le<uint16_t>(pbag.size() / 4) + Blob(12, 0);
		c.inst = inst + pad("EOI", 20) + le<uint16_t>(ibag.size() / 4);
		c.pbag += le<uint16_t>(pgen.size() / 4) + le<uint16_t>(0);
		c.ibag += le<uint16_t>(igen.size() / 4) + le<uint16_t>(0);
		c.pgen += Blob(4, 0); c.igen += Blob(4, 0);
		c.shdr += pad("EOS", 46);
		const Blob info = list("INFO", chunk("ifil", le<uint16_t>(2) + le<uint16_t>(4)) + chunk("INAM", Blob("Test bank\0", 10)));
		const Blob data = list("sdta", chunk("smpl", smpl)), pdta = list("pdta", chunk("phdr", c.phdr) + chunk("pbag", c.pbag) + chunk("pmod", Blob(10, 0)) + chunk("pgen", c.pgen)
				+ chunk("inst", c.inst) + chunk("ibag", c.ibag) + chunk("imod", Blob(10, 0)) + chunk("igen", c.igen) + chunk("shdr", c.shdr));
		return chunk("RIFF", Blob("sfbk") + info + data + pdta);
	}
};
static int range(int low, int high) { return high << 8 | low; }

/* 1: looped 1000 Hz at key 60, 2 velocity layers; 5: one shot; 7: filtered; 9: envelope */
static Blob testBank()
{
	SF2 b;
	const int loop = b.sample(sine(1000, kRate, 4800), kRate, 60, 480, 4800), octave = b.sample(sine(2000, kRate, 4800), kRate, 72, 480, 4800);
	const int shot = b.sample(sine(1000, kRate, 9600), kRate, 60);
	b.preset("Layers", 0, 1, { { 17, 0 } }, {
			{ { 43, range(0, 71) }, { 44, range(0, 63) }, { 54, 1 }, { 53, loop } }, { { 43, range(0, 71) }, { 44, range(64, 127) }, { 54, 1 }, { 53, octave } },
			{ { 43, range(72, 127) }, { 54, 1 }, { 53, loop } } });
	b.preset("Shot", 0, 5, {}, { { { 53, shot } } });
	b.preset("Filter", 0, 7, {}, { { { 8, 7000 }, { 54, 1 }, { 53, loop } } });	// 466 Hz
	b.preset("Envelope", 3, 9, { { 38, 1200 } }, { { { 34, -3986 }, { 36, 0 }, { 37, 200 }, { 38, -1200 }, { 54, 1 }, { 53, loop } } });
	b.preset("Until release", 0, 11, { { 52, 50 } }, { { { 54, 3 }, { 38, 1200 }, { 17, 500 }, { 53, loop } } });
	b.preset("Kit", 128, 0, {}, { { { 43, range(42, 42) }, { 57, 1 }, { 54, 1 }, { 58, 42 }, { 53, loop } }, { { 43, range(46, 46) }, { 57, 1 }, { 54, 1 }, { 58, 46 }, { 53, octave } } });
	return b.file();
}

static Blob wsmp(int key, int cents, double dB, bool loop, uint32_t start = 0, uint32_t length = 0)
{
	Blob b = le<uint32_t>(20) + le<uint16_t>(key) + le<int16_t>(cents) + le<int32_t>(dB * 655360) + le<uint32_t>(0) + le<uint32_t>(loop);
	if (loop) b += le<uint32_t>(16) + le<uint32_t>(0) + le<uint32_t>(start) + le<uint32_t>(length);
	return chunk("wsmp", b);
}
static Blob art(const std::vector<std::vector<int>>& connections)
{
	Blob b = le<uint32_t>(8) + le<uint32_t>(connections.size());
	for (auto& c : connections) b += le<uint16_t>(c[0]) + le<uint16_t>(0) + le<uint16_t>(c[1]) + le<uint16_t>(0) + le<int32_t>(c[2]);
	return list("lar2", chunk("art2", b));
}
static Blob dlsRegion(int low, int high, int cue, const Blob& more)
{
	return list("rgn2", chunk("rgnh", le<uint16_t>(low) + le<uint16_t>(high) + le<uint16_t>(0) + le<uint16_t>(127) + le<uint16_t>(0) + le<uint16_t>(0))
			+ more + chunk("wlnk", Blob(4, 0) + le<uint32_t>(1) + le<uint32_t>(cue)));
}
static Blob testDLS()
{
	const Blob w1 = list("wave", wave(sine(1000, kRate, 4800), kRate, wsmp(60, 0, 0, true, 480, 4320))), w2 = list("wave", wave(sine(3000, 24000, 2400), 24000, wsmp(60, 0, 0, true, 0, 2400)));
	auto ins = [](uint32_t bank, uint32_t number, const char* name, const Blob& regions, int count, const Blob& more) {
		return list("ins ", chunk("insh", le<uint32_t>(count) + le<uint32_t>(bank) + le<uint32_t>(number)) + list("lrgn", regions) + more + list("INFO", chunk("INAM", Blob(name) + Blob(1, 0))));
	};
	const int kTime = 65536;
	return chunk("RIFF", Blob("DLS ") + chunk("colh", le<uint32_t>(3)) + list("lins",
			ins(0, 1, "Split", dlsRegion(0, 59, 1, "") + dlsRegion(60, 127, 0, wsmp(60, 0, -6, true, 480, 4320)), 2, art({ { 0, 0x20a, 500 * 65536 }, { 0, 0x207, -1200 * kTime }, { 0, 0x209, 0 } }))
			+ ins(2 << 8 | 5, 4, "Variation", dlsRegion(0, 127, 0, art({ { 0, 4, 500 * 65536 }, { 3, 3, 0 } })), 1, "")
			+ ins(0x80000000, 0, "Drums", dlsRegion(38, 38, 1, wsmp(38, 0, 0, false)), 1, ""))
			+ chunk("ptbl", le<uint32_t>(8) + le<uint32_t>(2) + le<uint32_t>(0) + le<uint32_t>(w1.size())) + list("wvpl", w1 + w2)
			+ list("INFO", chunk("INAM", Blob("Test DLS\0", 9))));
}

/* ---------------------------------------------------------------- playing */

struct Player
{
	AudioUnit u;
	double now = 0;
	explicit Player(OSType subtype, bool start = true) : u(makeApple(kAudioUnitType_MusicDevice, subtype))
	{
		CHECK_EQ(setProperty(u, kAudioUnitProperty_StreamFormat, kAudioUnitScope_Output, 0, floatFormat(kRate, 2)), noErr);
		if (start) CHECK_EQ(AudioUnitInitialize(u), noErr);
	}
	~Player() { CHECK_EQ(AudioComponentInstanceDispose(u), noErr); }
	Buffers render(UInt32 frames, UInt32 slice = 512)
	{
		Buffers b(2, frames);
		CHECK_EQ(renderAll(u, b, slice, now), noErr);
		now += frames;
		return b;
	}
	void midi(int status, int data1, int data2 = 0, UInt32 offset = 0) { CHECK_EQ(MusicDeviceMIDIEvent(u, status, data1, data2, offset), noErr); }
	OSStatus load(const std::string& path, int type, int msb = kAUSampler_DefaultMelodicBankMSB, int program = 0, int lsb = 0)
	{
		AUSamplerInstrumentData d = { url(path), UInt8(type), UInt8(msb), UInt8(lsb), UInt8(program) };
		const OSStatus status = setProperty(u, kAUSamplerProperty_LoadInstrument, kAudioUnitScope_Global, 0, d);
		CFRelease(d.fileURL);
		return status;
	}
	OSStatus bank(const std::string& path)
	{
		CFURLRef r = url(path);
		const OSStatus status = setProperty(u, kMusicDeviceProperty_SoundBankURL, kAudioUnitScope_Global, 0, r);
		CFRelease(r);
		return status;
	}
};
static const double kCentre = M_SQRT1_2, kVolume = (100 / 127.) * (100 / 127.);
static double loud(int velocity) { return velocity / 127. * velocity / 127.; }
static bool silent(const Buffers& b, size_t from = 0) { double m = 0; for (auto& c : b.data) for (size_t i = from; i < c.size(); i++) m = std::max(m, double(fabs(c[i]))); return m < 2e-5; }

static void sine_without_an_instrument(void)
{
	for (OSType type : { OSType('samp'), OSType('dls ') })
	{
		Player p(type);
		CHECK(silent(p.render(512)));
		p.midi(0x90, 69, 127);
		Buffers b = p.render(48000);
		if (type == 'samp')
		{
			CHECK_NEAR(tone(b[0], 440, kRate, 4800), 0.5 * kCentre * kVolume, 0.003);
			CHECK_NEAR(rms(b[0], 4800) * M_SQRT2, 0.5 * kCentre * kVolume, 0.003);	// and nothing else
		}
		else
			CHECK(rms(b[0]) > 0.001);	// whichever bank the system has
		p.midi(0x80, 69, 0);
		p.render(48000 * 4);
		CHECK(silent(p.render(4800)));
	}
	AudioUnit u = makeApple(kAudioUnitType_MusicDevice, 'samp');
	CHECK_EQ(MusicDeviceMIDIEvent(u, 0x90, 60, 100, 0), kAudioUnitErr_Uninitialized);
	AudioStreamBasicDescription mono = floatFormat(kRate, 1);
	CHECK_EQ(setProperty(u, kAudioUnitProperty_StreamFormat, kAudioUnitScope_Output, 0, mono), kAudioUnitErr_FormatNotSupported);
	AudioComponentInstanceDispose(u);
}

static void audio_files(void)
{
	std::vector<Float32> s(6000);
	for (size_t i = 0; i < s.size(); i++) s[i] = rint(32768 * 0.6 * sin(i * i * 1e-5)) / 32768;
	const std::string plain = save("plain.wav", chunk("RIFF", Blob("WAVE") + wave(s, kRate)));
	/* samples come out as they are, at the frame the event names, however time is cut */
	std::vector<Float32> first;
	for (UInt32 slice : { 512, 64, 37, 1024 })
	{
		Player p('samp');
		CHECK_EQ(p.load(plain, kInstrumentType_Audiofile), noErr);
		p.midi(0x90, 60, 127, 33);
		Buffers b = p.render(8192, slice);
		double worst = 0;
		for (int i = 0; i < 8192; i++) worst = std::max(worst, fabs(b[0][i] - (i < 33 || i >= 6033 ? 0 : s[i - 33] * kCentre * kVolume)));
		CHECK(worst < 1e-6, "slice %u: %g", slice, worst);
		CHECK(b[0] == b[1]);
		p.midi(0x90, 67, 90, 100); p.midi(0xE0, 10, 80, 300); p.midi(0x80, 67, 0, 500);
		Buffers c = p.render(4096, slice);
		if (first.empty()) first = c[0];
		else CHECK(c[0] == first, "slice %u", slice);
	}
	/* pitch follows keys and the file's rate */
	const std::string half = save("tone.wav", chunk("RIFF", Blob("WAVE") + wave(sine(1000, 24000, 48000), 24000)));
	Player p('samp');
	CHECK_EQ(p.load(half, kInstrumentType_Audiofile), noErr);
	for (int key : { 48, 60, 67, 72 })
	{
		p.midi(0x90, key, 127);
		Buffers b = p.render(24000);
		const double f = 1000 * exp2((key - 60) / 12.);
		CHECK_NEAR(tone(b[0], f, kRate), 0.5 * kCentre * kVolume, 0.004);
		CHECK_NEAR(rms(b[0]) * M_SQRT2, 0.5 * kCentre * kVolume, 0.004);
		p.midi(0xB0, 120, 0); p.render(512);
	}
	/* a loop goes on for as long as the key is held, without a seam */
	const std::string looped = save("loop.wav", chunk("RIFF", Blob("WAVE") + wave(sine(1000, kRate, 960), kRate, smplChunk(72, 480, 959))));
	CHECK_EQ(p.load(looped, kInstrumentType_Audiofile), noErr);
	p.midi(0x90, 72, 127);
	Buffers b = p.render(96000);
	double worst = 0;
	for (int i = 0; i < 96000; i++) worst = std::max(worst, fabs(b[0][i] - 0.5 * kCentre * kVolume * sin(2 * M_PI * i / 48)));
	CHECK(worst < 4e-5, "%g", worst);
	/* AIFF says the same with other chunks */
	auto aiff = [](const char* id, const Blob& body) { return Blob(id, 4) + be(body.size(), 4) + body + (body.size() & 1 ? Blob(1, 0) : Blob()); };
	Blob samples;
	for (Float32 x : sine(1000, kRate, 960)) samples += be(uint16_t(lrintf(x * 32768)), 2);
	const Blob marks = be(2, 2) + be(1, 2) + be(480, 4) + Blob("\3abc", 4) + be(2, 2) + be(960, 4) + Blob("\2de\0", 4);
	const Blob inst = be(65, 1) + be(0, 1) + be(65, 1) + be(65, 1) + be(1, 1) + be(127, 1) + be(uint16_t(-6), 2) + be(1, 2) + be(1, 2) + be(2, 2) + be(0, 6);
	const std::string aif = save("loop.aif", Blob("FORM") + be(4 + 26 + 8 + marks.size() + 8 + inst.size() + 16 + samples.size(), 4) + "AIFF" + aiff("COMM", be(1, 2) + be(960, 4) + be(16, 2) + Blob("\x40\x0e\xbb\x80\0\0\0\0\0\0", 10))
			+ aiff("MARK", marks) + aiff("INST", inst) + aiff("SSND", Blob(8, 0) + samples));
	CHECK_EQ(p.load(aif, kInstrumentType_Audiofile), noErr);
	p.midi(0x90, 65, 127); p.midi(0x90, 66, 127);	// only one of them is in the range
	b = p.render(24000);
	CHECK_NEAR(tone(b[0], 1000, kRate), 0.5 * kCentre * kVolume * pow(10, -6 / 20.), 0.002);
	CHECK_NEAR(rms(b[0]) * M_SQRT2, 0.5 * kCentre * kVolume * pow(10, -6 / 20.), 0.002);
	/* several files: a key each */
	CFURLRef urls[] = { url(half), url(plain), url(looped) };
	CFArrayRef array = CFArrayCreate(NULL, (const void**) urls, 3, &kCFTypeArrayCallBacks);
	CHECK_EQ(setProperty(p.u, kAUSamplerProperty_LoadAudioFiles, kAudioUnitScope_Global, 0, array), noErr);
	CFRelease(array);
	for (CFURLRef u : urls) CFRelease(u);
	p.midi(0x90, 60, 127);
	b = p.render(24000);
	CHECK_NEAR(tone(b[0], 1000, kRate), 0.5 * kCentre * kVolume, 0.004);
	p.midi(0xB0, 120, 0); p.render(512); p.midi(0x90, 63, 127);
	CHECK(silent(p.render(512)));
	/* what can't be loaded leaves things as they were */
	CHECK_EQ(p.load(directory + "/missing.wav", kInstrumentType_Audiofile), kAudioUnitErr_InvalidFile);
	CHECK_EQ(p.load(save("junk.wav", "junk"), kInstrumentType_Audiofile), kAudioUnitErr_InvalidFile);
	CHECK_EQ(p.load(plain, kInstrumentType_EXS24), kAudioUnitErr_UnknownFileType);
	p.midi(0x90, 60, 127);
	CHECK(rms(p.render(2400)[0]) > 0.1);
}

static void sound_fonts(void)
{
	const std::string path = save("bank.sf2", testBank());
	Player p('samp');
	CHECK_EQ(p.load(path, kInstrumentType_SF2Preset, kAUSampler_DefaultMelodicBankMSB, 1), noErr);
	/* key and velocity ranges choose samples */
	const struct { int key, velocity; double frequency; } kLayers[] = { { 60, 40, 1000 }, { 60, 63, 1000 }, { 60, 64, 1000 }, { 60, 127, 1000 }, { 71, 100, 1000 * exp2(11 / 12.) }, { 72, 100, 2000 } };
	for (auto& l : kLayers)
	{
		p.midi(0x90, l.key, l.velocity);
		Buffers b = p.render(24000);
		CHECK_NEAR(tone(b[0], l.frequency, kRate) / (0.5 * kCentre * kVolume * loud(l.velocity)), 1, 0.01);
		p.midi(0xB0, 120, 0); p.render(512);
	}
	/* a filter: 1000 Hz above a cutoff of 466 Hz, 12 dB per octave */
	CHECK_EQ(p.load(path, kInstrumentType_SF2Preset, kAUSampler_DefaultMelodicBankMSB, 7), noErr);
	p.midi(0x90, 60, 127);
	Buffers b = p.render(24000);
	const double ratio = tan(M_PI * 1000 / kRate) / tan(M_PI * 466.16 / kRate);
	CHECK_NEAR(tone(b[0], 1000, kRate) / (0.5 * kCentre * kVolume), 1 / sqrt(1 + pow(ratio, 4)), 0.01);
	/* an envelope: 0.1 s attack, decays by 100 dB/s to 20 dB below, releases by 100 dB in 1 s (0.5 s doubled by the preset) */
	CHECK_EQ(p.load(path, kInstrumentType_SF2Preset, 3, 9), noErr);
	p.midi(0x90, 60, 127);
	b = p.render(48000);
	auto level = [&](double t) { const size_t i = t * kRate; return 20 * log10(tone(b[0], 1000, kRate, i - 480, i + 480) / (0.5 * kCentre * kVolume)); };
	CHECK_NEAR(level(0.05), -6, 0.3); CHECK_NEAR(level(0.2), -10, 0.5); CHECK_NEAR(level(0.25), -15, 0.5); CHECK_NEAR(level(0.6), -20, 0.1); CHECK_NEAR(level(0.9), -20, 0.1);
	p.midi(0x80, 60, 0);
	b = p.render(48000);
	CHECK_NEAR(level(0.1), -30, 0.5); CHECK_NEAR(level(0.4), -60, 0.5);
	/* a loop until the release, then on to the end of the sample; at the right, half a semitone up */
	CHECK_EQ(p.load(path, kInstrumentType_SF2Preset, kAUSampler_DefaultMelodicBankMSB, 11), noErr);
	p.midi(0x90, 60, 127);
	b = p.render(48000);
	CHECK(rms(b[0]) < 1e-5);
	CHECK_NEAR(tone(b[1], 1000 * exp2(0.5 / 12), kRate) / (0.5 * kVolume), 1, 0.01);
	p.midi(0x80, 60, 0);
	b = p.render(9600);
	CHECK(!silent(b) && silent(b, 4900));
	/* percussion, and what isn't there */
	CHECK_EQ(p.load(path, kInstrumentType_SF2Preset, kAUSampler_DefaultPercussionBankMSB, 0), noErr);
	CHECK_EQ(p.load(path, kInstrumentType_SF2Preset, kAUSampler_DefaultMelodicBankMSB, 99), kAudioUnitErr_InvalidPropertyValue);
	CHECK_EQ(p.load(path, kInstrumentType_SF2Preset, 9, 1), kAudioUnitErr_InvalidPropertyValue);
	/* 42 and 46 exclude each other */
	p.midi(0x90, 42, 127);
	p.render(4800);
	p.midi(0x90, 46, 127);
	p.render(512);
	b = p.render(24000);
	CHECK_NEAR(tone(b[0], 2000, kRate) / (0.5 * kCentre * kVolume), 1, 0.01);
	CHECK(tone(b[0], 1000, kRate) < 1e-4);
}

static void sixteen_channels(void)
{
	const std::string path = save("bank.sf2", testBank()), dls = save("bank.dls", testDLS());
	Player p('dls ');
	CHECK_EQ(p.bank(path), noErr);
	CHECK_EQ(property<UInt32>(p.u, kMusicDeviceProperty_InstrumentCount, kAudioUnitScope_Global), 6);
	bool kit = false;
	for (UInt32 i = 0; i < 6; i++)
	{
		const UInt32 id = property<UInt32>(p.u, kMusicDeviceProperty_InstrumentNumber, kAudioUnitScope_Global, i);
		CFStringRef name = property<CFStringRef>(p.u, kMusicDeviceProperty_InstrumentName, kAudioUnitScope_Global, id);
		if (CFEqual(name, CFSTR("Kit"))) { kit = true; CHECK_EQ(id >> 16, kAUSampler_DefaultPercussionBankMSB); }
		CFRelease(name);
	}
	CHECK(kit);
	CFStringRef name = property<CFStringRef>(p.u, kMusicDeviceProperty_BankName, kAudioUnitScope_Global);
	CHECK(CFEqual(name, CFSTR("Test bank")));
	CFRelease(name);
	/* a program per channel, drums on the tenth */
	p.midi(0xC0, 1); p.midi(0xC1, 5); p.midi(0xB2, 0, 3); p.midi(0xC2, 9);
	p.midi(0x90, 60, 127); p.midi(0x91, 67, 127); p.midi(0x99, 46, 127);
	Buffers b = p.render(4800);
	CHECK_NEAR(tone(b[0], 1000, kRate), 0.5 * kCentre * kVolume, 0.01);
	CHECK_NEAR(tone(b[0], 1000 * exp2(7 / 12.), kRate), 0.5 * kCentre * kVolume, 0.01);
	CHECK_NEAR(tone(b[0], 2000, kRate), 0.5 * kCentre * kVolume, 0.01);
	p.midi(0xB0, 120, 0); p.midi(0xB1, 120, 0); p.midi(0xB9, 120, 0); p.render(512);
	CHECK(silent(p.render(512)));

	/* DLS */
	CHECK_EQ(p.bank(dls), noErr);
	name = property<CFStringRef>(p.u, kMusicDeviceProperty_BankName, kAudioUnitScope_Global);
	CHECK(CFEqual(name, CFSTR("Test DLS")));
	CFRelease(name);
	p.midi(0xC0, 1);
	p.midi(0x90, 72, 127);
	b = p.render(48000);
	const double top = 0.5 * kCentre * kVolume;
	CHECK_NEAR(20 * log10(tone(b[0], 2000, kRate, 24000, 48000) / top), -6 - 48, 0.3);	// 50 % of 96 dB
	CHECK_NEAR(20 * log10(tone(b[0], 2000, kRate, 4320, 5280) / top), -6 - 20, 0.6);		// 200 dB/s
	p.midi(0xB0, 120, 0); p.render(512);
	p.midi(0x90, 48, 127);
	b = p.render(960);
	CHECK(tone(b[0], 1500, kRate) > 0.3 * top);
	p.midi(0xB0, 120, 0); p.render(512);
	/* a variation, of which the pitch ignores the key, at the right */
	p.midi(0xB3, 0, 2); p.midi(0xB3, 32, 5); p.midi(0xC3, 4);
	p.midi(0x93, 80, 127);
	b = p.render(24000);
	CHECK_NEAR(tone(b[1], 1000, kRate), 0.5 * kVolume, 0.005);
	CHECK(rms(b[0]) < 1e-5);
	p.midi(0xB3, 120, 0); p.render(512);
	p.midi(0x99, 38, 127);
	b = p.render(9600);
	CHECK_NEAR(tone(b[0], 3000, kRate, 0, 4800), top, 0.01);
	CHECK(silent(b, 4900));

	/* from memory, and refused */
	const Blob file = testDLS();
	CFDataRef data = CFDataCreate(NULL, (const UInt8*) file.data(), file.size()), junk = CFDataCreate(NULL, (const UInt8*) "RIFFjunkjunk", 12);
	CHECK_EQ(setProperty(p.u, kMusicDeviceProperty_SoundBankData, kAudioUnitScope_Global, 0, data), noErr);
	CHECK_EQ(setProperty(p.u, kMusicDeviceProperty_SoundBankData, kAudioUnitScope_Global, 0, junk), kAudioUnitErr_UnknownFileType);
	CHECK_EQ(property<UInt32>(p.u, kMusicDeviceProperty_InstrumentCount, kAudioUnitScope_Global), 3);
	CFRelease(data); CFRelease(junk);
	CHECK_EQ(p.bank(directory + "/none.sf2"), kAudioUnitErr_InvalidFile);
	CHECK_EQ(p.load(dls, kInstrumentType_DLSPreset), kAudioUnitErr_InvalidProperty);
	Player s('samp');
	CHECK_EQ(s.load(dls, kInstrumentType_DLSPreset, 2, 4, 5), noErr);
	CHECK_EQ(s.load(dls, kInstrumentType_DLSPreset, 2, 4, 6), kAudioUnitErr_InvalidPropertyValue);
}

static void controllers(void)
{
	Player p('samp');
	CHECK_EQ(p.load(save("bank.sf2", testBank()), kInstrumentType_SF2Preset, kAUSampler_DefaultMelodicBankMSB, 1), noErr);
	const double top = 0.5 * kCentre * kVolume;
	auto on = [&] { Buffers b = p.render(4800); return tone(b[0], 1000, kRate, 960); };
	auto quiet = [&] { p.render(4800); return silent(p.render(960)); };
	/* the sustain pedal */
	p.midi(0x90, 60, 127); p.midi(0xB0, 64, 127); p.midi(0x80, 60, 0);
	CHECK_NEAR(on(), top, 0.005);
	p.midi(0xB0, 64, 0);
	CHECK(quiet());
	/* sostenuto holds only what was down */
	p.midi(0x90, 60, 127); p.midi(0xB0, 66, 127); p.render(512); p.midi(0x90, 67, 127); p.midi(0x80, 60, 0); p.midi(0x80, 67, 0);
	p.render(4800);
	Buffers b = p.render(24000);
	CHECK_NEAR(tone(b[0], 1000, kRate), top, 0.003); CHECK_NEAR(rms(b[0]) * M_SQRT2, top, 0.003);
	p.midi(0xB0, 66, 0);
	CHECK(quiet());
	/* volume, expression and pan, while a note sounds */
	p.midi(0x90, 60, 127);
	p.midi(0xB0, 7, 127); CHECK_NEAR(on(), 0.5 * kCentre, 0.005);
	p.midi(0xB0, 11, 64); CHECK_NEAR(on(), 0.5 * kCentre * loud(64), 0.005);
	p.midi(0xB0, 11, 127); p.midi(0xB0, 10, 0); p.render(512); b = p.render(4800);
	CHECK_NEAR(tone(b[0], 1000, kRate), 0.5, 0.005); CHECK(rms(b[1]) < 1e-5);
	p.midi(0xB0, 10, 64); p.midi(0xB0, 7, 100);
	/* bend: two semitones, or as many as asked for */
	p.midi(0xE0, 0x7F, 0x7F); p.render(512); b = p.render(24000);
	CHECK_NEAR(tone(b[0], 1000 * exp2(2 / 12. * 8191 / 8192), kRate), top, 0.004);
	p.midi(0xB0, 101, 0); p.midi(0xB0, 100, 0); p.midi(0xB0, 6, 12); p.midi(0xE0, 0, 0); p.render(512); b = p.render(24000);
	CHECK_NEAR(tone(b[0], 500, kRate), top, 0.004);
	/* vibrato moves the pitch, not the level */
	p.midi(0xE0, 0, 64); p.midi(0xB0, 1, 127); p.render(512); b = p.render(48000);
	CHECK(tone(b[0], 1000, kRate) < 0.9 * top); CHECK_NEAR(rms(b[0]) * M_SQRT2, top, 0.003);
	p.midi(0xB0, 121, 0); CHECK_NEAR(on(), top, 0.005);
	p.midi(0xB0, 123, 0); CHECK(quiet());
	/* parameters: of the unit, and of the channels as the group scope */
	p.midi(0x90, 60, 127);
	CHECK_EQ(setParameter(p.u, kAUSamplerParam_Gain, -20), noErr); p.render(512); CHECK_NEAR(on(), top / 10, 0.001);
	CHECK_EQ(setParameter(p.u, kAUSamplerParam_Gain, 0), noErr);
	CHECK_EQ(setParameter(p.u, kAUSamplerParam_CoarseTuning, 12), noErr); p.render(512); b = p.render(24000);
	CHECK_NEAR(tone(b[0], 2000, kRate), top, 0.004);
	CHECK_EQ(setParameter(p.u, kAUSamplerParam_CoarseTuning, 0), noErr);
	CHECK_EQ(setParameter(p.u, kAUSamplerParam_Pan, 100), noErr); p.render(512); b = p.render(4800);
	CHECK(rms(b[0]) < 1e-5);
	CHECK_EQ(setParameter(p.u, kAUSamplerParam_Pan, 0), noErr);
	CHECK_EQ(setParameter(p.u, kAUGroupParameterID_Expression, 64, kAudioUnitScope_Group, 0), noErr); p.render(512); CHECK_NEAR(on(), top * loud(64), 0.003);
	CHECK_EQ(setParameter(p.u, kAUGroupParameterID_PitchBend, 0, kAudioUnitScope_Group, 0), noErr);
	CHECK_EQ(setParameter(p.u, kAUSamplerParam_Gain, NAN), kAudioUnitErr_InvalidParameter);
	CHECK_EQ(AudioUnitReset(p.u, kAudioUnitScope_Global, 0), noErr);
	CHECK(silent(p.render(512)));
}

static void notes_by_identifier(void)
{
	Player p('samp');
	CHECK_EQ(p.load(save("bank.sf2", testBank()), kInstrumentType_SF2Preset, kAUSampler_DefaultMelodicBankMSB, 1), noErr);
	MusicDeviceNoteParams n = { 2, 60.5, 127 };
	NoteInstanceID a = 0, b = 0;
	CHECK_EQ(MusicDeviceStartNote(p.u, kMusicNoteEvent_UseGroupInstrument, 0, &a, 0, &n), noErr);
	n.mPitch = 60;
	CHECK_EQ(MusicDeviceStartNote(p.u, kMusicNoteEvent_UseGroupInstrument, 0, &b, 100, &n), noErr);
	CHECK(a != b && a > 127 && b > 127);
	const double top = 0.5 * kCentre * kVolume, quarter = 1000 * exp2(0.5 / 12);
	p.render(512);
	Buffers s = p.render(24000);
	CHECK_NEAR(tone(s[0], quarter, kRate), top, 0.004); CHECK_NEAR(tone(s[0], 1000, kRate), top, 0.004);
	CHECK_EQ(MusicDeviceStopNote(p.u, 0, a, 0), noErr);
	p.render(2048);
	s = p.render(24000);
	CHECK(tone(s[0], quarter, kRate) < 1e-3); CHECK_NEAR(tone(s[0], 1000, kRate), top, 0.004);
	n.argCount = 1;
	CHECK_EQ(MusicDeviceStartNote(p.u, kMusicNoteEvent_UseGroupInstrument, 0, &a, 0, &n), kAudio_ParamError);
	n = { 2, 60, 127 };
	CHECK_EQ(MusicDeviceStartNote(p.u, kMusicNoteEvent_UseGroupInstrument, 99, &a, 0, &n), kAudioUnitErr_InvalidElement);
}

static void many_notes(void)
{
	Player p('dls ');
	CHECK_EQ(p.bank(save("bank.sf2", testBank())), noErr);
	for (int c = 0; c < 16; c++) p.midi(0xC0 | c, 1);
	unsigned seed = 1;
	double loudest = 0;
	bool finite = true;
	const uint64_t start = clock_gettime_nsec_np(CLOCK_THREAD_CPUTIME_ID);
	for (int i = 0; i < 1000; i++)
	{
		for (int k = 0; k < 8; k++) { const int r = rand_r(&seed), c = r & 15; if (c != 9) p.midi((r >> 4 & 3 ? 0x90 : 0x80) | c, r >> 8 & 127, 1 + (r >> 16) % 127, r >> 4 & 511); }
		Buffers b = p.render(512);
		for (Float32 x : b[0]) { finite &= isfinite(x); loudest = std::max(loudest, double(fabs(x))); }
	}
	const double load = (clock_gettime_nsec_np(CLOCK_THREAD_CPUTIME_ID) - start) * 1e-9 / (1000 * 512 / kRate);
	printf("  128 voices take %.0f%% of one processor\n", 100 * load);
	CHECK(finite && loudest > 0.5 && loudest < 128, "%g", loudest);
	CHECK(load < 1, "%g", load);
	for (int c = 0; c < 16; c++) p.midi(0xB0 | c, 123, 0);
	p.render(4800);
	CHECK(silent(p.render(4800)));	// nobody forgot to stop
}

static CFPropertyListRef classInfo(AudioUnit u) { return property<CFPropertyListRef>(u, kAudioUnitProperty_ClassInfo, kAudioUnitScope_Global); }
static OSStatus restore(AudioUnit u, CFPropertyListRef state) { return setProperty(u, kAudioUnitProperty_ClassInfo, kAudioUnitScope_Global, 0, state); }

static void state_and_moved_files(void)
{
	const std::string path = save("moving.sf2", testBank());
	Player a('samp');
	CHECK_EQ(a.load(path, kInstrumentType_SF2Preset, 3, 9), noErr);
	CHECK_EQ(setParameter(a.u, kAUSamplerParam_Gain, -3), noErr);
	CFPropertyListRef state = classInfo(a.u);
	a.midi(0x90, 60, 100);
	Buffers want = a.render(9600);
	{
		Player b('samp', false);
		CHECK_EQ(restore(b.u, state), noErr);
		CHECK_EQ(AudioUnitInitialize(b.u), noErr);
		b.midi(0x90, 60, 100);
		CHECK(b.render(9600).data == want.data);
	}
	/* hosts correct the documented list of files */
	CFMutableDictionaryRef moved = (CFMutableDictionaryRef) CFPropertyListCreateDeepCopy(NULL, state, kCFPropertyListMutableContainersAndLeaves);
	CFMutableDictionaryRef files = (CFMutableDictionaryRef) CFDictionaryGetValue(moved, CFSTR(kAUPresetExternalFileRefs));
	CHECK(files && CFDictionaryGetCount(files) == 1);
	const std::string other = directory + "/moved.sf2";
	rename(path.c_str(), other.c_str());
	Player b('samp');
	CHECK_EQ(restore(b.u, state), kAudioUnitErr_InvalidFile);
	b.midi(0x90, 60, 100);
	CHECK(silent(b.render(9600)));	// not some other sound
	CFPropertyListRef again = classInfo(b.u);
	CHECK(CFEqual(CFDictionaryGetValue((CFDictionaryRef) again, CFSTR(kAUPresetExternalFileRefs)), CFDictionaryGetValue((CFDictionaryRef) state, CFSTR(kAUPresetExternalFileRefs))));
	CFRelease(again);
	if (files)
	{
		const void* key;
		CFDictionaryGetKeysAndValues(files, &key, NULL);
		CFStringRef s = CFStringCreateWithCString(NULL, other.c_str(), kCFStringEncodingUTF8);
		CFDictionarySetValue(files, key, s);
		CFRelease(s);
	}
	CHECK_EQ(restore(b.u, moved), noErr);
	b.midi(0x90, 60, 100);
	CHECK(b.render(9600).data == want.data);
	/* below the standard folder for sounds */
	const std::string home = directory + "/home";
	for (const char* d : { "", "/Library", "/Library/Audio", "/Library/Audio/Sounds", "/Library/Audio/Sounds/Banks" }) mkdir((home + d).c_str(), 0755);
	setenv("HOME", home.c_str(), 1);
	rename(other.c_str(), (home + "/Library/Audio/Sounds/Banks/x.sf2").c_str());
	CHECK_EQ(b.load("/Volumes/Gone/Sounds/Banks/x.sf2", kInstrumentType_SF2Preset, 3, 9), noErr);
	/* a preset file */
	CFDataRef xml = CFPropertyListCreateData(NULL, (again = classInfo(b.u)), kCFPropertyListXMLFormat_v1_0, 0, NULL);
	const std::string preset = save("x.aupreset", Blob((const char*) CFDataGetBytePtr(xml), CFDataGetLength(xml)));
	CFRelease(xml); CFRelease(again);
	Player c('samp');
	CHECK_EQ(c.load(preset, kInstrumentType_AUPreset), noErr);
	CHECK_EQ(parameter(c.u, kAUSamplerParam_Gain), -3);
	CHECK_EQ(c.load(directory + "/missing.aupreset", kInstrumentType_AUPreset), kAudioUnitErr_InvalidFile);
	CFRelease(moved);
	CFRelease(state);
}

static void damaged_files(void)
{
	unsigned seed = 7;
	int loaded = 0, refused = 0;
	Player p('dls ');
	for (const Blob& good : { testBank(), testDLS() })
	{
		const size_t tables = good.size();
		for (int i = 0; i < 600; i++)
		{
			Blob b = good;
			if (i < 200)
				b.resize(tables * i / 200);
			else
				for (int k = 0; k < 1 + i % 7; k++)
				{
					/* the tables are at one end or the other; samples don't matter */
					const size_t r = rand_r(&seed), at = i & 1 ? r % std::min<size_t>(1500, tables) : tables - 1 - r % std::min<size_t>(1500, tables);
					b[at] = rand_r(&seed) & 1 ? 0xFF : rand_r(&seed);
				}
			CFDataRef d = CFDataCreate(NULL, (const UInt8*) b.data(), b.size());
			const OSStatus status = setProperty(p.u, kMusicDeviceProperty_SoundBankData, kAudioUnitScope_Global, 0, d);
			CFRelease(d);
			status ? refused++ : loaded++;
			for (int c : { 0, 1, 9 }) { MusicDeviceMIDIEvent(p.u, 0xC0 | c, i % 12, 0, 0); for (int k = 36; k < 90; k += 6) MusicDeviceMIDIEvent(p.u, 0x90 | c, k, 100, 0); }
			Buffers out(2, 512);
			CHECK_EQ(renderAll(p.u, out, 512), noErr);
		}
	}
	CHECK(loaded > 100 && refused > 100, "%d loaded, %d refused", loaded, refused);
}

static void loading_while_playing(void)
{
	const std::string bank = save("bank.sf2", testBank()), dls = save("bank.dls", testDLS());
	Player p('dls ');
	std::atomic<bool> done { false };
	std::atomic<int> failures { 0 };
	std::thread loader([&] { for (int i = 0; i < 60; i++) failures += p.bank(i & 1 ? bank : dls) != noErr; done = true; });
	std::thread keys([&] { unsigned s = 3; while (!done) { const int r = rand_r(&s); MusicDeviceMIDIEvent(p.u, (r & 16 ? 0x90 : 0x80) | (r & 15), r >> 8 & 127, 100, r >> 16 & 255); usleep(100); } });
	int slices = 0;
	while (!done) { p.render(256, 256); slices++; }
	loader.join(); keys.join();
	CHECK_EQ(failures, 0); CHECK(slices > 10);
	CHECK_EQ(p.bank(bank), noErr);
	p.midi(0xC0, 1); p.midi(0x90, 60, 127);
	CHECK(rms(p.render(4800)[0]) > 0.1);
}

static void validation(void)
{
	for (OSType subtype : { OSType('samp'), OSType('dls ') })
	{
		AudioComponentDescription desc = { kAudioUnitType_MusicDevice, subtype, kAudioUnitManufacturer_Apple, 0, 0 };
		AudioComponentValidationResult result = kAudioComponentValidationResult_Unknown;
		CHECK_EQ(AudioComponentValidate(AudioComponentFindNext(NULL, &desc), NULL, &result), noErr);
		CHECK_EQ(result, kAudioComponentValidationResult_Passed);
	}
}

int main(void)
{
	char name[] = "/tmp/instruments.XXXXXX";
	directory = mkdtemp(name);
	CASE(sine_without_an_instrument);
	CASE(audio_files);
	CASE(sound_fonts);
	CASE(sixteen_channels);
	CASE(controllers);
	CASE(notes_by_identifier);
	CASE(many_notes);
	CASE(state_and_moved_files);
	CASE(damaged_files);
	CASE(loading_while_playing);
	CASE(validation);
	return CHECK_DONE();
}
