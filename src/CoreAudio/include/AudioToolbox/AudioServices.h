/*
 This file is part of Darling.

 Copyright (C) 2026 Darling Developers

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

#ifndef AT_AUDIO_SERVICES_H
#define AT_AUDIO_SERVICES_H

#include <CoreFoundation/CoreFoundation.h>

typedef UInt32 SystemSoundID;
typedef UInt32 AudioServicesPropertyID;
typedef void (*AudioServicesSystemSoundCompletionProc)(SystemSoundID ssID, void *__nullable clientData);

enum {
	kAudioServicesNoError = 0,
	kAudioServicesUnsupportedPropertyError = 'pty?',
	kAudioServicesBadPropertySizeError = '!siz',
	kAudioServicesBadSpecifierSizeError = '!spc',
	kAudioServicesSystemSoundUnspecifiedError = -1500,
	kAudioServicesSystemSoundClientTimedOutError = -1501,
	kAudioServicesSystemSoundExceededMaximumDurationError = -1502
};

enum {
	kAudioServicesPropertyIsUISound = 'isui',
	kAudioServicesPropertyCompletePlaybackIfAppDies = 'ifdi'
};

enum {
	kSystemSoundID_UserPreferredAlert = 0x00001000,
	kSystemSoundID_FlashScreen = 0x00000FFE,
	kSystemSoundID_Vibrate = 0x00000FFF,
	kUserPreferredAlert = kSystemSoundID_UserPreferredAlert
};

#ifdef __cplusplus
extern "C" {
#endif

extern OSStatus AudioServicesAddSystemSoundCompletion(SystemSoundID inSystemSoundID, CFRunLoopRef inRunLoop, CFStringRef inRunLoopMode, AudioServicesSystemSoundCompletionProc inCompletionRoutine, void *inClientData);
extern OSStatus AudioServicesCreateSystemSoundID(CFURLRef inFileURL, SystemSoundID *outSystemSoundID);
extern OSStatus AudioServicesDisposeSystemSoundID(SystemSoundID inSystemSoundID);
extern void AudioServicesPlaySystemSound(SystemSoundID inSystemSoundID);
extern void AudioServicesPlayAlertSound(SystemSoundID inSystemSoundID);
extern void AudioServicesRemoveSystemSoundCompletion(SystemSoundID inSystemSoundID);
#ifdef __BLOCKS__
extern void AudioServicesPlaySystemSoundWithCompletion(SystemSoundID inSystemSoundID, void (^__nullable inCompletionBlock)(void));
extern void AudioServicesPlayAlertSoundWithCompletion(SystemSoundID inSystemSoundID, void (^__nullable inCompletionBlock)(void));
#endif
extern OSStatus AudioServicesGetPropertyInfo(AudioServicesPropertyID inPropertyID, UInt32 inSpecifierSize, const void *__nullable inSpecifier, UInt32 *__nullable outPropertyDataSize, Boolean *__nullable outWritable);
extern OSStatus AudioServicesGetProperty(AudioServicesPropertyID inPropertyID, UInt32 inSpecifierSize, const void *__nullable inSpecifier, UInt32 *ioPropertyDataSize, void *__nullable outPropertyData);
extern OSStatus AudioServicesSetProperty(AudioServicesPropertyID inPropertyID, UInt32 inSpecifierSize, const void *__nullable inSpecifier, UInt32 inPropertyDataSize, const void *inPropertyData);

#ifdef __cplusplus
}
#endif

#endif
