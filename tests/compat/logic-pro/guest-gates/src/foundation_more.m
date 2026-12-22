/* LINK: Foundation CoreFoundation objc */
/* Foundation contracts an editor leans on beyond the basic collections: URL
 * resource values and bookmarks, calendars, units and their formatters,
 * progress trees, undo, the errors of keyed archives, and activities. */
#include "check_objc.h"
#include <sys/stat.h>
#include <unistd.h>

static NSString *scratch(void)
{
	static NSString *directory;
	if (!directory) { char path[] = "/tmp/fndmore.XXXXXX"; directory = [[NSString alloc] initWithUTF8String:mkdtemp(path)]; }
	return directory;
}

static void url_components(void)
{
	NSURLComponents *c = [NSURLComponents componentsWithString:@"https://us%20er:pa%3Ass@h%C3%A9:81/a%2Fb/c?x=1&y=%20#f%23"];
	SAME(c.user, @"us er"); SAME(c.password, @"pa:ss"); SAME(c.port, @81); SAME(c.percentEncodedPath, @"/a%2Fb/c"); SAME(c.fragment, @"f#");
	EQ(c.queryItems.count, 2); SAME(((NSURLQueryItem *)c.queryItems[1]).value, @" ");
	EQ(c.rangeOfPort.location, 32); EQ(c.rangeOfPort.length, 2); EQ(c.rangeOfScheme.length, 5);
	c.port = nil; c.fragment = nil; c.query = nil; c.user = nil; c.password = nil;
	SAME(c.string, @"https://h%C3%A9/a%2Fb/c");
	OK([NSURLComponents componentsWithString:@"http://h:port/"] == nil);
	NSURLComponents *d = [NSURLComponents new]; d.scheme = @"file"; d.host = @""; d.path = @"/My Song.logicx";
	SAME(d.string, @"file:///My%20Song.logicx"); SAME(d.URL.path, @"/My Song.logicx");
	d.host = @"h"; d.path = @"relative"; OK(d.URL == nil);
	THROWS(NSInvalidArgumentException, d.scheme = @"1:");
	SAME([[NSURLComponents componentsWithURL:[NSURL URLWithString:@"../b?q" relativeToURL:[NSURL URLWithString:@"http://h/x/y/z"]] resolvingAgainstBaseURL:YES] string], @"http://h/x/b?q");
	SAME([@"a b/\u00e9?" stringByAddingPercentEncodingWithAllowedCharacters:NSCharacterSet.URLPathAllowedCharacterSet], @"a%20b/%C3%A9%3F");
	SAME([@"%41%zz" stringByRemovingPercentEncoding], nil);
}

static void resource_values(void)
{
	NSError *e = nil; id value = nil; NSString *path = [scratch() stringByAppendingPathComponent:@"take 1.wav"];
	OK([[NSData dataWithBytes:"12345" length:5] writeToFile:path options:NSDataWritingAtomic error:&e]);
	NSURL *u = [NSURL fileURLWithPath:path];
	OK([u getResourceValue:&value forKey:NSURLFileSizeKey error:&e]); SAME(value, @5);
	NSDictionary *all = [u resourceValuesForKeys:@[NSURLNameKey, NSURLIsDirectoryKey, NSURLIsRegularFileKey, NSURLIsSymbolicLinkKey, NSURLIsWritableKey, NSURLContentModificationDateKey, NSURLParentDirectoryURLKey] error:&e];
	SAME(all[NSURLNameKey], @"take 1.wav"); SAME(all[NSURLIsDirectoryKey], @NO); SAME(all[NSURLIsRegularFileKey], @YES); SAME(all[NSURLIsSymbolicLinkKey], @NO); SAME(all[NSURLIsWritableKey], @YES);
	NEAR([all[NSURLContentModificationDateKey] timeIntervalSinceNow], 0, 5);
	SAME([all[NSURLParentDirectoryURLKey] lastPathComponent], scratch().lastPathComponent);
	NSDate *then = [NSDate dateWithTimeIntervalSinceReferenceDate:1000]; OK([u setResourceValue:then forKey:NSURLContentModificationDateKey error:&e]);
	struct stat st; EQ(stat(path.fileSystemRepresentation, &st), 0); EQ(st.st_mtime, 978307200 + 1000);
	[u setTemporaryResourceValue:@"mine" forKey:@"own"]; [u getResourceValue:&value forKey:@"own" error:NULL]; SAME(value, @"mine");
	OK([[scratch() stringByAppendingPathComponent:@"d"] length] && [NSFileManager.defaultManager createDirectoryAtPath:[scratch() stringByAppendingPathComponent:@"d"] withIntermediateDirectories:NO attributes:nil error:&e]);
	[(NSURL *)[NSURL fileURLWithPath:[scratch() stringByAppendingPathComponent:@"d"]] getResourceValue:&value forKey:NSURLIsDirectoryKey error:NULL]; SAME(value, @YES);
	NSURL *missing = [NSURL fileURLWithPath:@"/tmp/not/there"]; e = nil;
	OK(![missing getResourceValue:&value forKey:NSURLFileSizeKey error:&e]); SAME(e.domain, NSCocoaErrorDomain); EQ(e.code, NSFileReadNoSuchFileError);
	OK(![missing checkResourceIsReachableAndReturnError:&e]); OK([u checkResourceIsReachableAndReturnError:NULL]);
	NSURL *volume = nil; OK([u getResourceValue:&volume forKey:NSURLVolumeURLKey error:NULL] && volume != nil);
	OK([u getResourceValue:&value forKey:NSURLVolumeAvailableCapacityKey error:NULL] && [value longLongValue] > 0);
}

static void bookmarks(void)
{
	NSError *e = nil; BOOL stale = YES; NSString *path = [scratch() stringByAppendingPathComponent:@"Kick.wav"], *moved = [scratch() stringByAppendingPathComponent:@"Renamed.wav"];
	OK([@"kick" writeToFile:path atomically:YES encoding:NSUTF8StringEncoding error:&e]); NSURL *u = [NSURL fileURLWithPath:path];
	NSData *mark = [u bookmarkDataWithOptions:0 includingResourceValuesForKeys:@[NSURLNameKey] relativeToURL:nil error:&e]; OK(mark != nil);
	NSURL *back = [NSURL URLByResolvingBookmarkData:mark options:NSURLBookmarkResolutionWithoutUI relativeToURL:nil bookmarkDataIsStale:&stale error:&e];
	SAME(back.URLByResolvingSymlinksInPath.path, u.URLByResolvingSymlinksInPath.path); OK(!stale);
	SAME([NSURL resourceValuesForKeys:@[NSURLNameKey] fromBookmarkData:mark][NSURLNameKey], @"Kick.wav");
	/* A bookmark finds a file that was renamed. */
	EQ(rename(path.fileSystemRepresentation, moved.fileSystemRepresentation), 0);
	back = [NSURL URLByResolvingBookmarkData:mark options:0 relativeToURL:nil bookmarkDataIsStale:&stale error:&e];
	SAME(back.lastPathComponent, @"Renamed.wav"); OK(stale);
	EQ(unlink(moved.fileSystemRepresentation), 0); e = nil;
	OK([NSURL URLByResolvingBookmarkData:mark options:0 relativeToURL:nil bookmarkDataIsStale:&stale error:&e] == nil); EQ(e.code, NSFileNoSuchFileError); e = nil;
	OK([NSURL URLByResolvingBookmarkData:[NSData dataWithBytes:"book" length:4] options:0 relativeToURL:nil bookmarkDataIsStale:&stale error:&e] == nil && e != nil);
	OK([[NSURL fileURLWithPath:@"/tmp/not/there"] bookmarkDataWithOptions:0 includingResourceValuesForKeys:nil relativeToURL:nil error:&e] == nil);
	NSString *alias = [scratch() stringByAppendingPathComponent:@"alias"]; [@"x" writeToFile:path atomically:YES encoding:NSUTF8StringEncoding error:NULL];
	mark = [u bookmarkDataWithOptions:NSURLBookmarkCreationSuitableForBookmarkFile includingResourceValuesForKeys:nil relativeToURL:nil error:&e];
	OK([NSURL writeBookmarkData:mark toURL:[NSURL fileURLWithPath:alias] options:0 error:&e]);
	SAME([NSURL bookmarkDataWithContentsOfURL:[NSURL fileURLWithPath:alias] error:&e], mark);
}

static void calendars(void)
{
	NSCalendar *g = [NSCalendar calendarWithIdentifier:NSCalendarIdentifierGregorian]; g.timeZone = [NSTimeZone timeZoneWithName:@"UTC"]; g.locale = [NSLocale localeWithLocaleIdentifier:@"en_US"];
	NSDate *leap = [g dateWithEra:1 year:2024 month:2 day:29 hour:13 minute:5 second:6 nanosecond:0];
	NEAR(leap.timeIntervalSince1970, 1709211906, 0);
	NSDateComponents *c = [g components:NSCalendarUnitYear | NSCalendarUnitMonth | NSCalendarUnitDay | NSCalendarUnitQuarter | NSCalendarUnitWeekOfYear fromDate:leap];
	EQ(c.year, 2024); EQ(c.month, 2); EQ(c.day, 29); EQ(c.hour, NSDateComponentUndefined);
	NSDate *next = [g dateByAddingUnit:NSCalendarUnitYear value:1 toDate:leap options:0]; EQ([g component:NSCalendarUnitDay fromDate:next], 28); EQ([g component:NSCalendarUnitMonth fromDate:next], 2);
	NSDate *start = [g startOfDayForDate:leap]; NEAR([leap timeIntervalSinceDate:start], 13 * 3600 + 5 * 60 + 6, 0);
	OK([g isDate:start inSameDayAsDate:leap]); OK(![g isDate:next inSameDayAsDate:leap]); OK(![g isDateInWeekend:leap]); OK([g isDateInWeekend:[g dateByAddingUnit:NSCalendarUnitDay value:2 toDate:leap options:0]]);
	EQ([g compareDate:start toDate:leap toUnitGranularity:NSCalendarUnitDay], NSOrderedSame); EQ([g compareDate:start toDate:leap toUnitGranularity:NSCalendarUnitHour], NSOrderedAscending);
	c = [g components:NSCalendarUnitMonth | NSCalendarUnitDay fromDate:leap toDate:[g dateWithEra:1 year:2024 month:5 day:1 hour:13 minute:5 second:6 nanosecond:0] options:0]; EQ(c.month, 2); EQ(c.day, 2);
	SAME(g.weekdaySymbols[0], @"Sunday"); SAME(g.shortMonthSymbols[11], @"Dec"); SAME(g.AMSymbol, @"AM");
	NSCalendar *iso = [NSCalendar calendarWithIdentifier:NSCalendarIdentifierISO8601]; iso.timeZone = g.timeZone; EQ(iso.firstWeekday, 2); EQ(iso.minimumDaysInFirstWeek, 4);
	c = [iso components:NSCalendarUnitWeekOfYear | NSCalendarUnitYearForWeekOfYear fromDate:[g dateWithEra:1 year:2021 month:1 day:3 hour:0 minute:0 second:0 nanosecond:0]]; EQ(c.weekOfYear, 53); EQ(c.yearForWeekOfYear, 2020);
	NSDateComponents *at = [NSDateComponents new]; at.hour = 9; NSDate *nine = [g nextDateAfterDate:leap matchingComponents:at options:NSCalendarMatchNextTime]; NEAR([nine timeIntervalSinceDate:start], (24 + 9) * 3600, 0);
	__block int found = 0; at.minute = 0; [g enumerateDatesStartingAfterDate:leap matchingComponents:at options:NSCalendarMatchNextTime usingBlock:^(NSDate *d, BOOL exact, BOOL *stop) { if (++found == 3) *stop = YES; }]; EQ(found, 3);
	NSDateComponents *bad = [NSDateComponents new]; bad.year = 2023; bad.month = 2; bad.day = 29; OK(![bad isValidDateInCalendar:g]); bad.year = 2024; OK([bad isValidDateInCalendar:g]);
	NSDateInterval *i = [[NSDateInterval alloc] initWithStartDate:start duration:100]; OK([i containsDate:[start dateByAddingTimeInterval:100]]); OK(![i containsDate:leap]);
	NEAR([i intersectionWithDateInterval:[[NSDateInterval alloc] initWithStartDate:[start dateByAddingTimeInterval:60] duration:100]].duration, 40, 0);
	THROWS(NSInvalidArgumentException, [[NSDateInterval alloc] initWithStartDate:leap endDate:start]);
}

static void measurements(void)
{
	NSMeasurement *m = [[NSMeasurement alloc] initWithDoubleValue:2 unit:NSUnitLength.kilometers];
	NEAR([m measurementByConvertingToUnit:NSUnitLength.meters].doubleValue, 2000, 1e-9);
	NEAR([m measurementByConvertingToUnit:NSUnitLength.miles].doubleValue, 2000 / 1609.344, 1e-4);
	OK([m canBeConvertedToUnit:NSUnitLength.feet]); OK(![m canBeConvertedToUnit:NSUnitDuration.seconds]);
	THROWS(NSInvalidArgumentException, [m measurementByConvertingToUnit:NSUnitDuration.seconds]);
	NEAR([[m measurementByAddingMeasurement:[[NSMeasurement alloc] initWithDoubleValue:500 unit:NSUnitLength.meters]] measurementByConvertingToUnit:NSUnitLength.meters].doubleValue, 2500, 1e-9);
	NEAR([[[NSMeasurement alloc] initWithDoubleValue:100 unit:NSUnitTemperature.celsius] measurementByConvertingToUnit:NSUnitTemperature.fahrenheit].doubleValue, 212, 1e-3);
	NEAR([[[NSMeasurement alloc] initWithDoubleValue:0.5 unit:NSUnitDuration.minutes] measurementByConvertingToUnit:NSUnitDuration.seconds].doubleValue, 30, 1e-9);
	NEAR([[[NSMeasurement alloc] initWithDoubleValue:44.1 unit:NSUnitFrequency.kilohertz] measurementByConvertingToUnit:NSUnitFrequency.hertz].doubleValue, 44100, 1e-6);
	SAME(NSUnitFrequency.hertz.symbol, @"Hz");
	NSError *e = nil; NSData *d = [NSKeyedArchiver archivedDataWithRootObject:m requiringSecureCoding:YES error:&e]; SAME([NSKeyedUnarchiver unarchivedObjectOfClass:NSMeasurement.class fromData:d error:&e], m);
	NSMeasurementFormatter *f = [NSMeasurementFormatter new]; f.locale = [NSLocale localeWithLocaleIdentifier:@"en_US"]; f.unitOptions = NSMeasurementFormatterUnitOptionsProvidedUnit; SAME([f stringFromMeasurement:m], @"2 km");
	NSListFormatter *l = [NSListFormatter new]; l.locale = [NSLocale localeWithLocaleIdentifier:@"en_US"]; SAME([l stringFromItems:@[@"a", @"b", @"c"]], @"a, b, and c");
	NSRelativeDateTimeFormatter *r = [NSRelativeDateTimeFormatter new]; r.locale = [NSLocale localeWithLocaleIdentifier:@"en_US"]; SAME([r localizedStringFromTimeInterval:-3600], @"1 hour ago");
	NSISO8601DateFormatter *iso = [NSISO8601DateFormatter new]; iso.formatOptions |= NSISO8601DateFormatWithFractionalSeconds; SAME([iso stringFromDate:[NSDate dateWithTimeIntervalSince1970:0.5]], @"1970-01-01T00:00:00.500Z"); NEAR([iso dateFromString:@"2001-01-01T02:00:00.250+02:00"].timeIntervalSinceReferenceDate, 0.25, 1e-9);
	NSDateComponentsFormatter *df = [NSDateComponentsFormatter new]; df.unitsStyle = NSDateComponentsFormatterUnitsStylePositional; df.allowedUnits = NSCalendarUnitMinute | NSCalendarUnitSecond; SAME([df stringFromTimeInterval:75], @"1:15");
}

@interface Changes : NSObject { @public NSMutableArray *seen; } @end
@implementation Changes - (id)init { seen = [NSMutableArray new]; return self; } - (void)observeValueForKeyPath:(NSString *)k ofObject:(id)o change:(NSDictionary *)c context:(void *)x { [seen addObject:[o valueForKeyPath:k]]; } @end
static void progress(void)
{
	NSProgress *whole = [NSProgress discreteProgressWithTotalUnitCount:10], *part = [NSProgress progressWithTotalUnitCount:4 parent:whole pendingUnitCount:5]; Changes *w = [Changes new];
	[whole addObserver:w forKeyPath:@"fractionCompleted" options:0 context:NULL]; part.completedUnitCount = 2;
	NEAR(whole.fractionCompleted, 0.25, 1e-12); OK(w->seen.count > 0); NEAR([w->seen.lastObject doubleValue], 0.25, 1e-12); EQ(whole.completedUnitCount, 0);
	part.completedUnitCount = 4; EQ(whole.completedUnitCount, 5); OK(part.isFinished && !whole.isFinished); whole.completedUnitCount = 10; NEAR(whole.fractionCompleted, 1, 0); OK(whole.isFinished);
	[whole removeObserver:w forKeyPath:@"fractionCompleted"];
	NSProgress *outer = [NSProgress progressWithTotalUnitCount:2]; __block int cancelled = 0; [outer becomeCurrentWithPendingUnitCount:2]; OK(NSProgress.currentProgress == outer);
	NSProgress *inner = [NSProgress progressWithTotalUnitCount:8]; [outer resignCurrent]; OK(NSProgress.currentProgress == nil); inner.cancellationHandler = ^{ __sync_add_and_fetch(&cancelled, 1); };
	inner.completedUnitCount = 4; NEAR(outer.fractionCompleted, 0.5, 1e-12); [outer cancel]; OK(outer.isCancelled && inner.isCancelled); usleep(50000); EQ(cancelled, 1);
	NSProgress *open = [NSProgress progressWithTotalUnitCount:-1]; OK(open.isIndeterminate); open.kind = NSProgressKindFile; [open setUserInfoObject:@3 forKey:NSProgressFileTotalCountKey]; SAME(open.fileTotalCount, @3);
}

@interface Mixer : NSObject { @public NSUndoManager *undo; int volume; NSString *name; } - (void)setVolume:(int)v; @end
@implementation Mixer
- (void)setVolume:(int)v { [[undo prepareWithInvocationTarget:self] setVolume:volume]; [undo setActionName:@"Volume"]; volume = v; }
- (void)rename:(NSString *)n { [undo registerUndoWithTarget:self selector:@selector(rename:) object:name]; name = [n copy]; }
@end
static void undo(void)
{
	NSUndoManager *u = [NSUndoManager new]; Mixer *m = [Mixer new]; m->undo = u; __block int posts = 0;
	id token = [NSNotificationCenter.defaultCenter addObserverForName:NSUndoManagerDidCloseUndoGroupNotification object:u queue:nil usingBlock:^(NSNotification *n) { posts++; }];
	u.groupsByEvent = NO; THROWS(NSInternalInconsistencyException, [m setVolume:1]); THROWS(NSInternalInconsistencyException, [u endUndoGrouping]);
	[u beginUndoGrouping]; [m setVolume:5]; [m rename:@"Bus"]; [u endUndoGrouping]; EQ(posts, 1); [u beginUndoGrouping]; [m setVolume:7]; [u endUndoGrouping];
	EQ(u.undoCount, 2); SAME(u.undoMenuItemTitle, @"Undo Volume"); [u undo]; EQ(m->volume, 5); OK(u.canRedo); SAME(u.redoMenuItemTitle, @"Redo Volume"); [u undo]; EQ(m->volume, 0); OK(m->name == nil); OK(!u.canUndo); EQ(u.redoCount, 2);
	[u redo]; EQ(m->volume, 5); SAME(m->name, @"Bus"); [u redo]; EQ(m->volume, 7); OK(!u.canRedo); [u undo]; EQ(m->volume, 5);
	[u beginUndoGrouping]; __block int undone = 0; [u registerUndoWithTarget:m handler:^(Mixer *x) { undone += x == m; }]; [u endUndoGrouping]; OK(!u.canRedo); [u undo]; EQ(undone, 1);
	[u disableUndoRegistration]; [m setVolume:1]; [u enableUndoRegistration]; EQ(u.undoCount, 1); THROWS(NSInternalInconsistencyException, [u enableUndoRegistration]);
	for (int i = 0; i < 5; i++) { [u beginUndoGrouping]; [m setVolume:i]; [u endUndoGrouping]; } EQ(u.undoCount, 6); u.levelsOfUndo = 3; EQ(u.undoCount, 3); u.levelsOfUndo = 0; EQ(u.undoCount, 3);
	[u removeAllActionsWithTarget:m]; OK(!u.canUndo);
	u.groupsByEvent = YES; [m setVolume:10]; [m setVolume:11]; EQ(u.groupingLevel, 1); [NSRunLoop.currentRunLoop runUntilDate:[NSDate dateWithTimeIntervalSinceNow:0.02]]; EQ(u.groupingLevel, 0); EQ(u.undoCount, 1); [u undo]; EQ(m->volume, 4);
	[u removeAllActions]; OK(!u.canUndo && !u.canRedo); [NSNotificationCenter.defaultCenter removeObserver:token];
}

@interface Plain : NSObject <NSCoding> @end
@implementation Plain - (void)encodeWithCoder:(NSCoder *)c { [c encodeInt64:1LL << 40 forKey:@"big"]; } - (id)initWithCoder:(NSCoder *)c { [c decodeInt32ForKey:@"big"]; return [super init]; } @end
@interface Swap : NSObject <NSKeyedArchiverDelegate, NSKeyedUnarchiverDelegate> { @public int finished, decoded; } @end
@implementation Swap
- (id)archiver:(NSKeyedArchiver *)a willEncodeObject:(id)o { return [o isEqual:@"old"] ? @"new" : o; }
- (void)archiverDidFinish:(NSKeyedArchiver *)a { finished++; } - (void)unarchiverDidFinish:(NSKeyedUnarchiver *)a { finished++; }
- (Class)unarchiver:(NSKeyedUnarchiver *)u cannotDecodeObjectOfClassName:(NSString *)n originalClasses:(NSArray *)c { return [n isEqual:@"Gone"] && [c containsObject:@"NSObject"] ? NSObject.class : Nil; }
@end
static void keyed_archives(void)
{
	NSError *e = nil; OK([NSKeyedArchiver archivedDataWithRootObject:[Plain new] requiringSecureCoding:YES error:&e] == nil && e != nil); SAME(e.domain, NSCocoaErrorDomain);
	NSData *d = [NSKeyedArchiver archivedDataWithRootObject:[Plain new] requiringSecureCoding:NO error:&e]; OK(d != nil);
	THROWS(NSRangeException, [NSKeyedUnarchiver unarchiveObjectWithData:d]);
	e = nil; OK([NSKeyedUnarchiver unarchivedObjectOfClass:Plain.class fromData:d error:&e] == nil); EQ(e.code, NSCoderReadCorruptError);
	Swap *s = [Swap new]; NSKeyedArchiver *a = [[NSKeyedArchiver alloc] initRequiringSecureCoding:YES]; a.delegate = s; [a encodeObject:@[@"old", @"$x"] forKey:@"$list"]; [a encodeInteger:NSIntegerMin forKey:@"min"]; [a encodeFloat:0.1f forKey:@"f"]; [a encodeBool:YES forKey:@"b"]; [a finishEncoding]; EQ(s->finished, 1);
	d = a.encodedData; THROWS(@"NSInvalidArchiveOperationException", [a encodeInt:1 forKey:@"late"]);
	NSKeyedUnarchiver *u = [[NSKeyedUnarchiver alloc] initForReadingFromData:d error:&e]; u.delegate = s; OK(u.requiresSecureCoding);
	SAME([u decodeArrayOfObjectsOfClass:NSString.class forKey:@"$list"], (@[@"new", @"$x"])); EQ([u decodeIntegerForKey:@"min"], NSIntegerMin); OK([u decodeFloatForKey:@"f"] == 0.1f); OK([u decodeBoolForKey:@"b"]); EQ([u decodeIntForKey:@"none"], 0); OK(![u containsValueForKey:@"none"]);
	OK(u.error == nil); [u decodeObjectOfClass:NSDictionary.class forKey:@"$list"]; EQ(u.error.code, NSCoderReadCorruptError); [u finishDecoding]; EQ(s->finished, 2);
	NSDictionary *mixed = @{@"a": @1, @"b": @[@2.5, [NSData dataWithBytes:"x" length:1]]}; d = [NSKeyedArchiver archivedDataWithRootObject:mixed requiringSecureCoding:YES error:&e];
	SAME(([NSKeyedUnarchiver unarchivedDictionaryWithKeysOfClasses:[NSSet setWithObject:NSString.class] objectsOfClasses:[NSSet setWithObjects:NSNumber.class, NSArray.class, NSData.class, nil] fromData:d error:&e]), mixed);
	OK([NSKeyedUnarchiver unarchivedDictionaryWithKeysOfClass:NSString.class objectsOfClass:NSNumber.class fromData:d error:&e] == nil);
	a = [[NSKeyedArchiver alloc] initRequiringSecureCoding:NO]; a.outputFormat = NSPropertyListXMLFormat_v1_0; [a setClassName:@"Gone" forClass:NSObject.class]; [a encodeObject:[NSMutableArray arrayWithObject:@1] forKey:@"m"]; [a finishEncoding];
	OK([[[NSString alloc] initWithData:a.encodedData encoding:NSUTF8StringEncoding] hasPrefix:@"<?xml"]); u = [[NSKeyedUnarchiver alloc] initForReadingWithData:a.encodedData]; NSMutableArray *m = [u decodeObjectForKey:@"m"]; [m addObject:@2]; EQ(m.count, 2);
	/* Every cut of an archive is refused or decodes, and never crashes. */
	int refused = 0; for (NSUInteger n = 0; n < d.length; n += 3) if (![NSKeyedUnarchiver unarchivedObjectOfClasses:[NSSet setWithObjects:NSDictionary.class, NSString.class, nil] fromData:[d subdataWithRange:NSMakeRange(0, n)] error:NULL]) refused++; EQ(refused, (d.length + 2) / 3);
	for (NSUInteger n = 8; n < d.length; n++) { NSMutableData *bad = [d mutableCopy]; ((unsigned char *)bad.mutableBytes)[n] ^= 0x55; [NSKeyedUnarchiver unarchivedObjectOfClasses:[NSSet setWithObjects:NSDictionary.class, NSArray.class, NSData.class, NSNumber.class, NSString.class, nil] fromData:bad error:NULL]; } OK(true);
}

static void process(void)
{
	NSProcessInfo *p = NSProcessInfo.processInfo; @autoreleasepool { id a = [p beginActivityWithOptions:NSActivityUserInitiated | NSActivityLatencyCritical reason:@"recording"]; OK(a != nil); [p endActivity:a]; [p endActivity:a]; }
	__block BOOL ran = NO; [p performActivityWithOptions:NSActivityBackground reason:@"r" usingBlock:^{ ran = YES; }]; OK(ran); OK(p.systemUptime > 0 && p.systemUptime < 10 * 365 * 86400.0); EQ(p.thermalState, NSProcessInfoThermalStateNominal);
	SAME(p.processName, @"foundation_more"); OK(p.activeProcessorCount > 0 && p.physicalMemory > 1 << 20);
	NSThread *t = [[NSThread alloc] initWithBlock:^{ while (!NSThread.currentThread.isCancelled) usleep(1000); }]; t.name = @"meter"; t.stackSize = 1 << 20; [t start]; OK(t.isExecuting); [t cancel]; OK(t.isCancelled); for (int i = 0; i < 2000 && !t.isFinished; i++) usleep(1000); OK(t.isFinished && !t.isExecuting);
	__block int n = 0; [NSRunLoop.currentRunLoop performBlock:^{ n = 1; }]; EQ(n, 0); [NSRunLoop.currentRunLoop runMode:NSDefaultRunLoopMode beforeDate:NSDate.date]; EQ(n, 1);
}

// An object that names its parent conditionally and writes plain values.
@interface Leaf : NSObject <NSCoding> { @public id parent; id child; int i; double d; float f; char *text; NSRect r; NSUInteger big; short a[3]; NSString *raw; } @end
@implementation Leaf
- (void)encodeWithCoder:(NSCoder *)c
{
	[c encodeConditionalObject:parent];
	[c encodeObject:child];
	[c encodeValuesOfObjCTypes:"idf", &i, &d, &f];
	[c encodeValueOfObjCType:@encode(char *) at:&text];
	[c encodeRect:r];
	[c encodeValueOfObjCType:@encode(NSUInteger) at:&big];
	[c encodeArrayOfObjCType:@encode(short) count:3 at:a];
	[c encodeBytes:"abc" length:3];
}
- (id)initWithCoder:(NSCoder *)c
{
	parent = [c decodeObject];
	child = [[c decodeObject] retain];
	[c decodeValuesOfObjCTypes:"idf", &i, &d, &f];
	[c decodeValueOfObjCType:@encode(char *) at:&text];
	r = [c decodeRect];
	[c decodeValueOfObjCType:@encode(NSUInteger) at:&big];
	[c decodeArrayOfObjCType:@encode(short) count:3 at:a];
	NSUInteger n; const void *b = [c decodeBytesWithReturnedLength:&n];
	raw = [[NSString alloc] initWithBytes:b length:n encoding:NSASCIIStringEncoding];
	return self;
}
@end

static void archiver(void)
{
	Leaf *top = [Leaf new], *low = [Leaf new];
	top->child = low; low->parent = top;
	top->i = -100000; top->d = 0.1; top->f = 12; top->text = "caf"; top->r = NSMakeRect(1, 2.5, -3, 1e9);
	top->big = 4000000000u; top->a[0] = -128; top->a[1] = 300; top->a[2] = 127;
	low->i = -110; low->d = -40000; low->text = NULL;
	NSData *data = [NSArchiver archivedDataWithRootObject:top];
	Leaf *got = [NSUnarchiver unarchiveObjectWithData:data];
	OK([got isKindOfClass:[Leaf class]] && got != top);
	EQ(got->i, -100000); EQ(got->d, 0.1); EQ(got->f, 12);
	OK(strcmp(got->text, "caf") == 0);
	OK(NSEqualRects(got->r, top->r)); EQ(got->big, 4000000000u);
	EQ(got->a[0], -128); EQ(got->a[1], 300); EQ(got->a[2], 127);
	SAME(got->raw, @"abc"); OK(got->parent == nil);
	Leaf *under = got->child;
	OK(under->parent == got); EQ(under->i, -110); EQ(under->d, -40000); OK(under->text == NULL);
	// Alone, the child has nobody who needs its parent.
	OK(((Leaf *)[NSUnarchiver unarchiveObjectWithData:[NSArchiver archivedDataWithRootObject:low]])->parent == nil);
	NSString *shared = [NSMutableString stringWithString:@"twice"];
	NSArray *pair = [NSUnarchiver unarchiveObjectWithData:[NSArchiver archivedDataWithRootObject:@[shared, shared, @{@"k": @1.5, @"n": @7}, [NSSet setWithObject:@"s"], [NSDate dateWithTimeIntervalSinceReferenceDate:9.5]]]];
	EQ(pair.count, 5); OK(pair[0] == pair[1]); SAME(pair[0], @"twice");
	SAME(pair[2], (@{@"k": @1.5, @"n": @7})); SAME(pair[3], [NSSet setWithObject:@"s"]);
	SAME(pair[4], [NSDate dateWithTimeIntervalSinceReferenceDate:9.5]);
	THROWS(NSInvalidArgumentException, [[[NSArchiver alloc] initForWritingWithMutableData:[NSMutableData data]] encodeConditionalObject:@1]);
	NSUInteger huge = NSUIntegerMax;
	THROWS(NSInvalidArgumentException, [[[NSArchiver alloc] initForWritingWithMutableData:[NSMutableData data]] encodeValueOfObjCType:@encode(NSUInteger) at:&huge]);
}

@interface Later : NSOperation { BOOL running, done; } @end
@implementation Later
- (BOOL)isAsynchronous { return YES; } - (BOOL)isExecuting { return running; } - (BOOL)isFinished { return done; }
- (void)start
{
	[self willChangeValueForKey:@"isExecuting"]; running = YES; [self didChangeValueForKey:@"isExecuting"];
	dispatch_after(dispatch_time(DISPATCH_TIME_NOW, 20 * NSEC_PER_MSEC), dispatch_get_global_queue(0, 0), ^{
		[self willChangeValueForKey:@"isExecuting"]; [self willChangeValueForKey:@"isFinished"]; running = NO; done = YES;
		[self didChangeValueForKey:@"isExecuting"]; [self didChangeValueForKey:@"isFinished"];
	});
}
@end
@interface KeyLog : NSObject { @public NSMutableArray *keys; } @end
@implementation KeyLog - (id)init { keys = [NSMutableArray new]; return self; } - (void)observeValueForKeyPath:(NSString *)k ofObject:(id)o change:(NSDictionary *)c context:(void *)x { @synchronized (self) { [keys addObject:k]; } } @end
@interface Calc : NSObject @end
@implementation Calc - (int)half:(NSNumber *)n { return [n intValue] / 2; } - (void)nothing {} - (id)fail { [NSException raise:@"Calc" format:@"no"]; return nil; } @end

static void operations(void)
{
	NSOperationQueue *q = [NSOperationQueue new]; NSMutableArray *order = [NSMutableArray array];
	void (^note)(id) = ^(id x) { @synchronized (order) { [order addObject:x]; } };
	q.maxConcurrentOperationCount = 1; q.suspended = YES;
	NSArray *priorities = @[@(NSOperationQueuePriorityLow), @(NSOperationQueuePriorityNormal), @(NSOperationQueuePriorityVeryHigh), @(NSOperationQueuePriorityNormal), @(NSOperationQueuePriorityVeryLow), @(NSOperationQueuePriorityHigh)];
	for (NSUInteger i = 0; i < 6; i++) { NSBlockOperation *o = [NSBlockOperation blockOperationWithBlock:^{ note(@(i)); }]; o.queuePriority = [priorities[i] integerValue]; [q addOperation:o]; }
	EQ(q.operationCount, 6); usleep(20000); EQ(order.count, 0); q.suspended = NO; [q waitUntilAllOperationsAreFinished];
	SAME(order, (@[@2, @5, @1, @3, @0, @4])); EQ(q.operationCount, 0);

	[order removeAllObjects]; q.maxConcurrentOperationCount = NSOperationQueueDefaultMaxConcurrentOperationCount;
	for (int i = 0; i < 20; i++) [q addOperationWithBlock:^{ usleep(1000); note(@0); }];
	[q addBarrierBlock:^{ note(@1); }];
	for (int i = 0; i < 20; i++) [q addOperationWithBlock:^{ note(@2); }];
	[q waitUntilAllOperationsAreFinished]; EQ(order.count, 41); EQ([order indexOfObject:@1], 20);

	Later *later = [Later new]; KeyLog *log = [KeyLog new]; __block int completed = 0; dispatch_semaphore_t ended = dispatch_semaphore_create(0);
	[later addObserver:log forKeyPath:@"isFinished" options:0 context:NULL]; [later addObserver:log forKeyPath:@"executing" options:0 context:NULL];
	later.completionBlock = ^{ completed++; dispatch_semaphore_signal(ended); };
	NSBlockOperation *after = [NSBlockOperation blockOperationWithBlock:^{ note(later.finished ? @"after" : @"early"); }]; [after addDependency:later]; OK(!after.ready && later.ready);
	[q addOperations:@[after, later] waitUntilFinished:YES]; SAME(order.lastObject, @"after");
	EQ(dispatch_semaphore_wait(ended, dispatch_time(DISPATCH_TIME_NOW, NSEC_PER_SEC)), 0); EQ(completed, 1); SAME(log->keys, (@[@"executing", @"executing", @"isFinished"]));
	[later removeObserver:log forKeyPath:@"isFinished"]; [later removeObserver:log forKeyPath:@"executing"];

	NSOperation *never = [NSOperation new]; __block int ran = 0; NSBlockOperation *held = [NSBlockOperation blockOperationWithBlock:^{ ran++; }]; [held addDependency:never]; [q addOperation:held];
	THROWS(NSInvalidArgumentException, [q addOperation:held]); usleep(20000); OK(!held.finished); SAME(q.operations, @[held]); [held cancel]; [held waitUntilFinished]; OK(held.finished && held.cancelled && ran == 0);
	THROWS(NSInvalidArgumentException, [q addOperation:held]); held = [NSBlockOperation blockOperationWithBlock:^{ ran++; }]; [held addDependency:never]; THROWS(NSInvalidArgumentException, [held start]); [held removeDependency:never]; [held start]; EQ(ran, 1); THROWS(NSInvalidArgumentException, [held addExecutionBlock:^{}]);

	Calc *calc = [Calc new]; NSInvocationOperation *half = [[NSInvocationOperation alloc] initWithTarget:calc selector:@selector(half:) object:@9]; OK(half.result == nil); [half start]; SAME(half.result, @4);
	NSInvocationOperation *none = [[NSInvocationOperation alloc] initWithTarget:calc selector:@selector(nothing) object:nil]; [none start]; THROWS(NSInvocationOperationVoidResultException, [none result]);
	NSInvocationOperation *fail = [[NSInvocationOperation alloc] initWithTarget:calc selector:@selector(fail) object:nil]; [fail start]; THROWS(@"Calc", [fail result]);

	q.progress.totalUnitCount = 3; __block NSOperationQueue *seen = nil; [q addOperationWithBlock:^{ seen = NSOperationQueue.currentQueue; }]; [q addOperationWithBlock:^{}]; [q waitUntilAllOperationsAreFinished]; OK(seen == q); EQ(q.progress.completedUnitCount, 2);
	__block BOOL onMain = NO; [NSOperationQueue.mainQueue addOperationWithBlock:^{ onMain = NSThread.isMainThread && NSOperationQueue.currentQueue == NSOperationQueue.mainQueue; }]; [NSRunLoop.currentRunLoop runUntilDate:[NSDate dateWithTimeIntervalSinceNow:0.05]]; OK(onMain);
	q.maxConcurrentOperationCount = 3; __block int now = 0, most = 0, total = 0; for (int i = 0; i < 2000; i++) [q addOperationWithBlock:^{ @synchronized (order) { if (++now > most) most = now; } @synchronized (order) { now--; total++; } }]; [q waitUntilAllOperationsAreFinished]; EQ(total, 2000); OK(most <= 3);
}

int main(void)
{
	OBJC_CASE(url_components); OBJC_CASE(resource_values); OBJC_CASE(bookmarks); OBJC_CASE(calendars); OBJC_CASE(measurements); OBJC_CASE(progress); OBJC_CASE(undo); OBJC_CASE(keyed_archives); OBJC_CASE(process); OBJC_CASE(archiver); OBJC_CASE(operations);
	[NSFileManager.defaultManager removeItemAtPath:scratch() error:NULL]; return CHECK_DONE();
}
