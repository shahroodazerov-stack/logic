/* LINK: AudioToolbox CoreFoundation cxx */
/* AUGraph.h: nodes, interactions, state, updates while rendering; AudioUnitUtilities.h:
 * listeners and display values. */
#include "auhelpers.h"
#include <algorithm>
#include <atomic>
#include <cmath>
#include <dispatch/dispatch.h>
#include <pthread.h>
#include <string>
#include <unistd.h>

static const AudioComponentDescription kGeneric = { 'auou', 'genr', 'appl', 0, 0 }, kMixer = { 'aumx', 'mcmx', 'appl', 0, 0 }, kLow = { 'aufx', 'lpas', 'appl', 0, 0 },
	kDelay = { 'aufx', 'dely', 'appl', 0, 0 }, kDefault = { 'auou', 'def ', 'appl', 0, 0 }, kNone = { 'aufx', 'none', 'appl', 0, 0 }, kMerger = { 'aufc', 'merg', 'appl', 0, 0 };

static AUNode add(AUGraph g, const AudioComponentDescription& d)
{
	AUNode n = -1;
	CHECK_EQ(AUGraphAddNode(g, &d, &n), noErr);
	return n;
}
static AudioUnit unitOf(AUGraph g, AUNode n)
{
	AudioUnit u = NULL;
	AudioComponentDescription d;
	CHECK_EQ(AUGraphNodeInfo(g, n, &d, &u), noErr);
	return u;
}
static Boolean ask(OSStatus (*f)(AUGraph, Boolean*), AUGraph g)
{
	Boolean b = 9;
	CHECK_EQ(f(g, &b), noErr);
	return b;
}
static UInt32 count(OSStatus (*f)(AUGraph, UInt32*), AUGraph g)
{
	UInt32 n = ~0;
	CHECK_EQ(f(g, &n), noErr);
	return n;
}

static void nodes(void)
{
	AUGraph g;
	CHECK_EQ(NewAUGraph(NULL), kAudio_ParamError);
	CHECK_EQ(NewAUGraph(&g), noErr);
	const AUNode out = add(g, kGeneric), mix = add(g, kMixer), low = add(g, kLow);
	CHECK(out != mix && mix != low);
	AUNode other = 0;
	CHECK_EQ(AUGraphAddNode(g, &kDefault, &other), kAUGraphErr_OutputNodeErr);
	CHECK_EQ(count(AUGraphGetNodeCount, g), 3);
	CHECK_EQ(AUGraphGetIndNode(g, 1, &other), noErr);
	CHECK_EQ(other, mix);
	CHECK(AUGraphGetIndNode(g, 3, &other) != noErr);
	AudioComponentDescription d;
	AudioUnit u = (AudioUnit) 1;
	CHECK_EQ(AUGraphNodeInfo(g, mix, &d, &u), noErr);
	CHECK(d.componentType == 'aumx' && d.componentSubType == 'mcmx' && u == NULL);
	CHECK_EQ(AUGraphNodeInfo(g, 999, &d, &u), kAUGraphErr_NodeNotFound);

	CHECK_EQ(AUGraphConnectNodeInput(g, low, 0, mix, 0), noErr);
	CHECK_EQ(AUGraphConnectNodeInput(g, mix, 0, out, 0), noErr);
	CHECK_EQ(AUGraphConnectNodeInput(g, mix, 0, 999, 0), kAUGraphErr_NodeNotFound);
	CHECK_EQ(AUGraphConnectNodeInput(g, 999, 0, mix, 1), kAUGraphErr_NodeNotFound);
	CHECK_EQ(AUGraphConnectNodeInput(g, mix, 0, low, 0), kAUGraphErr_InvalidConnection);	/* a cycle */
	CHECK_EQ(AUGraphConnectNodeInput(g, low, 0, low, 0), kAUGraphErr_InvalidConnection);
	CHECK_EQ(AUGraphConnectNodeInput(g, low, 0, mix, 0), kAUGraphErr_InvalidConnection);	/* taken */
	Source s;
	const AURenderCallbackStruct cb = s.callback();
	CHECK_EQ(AUGraphSetNodeInputCallback(g, mix, 0, &cb), kAUGraphErr_InvalidConnection);
	CHECK_EQ(AUGraphSetNodeInputCallback(g, low, 0, &cb), noErr);
	CHECK_EQ(AUGraphSetNodeInputCallback(g, low, 0, &cb), noErr);
	CHECK_EQ(AUGraphSetNodeInputCallback(g, 999, 0, &cb), kAUGraphErr_NodeNotFound);

	CHECK_EQ(count(AUGraphGetNumberOfInteractions, g), 3);
	UInt32 n;
	CHECK_EQ(AUGraphCountNodeInteractions(g, mix, &n), noErr);
	CHECK_EQ(n, 2);
	AUNodeInteraction list[4];
	n = 4;
	CHECK_EQ(AUGraphGetNodeInteractions(g, low, &n, list), noErr);
	CHECK_EQ(n, 2);
	CHECK(list[0].nodeInteractionType == kAUNodeInteraction_Connection && list[0].nodeInteraction.connection.destNode == mix);
	CHECK(list[1].nodeInteractionType == kAUNodeInteraction_InputCallback && list[1].nodeInteraction.inputCallback.cback.inputProcRefCon == &s);
	CHECK_EQ(AUGraphGetInteractionInfo(g, 1, &list[0]), noErr);
	CHECK(list[0].nodeInteraction.connection.sourceNode == mix && list[0].nodeInteraction.connection.destNode == out);
	CHECK(AUGraphGetInteractionInfo(g, 3, &list[0]) != noErr);
	CHECK_EQ(AUGraphDisconnectNodeInput(g, mix, 3), kAUGraphErr_InvalidConnection);
	CHECK_EQ(AUGraphDisconnectNodeInput(g, mix, 0), noErr);
	CHECK_EQ(count(AUGraphGetNumberOfInteractions, g), 2);
	CHECK_EQ(AUGraphRemoveNode(g, low), noErr);
	CHECK_EQ(AUGraphRemoveNode(g, low), kAUGraphErr_NodeNotFound);
	CHECK_EQ(count(AUGraphGetNumberOfInteractions, g), 1);
	CHECK_EQ(AUGraphClearConnections(g), noErr);
	CHECK_EQ(count(AUGraphGetNumberOfInteractions, g), 0);
	CHECK_EQ(DisposeAUGraph(g), noErr);
	CHECK_EQ(DisposeAUGraph(NULL), kAudio_ParamError);

	/* a graph as a node */
	AUGraph inner;
	CHECK_EQ(NewAUGraph(&g), noErr);
	AUNode sub;
	Boolean flag;
	CHECK_EQ(AUGraphNewNodeSubGraph(g, &sub), noErr);
	CHECK_EQ(AUGraphIsNodeSubGraph(g, sub, &flag), noErr);
	CHECK(flag);
	CHECK_EQ(AUGraphGetNodeInfoSubGraph(g, sub, &inner), noErr);
	const AUNode innerOut = add(inner, kGeneric), top = add(g, kGeneric);
	s.sample = [](UInt32, Float64 t) { return Float32(t); };
	CHECK_EQ(AUGraphSetNodeInputCallback(inner, innerOut, 0, &cb), noErr);
	CHECK_EQ(AUGraphConnectNodeInput(g, sub, 0, top, 0), noErr);
	CHECK_EQ(AUGraphOpen(g), noErr);
	CHECK_EQ(AUGraphInitialize(g), noErr);
	Buffers b(2, 64);
	CHECK_EQ(renderAll(unitOf(g, top), b, 64), noErr);
	CHECK_NEAR(b[0][33], 33, 0);
	CHECK_EQ(DisposeAUGraph(g), noErr);
}

struct Offline
{
	AUGraph g = NULL;
	AUNode out, mix;
	AudioUnit unit = NULL;
	Float64 at = 0;
	Offline()
	{
		CHECK_EQ(NewAUGraph(&g), noErr);
		out = add(g, kGeneric);
		mix = add(g, kMixer);
		CHECK_EQ(AUGraphConnectNodeInput(g, mix, 0, out, 0), noErr);
	}
	~Offline() { CHECK_EQ(DisposeAUGraph(g), noErr); }
	void open()
	{
		CHECK_EQ(AUGraphOpen(g), noErr);
		unit = unitOf(g, out);
	}
	OSStatus render(Buffers& b, UInt32 slice = 256)
	{
		OSStatus status = renderAll(unit, b, slice, at);
		at += b[0].size();
		return status;
	}
};

static void state(void)
{
	Offline o;
	CHECK(!ask(AUGraphIsOpen, o.g) && !ask(AUGraphIsInitialized, o.g) && !ask(AUGraphIsRunning, o.g));
	CHECK(AUGraphInitialize(o.g) != noErr);
	CHECK(AUGraphStart(o.g) != noErr);
	Source s;
	s.sample = [](UInt32, Float64) { return 0.5f; };
	AURenderCallbackStruct cb = s.callback();
	CHECK_EQ(AUGraphSetNodeInputCallback(o.g, o.mix, 0, &cb), noErr);
	o.open();
	CHECK(ask(AUGraphIsOpen, o.g));
	CHECK(o.unit != NULL);
	CHECK_EQ(AUGraphOpen(o.g), noErr);
	CHECK_EQ(unitOf(o.g, o.out), o.unit);
	CHECK_EQ(AUGraphInitialize(o.g), noErr);
	CHECK(ask(AUGraphIsInitialized, o.g));
	CHECK_EQ(AUGraphStart(o.g), noErr);
	CHECK(ask(AUGraphIsRunning, o.g));
	Buffers b(2, 256);
	CHECK_EQ(o.render(b), noErr);
	CHECK_NEAR(b[0][100], 0.5, 1e-6);
	CHECK_EQ(AUGraphStop(o.g), noErr);
	CHECK(!ask(AUGraphIsRunning, o.g));
	CHECK_EQ(AUGraphStop(o.g), noErr);
	CHECK_EQ(AUGraphUninitialize(o.g), noErr);
	CHECK(!ask(AUGraphIsInitialized, o.g));
	CHECK(o.render(b) != noErr);
	CHECK_EQ(AUGraphInitialize(o.g), noErr);
	CHECK_EQ(o.render(b), noErr);
	CHECK_EQ(AUGraphClose(o.g), noErr);
	CHECK(!ask(AUGraphIsOpen, o.g) && !ask(AUGraphIsInitialized, o.g));
	AudioComponentDescription d;
	AudioUnit u;
	CHECK_EQ(AUGraphNodeInfo(o.g, o.out, &d, &u), noErr);
	CHECK(u == NULL);
	CHECK_EQ(count(AUGraphGetNumberOfInteractions, o.g), 2);
	o.open();
	CHECK_EQ(AUGraphInitialize(o.g), noErr);
	CHECK_EQ(o.render(b), noErr);
	CHECK_NEAR(b[1][100], 0.5, 1e-6);

	/* without an output there is nothing to start */
	AUGraph g;
	CHECK_EQ(NewAUGraph(&g), noErr);
	add(g, kMixer);
	CHECK_EQ(AUGraphOpen(g), noErr);
	CHECK_EQ(AUGraphInitialize(g), noErr);
	CHECK_EQ(AUGraphStart(g), kAUGraphErr_OutputNodeErr);
	CHECK_EQ(DisposeAUGraph(g), noErr);
}

/* What fails leaves the graph as it was */
static void failures(void)
{
	Offline o;
	const AUNode none = add(o.g, kNone);
	CHECK(AUGraphOpen(o.g) != noErr);
	CHECK(!ask(AUGraphIsOpen, o.g));
	AudioComponentDescription d;
	AudioUnit u;
	CHECK_EQ(AUGraphNodeInfo(o.g, o.out, &d, &u), noErr);
	CHECK(u == NULL);
	CHECK_EQ(AUGraphRemoveNode(o.g, none), noErr);
	o.open();
	AUNode n;
	CHECK(AUGraphAddNode(o.g, &kNone, &n) != noErr);
	CHECK_EQ(count(AUGraphGetNodeCount, o.g), 2);

	Source s;
	s.sample = [](UInt32, Float64) { return 0.25f; };
	AURenderCallbackStruct cb = s.callback();
	CHECK_EQ(AUGraphSetNodeInputCallback(o.g, o.mix, 0, &cb), noErr);

	/* a merger of two stereo inputs cannot have a stereo output */
	const AUNode bad = add(o.g, kMerger);
	for (UInt32 i = 0; i < 2; i++)
		CHECK_EQ(setProperty(unitOf(o.g, bad), kAudioUnitProperty_StreamFormat, kAudioUnitScope_Input, i, floatFormat(44100, 2)), noErr);
	CHECK_EQ(AUGraphConnectNodeInput(o.g, bad, 0, o.mix, 1), noErr);
	CHECK(AUGraphInitialize(o.g) != noErr);
	CHECK(!ask(AUGraphIsInitialized, o.g));
	Buffers b(2, 256);
	CHECK(o.render(b) != noErr);
	CHECK_EQ(AUGraphDisconnectNodeInput(o.g, o.mix, 1), noErr);
	CHECK_EQ(AUGraphInitialize(o.g), noErr);	/* the merger is not involved */
	CHECK_EQ(o.render(b), noErr);
	CHECK_NEAR(b[0][9], 0.25, 1e-6);

	CHECK_EQ(AUGraphConnectNodeInput(o.g, bad, 0, o.mix, 1), noErr);
	Boolean updated = true;
	CHECK(AUGraphUpdate(o.g, &updated) != noErr);
	CHECK(!updated);
	CHECK_EQ(o.render(b), noErr);
	CHECK_NEAR(b[0][9], 0.25, 1e-6);
	CHECK_EQ(AUGraphDisconnectNodeInput(o.g, o.mix, 1), noErr);
	CHECK_EQ(AUGraphUpdate(o.g, &updated), noErr);
	CHECK(updated);
}

/* Edits show at the next update, and not before */
static void updates(void)
{
	Offline o;
	Source s[3];
	AURenderCallbackStruct cb[3];
	const Float32 level[3] = { 0.5, 0.125, 0.0625 };
	for (int i = 0; i < 3; i++)
	{
		const Float32 v = level[i];
		s[i].sample = [v](UInt32, Float64) { return v; };
		cb[i] = s[i].callback();
	}
	CHECK_EQ(AUGraphSetNodeInputCallback(o.g, o.mix, 0, &cb[0]), noErr);
	o.open();
	CHECK_EQ(AUGraphInitialize(o.g), noErr);
	Buffers b(2, 256);
	auto expect = [&](Float32 v) {
		CHECK_EQ(o.render(b), noErr);
		CHECK_NEAR(b[0][255], v, 1e-5);
	};
	expect(0.5);
	CHECK_EQ(AUGraphSetNodeInputCallback(o.g, o.mix, 1, &cb[1]), noErr);
	expect(0.5);
	CHECK_EQ(AUGraphUpdate(o.g, NULL), noErr);
	expect(0.625);
	CHECK_EQ(AUGraphSetNodeInputCallback(o.g, o.mix, 1, &cb[2]), noErr);
	CHECK_EQ(AUGraphUpdate(o.g, NULL), noErr);
	expect(0.5625);

	/* a new node is opened right away and initialized with the update */
	const AUNode low = add(o.g, kLow);
	CHECK(unitOf(o.g, low) != NULL);
	CHECK_EQ(AUGraphSetNodeInputCallback(o.g, low, 0, &cb[1]), noErr);
	CHECK_EQ(AUGraphDisconnectNodeInput(o.g, o.mix, 0), noErr);
	CHECK_EQ(AUGraphConnectNodeInput(o.g, low, 0, o.mix, 0), noErr);
	CHECK_EQ(AUGraphUpdate(o.g, NULL), noErr);
	expect(0.1875);
	const size_t before = (s[1].requests.reserve(1000), s[1].requests.size());
	CHECK_EQ(AUGraphRemoveNode(o.g, low), noErr);
	AudioComponentDescription d;
	AudioUnit u;
	CHECK_EQ(AUGraphNodeInfo(o.g, low, &d, &u), kAUGraphErr_NodeNotFound);
	CHECK_EQ(o.render(b), noErr);		/* it still sounds */
	CHECK(s[1].requests.size() > before);
	Boolean updated = false;
	CHECK_EQ(AUGraphUpdate(o.g, &updated), noErr);
	CHECK(updated);
	expect(0.0625);
	CHECK_EQ(AUGraphClearConnections(o.g), noErr);
	CHECK_EQ(AUGraphUpdate(o.g, NULL), noErr);
	CHECK(o.render(b) != noErr);
}

struct Notes
{
	std::atomic<int> pre { 0 }, post { 0 };
	AUGraph graph = NULL;
	OSStatus synchronous = noErr, asynchronous = 1;
	Boolean updated = true;
	static OSStatus proc(void* user, AudioUnitRenderActionFlags* flags, const AudioTimeStamp*, UInt32, UInt32, AudioBufferList*)
	{
		Notes* n = (Notes*) user;
		(*flags & kAudioUnitRenderAction_PreRender ? n->pre : n->post)++;
		if (n->graph && (*flags & kAudioUnitRenderAction_PreRender))
		{
			n->synchronous = AUGraphUpdate(n->graph, NULL);
			n->asynchronous = AUGraphUpdate(n->graph, &n->updated);
		}
		return noErr;
	}
};

static void notifications(void)
{
	Offline o;
	Notes n, m;
	Source s;
	s.sample = [](UInt32, Float64) { return 0.5f; };
	AURenderCallbackStruct cb = s.callback();
	CHECK_EQ(AUGraphSetNodeInputCallback(o.g, o.mix, 0, &cb), noErr);
	CHECK_EQ(AUGraphAddRenderNotify(o.g, Notes::proc, &n), noErr);	/* before there is a unit */
	o.open();
	CHECK_EQ(AUGraphAddRenderNotify(o.g, Notes::proc, &m), noErr);
	CHECK_EQ(AUGraphInitialize(o.g), noErr);
	Buffers b(2, 1024);
	CHECK_EQ(o.render(b), noErr);
	CHECK(n.pre == 4 && n.post == 4 && m.pre == 4 && m.post == 4);
	/* in a cycle a change cannot be waited for */
	n.graph = o.g;
	CHECK_EQ(o.render(b), noErr);
	CHECK_EQ(n.synchronous, kAUGraphErr_CannotDoInCurrentContext);
	CHECK_EQ(n.asynchronous, noErr);
	CHECK(!n.updated);
	n.graph = NULL;
	CHECK_EQ(AUGraphRemoveRenderNotify(o.g, Notes::proc, &m), noErr);
	CHECK(AUGraphRemoveRenderNotify(o.g, Notes::proc, &m) != noErr);
	CHECK_EQ(o.render(b), noErr);
	CHECK(n.pre == 12 && m.pre == 8);
	Float32 load = -1, most = -1;
	CHECK_EQ(AUGraphGetCPULoad(o.g, &load), noErr);
	CHECK_EQ(AUGraphGetMaxCPULoad(o.g, &most), noErr);
	CHECK(load > 0 && most >= load, "%g %g", load, most);
	CHECK_EQ(AUGraphGetMaxCPULoad(o.g, &most), noErr);
	CHECK_NEAR(most, 0, 0);
	CAShow(o.g);
}

/* One thread renders, another one edits. Each slice sounds like one of the two graphs. */
static void live(void)
{
	Offline o;
	Source a, c;
	a.sample = [](UInt32, Float64) { return 0.5f; };
	c.sample = [](UInt32, Float64) { return 0.25f; };
	AURenderCallbackStruct cb = a.callback(), cc = c.callback();
	CHECK_EQ(AUGraphSetNodeInputCallback(o.g, o.mix, 0, &cb), noErr);
	o.open();
	CHECK_EQ(AUGraphInitialize(o.g), noErr);
	CHECK_EQ(AUGraphStart(o.g), noErr);
	struct Shared { Offline* o; std::atomic<bool> stop { false }; std::atomic<int> slices { 0 }, bad { 0 }, errors { 0 }; } shared;
	shared.o = &o;
	pthread_t thread;
	pthread_create(&thread, NULL, [](void* p) -> void* {
		Shared* s = (Shared*) p;
		Buffers b(2, 128);
		while (!s->stop)
		{
			if (s->o->render(b, 128) != noErr)
				s->errors++;
			for (Float32 v : b[0])
				if (std::fabs(v - 0.5f) > 1e-5 && std::fabs(v - 0.75f) > 1e-5)
				{
					s->bad++;
					break;
				}
			s->slices++;
			usleep(50);
		}
		return NULL;
	}, &shared);
	int failed = 0;
	for (int i = 0; i < 200; i++)
	{
		const AUNode delay = add(o.g, kDelay);
		AudioUnitSetParameter(unitOf(o.g, delay), kDelayParam_WetDryMix, kAudioUnitScope_Global, 0, 0, 0);
		failed += AUGraphSetNodeInputCallback(o.g, delay, 0, &cc) != noErr;
		failed += AUGraphConnectNodeInput(o.g, delay, 0, o.mix, 1) != noErr;
		failed += AUGraphUpdate(o.g, NULL) != noErr;
		usleep(200);
		failed += AUGraphRemoveNode(o.g, delay) != noErr;
		failed += AUGraphUpdate(o.g, NULL) != noErr;
	}
	shared.stop = true;
	pthread_join(thread, NULL);
	CHECK_EQ(failed, 0);
	CHECK_EQ(shared.errors, 0);
	CHECK_EQ(shared.bad, 0);
	CHECK(shared.slices > 100, "%d", int(shared.slices));
}

/* With a device: 100 cycles of everything */
static void device(void)
{
	Source s;
	std::atomic<int> calls { 0 };
	s.sample = [&](UInt32 c, Float64) { calls++; return 0.f; };
	int failed = 0;
	for (int i = 0; i < 100; i++)
	{
		AUGraph g;
		failed += NewAUGraph(&g) != noErr;
		AUNode out = add(g, kDefault), mix = add(g, kMixer);
		AURenderCallbackStruct cb = s.callback();
		failed += AUGraphOpen(g) != noErr;
		failed += AUGraphConnectNodeInput(g, mix, 0, out, 0) != noErr;
		failed += AUGraphSetNodeInputCallback(g, mix, 0, &cb) != noErr;
		failed += AUGraphInitialize(g) != noErr;
		failed += AUGraphStart(g) != noErr;
		if (i % 10 == 0)
		{
			for (int w = 0; w < 200 && !calls; w++)
				usleep(5000);
			CHECK(calls > 0);
		}
		failed += AUGraphStop(g) != noErr;
		calls = 0;
		failed += DisposeAUGraph(g) != noErr;
	}
	CHECK_EQ(failed, 0);
	const int now = calls;
	usleep(30000);
	CHECK_EQ(calls, now);
}

struct Heard { std::vector<std::string> list; };
static void heard(void* user, void* object, const AudioUnitEvent* e, UInt64 time, AudioUnitParameterValue value)
{
	char text[64];
	snprintf(text, sizeof(text), "%d %ld %g", int(e->mEventType), long(object), value);
	((Heard*) user)->list.push_back(text);
	CHECK(time != 0);
}
static void heardParameter(void* user, void*, const AudioUnitParameter* p, AudioUnitParameterValue value)
{
	char text[64];
	snprintf(text, sizeof(text), "%u %g", unsigned(p->mParameterID), value);
	((Heard*) user)->list.push_back(text);
}
static void turn(double seconds = 0.05) { CFRunLoopRunInMode(kCFRunLoopDefaultMode, seconds, false); }

static void listeners(void)
{
	AudioUnit u = makeApple('aufx', 'lpas');
	AudioUnitParameter cutoff = { u, kLowPassParam_CutoffFrequency, kAudioUnitScope_Global, 0 }, resonance = { u, kLowPassParam_Resonance, kAudioUnitScope_Global, 0 };
	Heard a, b;
	AUEventListenerRef l = NULL;
	AUParameterListenerRef p = NULL;
	CHECK_EQ(AUEventListenerCreate(NULL, &a, NULL, NULL, 0, 0, &l), kAudio_ParamError);
	CHECK_EQ(AUEventListenerCreate(heard, &a, CFRunLoopGetCurrent(), kCFRunLoopDefaultMode, 0.01, 0.01, &l), noErr);
	CHECK_EQ(AUListenerCreate(heardParameter, &b, CFRunLoopGetCurrent(), kCFRunLoopDefaultMode, 0.01, &p), noErr);
	AudioUnitEvent e = {};
	e.mEventType = kAudioUnitEvent_ParameterValueChange;
	e.mArgument.mParameter = cutoff;
	CHECK_EQ(AUEventListenerAddEventType(l, (void*) 1, &e), noErr);
	CHECK_EQ(AUEventListenerAddEventType(l, (void*) 2, &e), noErr);
	AudioUnitEvent begin = e, end = e, property = {};
	begin.mEventType = kAudioUnitEvent_BeginParameterChangeGesture;
	end.mEventType = kAudioUnitEvent_EndParameterChangeGesture;
	property.mEventType = kAudioUnitEvent_PropertyChange;
	property.mArgument.mProperty = { u, kAudioUnitProperty_MaximumFramesPerSlice, kAudioUnitScope_Global, 0 };
	CHECK_EQ(AUEventListenerAddEventType(l, (void*) 1, &begin), noErr);
	CHECK_EQ(AUEventListenerAddEventType(l, (void*) 1, &end), noErr);
	CHECK_EQ(AUEventListenerAddEventType(l, (void*) 1, &property), noErr);
	CHECK_EQ(AUListenerAddParameter(p, NULL, &cutoff), noErr);
	CHECK_EQ(AUListenerAddParameter(p, NULL, &resonance), noErr);

	/* the last value of a quick series, within the gesture; not for the one who sends */
	CHECK_EQ(AUEventListenerNotify(l, (void*) 2, &begin), noErr);
	for (int i = 1; i <= 5; i++)
		CHECK_EQ(AUParameterSet(l, (void*) 2, &cutoff, 1000 * i, 0), noErr);
	CHECK_EQ(AUEventListenerNotify(l, (void*) 2, &end), noErr);
	CHECK(a.list.empty() && b.list.empty());
	turn();
	CHECK_EQ(a.list.size(), 3);
	CHECK(a.list.size() == 3 && a.list[0] == "1 1 0" && a.list[1] == "0 1 5000" && a.list[2] == "2 1 0");
	CHECK(b.list.size() == 1 && b.list[0] == "0 5000");
	a.list.clear();
	b.list.clear();

	/* a plain change is not told, a property is told by the unit */
	CHECK_EQ(setParameter(u, kLowPassParam_CutoffFrequency, 77), noErr);
	CHECK_EQ(setProperty<UInt32>(u, kAudioUnitProperty_MaximumFramesPerSlice, kAudioUnitScope_Global, 0, 777), noErr);
	turn();
	CHECK(a.list.size() == 1 && a.list[0] == "3 1 0");
	CHECK(b.list.empty());
	a.list.clear();

	/* all parameters */
	AudioUnitParameter any = { u, kAUParameterListener_AnyParameter, kAudioUnitScope_Global, 0 };
	CHECK_EQ(AUParameterListenerNotify(NULL, NULL, &any), noErr);
	turn();
	CHECK_EQ(a.list.size(), 2);
	CHECK_EQ(b.list.size(), 2);

	b.list.clear();
	CHECK_EQ(AUListenerRemoveParameter(p, NULL, &cutoff), noErr);
	CHECK(AUListenerRemoveParameter(p, NULL, &cutoff) != noErr);
	CHECK_EQ(AUParameterSet(NULL, NULL, &cutoff, 100, 0), noErr);
	CHECK_EQ(AUParameterSet(NULL, NULL, &resonance, 3, 0), noErr);
	turn();
	CHECK(b.list.size() == 1 && b.list[0] == "1 3");
	CHECK_EQ(AUParameterSet(NULL, NULL, &resonance, 4, 0), noErr);
	CHECK_EQ(AUListenerDispose(p), noErr);
	CHECK_EQ(AUListenerDispose(p), kAudio_ParamError);
	turn();
	CHECK_EQ(b.list.size(), 1);
	CHECK_EQ(AUListenerDispose(l), noErr);

	/* on a queue */
	dispatch_semaphore_t done = dispatch_semaphore_create(0);
	dispatch_queue_t queue = dispatch_queue_create("listener", NULL);
	__block Float32 got = 0;
	CHECK_EQ(AUListenerCreateWithDispatchQueue(&p, 0, queue, ^(void*, const AudioUnitParameter*, AudioUnitParameterValue v) { got = v; dispatch_semaphore_signal(done); }), noErr);
	CHECK_EQ(AUListenerAddParameter(p, NULL, &cutoff), noErr);
	CHECK_EQ(AUParameterSet(NULL, NULL, &cutoff, 440, 0), noErr);
	CHECK_EQ(dispatch_semaphore_wait(done, dispatch_time(DISPATCH_TIME_NOW, 2 * NSEC_PER_SEC)), 0);
	CHECK_NEAR(got, 440, 0);
	CHECK_EQ(AUListenerDispose(p), noErr);

	/* cutoff is shown logarithmically, resonance is not */
	CHECK_NEAR(AUParameterValueFromLinear(0, &cutoff), 10, 1e-3);
	CHECK_NEAR(AUParameterValueFromLinear(1, &cutoff), 22050, 0.1);
	CHECK_NEAR(AUParameterValueFromLinear(0.5, &cutoff), sqrt(10 * 22050.0), 0.1);
	CHECK_NEAR(AUParameterValueToLinear(AUParameterValueFromLinear(0.3, &cutoff), &cutoff), 0.3, 1e-5);
	CHECK_NEAR(AUParameterValueFromLinear(0.5, &resonance), 10, 1e-4);
	CHECK_NEAR(AUParameterValueToLinear(10, &resonance), 0.5, 1e-6);
	char text[64];
	CHECK(AUParameterFormatValue(3.14159, &resonance, text, 3) == text && !strcmp(text, "3.14"), "%s", text);
	CHECK(!strcmp(AUParameterFormatValue(1234.5678, &cutoff, text, 2), "1234.57"), "%s", text);
	CHECK_EQ(AudioComponentInstanceDispose(u), noErr);
}

int main(void)
{
	CASE(nodes);
	CASE(state);
	CASE(failures);
	CASE(updates);
	CASE(notifications);
	CASE(live);
	CASE(device);
	CASE(listeners);
	return CHECK_DONE();
}
