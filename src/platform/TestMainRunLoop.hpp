#pragma once

#include <CoreFoundation/CoreFoundation.h>
#include <chrono>

// Pump the main runloop instead of parking main in a sleep.
//
// The image's SDL/AppKit init reaches -[NSMenu insertItemWithTitle:action:
// keyEquivalent:atIndex:] through FFI on the VM thread.  AppKit posts a
// notification from there that ends in -[NSOperation waitUntilFinished]
// against the main thread.  swizzleCatalystAppKit() no-ops that call only
// under TARGET_OS_MACCATALYST, so in a plain macOS CLI harness the real one
// runs -- and if main is asleep the VM thread blocks in __psynch_cvwait
// forever: no bytecodes, no event drain, and interpret() can no longer
// return, which would strand the parked worker and make every cycle after
// the first execute nothing at all.  The app's main thread pumps a runloop,
// so this harness does too.
inline void pumpMainRunLoop(std::chrono::duration<double> duration) {
    auto end = std::chrono::steady_clock::now() + duration;
    while (std::chrono::steady_clock::now() < end) {
        CFRunLoopRunInMode(kCFRunLoopDefaultMode, 0.02, true);
    }
}
