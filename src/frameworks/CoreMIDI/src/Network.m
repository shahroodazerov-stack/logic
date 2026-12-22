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

#import <CoreMIDI/MIDICapabilityInquiry.h>
#import <CoreMIDI/MIDINetworkSession.h>

NSString* const MIDINetworkNotificationContactsDidChange = @"MIDINetworkNotificationContactsDidChange";
NSString* const MIDINetworkNotificationSessionDidChange = @"MIDINetworkNotificationSessionDidChange";

static BOOL same(id a, id b) { return a == b || [a isEqual:b]; }

@implementation MIDINetworkHost
@synthesize name = _name, address = _address, port = _port, netServiceName = _netServiceName, netServiceDomain = _netServiceDomain;

- (instancetype)initWithName:(NSString*)name address:(NSString*)address port:(NSUInteger)port service:(NSString*)service domain:(NSString*)domain
{
	if ((self = [super init]))
	{
		_name = [name copy];
		_address = [address copy];
		_port = port;
		_netServiceName = [service copy];
		_netServiceDomain = [domain copy];
	}
	return self;
}

+ (instancetype)hostWithName:(NSString*)name netService:(NSNetService*)netService
{
	return [self hostWithName:name netServiceName:[netService name] netServiceDomain:[netService domain]];
}

+ (instancetype)hostWithName:(NSString*)name netServiceName:(NSString*)netServiceName netServiceDomain:(NSString*)netServiceDomain
{
	return [[[self alloc] initWithName:name address:nil port:0 service:netServiceName domain:netServiceDomain] autorelease];
}

+ (instancetype)hostWithName:(NSString*)name address:(NSString*)address port:(NSUInteger)port
{
	return [[[self alloc] initWithName:name address:address port:port service:nil domain:nil] autorelease];
}

- (void)dealloc
{
	[_name release];
	[_address release];
	[_netServiceName release];
	[_netServiceDomain release];
	[super dealloc];
}

- (BOOL)hasSameAddressAs:(MIDINetworkHost*)other
{
	return other && same(_address, other.address) && _port == other.port && same(_netServiceName, other.netServiceName)
		&& same(_netServiceDomain, other.netServiceDomain);
}

- (BOOL)isEqual:(id)other
{
	return [other isKindOfClass:[MIDINetworkHost class]] && same(_name, [other name]) && [self hasSameAddressAs:other];
}

- (NSUInteger)hash
{
	return [_name hash];
}

@end

@implementation MIDINetworkConnection
@synthesize host = _host;

+ (instancetype)connectionWithHost:(MIDINetworkHost*)host
{
	MIDINetworkConnection* c = [[[self alloc] init] autorelease];
	c->_host = [host retain];
	return c;
}

- (void)dealloc
{
	[_host release];
	[super dealloc];
}

@end

@implementation MIDINetworkSession

+ (MIDINetworkSession*)defaultSession
{
	static MIDINetworkSession* session;
	static dispatch_once_t once;
	dispatch_once(&once, ^{
		session = [self new];
		session->_contacts = [NSMutableSet new];
	});
	return session;
}

- (BOOL)isEnabled { return NO; }
- (void)setEnabled:(BOOL)enabled {}
- (NSUInteger)networkPort { return 0; }
- (NSString*)networkName { return [[NSProcessInfo processInfo] hostName]; }
- (NSString*)localName { return [self networkName]; }

- (MIDINetworkConnectionPolicy)connectionPolicy
{
	@synchronized (self) { return _connectionPolicy; }
}

- (void)setConnectionPolicy:(MIDINetworkConnectionPolicy)policy
{
	@synchronized (self) { _connectionPolicy = policy; }
}

- (NSSet*)contacts
{
	@synchronized (self) { return [[_contacts copy] autorelease]; }
}

- (BOOL)changeContact:(MIDINetworkHost*)contact present:(BOOL)present
{
	@synchronized (self)
	{
		if (!contact || [_contacts containsObject:contact] == present)
			return NO;
		if (present)
			[_contacts addObject:contact];
		else
			[_contacts removeObject:contact];
	}
	[[NSNotificationCenter defaultCenter] postNotificationName:MIDINetworkNotificationContactsDidChange object:self];
	return YES;
}

- (BOOL)addContact:(MIDINetworkHost*)contact { return [self changeContact:contact present:YES]; }
- (BOOL)removeContact:(MIDINetworkHost*)contact { return [self changeContact:contact present:NO]; }
- (NSSet*)connections { return [NSSet set]; }
- (BOOL)addConnection:(MIDINetworkConnection*)connection { return NO; }
- (BOOL)removeConnection:(MIDINetworkConnection*)connection { return NO; }
- (MIDIEndpointRef)sourceEndpoint { return 0; }
- (MIDIEndpointRef)destinationEndpoint { return 0; }

@end

@implementation MIDICIProfile
@synthesize name = _name, profileID = _profileID;

+ (BOOL)supportsSecureCoding { return YES; }

- (instancetype)initWithData:(NSData*)data { return [self initWithData:data name:@""]; }

- (instancetype)initWithData:(NSData*)data name:(NSString*)name
{
	if ((self = [super init]))
	{
		_profileID = [data copy];
		_name = [name copy];
	}
	return self;
}

- (instancetype)initWithCoder:(NSCoder*)coder
{
	return [self initWithData:[coder decodeObjectOfClass:[NSData class] forKey:@"profileID"] name:[coder decodeObjectOfClass:[NSString class] forKey:@"name"]];
}

- (void)encodeWithCoder:(NSCoder*)coder
{
	[coder encodeObject:_profileID forKey:@"profileID"];
	[coder encodeObject:_name forKey:@"name"];
}

- (void)dealloc
{
	[_profileID release];
	[_name release];
	[super dealloc];
}

- (BOOL)isEqual:(id)other { return [other isKindOfClass:[MIDICIProfile class]] && same(_profileID, [other profileID]); }
- (NSUInteger)hash { return [_profileID hash]; }

@end

@implementation MIDICIProfileState
@synthesize midiChannel = _midiChannel, enabledProfiles = _enabledProfiles, disabledProfiles = _disabledProfiles;

+ (BOOL)supportsSecureCoding { return YES; }

- (instancetype)initWithChannel:(MIDIChannelNumber)channel enabledProfiles:(NSArray*)enabled disabledProfiles:(NSArray*)disabled
{
	if ((self = [super init]))
	{
		_midiChannel = channel;
		_enabledProfiles = [enabled copy];
		_disabledProfiles = [disabled copy];
	}
	return self;
}

- (instancetype)initWithEnabledProfiles:(NSArray*)enabled disabledProfiles:(NSArray*)disabled
{
	return [self initWithChannel:0 enabledProfiles:enabled disabledProfiles:disabled];
}

- (instancetype)initWithCoder:(NSCoder*)coder
{
	NSSet* classes = [NSSet setWithObjects:[NSArray class], [MIDICIProfile class], nil];
	return [self initWithChannel:[coder decodeIntForKey:@"channel"] enabledProfiles:[coder decodeObjectOfClasses:classes forKey:@"enabled"]
		disabledProfiles:[coder decodeObjectOfClasses:classes forKey:@"disabled"]];
}

- (void)encodeWithCoder:(NSCoder*)coder
{
	[coder encodeInt:_midiChannel forKey:@"channel"];
	[coder encodeObject:_enabledProfiles forKey:@"enabled"];
	[coder encodeObject:_disabledProfiles forKey:@"disabled"];
}

- (void)dealloc
{
	[_enabledProfiles release];
	[_disabledProfiles release];
	[super dealloc];
}

@end

@implementation MIDICISession

- (instancetype)init
{
	[self release];
	return nil;
}

@end
