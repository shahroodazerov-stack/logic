/* What the fixture Audio Units and the tests agree on. */
#ifndef LINUX_GATE_FIXTURES_H
#define LINUX_GATE_FIXTURES_H
#include <AudioToolbox/AudioToolbox.h>

enum { kFixtureManufacturer = 'Lgat' };
enum { kFixtureGain_Gain = 0, kFixtureGain_Latency = 1 };
enum { kFixtureErr_Open = -4242 };
enum { kFixtureProperty_EventLog = 64000, kFixtureEventLogSize = 512 };

enum {
	kFixtureEvent_NoteOn = 1, kFixtureEvent_NoteOff, kFixtureEvent_StartNote, kFixtureEvent_StopNote,
	kFixtureEvent_Control, kFixtureEvent_Program, kFixtureEvent_PitchBend, kFixtureEvent_SysEx
};
typedef struct FixtureEvent { UInt32 kind, a, b, offset, note; } FixtureEvent;
typedef struct FixtureEventLog { UInt32 count; FixtureEvent events[kFixtureEventLogSize]; } FixtureEventLog;
#endif
