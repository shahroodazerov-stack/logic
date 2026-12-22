#ifndef AUDIOTOOLBOX_H
#define AUDIOTOOLBOX_H

#include <AudioToolbox/AudioQueue.h>
#include <AudioToolbox/AudioServices.h>
#include <AudioToolbox/AudioFile.h>
#include <AudioToolbox/AudioConverter.h>
#include <AudioToolbox/AUGraph.h>
#include <AudioToolbox/AudioUnitParameters.h>
#include <AudioToolbox/AudioFormat.h>
#include <AudioToolbox/AudioUnit.h>
#include <AudioToolbox/ExtendedAudioFile.h>
#include <AudioToolbox/MusicDevice.h>
#include <AudioToolbox/MusicPlayer.h>
#include <AudioToolbox/AudioUnitUtilities.h>
#include <AudioToolbox/AudioCodec.h>
#include <AudioToolbox/AudioHardwareService.h>
#include <AudioToolbox/AudioWorkInterval.h>

// CA helper classes expect this
#include <CoreServices/FileManager.h>
#include <CarbonCore/Components.h>

// OpenAL expects this
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifdef __cplusplus
extern "C" {
#endif

extern void CAShow(void* inObject);
extern void CAShowFile(void* inObject, FILE* inFile);

#ifdef __cplusplus
}
#endif

#endif
