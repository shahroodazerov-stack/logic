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

#ifndef __MIDINetworkSession_h__
#define __MIDINetworkSession_h__

#import <CoreMIDI/MIDIServices.h>
#import <Foundation/Foundation.h>

#define MIDINetworkBonjourServiceType @"_apple-midi._udp"

typedef NS_ENUM(NSUInteger, MIDINetworkConnectionPolicy) {
	MIDINetworkConnectionPolicy_NoOne = 0,
	MIDINetworkConnectionPolicy_HostsInContactList = 1,
	MIDINetworkConnectionPolicy_Anyone = 2,
};

extern NSString* const MIDINetworkNotificationContactsDidChange;
extern NSString* const MIDINetworkNotificationSessionDidChange;

@interface MIDINetworkHost : NSObject
{
	NSString *_name, *_address, *_netServiceName, *_netServiceDomain;
	NSUInteger _port;
}
@property(nonatomic, readonly, retain) NSString* name;
@property(nonatomic, readonly, retain) NSString* address;
@property(nonatomic, readonly) NSUInteger port;
@property(nonatomic, readonly, retain) NSString* netServiceName;
@property(nonatomic, readonly, retain) NSString* netServiceDomain;
+ (instancetype)hostWithName:(NSString*)name netService:(NSNetService*)netService;
+ (instancetype)hostWithName:(NSString*)name netServiceName:(NSString*)netServiceName netServiceDomain:(NSString*)netServiceDomain;
+ (instancetype)hostWithName:(NSString*)name address:(NSString*)address port:(NSUInteger)port;
- (BOOL)hasSameAddressAs:(MIDINetworkHost*)other;
@end

@interface MIDINetworkConnection : NSObject
{
	MIDINetworkHost* _host;
}
@property(nonatomic, readonly, retain) MIDINetworkHost* host;
+ (instancetype)connectionWithHost:(MIDINetworkHost*)host;
@end

// The transport is not implemented: the session keeps its settings and
// contacts, but cannot be enabled, accepts no connection and has no endpoints.
@interface MIDINetworkSession : NSObject
{
	NSMutableSet* _contacts;
	MIDINetworkConnectionPolicy _connectionPolicy;
}
@property(nonatomic, assign, getter=isEnabled) BOOL enabled;
@property(nonatomic, readonly) NSUInteger networkPort;
@property(nonatomic, readonly) NSString* networkName;
@property(nonatomic, readonly) NSString* localName;
@property(nonatomic, assign) MIDINetworkConnectionPolicy connectionPolicy;
+ (MIDINetworkSession*)defaultSession;
- (NSSet*)contacts;
- (BOOL)addContact:(MIDINetworkHost*)contact;
- (BOOL)removeContact:(MIDINetworkHost*)contact;
- (NSSet*)connections;
- (BOOL)addConnection:(MIDINetworkConnection*)connection;
- (BOOL)removeConnection:(MIDINetworkConnection*)connection;
- (MIDIEndpointRef)sourceEndpoint;
- (MIDIEndpointRef)destinationEndpoint;
@end

#endif
