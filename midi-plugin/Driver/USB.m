// The unit's MIDI interface through IOUSBHost.
#import "USB.h"
#import "../Sources/Unit.h"
#import <Foundation/Foundation.h>
#import <IOKit/IOKitLib.h>
#import <IOUSBHost/IOUSBHost.h>

@interface UnitUSB : NSObject {
  @public
    void (*_log)(void *, const char *);
    NSString *_lastProblem;
    IOUSBHostInterface *_interface;
    IOUSBHostPipe *_out, *_in;
    bool _outFailed, _inFailed;
    NSMutableData *_outData, *_inData;
}
@end

@implementation UnitUSB

- (void)problem:(NSString *)what error:(NSError *)error {
    NSString *text = [NSString stringWithFormat:@"%@: %@", what, error.localizedDescription];
    if ([text isEqualToString:_lastProblem]) return;
    _lastProblem = text;
    _log(NULL, text.UTF8String);
}

static io_service_t Find(NSString *class, NSDictionary *more) {
    NSMutableDictionary *match = CFBridgingRelease(IOServiceMatching(class.UTF8String));
    match[@"idVendor"]         = @(kVendorID);
    match[@"idProduct"]        = @(kProductID);
    [match addEntriesFromDictionary:more];
    return IOServiceGetMatchingService(kIOMainPortDefault,
                                       (CFDictionaryRef)CFBridgingRetain(match));
}

static int CountInterfaces(io_service_t device) {
    io_iterator_t children = IO_OBJECT_NULL;
    if (IORegistryEntryGetChildIterator(device, kIOServicePlane, &children) != KERN_SUCCESS)
        return -1;
    int count = 0;
    for (io_object_t child; (child = IOIteratorNext(children)) != IO_OBJECT_NULL;
         IOObjectRelease(child))
        if (IOObjectConformsTo(child, "IOUSBHostInterface")) count++;
    IOObjectRelease(children);
    return count;
}

// macOS may leave the unit without interfaces until someone sets its
// configuration. The audio driver does the same, and setting it twice would cut
// off whoever came first. So: only while holding the device alone, and only if
// there are still none.
- (void)configure:(io_service_t)service {
    NSError *error = nil;
    IOUSBHostDevice *device =
        [[IOUSBHostDevice alloc] initWithIOService:service
                                           options:IOUSBHostObjectInitOptionsNone
                                             queue:nil
                                             error:&error
                                   interestHandler:nil];
    if (device == nil) return;  // Someone else is at it. Look again soon.
    if (CountInterfaces(service) == 0) {
        if ([device configureWithValue:kConfiguration matchInterfaces:YES error:&error])
            _log(NULL, "configured the unit");
        else
            [self problem:@"could not configure the unit" error:error];
    }
    [device destroy];
}

- (USBResult)open {
    io_service_t service =
        Find(@"IOUSBHostInterface",
             @{@"bInterfaceNumber" : @(kInterface), @"bConfigurationValue" : @(kConfiguration)});
    if (service == IO_OBJECT_NULL) {
        service = Find(@"IOUSBHostDevice", @{});
        if (service == IO_OBJECT_NULL) return kUSBAbsent;
        [self configure:service];
        IOObjectRelease(service);
        return kUSBNotReady;
    }
    NSError *error = nil;
    _interface     = [[IOUSBHostInterface alloc] initWithIOService:service
                                                       options:IOUSBHostObjectInitOptionsNone
                                                         queue:nil
                                                         error:&error
                                               interestHandler:nil];
    IOObjectRelease(service);
    if (_interface != nil) {
        _out = [_interface copyPipeWithAddress:kPipeOut error:&error];
        if (_out != nil) _in = [_interface copyPipeWithAddress:kPipeIn error:&error];
    }
    if (_in == nil) {
        [self problem:@"could not open the MIDI interface" error:error];
        [self close];
        return kUSBNotReady;
    }
    _lastProblem = nil;
    return kUSBOpen;
}

- (void)close {
    // A pipe that failed stays halted until cleared. Never clear a sound one: it
    // resets only the Mac's side of USB's packet numbering, and the unit then takes
    // the next first message for a repeat and drops it.
    if (_outFailed) [_out clearStallWithError:nil];
    if (_inFailed) [_in clearStallWithError:nil];
    _outFailed = _inFailed = false;
    [_interface destroy];
    _out = _in = nil;
    _interface = nil;
}

@end

// Our own abort is not a failure.
static bool IsFailure(NSError *error) { return error.code != (NSInteger)kIOReturnAborted; }

static USBResult Open(void *context) {
    @autoreleasepool {
        return [(__bridge UnitUSB *)context open];
    }
}

// No time limit: the unit holds the Mac off while its buffer is full.
static bool Write(void *context, const uint8_t *bytes, size_t count) {
    @autoreleasepool {
        UnitUSB *u         = (__bridge UnitUSB *)context;
        NSError *error     = nil;
        u->_outData.length = 0;
        [u->_outData appendBytes:bytes length:count];
        if ([u->_out sendIORequestWithData:u->_outData
                          bytesTransferred:NULL
                         completionTimeout:0
                                     error:&error])
            return true;
        u->_outFailed = IsFailure(error);
        return false;
    }
}

static long Read(void *context, uint8_t *bytes, size_t size) {
    @autoreleasepool {
        UnitUSB *u        = (__bridge UnitUSB *)context;
        NSError *error    = nil;
        NSUInteger count  = 0;
        u->_inData.length = size;
        if (![u->_in sendIORequestWithData:u->_inData
                          bytesTransferred:&count
                         completionTimeout:0
                                     error:&error]) {
            u->_inFailed = IsFailure(error);
            return -1;
        }
        if (count > size) count = size;
        memcpy(bytes, u->_inData.bytes, count);
        return (long)count;
    }
}

static void Abort(void *context) {
    @autoreleasepool {
        UnitUSB *u = (__bridge UnitUSB *)context;
        [u->_out abortWithOption:IOUSBHostAbortOptionSynchronous error:nil];
        [u->_in abortWithOption:IOUSBHostAbortOptionSynchronous error:nil];
    }
}

static void Close(void *context) {
    @autoreleasepool {
        [(__bridge UnitUSB *)context close];
    }
}

USB USBCreate(void (*log)(void *, const char *)) {
    UnitUSB *u  = [UnitUSB new];
    u->_log     = log;
    u->_outData = [NSMutableData dataWithCapacity:64];
    u->_inData  = [NSMutableData dataWithCapacity:64];
    // Kept until USBDestroy, which the analyzer cannot see through a plain pointer.
#ifdef __clang_analyzer__
    return (USB){Open, Write, Read, Abort, Close, (__bridge void *)u};
#else
    return (USB){Open, Write, Read, Abort, Close, (__bridge_retained void *)u};
#endif
}

void USBDestroy(USB usb) { CFRelease(usb.context); }
