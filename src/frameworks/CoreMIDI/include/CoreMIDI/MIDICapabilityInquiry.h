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

#ifndef __MIDICapabilityInquiry_h__
#define __MIDICapabilityInquiry_h__

#import <CoreMIDI/MIDIServices.h>
#import <Foundation/Foundation.h>

typedef UInt8 MIDIChannelNumber;

// A MIDI-CI profile: a name and the five byte ID of M2-101-UM.
@interface MIDICIProfile : NSObject <NSSecureCoding>
{
	NSData* _profileID;
	NSString* _name;
}
@property(nonatomic, readonly) NSString* name;
@property(nonatomic, readonly) NSData* profileID;
- (instancetype)initWithData:(NSData*)data;
- (instancetype)initWithData:(NSData*)data name:(NSString*)name;
@end

@interface MIDICIProfileState : NSObject <NSSecureCoding>
{
	NSArray *_enabledProfiles, *_disabledProfiles;
	MIDIChannelNumber _midiChannel;
}
@property(nonatomic, readonly) MIDIChannelNumber midiChannel;
@property(nonatomic, readonly) NSArray* enabledProfiles;
@property(nonatomic, readonly) NSArray* disabledProfiles;
- (instancetype)initWithChannel:(MIDIChannelNumber)midiChannelNumber enabledProfiles:(NSArray*)enabled disabledProfiles:(NSArray*)disabled;
- (instancetype)initWithEnabledProfiles:(NSArray*)enabled disabledProfiles:(NSArray*)disabled;
@end

// Sessions exist between this host and a discovered MIDI-CI node. Nothing
// performs discovery, so there is no node to start one with.
@interface MIDICISession : NSObject
@end

#endif
