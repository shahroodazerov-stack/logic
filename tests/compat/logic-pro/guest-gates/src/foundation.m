/* LINK: Foundation CoreFoundation objc */
/* Foundation and CoreFoundation contracts beneath a document-based application:
 * collections, strings, data, property lists, archives, errors, KVO and run
 * loops, and toll-free bridging between the two layers. */
#include "check_objc.h"

static void collections(void)
{
	NSArray *a = @[@3, @1, @2, @1];
	SAME([a sortedArrayUsingSelector:@selector(compare:)], (@[@1, @1, @2, @3])); EQ([a indexOfObject:@1], 1); EQ([a indexOfObject:@9], NSNotFound);
	THROWS(NSRangeException, [a objectAtIndex:4]);
	THROWS(NSInvalidArgumentException, [NSMutableArray.array addObject:nil]);
	THROWS(NSInvalidArgumentException, [NSMutableDictionary.dictionary setObject:@1 forKey:nil]);
	NSMutableArray *m = [a mutableCopy]; [m removeObject:@1];
	SAME(m, (@[@3, @2])); [m insertObject:@7 atIndex:2];
	SAME(m.lastObject, @7); [m exchangeObjectAtIndex:0 withObjectAtIndex:2];
	SAME(m, (@[@7, @2, @3]));
	THROWS(NSGenericException, for (id x in m) [m addObject:x]); THROWS(NSInvalidArgumentException, [(NSMutableArray *)a addObject:@1]);
	NSMutableString *k = [NSMutableString stringWithString:@"key"]; NSMutableDictionary *d = [NSMutableDictionary dictionary]; d[k] = @1; [k appendString:@"x"];
	SAME(d[@"key"], @1);
	OK(d[@"keyx"] == nil);
	SAME([[d allKeys] firstObject], @"key"); d[@"key"] = nil; EQ(d.count, 0);
	SAME(([NSSet setWithArray:a]), ([NSSet setWithObjects:@1, @2, @3, nil])); EQ([[NSCountedSet setWithArray:a] countForObject:@1], 2);
	NSOrderedSet *o = [NSOrderedSet orderedSetWithArray:a]; SAME(o.array, (@[@3, @1, @2]));
	NSMutableIndexSet *is = [NSMutableIndexSet indexSetWithIndexesInRange:NSMakeRange(2, 4)]; [is removeIndex:4]; [is addIndex:9];
	EQ(is.count, 4); __block NSUInteger ranges = 0; [is enumerateRangesUsingBlock:^(NSRange r, BOOL *s) { ranges++; }];
	EQ(ranges, 3);
	SAME([a subarrayWithRange:NSMakeRange(1, 2)], (@[@1, @2])); SAME([a filteredArrayUsingPredicate:[NSPredicate predicateWithFormat:@"SELF > 1"]], (@[@3, @2]));
	NSArray *people = @[@{@"n": @"b", @"v": @2}, @{@"n": @"a", @"v": @2}, @{@"n": @"c", @"v": @1}];
	SAME([[people sortedArrayUsingDescriptors:@[[NSSortDescriptor sortDescriptorWithKey:@"v" ascending:NO], [NSSortDescriptor sortDescriptorWithKey:@"n" ascending:YES]]] valueForKey:@"n"], (@[@"a", @"b", @"c"]));
	SAME([people valueForKeyPath:@"@sum.v"], @5);
	SAME([people valueForKeyPath:@"@max.v"], @2);
	SAME([people valueForKeyPath:@"@count"], @3);
	EQ([[people filteredArrayUsingPredicate:[NSPredicate predicateWithFormat:@"n IN %@ AND v == %d", @[@"a", @"c"], 2]] count], 1);
	EQ([[people filteredArrayUsingPredicate:[NSPredicate predicateWithFormat:@"n BEGINSWITH[c] 'A' OR n LIKE 'c*'"]] count], 2);
	NSMapTable *w = [NSMapTable strongToWeakObjectsMapTable]; @autoreleasepool { [w setObject:[[NSObject new] autorelease] forKey:@"gone"]; } OK([w objectForKey:@"gone"] == nil);
	NSCache *cache = [NSCache new]; [cache setObject:@1 forKey:@"a"]; SAME([cache objectForKey:@"a"], @1); [cache removeAllObjects]; OK([cache objectForKey:@"a"] == nil);
	__block int seen = 0; [a enumerateObjectsWithOptions:NSEnumerationReverse usingBlock:^(id x, NSUInteger i, BOOL *stop) { seen = seen * 10 + [x intValue]; if (i == 1) *stop = YES; }]; EQ(seen, 121);
	NSPointerArray *pa = [NSPointerArray weakObjectsPointerArray]; [pa addPointer:NULL]; EQ(pa.count, 1);
}

static void strings(void)
{
	NSString *s = @"Caf\u00e9 \U0001F3B5 mix";
	EQ(s.length, 11);
	EQ([s lengthOfBytesUsingEncoding:NSUTF8StringEncoding], 14);
	EQ([s characterAtIndex:5], 0xD83C);
	OK(NSEqualRanges([s rangeOfComposedCharacterSequenceAtIndex:6], NSMakeRange(5, 2)));
	SAME([s decomposedStringWithCanonicalMapping].precomposedStringWithCanonicalMapping, s);
	OK([s compare:s.decomposedStringWithCanonicalMapping] == NSOrderedSame);
	OK(![s isEqualToString:s.decomposedStringWithCanonicalMapping]);
	OK([s dataUsingEncoding:NSASCIIStringEncoding] == nil);
	EQ([[s dataUsingEncoding:NSASCIIStringEncoding allowLossyConversion:YES] length] > 0, 1);
	OK([[NSString alloc] initWithBytes:"\xff\xfe\xff" length:3 encoding:NSUTF8StringEncoding] == nil);
	for (NSNumber *e in @[@(NSUTF8StringEncoding), @(NSUTF16StringEncoding), @(NSUTF16LittleEndianStringEncoding), @(NSUTF16BigEndianStringEncoding), @(NSUTF32StringEncoding)]) SAME([[NSString alloc] initWithData:[s dataUsingEncoding:e.unsignedIntegerValue] encoding:e.unsignedIntegerValue], s);
	SAME([[NSString alloc] initWithBytes:"\x8e" length:1 encoding:NSMacOSRomanStringEncoding], @"\u00e9");
	SAME(([NSString stringWithFormat:@"%2$@-%1$@", @"a", @"b"]), @"b-a");
	SAME(([NSString stringWithFormat:@"%05.2f|%#x|%-4d|%lld|%C|%%|%s", 3.14159, 255, 7, 1LL << 40, (unichar)0xe9, "c"]), @"03.14|0xff|7   |1099511627776|\u00e9|%|c");
	SAME(([@"a,b,,c" componentsSeparatedByString:@","]), (@[@"a", @"b", @"", @"c"]));
	SAME([@"  x y \n" stringByTrimmingCharactersInSet:NSCharacterSet.whitespaceAndNewlineCharacterSet], @"x y");
	SAME([@"Track 01" stringByReplacingOccurrencesOfString:@"[0-9]+" withString:@"<$0>" options:NSRegularExpressionSearch range:NSMakeRange(0, 8)], @"Track <01>");
	OK([@"Track 10" compare:@"Track 9" options:NSNumericSearch] == NSOrderedDescending);
	OK([@"Track 10" localizedStandardCompare:@"track 9"] == NSOrderedDescending);
	OK([@"ABC" caseInsensitiveCompare:@"abc"] == NSOrderedSame);
	OK([@"resume" compare:@"R\u00e9sum\u00e9" options:NSCaseInsensitiveSearch | NSDiacriticInsensitiveSearch] == NSOrderedSame);
	SAME([@"/a/b.logicx/" lastPathComponent], @"b.logicx");
	SAME([@"/a/b.tar.gz" pathExtension], @"gz");
	SAME([@"/a/b.tar.gz" stringByDeletingPathExtension], @"/a/b.tar");
	SAME([@"/a" stringByAppendingPathComponent:@"b"], @"/a/b");
	SAME([@"/a/./b/../c" stringByStandardizingPath], @"/a/c");
	SAME([@"/" pathComponents], (@[@"/"]));
	SAME([@"a b&c=d/\u00e9" stringByAddingPercentEncodingWithAllowedCharacters:NSCharacterSet.URLQueryAllowedCharacterSet], @"a%20b&c=d/%C3%A9");
	SAME([@"%41%zz" stringByRemovingPercentEncoding] ?: @"nil", @"nil");
	EQ([@"  42abc" intValue], 42);
	NEAR([@"1e3x" doubleValue], 1000, 0);
	OK([@"Yes" boolValue] && ![@"no" boolValue]);
	SAME([@"hello world" capitalizedString], @"Hello World");
	SAME([@"\u00df" uppercaseString], @"SS");
	NSMutableString *m = [NSMutableString stringWithString:@"abcabc"];
	EQ([m replaceOccurrencesOfString:@"b" withString:@"--" options:0 range:NSMakeRange(0, 4)], 1);
	SAME(m, @"a--cabc");
	THROWS(NSRangeException, [m deleteCharactersInRange:NSMakeRange(5, 9)]);
	THROWS(NSRangeException, [s substringFromIndex:12]);
	__block int lines = 0; [@"one\r\ntwo\nthree" enumerateLinesUsingBlock:^(NSString *l, BOOL *st) { lines++; }];
	EQ(lines, 3); __block int words = 0; [@"It's a test, really." enumerateSubstringsInRange:NSMakeRange(0, 20) options:NSStringEnumerationByWords usingBlock:^(NSString *w, NSRange r, NSRange e, BOOL *st) { words++; }];
	EQ(words, 4);
	NSRegularExpression *re = [NSRegularExpression regularExpressionWithPattern:@"(\\w+)=(\\d+)" options:0 error:NULL]; NSTextCheckingResult *r = [re firstMatchInString:@"x tempo=120" options:0 range:NSMakeRange(0, 11)];
	OK(NSEqualRanges([r rangeAtIndex:2], NSMakeRange(8, 3))); NSError *err = nil;
	OK(![NSRegularExpression regularExpressionWithPattern:@"(" options:0 error:&err] && err);
	NSScanner *sc = [NSScanner scannerWithString:@"tempo: 128.5 bpm"]; double t = 0; NSString *w = nil;
	OK([sc scanString:@"tempo:" intoString:NULL] && [sc scanDouble:&t] && t == 128.5 && [sc scanCharactersFromSet:NSCharacterSet.letterCharacterSet intoString:&w] && sc.isAtEnd);
	SAME(w, @"bpm"); unsigned hex = 0;
	OK([[NSScanner scannerWithString:@"0xFf"] scanHexInt:&hex] && hex == 255);
	NSMutableAttributedString *as = [[NSMutableAttributedString alloc] initWithString:@"abcdef" attributes:@{@"k": @1}]; [as addAttribute:@"k" value:@2 range:NSMakeRange(2, 2)]; NSRange er;
	SAME([as attribute:@"k" atIndex:3 effectiveRange:&er], @2);
	OK(NSEqualRanges(er, NSMakeRange(2, 2))); [as replaceCharactersInRange:NSMakeRange(0, 3) withString:@"Z"];
	SAME(as.string, @"Zdef");
	SAME([as attribute:@"k" atIndex:0 effectiveRange:NULL], @1);
}

static void values(void)
{
	NSMutableData *d = [NSMutableData dataWithBytes:"abcdef" length:6]; [d replaceBytesInRange:NSMakeRange(1, 2) withBytes:"XYZ" length:3];
	OK(d.length == 7 && !memcmp(d.bytes, "aXYZdef", 7));
	EQ([d rangeOfData:[NSData dataWithBytes:"de" length:2] options:0 range:NSMakeRange(0, 7)].location, 4);
	THROWS(NSRangeException, [d subdataWithRange:NSMakeRange(5, 3)]);
	SAME([[NSData dataWithBytes:"\0\xff\x10" length:3] base64EncodedStringWithOptions:0], @"AP8Q");
	SAME([[NSData alloc] initWithBase64EncodedString:@"AP8Q" options:0], [NSData dataWithBytes:"\0\xff\x10" length:3]);
	OK([[NSData alloc] initWithBase64EncodedString:@"A*8Q" options:0] == nil);
	__block int freed = 0; void *raw = malloc(4); @autoreleasepool { NSData *n = [[NSData alloc] initWithBytesNoCopy:raw length:4 deallocator:^(void *p, NSUInteger l) { freed += (int)l; free(p); }];
	OK(n.bytes == raw); [n release]; } EQ(freed, 4);
	SAME(@(1), @(1.0));
	EQ(@(1).hash, @(1.0).hash);
	OK(!strcmp([@((short)5) objCType], "s") || !strcmp([@((short)5) objCType], "i"));
	OK(!strcmp(@YES.objCType, "c"));
	EQ([@(-1) unsignedLongLongValue], ~0ull);
	OK([@(0.1f) compare:@(0.1)] == NSOrderedDescending);
	SAME([@(1.5) stringValue], @"1.5");
	SAME([@YES description], @"1");
	SAME([[NSDecimalNumber decimalNumberWithString:@"0.1"] decimalNumberByAdding:[NSDecimalNumber decimalNumberWithString:@"0.2"]], [NSDecimalNumber decimalNumberWithString:@"0.3"]);
	THROWS(NSDecimalNumberDivideByZeroException, [NSDecimalNumber.one decimalNumberByDividingBy:NSDecimalNumber.zero]);
	SAME([NSValue valueWithRange:NSMakeRange(1, 2)], [NSValue valueWithRange:NSMakeRange(1, 2)]); struct { int a; double b; } st = {1, 2}, back = {0}; NSValue *v = [NSValue valueWithBytes:&st objCType:@encode(typeof(st))]; [v getValue:&back];
	OK(back.a == 1 && back.b == 2);
	NSUUID *u = [NSUUID UUID];
	SAME([[NSUUID alloc] initWithUUIDString:u.UUIDString], u);
	OK([[NSUUID alloc] initWithUUIDString:@"nope"] == nil); NSError *e = [NSError errorWithDomain:NSCocoaErrorDomain code:NSFileNoSuchFileError userInfo:@{NSLocalizedDescriptionKey: @"gone"}];
	SAME(e.localizedDescription, @"gone");
	SAME(e, [e copy]);
	NSCalendar *g = [[NSCalendar alloc] initWithCalendarIdentifier:NSCalendarIdentifierGregorian]; g.timeZone = [NSTimeZone timeZoneWithName:@"America/New_York"]; NSDateComponents *c = [NSDateComponents new]; c.year = 2021; c.month = 3; c.day = 13; c.hour = 12; NSDate *noon = [g dateFromComponents:c];
	NEAR(noon.timeIntervalSince1970, 1615654800, 0);
	NSDateComponents *one = [NSDateComponents new]; one.day = 1;
	NEAR([[g dateByAddingComponents:one toDate:noon options:0] timeIntervalSinceDate:noon], 23 * 3600, 0);
	EQ([g components:NSCalendarUnitWeekday fromDate:noon].weekday, 7);
	EQ([g rangeOfUnit:NSCalendarUnitDay inUnit:NSCalendarUnitMonth forDate:noon].length, 31);
	NSDateFormatter *f = [NSDateFormatter new]; f.locale = [NSLocale localeWithLocaleIdentifier:@"en_US_POSIX"]; f.timeZone = [NSTimeZone timeZoneForSecondsFromGMT:0]; f.dateFormat = @"yyyy-MM-dd'T'HH:mm:ss.SSS";
	SAME([f stringFromDate:[NSDate dateWithTimeIntervalSince1970:1.25]], @"1970-01-01T00:00:01.250");
	NEAR([f dateFromString:@"2001-01-01T00:00:00.500"].timeIntervalSinceReferenceDate, 0.5, 1e-9);
	OK([f dateFromString:@"rubbish"] == nil);
	SAME([[NSISO8601DateFormatter new] stringFromDate:[NSDate dateWithTimeIntervalSince1970:0]], @"1970-01-01T00:00:00Z"); NSNumberFormatter *nf = [NSNumberFormatter new]; nf.locale = [NSLocale localeWithLocaleIdentifier:@"en_US"]; nf.numberStyle = NSNumberFormatterDecimalStyle;
	SAME([nf stringFromNumber:@1234567.891], @"1,234,567.891"); nf.locale = [NSLocale localeWithLocaleIdentifier:@"de_DE"];
	SAME([nf stringFromNumber:@1234.5], @"1.234,5");
	SAME([nf numberFromString:@"1.234,5"], @1234.5);
	SAME([NSByteCountFormatter stringFromByteCount:1500000 countStyle:NSByteCountFormatterCountStyleFile], @"1.5 MB"); NSDateComponentsFormatter *df = [NSDateComponentsFormatter new]; df.unitsStyle = NSDateComponentsFormatterUnitsStylePositional; df.allowedUnits = NSCalendarUnitHour | NSCalendarUnitMinute | NSCalendarUnitSecond;
	SAME([df stringFromTimeInterval:3661], @"1:01:01");
}

static void urls(void)
{
	NSURL *u = [NSURL URLWithString:@"https://me:pw@host.example:8080/a%20b/c.wav;p?q=1&r=%26#frag"];
	SAME(u.scheme, @"https");
	SAME(u.host, @"host.example");
	SAME(u.port, @8080);
	SAME(u.path, @"/a b/c.wav");
	SAME(u.query, @"q=1&r=%26");
	SAME(u.fragment, @"frag");
	SAME(u.user, @"me");
	SAME(u.lastPathComponent, @"c.wav");
	SAME([[NSURL URLWithString:@"../x?y" relativeToURL:[NSURL URLWithString:@"http://h/a/b/c"]] absoluteString], @"http://h/a/x?y");
	SAME(((NSURL *)[NSURL fileURLWithPath:@"/tmp/a b" isDirectory:NO]).absoluteString, @"file:///tmp/a%20b");
	OK([((NSURL *)[NSURL fileURLWithPath:@"/tmp/b\u00e9" isDirectory:NO]).path compare:@"/tmp/b\u00e9"] == NSOrderedSame);
	SAME(((NSURL *)[NSURL fileURLWithPath:@"/tmp/a#b?c" isDirectory:NO]).path, @"/tmp/a#b?c");
	SAME(((NSURL *)[[NSURL fileURLWithPath:@"/tmp/x" isDirectory:YES] URLByAppendingPathComponent:@"y.logicx"]).path, @"/tmp/x/y.logicx");
	SAME(((NSURL *)[NSURL fileURLWithPath:@"/tmp/x.a" isDirectory:NO]).URLByDeletingPathExtension.path, @"/tmp/x");
	OK(((NSURL *)[NSURL fileURLWithPath:@"/tmp"]).hasDirectoryPath);
	NSURLComponents *c = [NSURLComponents componentsWithString:@"http://h/p"]; c.queryItems = @[[NSURLQueryItem queryItemWithName:@"a b" value:@"c&d"], [NSURLQueryItem queryItemWithName:@"n" value:nil]];
	SAME(c.URL.absoluteString, @"http://h/p?a%20b=c%26d&n");
	SAME([c.queryItems[0] value], @"c&d");
	OK([NSURL URLWithString:@""] == nil || [[NSURL URLWithString:@""] absoluteString].length == 0);
}

static void property_lists(void)
{
	NSDictionary *root = @{@"int": @-5, @"big": @(1LL << 40), @"real": @2.5, @"yes": @YES, @"date": [NSDate dateWithTimeIntervalSinceReferenceDate:1000], @"data": [NSData dataWithBytes:"\1\2" length:2], @"str": @"\u00e9<&>", @"arr": @[@1, @[], @{}]}; NSError *e = nil;
	for (NSNumber *f in @[@(NSPropertyListXMLFormat_v1_0), @(NSPropertyListBinaryFormat_v1_0)]) { NSData *d = [NSPropertyListSerialization dataWithPropertyList:root format:f.unsignedIntegerValue options:0 error:&e];
	OK(d != nil); NSPropertyListFormat got = 0; id back = [NSPropertyListSerialization propertyListWithData:d options:NSPropertyListMutableContainersAndLeaves format:&got error:&e];
	SAME(back, root);
	EQ(got, f.integerValue);
	OK(back[@"yes"] == (id)kCFBooleanTrue); [back[@"arr"] addObject:@"m"]; [back[@"str"] appendString:@"m"];
	EQ([back[@"arr"] count], 4); }
	OK([NSPropertyListSerialization dataWithPropertyList:@{@1: @2} format:NSPropertyListXMLFormat_v1_0 options:0 error:&e] == nil && e != nil); e = nil;
	OK([NSPropertyListSerialization propertyListWithData:[@"<plist><dict><key>a</key>" dataUsingEncoding:NSUTF8StringEncoding] options:0 format:NULL error:&e] == nil && e != nil);
	OK(![NSPropertyListSerialization propertyList:@{@"n": NSNull.null} isValidForFormat:NSPropertyListBinaryFormat_v1_0]);
	SAME([NSPropertyListSerialization propertyListWithData:[@"{ a = (1, \"b c\"); d = <0102>; }" dataUsingEncoding:NSUTF8StringEncoding] options:0 format:NULL error:NULL], (@{@"a": @[@"1", @"b c"], @"d": [NSData dataWithBytes:"\1\2" length:2]}));
	NSData *j = [NSJSONSerialization dataWithJSONObject:@{@"b": @[@1, @1.5, @YES, NSNull.null, @"\"\n\u00e9"]} options:0 error:NULL];
	SAME([[NSString alloc] initWithData:j encoding:NSUTF8StringEncoding], @"{\"b\":[1,1.5,true,null,\"\\\"\\n\u00e9\"]}");
	SAME([NSJSONSerialization JSONObjectWithData:j options:0 error:NULL][@"b"][4], @"\"\n\u00e9"); e = nil;
	OK(![NSJSONSerialization JSONObjectWithData:[@"{\"a\":}" dataUsingEncoding:NSUTF8StringEncoding] options:0 error:&e] && e);
	EQ(e.code, NSPropertyListReadCorruptError);
	THROWS(NSInvalidArgumentException, [NSJSONSerialization dataWithJSONObject:@{@"d": NSDate.date} options:0 error:NULL]);
	SAME([[NSString alloc] initWithData:[NSJSONSerialization dataWithJSONObject:@{@"b": @1, @"a": @{}} options:NSJSONWritingSortedKeys error:NULL] encoding:NSUTF8StringEncoding], @"{\"a\":{},\"b\":1}");
	SAME([NSJSONSerialization JSONObjectWithData:[@"5" dataUsingEncoding:NSUTF8StringEncoding] options:NSJSONReadingAllowFragments error:NULL], @5);
}

@interface Region : NSObject <NSSecureCoding> { @public NSString *_name; double _start; int _track; Region *_next; Region *_owner; } @property (copy) NSString *name; @property double start; @property (readonly) NSString *label; @property (retain) NSMutableArray *notes; @end
@implementation Region @synthesize name = _name, start = _start, notes = _notes;
+ (BOOL)supportsSecureCoding { return YES; }
+ (NSSet *)keyPathsForValuesAffectingLabel { return [NSSet setWithObject:@"name"]; }
- (NSString *)label { return [@"L" stringByAppendingString:_name ?: @""]; }
- (void)encodeWithCoder:(NSCoder *)c { [c encodeObject:_name forKey:@"name"]; [c encodeDouble:_start forKey:@"start"]; [c encodeInt:_track forKey:@"track"]; [c encodeObject:_next forKey:@"next"]; [c encodeConditionalObject:_owner forKey:@"owner"]; [c encodeRect:NSMakeRect(1, 2, 3, 4) forKey:@"r"]; [c encodeBytes:(const uint8_t *)"xyz" length:3 forKey:@"b"]; }
- (id)initWithCoder:(NSCoder *)c { if ((self = [super init])) { _name = [[c decodeObjectOfClass:NSString.class forKey:@"name"] copy]; _start = [c decodeDoubleForKey:@"start"]; _track = [c decodeIntForKey:@"track"]; _next = [[c decodeObjectOfClass:Region.class forKey:@"next"] retain]; _owner = [c decodeObjectOfClass:Region.class forKey:@"owner"]; NSUInteger n; const uint8_t *b = [c decodeBytesForKey:@"b" returnedLength:&n]; if (!NSEqualRects([c decodeRectForKey:@"r"], NSMakeRect(1, 2, 3, 4)) || n != 3 || memcmp(b, "xyz", 3) || [c containsValueForKey:@"zz"]) { [self release]; return nil; } } return self; }
@end
static void archives(void)
{
	Region *a = [Region new], *b = [Region new]; a.name = @"Drums"; a.start = 1.25; a->_track = -3; a->_next = b; b->_owner = a; b.name = @"Bass"; NSError *e = nil;
	NSData *d = [NSKeyedArchiver archivedDataWithRootObject:@[a, b, a] requiringSecureCoding:YES error:&e];
	OK(d && !e); NSArray *r = [NSKeyedUnarchiver unarchivedObjectOfClasses:[NSSet setWithObjects:NSArray.class, Region.class, nil] fromData:d error:&e];
	OK(r && !e); Region *x = r[0];
	OK(x == r[2] && x->_next == r[1] && x->_next->_owner == x);
	SAME(x.name, @"Drums");
	OK(x.start == 1.25 && x->_track == -3);
	e = nil;
	OK([NSKeyedUnarchiver unarchivedObjectOfClass:NSDictionary.class fromData:d error:&e] == nil && e != nil); e = nil;
	OK([NSKeyedUnarchiver unarchivedObjectOfClass:NSArray.class fromData:[NSData dataWithBytes:"junk" length:4] error:&e] == nil && e != nil);
	THROWS(NSInvalidArgumentException, [NSKeyedUnarchiver unarchiveObjectWithData:[NSData dataWithBytes:"junkjunk" length:8]]);
	d = [NSKeyedArchiver archivedDataWithRootObject:b]; Region *y = [NSKeyedUnarchiver unarchiveObjectWithData:d];
	OK(y && y->_owner == nil); d = [NSKeyedArchiver archivedDataWithRootObject:@{@"k": [NSDate dateWithTimeIntervalSinceReferenceDate:7], @"u": [NSURL URLWithString:@"http://a/b"], @"s": [NSSet setWithObject:@1], @"i": [NSIndexSet indexSetWithIndex:4], @"v": [NSValue valueWithRange:NSMakeRange(3, 4)], @"as": [[NSAttributedString alloc] initWithString:@"q" attributes:@{@"z": @1}]}]; NSDictionary *g = [NSKeyedUnarchiver unarchiveObjectWithData:d];
	SAME(g[@"u"], [NSURL URLWithString:@"http://a/b"]);
	SAME(g[@"i"], [NSIndexSet indexSetWithIndex:4]);
	EQ([g[@"v"] rangeValue].length, 4);
	SAME([g[@"as"] attribute:@"z" atIndex:0 effectiveRange:NULL], @1);
	NSDictionary *p = [NSPropertyListSerialization propertyListWithData:d options:0 format:NULL error:NULL];
	SAME(p[@"$archiver"], @"NSKeyedArchiver");
	SAME(p[@"$version"], @100000);
	SAME(p[@"$objects"][0], @"$null");
	SAME([NSUnarchiver unarchiveObjectWithData:[NSArchiver archivedDataWithRootObject:@[@1, @"two", [NSData dataWithBytes:"3" length:1]]]], (@[@1, @"two", [NSData dataWithBytes:"3" length:1]]));
}

@interface Watcher : NSObject { @public NSMutableArray *log; } @end
@implementation Watcher - (id)init { log = [NSMutableArray new]; return self; } - (void)observeValueForKeyPath:(NSString *)k ofObject:(id)o change:(NSDictionary *)c context:(void *)x { [log addObject:@[k, c, @((long)x)]]; } @end
static void observing(void)
{
	Region *r = [Region new]; Watcher *w = [Watcher new]; r.name = @"a"; [r addObserver:w forKeyPath:@"name" options:NSKeyValueObservingOptionNew | NSKeyValueObservingOptionOld | NSKeyValueObservingOptionInitial context:(void *)9];
	EQ(w->log.count, 1); r.name = @"b";
	EQ(w->log.count, 2);
	SAME(w->log[1][1][NSKeyValueChangeOldKey], @"a");
	SAME(w->log[1][1][NSKeyValueChangeNewKey], @"b");
	SAME(w->log[1][2], @9);
	OK(r.class == Region.class); [r setValue:@"c" forKey:@"name"];
	EQ(w->log.count, 3); [r removeObserver:w forKeyPath:@"name" context:(void *)9]; r.name = @"d";
	EQ(w->log.count, 3);
	[w->log removeAllObjects]; [r addObserver:w forKeyPath:@"label" options:NSKeyValueObservingOptionNew context:NULL]; r.name = @"z";
	EQ(w->log.count, 1);
	SAME(w->log.lastObject[1][NSKeyValueChangeNewKey], @"Lz"); [r removeObserver:w forKeyPath:@"label"];
	THROWS(NSRangeException, [r removeObserver:w forKeyPath:@"label"]);
	[w->log removeAllObjects]; r.notes = [NSMutableArray array]; [r addObserver:w forKeyPath:@"notes" options:NSKeyValueObservingOptionNew context:NULL]; [[r mutableArrayValueForKey:@"notes"] addObject:@60];
	EQ(w->log.count, 1);
	SAME(w->log.lastObject[1][NSKeyValueChangeKindKey], @(NSKeyValueChangeInsertion));
	SAME(w->log.lastObject[1][NSKeyValueChangeIndexesKey], [NSIndexSet indexSetWithIndex:0]); [r removeObserver:w forKeyPath:@"notes"];
	THROWS(NSUndefinedKeyException, [r valueForKey:@"nope"]);
	SAME([r valueForKey:@"start"], @0.0); [r setValue:@3 forKey:@"start"];
	OK(r.start == 3);
	THROWS(NSInvalidArgumentException, [r setValue:nil forKey:@"start"]);
	SAME([(id)@{@"a": @{@"b": @7}} valueForKeyPath:@"a.b"], @7);
	__block int hits = 0; NSNotificationCenter *nc = NSNotificationCenter.defaultCenter; id tok = [nc addObserverForName:@"N" object:r queue:nil usingBlock:^(NSNotification *n) { hits += [n.userInfo[@"by"] intValue]; }]; [nc postNotificationName:@"N" object:r userInfo:@{@"by": @2}]; [nc postNotificationName:@"N" object:w]; [nc postNotificationName:@"M" object:r];
	EQ(hits, 2); [nc removeObserver:tok]; [nc postNotificationName:@"N" object:r userInfo:@{@"by": @2}];
	EQ(hits, 2);
	id tok2 = [nc addObserverForName:@"Q" object:nil queue:nil usingBlock:^(NSNotification *n) { hits++; }]; hits = 0; NSNotificationQueue *q = NSNotificationQueue.defaultQueue; for (int i = 0; i < 3; i++) [q enqueueNotification:[NSNotification notificationWithName:@"Q" object:nil] postingStyle:NSPostWhenIdle coalesceMask:NSNotificationCoalescingOnName forModes:nil];
	EQ(hits, 0); [NSRunLoop.currentRunLoop runUntilDate:[NSDate dateWithTimeIntervalSinceNow:0.05]];
	EQ(hits, 1); [nc removeObserver:tok2];
	NSUndoManager *um = [NSUndoManager new]; um.groupsByEvent = NO; r.name = @"one"; [um beginUndoGrouping]; [[um prepareWithInvocationTarget:r] setName:@"one"]; [um setActionName:@"Rename"]; r.name = @"two"; [um endUndoGrouping];
	OK(um.canUndo && !um.canRedo);
	SAME(um.undoActionName, @"Rename"); [um undo];
	SAME(r.name, @"one");
	OK(!um.canUndo);
}

@interface Ticker : NSObject { @public int ticks, modal, late; NSThread *thread; } @end
@implementation Ticker - (void)tick:(NSTimer *)t { ticks++; thread = NSThread.currentThread; } - (void)modal:(NSTimer *)t { modal++; } - (void)late:(id)x { late += [x intValue]; thread = NSThread.currentThread; } @end
static void run_loops(void)
{
	Ticker *t = [Ticker new]; NSRunLoop *rl = NSRunLoop.currentRunLoop; NSTimer *a = [NSTimer scheduledTimerWithTimeInterval:0.01 target:t selector:@selector(tick:) userInfo:nil repeats:YES], *b = [NSTimer timerWithTimeInterval:0.01 target:t selector:@selector(modal:) userInfo:nil repeats:YES]; [rl addTimer:b forMode:@"Modal"];
	[rl runUntilDate:[NSDate dateWithTimeIntervalSinceNow:0.1]];
	OK(t->ticks > 3 && t->modal == 0); int before = t->ticks; NSDate *end = [NSDate dateWithTimeIntervalSinceNow:0.1]; while (end.timeIntervalSinceNow > 0) [rl runMode:@"Modal" beforeDate:end];
	OK(t->modal > 3 && t->ticks == before); [a invalidate]; [b invalidate];
	OK(!a.isValid);
	OK(![rl runMode:@"Empty" beforeDate:NSDate.distantFuture]);
	[t performSelector:@selector(late:) withObject:@1 afterDelay:0.01]; [t performSelector:@selector(late:) withObject:@10 afterDelay:0.01]; [NSObject cancelPreviousPerformRequestsWithTarget:t selector:@selector(late:) object:@10]; [rl runUntilDate:[NSDate dateWithTimeIntervalSinceNow:0.05]];
	EQ(t->late, 1);
	__block int order = 0; dispatch_async(dispatch_get_main_queue(), ^{ order = order * 10 + 1; [NSRunLoop.currentRunLoop runUntilDate:[NSDate dateWithTimeIntervalSinceNow:0.02]]; order = order * 10 + 3; }); dispatch_async(dispatch_get_main_queue(), ^{ order = order * 10 + 2; }); [rl performBlock:^{ order += 0; }]; [rl runUntilDate:[NSDate dateWithTimeIntervalSinceNow:0.1]];
	EQ(order, 132);
	NSThread *worker = [[NSThread alloc] initWithBlock:^{ [t performSelectorOnMainThread:@selector(late:) withObject:@100 waitUntilDone:YES]; }]; [worker start]; end = [NSDate dateWithTimeIntervalSinceNow:2]; while (!worker.isFinished && end.timeIntervalSinceNow > 0) [rl runMode:NSDefaultRunLoopMode beforeDate:[NSDate dateWithTimeIntervalSinceNow:0.01]];
	EQ(t->late, 101);
	OK(t->thread == NSThread.mainThread && worker.isFinished);
	NSOperationQueue *q = [NSOperationQueue new]; __block int sum = 0; NSBlockOperation *x = [NSBlockOperation blockOperationWithBlock:^{ usleep(10000); sum = 5; }], *y = [NSBlockOperation blockOperationWithBlock:^{ sum *= 2; }], *z = [NSBlockOperation blockOperationWithBlock:^{ sum = -1; }]; [y addDependency:x]; [z cancel]; [q addOperations:@[y, z, x] waitUntilFinished:YES];
	EQ(sum, 10);
	OK(z.isFinished && z.isCancelled);
	__block int observed = 0; CFRunLoopObserverRef ob = CFRunLoopObserverCreateWithHandler(NULL, kCFRunLoopBeforeWaiting, true, 0, ^(CFRunLoopObserverRef o, CFRunLoopActivity ac) { observed++; }); CFRunLoopAddObserver(CFRunLoopGetCurrent(), ob, kCFRunLoopCommonModes); [rl runUntilDate:[NSDate dateWithTimeIntervalSinceNow:0.02]];
	OK(observed > 0); CFRunLoopRemoveObserver(CFRunLoopGetCurrent(), ob, kCFRunLoopCommonModes); CFRelease(ob);
	EQ(CFRunLoopRunInMode(kCFRunLoopDefaultMode, 0.01, false), kCFRunLoopRunTimedOut);
}

static const void *keep(CFAllocatorRef a, const void *v) { return CFRetain(v); }
static void bridging(void)
{
	CFMutableDictionaryRef cd = CFDictionaryCreateMutable(NULL, 0, &kCFTypeDictionaryKeyCallBacks, &kCFTypeDictionaryValueCallBacks); [(NSMutableDictionary *)cd setObject:@1 forKey:@"a"];
	EQ(CFDictionaryGetCount(cd), 1); CFDictionarySetValue(cd, CFSTR("b"), kCFBooleanTrue);
	SAME([(id)cd objectForKey:@"b"], @YES);
	OK([(id)cd isKindOfClass:NSMutableDictionary.class]); CFRelease(cd);
	NSMutableArray *na = [NSMutableArray arrayWithObject:@"x"]; CFArrayAppendValue((CFMutableArrayRef)na, CFSTR("y"));
	EQ(na.count, 2);
	EQ(CFGetTypeID(na), CFArrayGetTypeID());
	EQ(CFGetTypeID(@"x"), CFStringGetTypeID());
	EQ(CFGetTypeID(@5), CFNumberGetTypeID());
	EQ(CFGetTypeID(@YES), CFBooleanGetTypeID());
	EQ(CFGetTypeID([NSDate date]), CFDateGetTypeID());
	EQ(CFGetTypeID([NSURL URLWithString:@"a:b"]), CFURLGetTypeID());
	EQ(CFGetTypeID([NSSet set]), CFSetGetTypeID());
	EQ(CFGetTypeID([NSData data]), CFDataGetTypeID());
	OK(CFEqual(CFSTR("ab"), [NSString stringWithFormat:@"a%@", @"b"]));
	EQ(CFHash(CFSTR("ab")), [@"ab" hash]); CFErrorRef ce = CFErrorCreate(NULL, kCFErrorDomainPOSIX, ENOENT, NULL);
	SAME([(NSError *)ce domain], NSPOSIXErrorDomain);
	EQ([(NSError *)ce code], ENOENT);
	OK([(NSError *)ce localizedDescription].length > 0); CFRelease(ce); NSObject *o = [NSObject new];
	EQ(CFGetRetainCount(o), 1); CFRetain(o);
	EQ(o.retainCount, 2); CFRelease(o); [o release];
	CFArrayCallBacks cb = {0, keep, NULL, NULL, NULL}; (void)cb; CFStringRef s = CFStringCreateWithFormat(NULL, NULL, CFSTR("%@/%d"), @[@1], 5);
	OK(s && CFStringGetLength(s) > 3); CFRelease(s); int32_t v = 0;
	OK(CFNumberGetValue((CFNumberRef)@(1LL << 40), kCFNumberSInt32Type, &v) == false); CFTreeContext tc = {0}; CFTreeRef tr = CFTreeCreate(NULL, &tc), ch = CFTreeCreate(NULL, &tc); CFTreeAppendChild(tr, ch);
	OK(CFTreeGetParent(ch) == tr && CFTreeGetChildCount(tr) == 1); CFRelease(ch); CFRelease(tr);
	NSUserDefaults *ud = [[NSUserDefaults alloc] initWithSuiteName:@"org.darlinghq.gate.foundation"]; [ud removePersistentDomainForName:@"org.darlinghq.gate.foundation"]; [ud registerDefaults:@{@"tempo": @120, @"n": @"3"}];
	EQ([ud integerForKey:@"tempo"], 120);
	EQ([ud integerForKey:@"n"], 3); [ud setObject:@{@"w": @[@1]} forKey:@"win"]; [ud setBool:YES forKey:@"flag"]; [ud setURL:[NSURL fileURLWithPath:@"/tmp"] forKey:@"url"];
	OK([ud synchronize]);
	SAME([(id)CFPreferencesCopyAppValue(CFSTR("win"), CFSTR("org.darlinghq.gate.foundation")) autorelease], (@{@"w": @[@1]}));
	SAME([ud URLForKey:@"url"].path, @"/tmp"); [ud removeObjectForKey:@"flag"];
	OK(![ud boolForKey:@"flag"]);
	THROWS(NSInvalidArgumentException, [ud setObject:[NSObject new] forKey:@"bad"]);
	NSInvocation *inv = [NSInvocation invocationWithMethodSignature:[@"" methodSignatureForSelector:@selector(substringWithRange:)]]; NSRange rg = {1, 2}; inv.selector = @selector(substringWithRange:); [inv setArgument:&rg atIndex:2]; [inv invokeWithTarget:@"abcd"]; NSString *res = nil; [inv getReturnValue:&res];
	SAME(res, @"bc");
}
int main(void) { @autoreleasepool { OBJC_CASE(collections); OBJC_CASE(strings); OBJC_CASE(values); OBJC_CASE(urls); OBJC_CASE(property_lists); OBJC_CASE(archives); OBJC_CASE(observing); OBJC_CASE(run_loops); OBJC_CASE(bridging); return CHECK_DONE(); } }
