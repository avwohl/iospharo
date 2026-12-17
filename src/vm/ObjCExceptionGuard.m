/*
 * ObjCExceptionGuard.m - Objective-C exception catching for FFI calls
 *
 * Must be compiled as Objective-C (.m) so @try/@catch works.
 * C++ catch(...) does not reliably catch ObjC exceptions in .cpp files.
 */

#import <Foundation/Foundation.h>
#include "ObjCExceptionGuard.h"
#if TARGET_OS_OSX
#import <AppKit/AppKit.h>
#import <objc/message.h>
#import <objc/runtime.h>
#include "../platform/PlatformBridge.h"
#endif

bool objc_guarded_call(ObjCGuardFunc func, void* context) {
    @try {
        func(context);
        return true;
    } @catch (NSException* exception) {
        fprintf(stderr, "[FFI-OBJC-CATCH] %s — %s\n",
                [exception.name UTF8String] ?: "?",
                [exception.reason UTF8String] ?: "?");
        fflush(stderr);
        NSLog(@"[PharoVM] ObjC exception caught in FFI call: %@ — %@",
              exception.name, exception.reason);
        return false;
    } @catch (id exception) {
        fprintf(stderr, "[FFI-OBJC-CATCH] Unknown ObjC exception\n");
        fflush(stderr);
        NSLog(@"[PharoVM] Unknown ObjC exception caught in FFI call");
        return false;
    }
}

#if TARGET_OS_OSX
typedef struct {
    ObjCGuardFunc call;
    void* context;
    SEL selector;
    void** arguments;
} MenuCall;

static bool isMenuReceiver(void* argument) {
    // A non-AppKit object may implement addItem: and friends too.
    id __unsafe_unretained receiver = *(id __unsafe_unretained*)argument;
    for (Class cls = object_getClass(receiver); cls; cls = class_getSuperclass(cls)) {
        if (cls == [NSMenu class] || cls == [NSMenuItem class] ||
            cls == [NSApplication class]) return true;
    }
    return false;
}

static bool isMenuMutation(SEL selector, unsigned count) {
    // NSMenu retains the items returned by its insertion methods.
    switch (count) {
        case 2: return selector == @selector(removeAllItems);
        case 3: return selector == @selector(setMainMenu:) ||
                       selector == @selector(setServicesMenu:) ||
                       selector == @selector(setSubmenu:) ||
                       selector == @selector(addItem:) ||
                       selector == @selector(removeItem:) ||
                       selector == @selector(removeItemAtIndex:);
        case 4: return selector == @selector(insertItem:atIndex:) ||
                       selector == @selector(setSubmenu:forItem:);
        case 5: return selector == @selector(addItemWithTitle:action:keyEquivalent:);
        case 6: return selector == @selector(insertItemWithTitle:action:keyEquivalent:atIndex:);
        default: return false;
    }
}

static void installMenu(void* data) {
    MenuCall* menuCall = data;
    if (menuCall->selector == @selector(setSubmenu:)) {
        // NSApplication keeps the Services menu across image launches.
        // AppKit permits only one parent item for that shared menu.
        NSMenu* submenu = *(NSMenu* __unsafe_unretained*)menuCall->arguments[2];
        if (submenu && submenu == NSApp.servicesMenu) {
            NSMenu* parent = submenu.supermenu;
            if (parent) {
                NSInteger index = [parent indexOfItemWithSubmenu:submenu];
                if (index >= 0) [parent itemAtIndex:index].submenu = nil;
            }
        }
    }
    menuCall->call(menuCall->context);
}
#endif

bool objc_guarded_ffi_call(ObjCGuardFunc func, void* context, void* target,
                           unsigned argumentCount, void** arguments) {
#if TARGET_OS_OSX
    // Keep standalone object creation on the VM thread. Its autorelease
    // lifetime extends across callouts, unlike the main run loop's pool.
    if (target == (void*)objc_msgSend && argumentCount >= 2 && vm_isRunning()) {
        SEL selector = *(SEL*)arguments[1];
        if (isMenuMutation(selector, argumentCount) && isMenuReceiver(arguments[0])) {
            __block MenuCall call = {func, context, selector, arguments};
            if ([NSThread isMainThread]) return objc_guarded_call(installMenu, &call);
            __block bool success;
            dispatch_sync(dispatch_get_main_queue(), ^{
                success = objc_guarded_call(installMenu, &call);
            });
            return success;
        }
    }
#endif
    return objc_guarded_call(func, context);
}

static void uncaughtExceptionHandler(NSException* exception) {
    NSLog(@"[PharoVM] Uncaught ObjC exception: %@ — %@\n%@",
          exception.name, exception.reason, exception.callStackSymbols);
}

void objc_install_exception_handler(void) {
    NSSetUncaughtExceptionHandler(&uncaughtExceptionHandler);
}
