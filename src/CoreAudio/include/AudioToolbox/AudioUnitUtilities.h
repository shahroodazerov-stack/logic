#ifndef AUDIOUNITUTILITIES_H
#define AUDIOUNITUTILITIES_H
#include <AudioToolbox/AudioUnit.h>
#include <CoreFoundation/CoreFoundation.h>
#include <dispatch/dispatch.h>

#ifdef __cplusplus
extern "C" {
#endif

#define kAUParameterListener_AnyParameter ((AudioUnitParameterID) 0xFFFFFFFF)

typedef enum
{
	kAudioUnitEvent_ParameterValueChange = 0,
	kAudioUnitEvent_BeginParameterChangeGesture = 1,
	kAudioUnitEvent_EndParameterChangeGesture = 2,
	kAudioUnitEvent_PropertyChange = 3
} AudioUnitEventType;

typedef struct AUListenerBase* AUParameterListenerRef;
typedef struct AUListenerBase* AUEventListenerRef;

typedef struct AudioUnitEvent
{
	AudioUnitEventType mEventType;
	union
	{
		AudioUnitParameter mParameter;
		AudioUnitProperty mProperty;
	} mArgument;
} AudioUnitEvent;

typedef void (*AUParameterListenerProc)(void* inUserData, void* inObject, const AudioUnitParameter* inParameter, AudioUnitParameterValue inValue);
typedef void (*AUEventListenerProc)(void* inUserData, void* inObject, const AudioUnitEvent* inEvent, UInt64 inEventHostTime, AudioUnitParameterValue inParameterValue);

OSStatus AUListenerCreate(AUParameterListenerProc inProc, void* inUserData, CFRunLoopRef inRunLoop, CFStringRef inRunLoopMode, Float32 inNotificationInterval, AUParameterListenerRef* outListener);
OSStatus AUListenerDispose(AUParameterListenerRef inListener);
OSStatus AUListenerAddParameter(AUParameterListenerRef inListener, void* inObject, const AudioUnitParameter* inParameter);
OSStatus AUListenerRemoveParameter(AUParameterListenerRef inListener, void* inObject, const AudioUnitParameter* inParameter);
OSStatus AUParameterSet(AUParameterListenerRef inSendingListener, void* inSendingObject, const AudioUnitParameter* inParameter, AudioUnitParameterValue inValue, UInt32 inBufferOffsetInFrames);
OSStatus AUParameterListenerNotify(AUParameterListenerRef inSendingListener, void* inSendingObject, const AudioUnitParameter* inParameter);

OSStatus AUEventListenerCreate(AUEventListenerProc inProc, void* inUserData, CFRunLoopRef inRunLoop, CFStringRef inRunLoopMode, Float32 inNotificationInterval, Float32 inValueChangeGranularity, AUEventListenerRef* outListener);
OSStatus AUEventListenerAddEventType(AUEventListenerRef inListener, void* inObject, const AudioUnitEvent* inEvent);
OSStatus AUEventListenerRemoveEventType(AUEventListenerRef inListener, void* inObject, const AudioUnitEvent* inEvent);
OSStatus AUEventListenerNotify(AUEventListenerRef inSendingListener, void* inSendingObject, const AudioUnitEvent* inEvent);

#ifdef __BLOCKS__
typedef void (^AUParameterListenerBlock)(void* inObject, const AudioUnitParameter* inParameter, AudioUnitParameterValue inValue);
typedef void (^AUEventListenerBlock)(void* inObject, const AudioUnitEvent* inEvent, UInt64 inEventHostTime, AudioUnitParameterValue inParameterValue);
OSStatus AUListenerCreateWithDispatchQueue(AUParameterListenerRef* outListener, Float32 inNotificationInterval, dispatch_queue_t inDispatchQueue, AUParameterListenerBlock inBlock);
OSStatus AUEventListenerCreateWithDispatchQueue(AUEventListenerRef* outListener, Float32 inNotificationInterval, Float32 inValueChangeGranularity, dispatch_queue_t inDispatchQueue, AUEventListenerBlock inBlock);
#endif

AudioUnitParameterValue AUParameterValueFromLinear(Float32 inLinearValue, const AudioUnitParameter* inParameter);
Float32 AUParameterValueToLinear(AudioUnitParameterValue inParameterValue, const AudioUnitParameter* inParameter);
char* AUParameterFormatValue(Float64 inParameterValue, const AudioUnitParameter* inParameter, char* inTextBuffer, UInt32 inDigits);

#ifdef __cplusplus
}
#endif
#endif
