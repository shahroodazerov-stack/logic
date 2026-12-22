/* LINK: CoreMIDI Foundation objc CoreFoundation */
/* Network MIDI and MIDI-CI value objects; without a transport the session says so. */
#include "check_objc.h"
#import <CoreMIDI/MIDICapabilityInquiry.h>
#import <CoreMIDI/MIDINetworkSession.h>

static void network(void)
{
	MIDINetworkSession *s = [MIDINetworkSession defaultSession];
	MIDINetworkHost *a = [MIDINetworkHost hostWithName:@"Studio" address:@"192.0.2.1" port:5004], *b = [MIDINetworkHost hostWithName:@"Other" address:@"192.0.2.1" port:5004];
	OK(s == [MIDINetworkSession defaultSession]);
	SAME([a name], @"Studio"); EQ([a port], 5004); OK([a hasSameAddressAs:b]); OK(![a isEqual:b]);
	__block int changes = 0;
	id token = [[NSNotificationCenter defaultCenter] addObserverForName:MIDINetworkNotificationContactsDidChange object:s queue:nil usingBlock:^(NSNotification *n) { changes++; }];
	OK([s addContact:a]); OK(![s addContact:a]); SAME([s contacts], [NSSet setWithObject:a]); OK([s removeContact:a]); OK(![s removeContact:a]); EQ(changes, 2);
	[[NSNotificationCenter defaultCenter] removeObserver:token];
	s.connectionPolicy = MIDINetworkConnectionPolicy_Anyone; EQ(s.connectionPolicy, MIDINetworkConnectionPolicy_Anyone);
	s.enabled = YES; OK(!s.isEnabled); OK(![s addConnection:[MIDINetworkConnection connectionWithHost:a]]); EQ([[s connections] count], 0); EQ([s sourceEndpoint], 0);
	SAME([[MIDINetworkConnection connectionWithHost:a] host], a);
}
static void profiles(void)
{
	const UInt8 bytes[5] = { 0x7E, 0, 0, 1, 1 };
	MIDICIProfile *p = [[MIDICIProfile alloc] initWithData:[NSData dataWithBytes:bytes length:5] name:@"Drawbar"];
	MIDICIProfileState *state = [[MIDICIProfileState alloc] initWithChannel:3 enabledProfiles:@[p] disabledProfiles:@[]];
	MIDICIProfileState *back = [NSKeyedUnarchiver unarchiveObjectWithData:[NSKeyedArchiver archivedDataWithRootObject:state]];
	EQ([back midiChannel], 3); SAME([back enabledProfiles], @[p]); SAME([[back enabledProfiles][0] name], @"Drawbar"); EQ([[back disabledProfiles] count], 0);
}
int main(void) { @autoreleasepool { OBJC_CASE(network); OBJC_CASE(profiles); } return CHECK_DONE(); }
