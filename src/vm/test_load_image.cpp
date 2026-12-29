/*
 * test_load_image.cpp - Test loading a Pharo image
 *
 * Usage: ./test_load_image <path-to-image>
 */

#include <condition_variable>
#include <mutex>
#include "ObjectMemory.hpp"
#include "ImageLoader.hpp"
#include "Interpreter.hpp"
#include "../platform/Platform.hpp"
#ifdef _WIN32
#include "../platform/Win32DisplaySurface.hpp"
#endif
#include "DebugSettings.hpp"
#include "DebugVars.hpp"
#include "Profiler.hpp"
#include "plugins/SocketPlugin.h"   // socketPluginShutdown (orderly exit)
// Stops/joins all TFFI worker threads before static teardown (Primitives.cpp).
extern "C" void pharo_tffiWorkerShutdownAll(void);
extern "C" void pharo_dnsLookupDrain(int maxMs);
extern "C" void pharo_xtcbShutdown(void);
#include "../platform/DisplaySurface.hpp"
#include "../platform/EventQueue.hpp"
#include <iostream>
#include <iomanip>
#include <chrono>
#include <vector>
#include <memory>
#include <cstring>
#include <csignal>
#include <csetjmp>
#include <sys/stat.h>
#ifndef _WIN32
#include <execinfo.h>   // backtrace (stubbed via win_compat.h on Windows)
#include <libgen.h>     // dirname  (no MinGW equivalent; see win shim below)
#endif
#include <unistd.h>   // chdir
#include <thread>
#if defined(__APPLE__)
#include <mach-o/dyld.h>
#endif
#include <atomic>
#include <fstream>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>   // Vectored Exception Handler crash dump (pharoWinCrashHandler)
#include <shellapi.h>  // CommandLineToArgvW
#include <cstdlib>   // _fullpath
// dirname / realpath shims (no MinGW equivalents).  Only the small subset
// this file uses: dirname() for the imagePath chdir, realpath(path, nullptr)
// to canonicalize the image + executable paths.
static inline char* dirname(char* path) {
    if (!path || !*path) return const_cast<char*>(".");
    char* lastSep = nullptr;
    for (char* p = path; *p; ++p)
        if (*p == '/' || *p == '\\') lastSep = p;
    if (!lastSep) return const_cast<char*>(".");
    if (lastSep == path) { path[1] = '\0'; return path; }  // root
    *lastSep = '\0';
    return path;
}
static inline char* realpath(const char* path, char* resolved) {
    // _fullpath mallocs when resolved==nullptr (caller frees), matching
    // realpath(path, nullptr) — the only form this file uses.
    return _fullpath(resolved, path, resolved ? 260 : 0);
}
#endif

#ifdef __APPLE__
#include <dlfcn.h>
// Activate the process as a foreground app so SDL2 windows are visible
static void activateMacOSApp() {
    // Use dlsym to avoid objc header conflicts (objc.h #defines nil)
    typedef void* (*objc_getClass_t)(const char*);
    typedef void* (*sel_registerName_t)(const char*);
    typedef void* (*objc_msgSend_t)(void*, void*, ...);
    auto getClass = (objc_getClass_t)dlsym(RTLD_DEFAULT, "objc_getClass");
    auto regName = (sel_registerName_t)dlsym(RTLD_DEFAULT, "sel_registerName");
    auto msgSend = (objc_msgSend_t)dlsym(RTLD_DEFAULT, "objc_msgSend");
    if (!getClass || !regName || !msgSend) return;
    void* nsAppClass = getClass("NSApplication");
    if (!nsAppClass) return;
    void* app = msgSend(nsAppClass, regName("sharedApplication"));
    if (!app) return;
    msgSend(app, regName("setActivationPolicy:"), (long)0); // Regular
    msgSend(app, regName("activateIgnoringOtherApps:"), (int)1); // YES
}
#endif

// SIGSEGV recovery support - defined in Interpreter.cpp
extern sigjmp_buf g_sigsegvRecovery;
extern volatile sig_atomic_t g_sigsegvRecoveryEnabled;
// JIT code zone for crash diagnostics - set by Interpreter
#if PHARO_JIT_ENABLED
#include "jit/CodeZone.hpp"
#include "jit/JITMethod.hpp"
extern pharo::jit::CodeZone* g_jitCodeZone;
using pharo::jit::JITMethod;
#else
extern void* g_jitCodeZone;
#endif

// Watchdog step counter - defined in Interpreter.cpp
extern std::atomic<long long> g_watchdogSteps;
#include <unordered_map>

using namespace pharo;

// Global interpreter pointer for event callback
static Interpreter* gTestInterpreter = nullptr;

// Path of one state file of the SUnit runner: <prefix>_<name>.  The prefix is
// the SUNIT_PREFIX environment variable, and /tmp/sunit when the variable is
// not set.  The runner in the image builds the same paths
// (SUnitRunner class>>tmpPath:).
static std::string sunitStatePath(const char* name) {
    const char* prefix = GET_DEBUG_STR(SUNIT_PREFIX);
    return std::string(prefix ? prefix : "/tmp/sunit") + "_" + name;
}

// Event callback to signal input semaphore when events arrive
static void testEventCallback(void* context) {
    (void)context;
    if (gTestInterpreter) {
        int semIndex = gEventQueue.getInputSemaphoreIndex();
        if (semIndex <= 0) semIndex = 1;  // Default to semaphore 1 if not set
        gTestInterpreter->signalExternalSemaphore(semIndex);
    }
}

// Inject a mouse click event (down then up)
// button: 4=left (red), 2=right (yellow), 1=middle (blue)
static void injectMouseClick(int x, int y, int button, int modifiers = 0) {
    auto now = std::chrono::steady_clock::now();
    auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(now.time_since_epoch()).count();

    // Mouse down event
    // Pharo event format: arg1=x, arg2=y, arg3=buttons, arg4=modifiers, arg5=subtype
    // Subtype: 1=mouse down, 2=mouse up, 3=mouse move
    Event downEvent;
    downEvent.type = static_cast<int>(EventType::Mouse);
    downEvent.timeStamp = static_cast<int>(ms & 0x7FFFFFFF);
    downEvent.arg1 = x;  // x position
    downEvent.arg2 = y;  // y position
    downEvent.arg3 = button;  // buttons pressed
    downEvent.arg4 = modifiers;  // modifiers
    downEvent.arg5 = 1;  // CRITICAL: subtype 1 = mouse down
    downEvent.windowIndex = 1;
    gEventQueue.push(downEvent);

    std::cout << "[TEST] Injected mouse DOWN at (" << x << "," << y
              << ") button=" << button << " subtype=" << downEvent.arg5
              << " queueAddr=" << (void*)&gEventQueue
              << " isEmpty=" << gEventQueue.isEmpty() << std::endl;

    // Mouse up event (a few ms later)
    Event upEvent = downEvent;
    upEvent.timeStamp += 50;  // 50ms later
    upEvent.arg3 = 0;  // no buttons pressed
    upEvent.arg5 = 2;  // CRITICAL: subtype 2 = mouse up
    gEventQueue.push(upEvent);

    std::cout << "[TEST] Injected mouse UP at (" << x << "," << y
              << ") subtype=" << upEvent.arg5 << std::endl;
}

// Inject a mouse move event
static void injectMouseMove(int x, int y, int modifiers = 0) {
    auto now = std::chrono::steady_clock::now();
    auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(now.time_since_epoch()).count();

    Event moveEvent;
    moveEvent.type = static_cast<int>(EventType::Mouse);
    moveEvent.timeStamp = static_cast<int>(ms & 0x7FFFFFFF);
    moveEvent.arg1 = x;
    moveEvent.arg2 = y;
    moveEvent.arg3 = 0;  // no buttons
    moveEvent.arg4 = modifiers;
    moveEvent.windowIndex = 1;
    gEventQueue.push(moveEvent);
}

// Test display surface for verifying Morphic rendering
class TestDisplaySurface : public DisplaySurface {
private:
    int width_;
    int height_;
    std::vector<uint32_t> pixels_;
    int updateCount_ = 0;
    uint32_t initialChecksum_ = 0;

public:
    TestDisplaySurface(int w, int h) : width_(w), height_(h), pixels_(w * h, 0xFF808080) {
        // Initialize with gray pattern so we can detect changes
        initialChecksum_ = checksum();
    }

    int width() const override { return width_; }
    int height() const override { return height_; }
    int depth() const override { return 32; }

    uint32_t* pixels() override { return pixels_.data(); }
    size_t pitch() const override { return width_ * sizeof(uint32_t); }

    void invalidateRect(int x, int y, int w, int h) override {
        // Could track dirty regions, but for testing we just note it
    }

    void update() override {
        updateCount_++;
        // PHARO_DUMP_DISPLAY: dump the surface to a PPM at a few render-present
        // points so we can SEE what the VM draws (screencapture can't grab the
        // app's Metal layer; this proves whether the World reaches gDisplaySurface).
        if (GET_DEBUG_BOOL(PHARO_DUMP_DISPLAY)
                && (updateCount_ == 20 || updateCount_ == 60 || updateCount_ == 150)) {
            char path[80];
            snprintf(path, sizeof(path), "/tmp/vm-display-%d.ppm", updateCount_);
            savePPM(path);
            fprintf(stderr, "[DISPLAY-DUMP] wrote %s (update #%d, changed=%d)\n",
                    path, updateCount_, hasPixelsChanged() ? 1 : 0);
        }
    }

    int getUpdateCount() const { return updateCount_; }

    void savePPM(const char* path) const {
        FILE* f = fopen(path, "wb");
        if (!f) return;
        fprintf(f, "P6\n%d %d\n255\n", width_, height_);
        for (int i = 0; i < width_ * height_; i++) {
            uint32_t p = pixels_[i];
            uint8_t rgb[3] = { (uint8_t)((p >> 16) & 0xFF),
                               (uint8_t)((p >> 8) & 0xFF),
                               (uint8_t)(p & 0xFF) };
            fwrite(rgb, 1, 3, f);
        }
        fclose(f);
    }

    uint32_t checksum() const {
        uint32_t sum = 0;
        for (size_t i = 0; i < pixels_.size(); i += 100) {
            sum ^= pixels_[i];
            sum = (sum << 7) | (sum >> 25);
        }
        return sum;
    }

    bool hasPixelsChanged() const {
        return checksum() != initialChecksum_;
    }

    void printStats() const {
        std::cout << "\n=== Display Surface Stats ===" << std::endl;
        std::cout << "Size: " << width_ << "x" << height_ << std::endl;
        std::cout << "Update calls: " << updateCount_ << std::endl;
        std::cout << "Pixels changed: " << (hasPixelsChanged() ? "YES" : "NO") << std::endl;
        std::cout << "Initial checksum: 0x" << std::hex << initialChecksum_ << std::dec << std::endl;
        std::cout << "Current checksum: 0x" << std::hex << checksum() << std::dec << std::endl;

        // Sample some pixels to see what's there
        std::cout << "\nSample pixels:" << std::endl;
        int samples[][2] = {{0,0}, {10,35}, {100,100}, {width_/2, height_/2}, {width_-1, height_-1}};
        for (auto& s : samples) {
            int x = s[0], y = s[1];
            if (x < width_ && y < height_) {
                uint32_t p = pixels_[y * width_ + x];
                std::cout << "  [" << x << "," << y << "]: 0x" << std::hex << p << std::dec
                          << " (A=" << ((p >> 24) & 0xFF)
                          << " R=" << ((p >> 16) & 0xFF)
                          << " G=" << ((p >> 8) & 0xFF)
                          << " B=" << (p & 0xFF) << ")" << std::endl;
            }
        }

        // Count unique colors
        std::unordered_map<uint32_t, int> colorCounts;
        for (uint32_t p : pixels_) {
            colorCounts[p]++;
        }
        std::cout << "\nUnique colors: " << colorCounts.size() << std::endl;
        if (colorCounts.size() <= 10) {
            for (auto& [color, count] : colorCounts) {
                std::cout << "  0x" << std::hex << color << std::dec << ": " << count << " pixels" << std::endl;
            }
        }

        // Dump framebuffer to PPM file
        const char* ppmPath = "/tmp/pharo-display.ppm";
        FILE* f = fopen(ppmPath, "wb");
        if (f) {
            fprintf(f, "P6\n%d %d\n255\n", width_, height_);
            for (int i = 0; i < width_ * height_; i++) {
                uint32_t p = pixels_[i];
                uint8_t rgb[3] = {
                    (uint8_t)((p >> 16) & 0xFF),
                    (uint8_t)((p >> 8) & 0xFF),
                    (uint8_t)(p & 0xFF)
                };
                fwrite(rgb, 1, 3, f);
            }
            fclose(f);
            std::cout << "\nFramebuffer saved to " << ppmPath << std::endl;
        }
    }
};

// Global test surface
static TestDisplaySurface* gTestSurface = nullptr;

void printHeader(const SpurImageHeader& header) {
    std::cout << "=== Image Header ===" << std::endl;
    std::cout << "Format:            " << header.imageFormat;
    if (header.imageFormat == 68021) std::cout << " (Spur 64-bit)";
    else if (header.imageFormat == 68533) std::cout << " (Spur 64-bit Sista)";
    std::cout << std::endl;

    std::cout << "Header size:       " << header.headerSize << " bytes" << std::endl;
    std::cout << "Image size:        " << header.imageBytes << " bytes ("
              << (header.imageBytes / 1024 / 1024) << " MB)" << std::endl;
    std::cout << "Old base address:  0x" << std::hex << header.startOfMemory
              << std::dec << std::endl;
    std::cout << "Special objects:   0x" << std::hex << header.specialObjectsOop
              << std::dec << std::endl;
    std::cout << "Last hash:         " << header.lastHash << std::endl;

    uint32_t width = static_cast<uint32_t>((header.screenSize >> 16) & 0xFFFF);
    uint32_t height = static_cast<uint32_t>(header.screenSize & 0xFFFF);
    std::cout << "Screen size:       " << width << " x " << height << std::endl;

    std::cout << "Flags:             0x" << std::hex << header.imageHeaderFlags
              << std::dec << std::endl;
    if (header.imageHeaderFlags & 1) std::cout << "  - Full block closures" << std::endl;
    if (header.imageHeaderFlags & 8) std::cout << "  - Sista V1 bytecodes" << std::endl;

    // Segment info
    std::cout << "First segment:     " << header.firstSegmentBytes << " bytes" << std::endl;
    std::cout << "Free old space:    " << header.freeOldSpaceInImage << " bytes" << std::endl;
    std::cout << "Eden bytes:        " << header.edenBytes << std::endl;
}

void printSpecialObjects(ObjectMemory& memory) {
    std::cout << "\n=== Special Objects ===" << std::endl;

    // Note: In Smalltalk, nil/true/false are actual singleton objects,
    // not special pointer values. So nil.isNil() checks for null pointer (0),
    // but the nil singleton has a real address.

    Oop specialArray = memory.specialObjectsArray();
    std::cout << "Special objects array: 0x" << std::hex << specialArray.rawBits()
              << std::dec << std::endl;

    if (!specialArray.isObject()) {
        std::cout << "ERROR: Special objects array is not valid" << std::endl;
        return;
    }

    ObjectHeader* arrayHeader = specialArray.asObjectPtr();
    uint64_t rawHeader = arrayHeader->rawHeader();
    std::cout << "  Raw header: 0x" << std::hex << rawHeader << std::dec << std::endl;
    std::cout << "  Slot count (bits 0-7): " << (rawHeader & 0xFF) << std::endl;
    std::cout << "  Hash (bits 8-29): " << ((rawHeader >> 8) & 0x3FFFFF) << std::endl;
    std::cout << "  Format (bits 30-34): " << ((rawHeader >> 30) & 0x1F) << std::endl;
    std::cout << "  Class index (bits 35-56): " << ((rawHeader >> 35) & 0x3FFFFF) << std::endl;
    std::cout << "  Flags (bits 57-63): " << ((rawHeader >> 57) & 0x7F) << std::endl;

    size_t slotCount = arrayHeader->slotCount();
    std::cout << "  Computed slot count: " << slotCount << std::endl;

    // Sanity check
    if (slotCount > 1000) {
        std::cout << "ERROR: Slot count too large, header may be corrupt" << std::endl;
        return;
    }

    // Print first few special objects
    std::cout << "\nFirst 20 special objects:" << std::endl;
    for (size_t i = 0; i < 20 && i < slotCount; i++) {
        Oop obj = arrayHeader->slotAt(i);
        std::cout << "  [" << i << "]: 0x" << std::hex << obj.rawBits() << std::dec;
        if (obj.isSmallInteger()) {
            std::cout << " (SmallInteger: " << obj.asSmallInteger() << ")";
        } else if (obj.rawBits() == 0) {
            std::cout << " (nil/zero)";
        } else if (obj.isObject()) {
            // Check if address looks valid
            uint64_t addr = obj.rawBits() & ~7ULL;
            if (memory.isValidHeapAddress(reinterpret_cast<void*>(addr))) {
                std::cout << " (object, class: " << obj.asObjectPtr()->classIndex() << ")";
            } else {
                std::cout << " (INVALID ADDRESS)";
            }
        }
        std::cout << std::endl;
    }
}

void printMemoryStats(ObjectMemory& memory) {
    std::cout << "\n=== Memory Layout ===" << std::endl;
    std::cout << "Old space:  0x" << std::hex
              << reinterpret_cast<uint64_t>(memory.oldSpaceStart())
              << " - 0x"
              << reinterpret_cast<uint64_t>(memory.oldSpaceEnd())
              << std::dec << std::endl;

    auto stats = memory.statistics();
    std::cout << "Allocated:  " << (stats.bytesAllocated / 1024 / 1024) << " MB" << std::endl;
    std::cout << "Free:       " << (stats.bytesFree / 1024 / 1024) << " MB" << std::endl;

    // Debug: show first few bytes at start of old space
    std::cout << "\nFirst 128 bytes of old space (raw):" << std::endl;
    uint64_t* ptr = reinterpret_cast<uint64_t*>(memory.oldSpaceStart());
    for (int i = 0; i < 16; i++) {
        std::cout << "  [" << (i * 8) << "]: 0x" << std::hex << ptr[i] << std::dec << std::endl;
    }

    // Try to interpret first object
    ObjectHeader* firstObj = reinterpret_cast<ObjectHeader*>(memory.oldSpaceStart());
    uint64_t header = firstObj->rawHeader();
    std::cout << "\nFirst object header analysis:" << std::endl;
    std::cout << "  Raw: 0x" << std::hex << header << std::dec << std::endl;
    if (header != 0) {
        std::cout << "  Slot count: " << (header & 0xFF) << std::endl;
        std::cout << "  Format: " << ((header >> 30) & 0x1F) << std::endl;
        std::cout << "  Class index: " << ((header >> 35) & 0x3FFFFF) << std::endl;
    }
}

void countObjects(ObjectMemory& memory) {
    std::cout << "\n=== Object Statistics ===" << std::endl;

    size_t totalObjects = 0;
    size_t pointerObjects = 0;
    size_t byteObjects = 0;
    size_t methodObjects = 0;
    size_t totalBytes = 0;

    memory.allObjectsDo([&](Oop obj) {
        if (!obj.isObject()) return;

        ObjectHeader* header = obj.asObjectPtr();
        totalObjects++;
        size_t objSize = header->totalSize();

        // Debug: catch objects with suspicious sizes
        if (objSize > 100 * 1024 * 1024) {  // > 100 MB
            std::cout << "WARNING: Huge object at 0x" << std::hex
                      << reinterpret_cast<uint64_t>(header) << std::dec
                      << " size=" << objSize
                      << " slots=" << header->slotCount()
                      << " format=" << static_cast<int>(header->format())
                      << " raw=0x" << std::hex << header->rawHeader() << std::dec
                      << std::endl;
        }

        totalBytes += objSize;

        if (header->isBytesObject()) {
            byteObjects++;
        } else if (header->isCompiledMethod()) {
            methodObjects++;
        } else if (header->isPointersObject()) {
            pointerObjects++;
        }
    });

    std::cout << "Total objects:    " << totalObjects << std::endl;
    std::cout << "Pointer objects:  " << pointerObjects << std::endl;
    std::cout << "Byte objects:     " << byteObjects << std::endl;
    std::cout << "Compiled methods: " << methodObjects << std::endl;
    std::cout << "Total size:       " << (totalBytes / 1024 / 1024) << " MB" << std::endl;
}

void testOopTagging() {
    std::cout << "\n=== Oop Tagging Tests ===" << std::endl;

    // Test SmallInteger
    Oop si = Oop::fromSmallInteger(42);
    std::cout << "SmallInteger 42:  0x" << std::hex << si.rawBits() << std::dec;
    std::cout << " isSmallInteger=" << si.isSmallInteger();
    std::cout << " value=" << si.asSmallInteger() << std::endl;

    // Test negative SmallInteger
    Oop neg = Oop::fromSmallInteger(-100);
    std::cout << "SmallInteger -100: 0x" << std::hex << neg.rawBits() << std::dec;
    std::cout << " value=" << neg.asSmallInteger() << std::endl;

    // Test Character
    Oop ch = Oop::fromCharacter('A');
    std::cout << "Character 'A':    0x" << std::hex << ch.rawBits() << std::dec;
    std::cout << " isCharacter=" << ch.isCharacter();
    std::cout << " codepoint=" << ch.asCharacter() << std::endl;

    // Test nil
    Oop nil = Oop::nil();
    std::cout << "nil:              0x" << std::hex << nil.rawBits() << std::dec;
    std::cout << " isNil=" << nil.isNil() << std::endl;

    // Test SmallFloat encoding/decoding
    std::cout << "\nSmallFloat tests:" << std::endl;
    Oop sf;
    double testValues[] = {1.0, 168.0, 80.0, -42.5, 0.0, 1024.0, 0.5};
    for (double val : testValues) {
        if (Oop::tryFromSmallFloat(val, sf)) {
            double decoded = sf.asSmallFloat();
            std::cout << "  " << val << " -> 0x" << std::hex << sf.rawBits() << std::dec
                      << " -> " << decoded;
            if (decoded == val) std::cout << " OK";
            else std::cout << " FAIL";
            std::cout << std::endl;
        } else {
            std::cout << "  " << val << " cannot be encoded as SmallFloat" << std::endl;
        }
    }

    // Test decoding known Pharo values (tag 5)
    std::cout << "\nDecoding known SmallFloat values from Pharo:" << std::endl;
    uint64_t known[] = {0x8540000000000005, 0x8650000000000005, 0x8000000000000005};
    for (uint64_t bits : known) {
        Oop oop = Oop::nil();
        // Manually create Oop from raw bits for testing
        Oop* oopPtr = &oop;
        std::memcpy(oopPtr, &bits, sizeof(bits));
        if (oop.isSmallFloat()) {
            std::cout << "  0x" << std::hex << bits << std::dec
                      << " -> " << oop.asSmallFloat() << std::endl;
        } else {
            std::cout << "  0x" << std::hex << bits << std::dec
                      << " is not SmallFloat (tag=" << (bits & 7) << ")" << std::endl;
        }
    }

    // Verify tagging uses low bits (iOS ASLR compatible)
    std::cout << "\nTag verification (should use low 3 bits only):" << std::endl;
    std::cout << "  SmallInteger tag: " << (si.rawBits() & 7) << " (expected 1)" << std::endl;
    std::cout << "  Character tag:    " << (ch.rawBits() & 7) << " (expected 3)" << std::endl;
}

#ifndef _WIN32
extern "C" void pharo_dumpCrashState();  // Interpreter.cpp

static void sigsegvAction(int sig, siginfo_t* info, void* ctx) {
    if (g_sigsegvRecoveryEnabled) {
        // Recoverable SIGSEGV during executeFromContext - jump back
        static int recoveryCount = 0;
        if (++recoveryCount <= 10) {
            fprintf(stderr, "\n[SIGSEGV-RECOVER] Signal %d at %p (recovery #%d)\n",
                    sig, info->si_addr, recoveryCount);
        }
        g_sigsegvRecoveryEnabled = 0;
        siglongjmp(g_sigsegvRecovery, 1);
    }
    // Handle Character-immediate dereference: if fault addr has tag=3 (Character)
    // and is a valid codepoint, skip the faulting instruction and zero the result.
    // This allows session handlers that dereference path characters to fail
    // gracefully at the Smalltalk level instead of crashing the VM.
#if defined(__APPLE__) && defined(__arm64__)
    {
        uint64_t faultAddr = reinterpret_cast<uint64_t>(info->si_addr);
        if ((faultAddr & 0x7) == 3 && faultAddr < 0x800000) {
            ucontext_t* uc = static_cast<ucontext_t*>(ctx);
            if (uc && uc->uc_mcontext) {
                uint64_t pc = uc->uc_mcontext->__ss.__pc;
                uint32_t insn = *reinterpret_cast<uint32_t*>(pc);
                // LDR Xt, [Xn] = 0xF9400000 | (imm12 << 10) | (Rn << 5) | Rt
                if ((insn & 0xFFC00000) == 0xF9400000) {
                    int rt = insn & 0x1F;
                    uc->uc_mcontext->__ss.__x[rt] = 0;  // nil
                    uc->uc_mcontext->__ss.__pc = pc + 4;
                    static int charSkipCount = 0;
                    if (++charSkipCount <= 5) {
                        fprintf(stderr, "[SIGSEGV-CHAR] Skipping Character dereference at PC=0x%llx "
                                "addr=0x%llx x%d=0 (#%d)\n",
                                (unsigned long long)pc, (unsigned long long)faultAddr, rt, charSkipCount);
                    }
                    return;  // Resume execution
                }
            }
        }
    }
#endif

    fprintf(stderr, "\n[SIGSEGV] Signal %d caught! Fault addr=%p\n", sig, info->si_addr);
#if defined(__APPLE__) && defined(__arm64__)
    ucontext_t* uc = static_cast<ucontext_t*>(ctx);
    if (uc && uc->uc_mcontext) {
        uint64_t pc = uc->uc_mcontext->__ss.__pc;
        uint64_t lr = uc->uc_mcontext->__ss.__lr;
        fprintf(stderr, "[CRASH] PC=0x%llx LR=0x%llx\n",
                (unsigned long long)pc, (unsigned long long)lr);
        // Dump all general-purpose registers for crash diagnosis
        for (int r = 0; r < 29; r++) {
            uint64_t xr = uc->uc_mcontext->__ss.__x[r];
            if (xr != 0) fprintf(stderr, "[CRASH] x%d=0x%llx\n", r, (unsigned long long)xr);
        }
        fprintf(stderr, "[CRASH] fp=0x%llx sp=0x%llx\n",
                (unsigned long long)uc->uc_mcontext->__ss.__fp,
                (unsigned long long)uc->uc_mcontext->__ss.__sp);
        // Dump a few instructions around the faulting PC
        uint32_t* pcInsn = reinterpret_cast<uint32_t*>(pc);
        fprintf(stderr, "[CRASH] Instructions at PC: ");
        for (int i = -2; i <= 2; i++) {
            fprintf(stderr, "%s0x%08x ", i == 0 ? ">>>" : "", pcInsn[i]);
        }
        fprintf(stderr, "\n");
        // Wider window: 32 instructions back, 8 forward — gives enough
        // context to trace where a register (e.g. x24) is loaded.
        fprintf(stderr, "[CRASH] Wide insn window PC-128..PC+32:\n");
        for (int i = -32; i <= 8; i++) {
            if ((i + 32) % 4 == 0)
                fprintf(stderr, "[CRASH]  %+4d: ", i);
            fprintf(stderr, "%s0x%08x%s",
                    i == 0 ? ">>>" : " ",
                    pcInsn[i],
                    ((i + 32) % 4 == 3) ? "\n" : "");
        }
        fprintf(stderr, "\n");
#if PHARO_JIT_ENABLED
        // Classify PC: is it in JIT code, our binary, or a system library?
        Dl_info pcInfo;
        bool haveDl = (dladdr(reinterpret_cast<void*>(pc), &pcInfo) != 0);
        // Look up JIT method containing the crash PC
        if (g_jitCodeZone) {
            auto* m = g_jitCodeZone->findMethodByPC(pc);
            if (m) {
                std::string sel = "?";
                if (gTestInterpreter) {
                    pharo::Oop methOop = pharo::Oop::fromRawBits(m->compiledMethodOop);
                    sel = gTestInterpreter->memory().selectorOf(methOop);
                }
                fprintf(stderr, "[CRASH] JIT method: sel=#%s oop=0x%llx codeStart=%p codeSize=%u "
                        "numBC=%u numIC=%u offsetInCode=%lld\n",
                        sel.c_str(),
                        (unsigned long long)m->compiledMethodOop,
                        (void*)m->codeStart(), m->codeSize,
                        m->numBytecodes, m->numICEntries,
                        (long long)(pc - reinterpret_cast<uint64_t>(m->codeStart())));
            } else if (haveDl && pcInfo.dli_sname) {
                // PC is in a resolved C++ or system-library symbol.  NOT a JIT
                // eviction crash — almost certainly a fault dereferencing a bad
                // pointer from a register.  The old "evicted?" message here was
                // misleading.
                fprintf(stderr, "[CRASH] PC in C symbol: %s + %lld (fname=%s)\n",
                        pcInfo.dli_sname,
                        (long long)(pc - reinterpret_cast<uint64_t>(pcInfo.dli_saddr)),
                        pcInfo.dli_fname ? pcInfo.dli_fname : "?");
                fprintf(stderr,
                        "[CRASH] This is not a JIT-eviction crash — a C function "
                        "is dereferencing a bad pointer (check fault addr vs "
                        "register values above).\n");
                pharo_dumpCrashState();
            } else {
                fprintf(stderr, "[CRASH] PC not in any active JIT method and "
                        "not in a named C symbol%s\n",
                        haveDl && pcInfo.dli_fname ?
                            " (image-only address)" : " (unmapped?)");
                // Layer-5 diagnostic: scan every JITMethod's IC entries
                // for slots whose stored J2J entryAddr matches this PC
                // (or lies within ±64 bytes).  Bug 11b layer 5: a stale
                // IC J2J cache holds a code address from a previously
                // compiled-and-rejected (or stale) target, BLR'ing into
                // its data area.  Print up to 5 matches so we can tell
                // WHICH IC site / source method holds the bad pointer.
                using namespace pharo::jit;
                int matches = 0;
                JITMethod* m2 = g_jitCodeZone->firstMethod();
                while (m2 && matches < 5) {
                    if (m2->numICEntries > 0 && m2->icBuffer) {
                        uint8_t* icStart = m2->icZoneStart();
                        for (uint32_t i = 0; i < m2->numICEntries && matches < 5; i++) {
                            uint64_t* slots = reinterpret_cast<uint64_t*>(
                                icStart + i * IC_BYTES_PER_SITE);
                            for (uint32_t e = 0; e < IC_ENTRIES_PER_SITE && matches < 5; e++) {
                                uint64_t extra = slots[e * 3 + 2];
                                // J2J entries have bit 60 set; low 48 bits = entryAddr
                                if (extra & (1ULL << 60)) {
                                    uint64_t addr = extra & 0x0000FFFFFFFFFFFFULL;
                                    int64_t delta = (int64_t)addr - (int64_t)pc;
                                    if (delta > -64 && delta < 64) {
                                        fprintf(stderr,
                                            "[CRASH] STALE IC J2J: m2=%p ic=%u slot=%u "
                                            "addr=0x%llx pc-delta=%lld m2_oop=0x%llx\n",
                                            (void*)m2, i, e,
                                            (unsigned long long)addr, (long long)delta,
                                            (unsigned long long)m2->compiledMethodOop);
                                        matches++;
                                    }
                                }
                            }
                        }
                    }
                    m2 = m2->nextInZone;
                }
                if (matches == 0) {
                    fprintf(stderr, "[CRASH] No stale IC entry within ±64B of PC\n");
                }
                // Also scan J2J pool entries' resumeAddr field — those are
                // direct code pointers held in saved chain-loop frames.
                if (gTestInterpreter) {
                    int j2jLive = gTestInterpreter->j2jPoolLiveCount();
                    const auto* base = gTestInterpreter->j2jPoolBase();
                    int j2jMatches = 0;
                    for (int i = 0; i < j2jLive && j2jMatches < 5; i++) {
                        uint64_t ra = (uint64_t)base[i].resumeAddr;
                        int64_t delta = (int64_t)ra - (int64_t)pc;
                        if (delta > -64 && delta < 64) {
#if PHARO_J2J_SAVE_V2
                            fprintf(stderr,
                                "[CRASH] STALE J2J resumeAddr: pool[%d] addr=0x%llx "
                                "pc-delta=%lld (V2 packed)\n",
                                i, (unsigned long long)ra, (long long)delta);
#else
                            fprintf(stderr,
                                "[CRASH] STALE J2J resumeAddr: pool[%d] addr=0x%llx "
                                "pc-delta=%lld jitMethod=%p\n",
                                i, (unsigned long long)ra, (long long)delta,
                                (void*)base[i].jitMethod);
#endif
                            j2jMatches++;
                        }
                    }
                    if (j2jMatches == 0) {
                        fprintf(stderr,
                            "[CRASH] No stale J2J resumeAddr within ±64B "
                            "(scanned %d live entries)\n", j2jLive);
                    }
                }
                // Scan megaCache for stale jitEntry pointers near PC.
                if (gTestInterpreter) {
                    auto& jitRT = gTestInterpreter->jitRuntime();
                    if (jitRT.isInitialized()) {
                        const MegaCacheEntry* mc = jitRT.megaCache();
                        int mcMatches = 0;
                        for (size_t h = 0; h < MegaCacheSize && mcMatches < 5; h++) {
                            uint64_t ra = mc[h].jitEntry;
                            if (ra == 0) continue;
                            int64_t delta = (int64_t)ra - (int64_t)pc;
                            if (delta > -64 && delta < 64) {
                                fprintf(stderr,
                                    "[CRASH] STALE megaCache jitEntry: h=%zu addr=0x%llx "
                                    "pc-delta=%lld methodBits=0x%llx selectorBits=0x%llx\n",
                                    h, (unsigned long long)ra, (long long)delta,
                                    (unsigned long long)mc[h].methodBits,
                                    (unsigned long long)mc[h].selectorBits);
                                mcMatches++;
                            }
                        }
                        if (mcMatches == 0) {
                            fprintf(stderr, "[CRASH] No stale megaCache jitEntry within ±64B\n");
                        }
                    }
                }
                // Scan ALL JIT methods to find any whose code area
                // STRADDLES the PC, even if findMethodByPC said no.
                // (Could be the codeSize field is wrong on the owning
                // method, or PC is in the post-code data area of an
                // adjacent method.)
                {
                    JITMethod* m3 = g_jitCodeZone->firstMethod();
                    int over = 0;
                    while (m3 && over < 5) {
                        uint64_t s = (uint64_t)m3->codeStart();
                        uint64_t e = s + m3->codeSize;
                        // Allocation footprint = JITMethod header + payload
                        uint64_t hdr = (uint64_t)m3;
                        uint64_t allocEnd = hdr + sizeof(JITMethod) + m3->codeSize;
                        if (pc >= hdr && pc < allocEnd) {
                            fprintf(stderr,
                                "[CRASH] PC inside method ALLOC: m=%p hdr=0x%llx "
                                "code=[0x%llx,0x%llx) allocEnd=0x%llx pc-offset=%lld "
                                "oop=0x%llx codeSize=%u numIC=%u\n",
                                (void*)m3, (unsigned long long)hdr,
                                (unsigned long long)s, (unsigned long long)e,
                                (unsigned long long)allocEnd,
                                (long long)(pc - s),
                                (unsigned long long)m3->compiledMethodOop,
                                m3->codeSize, m3->numICEntries);
                            over++;
                        }
                        m3 = m3->nextInZone;
                    }
                    if (over == 0) {
                        fprintf(stderr, "[CRASH] PC not in any method's allocation footprint either\n");
                    }
                }
            }
            auto* lrm = g_jitCodeZone->findMethodByPC(lr);
            if (lrm && lrm != m) {
                fprintf(stderr, "[CRASH] LR JIT method: oop=0x%llx codeStart=%p codeSize=%u\n",
                        (unsigned long long)lrm->compiledMethodOop,
                        (void*)lrm->codeStart(), lrm->codeSize);
            }
        }
#endif
    }
#else
    (void)ctx;
#endif
    void* callstack[128];
    int frames = backtrace(callstack, 128);
    backtrace_symbols_fd(callstack, frames, 2);
    _exit(139);
}
#endif  // !_WIN32 (POSIX SIGSEGV handler; Windows uses default crash behavior for milestone 1)

static void sigtermHandler(int) {
    if (gTestInterpreter) gTestInterpreter->dumpJITStats();
    _exit(0);
}

#ifdef _WIN32
// Windows crash diagnostics.  POSIX SIGSEGV recovery is compiled out here, so
// without this a fault just exits 139 with no info.  This Vectored Exception
// Handler DUMPS the fault (address, faulting RIP, step count, the VM's active
// method oop, and a native backtrace) then lets the process crash
// (CONTINUE_SEARCH) — it does NOT attempt longjmp recovery (a VEH can't safely
// unwind, and the failures we see are heap corruption, not recoverable faults).
// Re-entrancy-guarded so a fault inside the handler can't loop.
static LONG WINAPI pharoWinCrashHandler(EXCEPTION_POINTERS* ep) {
    const DWORD code = ep->ExceptionRecord->ExceptionCode;
    if (code != EXCEPTION_ACCESS_VIOLATION &&
        code != EXCEPTION_ILLEGAL_INSTRUCTION &&
        code != EXCEPTION_IN_PAGE_ERROR &&
        code != EXCEPTION_STACK_OVERFLOW) {
        return EXCEPTION_CONTINUE_SEARCH;
    }
    static volatile LONG inHandler = 0;
    if (InterlockedExchange(&inHandler, 1) != 0) return EXCEPTION_CONTINUE_SEARCH;

    void* faultAddr = (ep->ExceptionRecord->NumberParameters >= 2)
        ? reinterpret_cast<void*>(ep->ExceptionRecord->ExceptionInformation[1])
        : nullptr;
    void* rip = ep->ExceptionRecord->ExceptionAddress;
    unsigned long long methBits = 0;
    if (gTestInterpreter) methBits = gTestInterpreter->activeMethod().rawBits();
    void* modBase = reinterpret_cast<void*>(GetModuleHandleA(nullptr));
    std::fprintf(stderr,
        "\n[WIN-CRASH] code=0x%lx faultAddr=%p rip=%p rva=0x%llx base=%p steps=%lld activeMethod=0x%llx\n",
        static_cast<unsigned long>(code), faultAddr, rip,
        (unsigned long long)((char*)rip - (char*)modBase), modBase,
        static_cast<long long>(g_watchdogSteps.load()), methBits);
    void* frames[32];
    USHORT n = RtlCaptureStackBackTrace(0, 32, frames, nullptr);
    // Symbolized via the real backtrace_symbols in platform/windows.cpp
    // (module!symbol+off, or module+off resolvable with llvm-addr2line).
    char** syms = backtrace_symbols(frames, n);
    for (USHORT i = 0; i < n; ++i) {
        if (syms) std::fprintf(stderr, "[WIN-CRASH]   #%u %s\n", i, syms[i]);
        else      std::fprintf(stderr, "[WIN-CRASH]   #%u %p\n", i, frames[i]);
    }
    if (syms) free(syms);
    std::fprintf(stderr,
        "[WIN-CRASH] resolve exe offsets: llvm-addr2line -f -C -e test_load_image.exe 0x14XXXXXXX (0x140000000 + offset)\n");
    std::fflush(stderr);
    InterlockedExchange(&inHandler, 0);
    return EXCEPTION_CONTINUE_SEARCH;  // proceed to crash, but diagnosed
}
#endif  // _WIN32

extern "C" void pharo_dumpPrimSeq();

extern "C" size_t g_pinCalls;
extern "C" size_t g_pinNewlyPinned;
extern "C" size_t g_pinRelocated;
extern "C" size_t g_pinSkipNotObj, g_pinSkipYoung, g_pinSkipPinned, g_pinSkipNoChunk, g_pinSkipNotLower;
extern "C" size_t g_pinTenuredLow;

int main(int argc, char* argv[]) {
#ifdef _WIN32
    // The C runtime gives argv in the ANSI code page, so an eval text with a
    // character outside ASCII reached the image as invalid UTF-8.  Take the
    // UTF-16 command line and convert it to UTF-8, as the stock VM does.
    static std::vector<std::string> utf8Args;
    static std::vector<char*> utf8Argv;
    {
        int wargc = 0;
        LPWSTR* wargv = CommandLineToArgvW(GetCommandLineW(), &wargc);
        if (wargv && wargc == argc) {
            for (int i = 0; i < wargc; i++) {
                int n = WideCharToMultiByte(CP_UTF8, 0, wargv[i], -1, nullptr, 0, nullptr, nullptr);
                std::string a8(n > 0 ? static_cast<size_t>(n - 1) : 0, '\0');
                if (n > 1) WideCharToMultiByte(CP_UTF8, 0, wargv[i], -1, a8.data(), n, nullptr, nullptr);
                utf8Args.push_back(std::move(a8));
            }
            for (auto& a8 : utf8Args) utf8Argv.push_back(a8.data());
            utf8Argv.push_back(nullptr);
            argv = utf8Argv.data();
        }
        if (wargv) LocalFree(wargv);
    }
#endif
#ifndef _WIN32
    struct sigaction sa;
    sa.sa_sigaction = sigsegvAction;
    sa.sa_flags = SA_SIGINFO;
    sigemptyset(&sa.sa_mask);
    sigaction(SIGSEGV, &sa, nullptr);
    sigaction(SIGBUS, &sa, nullptr);
    sigaction(SIGILL, &sa, nullptr);
    // Ignore SIGPIPE globally (OpenSmalltalk/Cog does the same): a write to a
    // peer-closed socket must fail with EPIPE for the image to handle, not
    // kill the VM.  The Windows SocketPlugin rewrite (6857cbe6/f30ed9f7)
    // reordered close/write so SocketStreamTest>>
    // testFlushLargeMessageOtherEndClosed now writes after the peer closes —
    // fine on Windows (no SIGPIPE exists), fatal exit 141 on macOS
    // (2026-07-04 catalog tail run).
    signal(SIGPIPE, SIG_IGN);
#else
    AddVectoredExceptionHandler(1, pharoWinCrashHandler);
    // One-time platform startup hook — on Windows this runs WSAStartup, which
    // MUST happen before any socket()/getaddrinfo() (SocketPlugin + the DNS
    // resolver).  It was previously never called (sockets/DNS silently failed).
    pharo::platform::platformInit();
#endif  // SIGSEGV/BUS/ILL recovery is POSIX-only; Windows gets a crash-dump VEH
    signal(SIGTERM, sigtermHandler);
#ifdef __APPLE__
    activateMacOSApp();
#endif
    std::cout << "Pharo Clean VM - Image Loader Test" << std::endl;
    std::cout << "===================================" << std::endl;

    // Run tagging tests first
    testOopTagging();

    if (argc < 2) {
        std::cout << "\nUsage: " << argv[0] << " <path-to-image> [image-args...]" << std::endl;
        std::cout << "Example: " << argv[0] << " Pharo.image test \"Kernel-Tests\"" << std::endl;
        std::cout << "\nNo image specified, skipping image load test." << std::endl;
        return 0;
    }

    // First arg is the image path, rest are image arguments
    const char* imagePath = argv[1];
    std::vector<std::string> imageArgs;
    for (int i = 2; i < argc; i++) {
        imageArgs.push_back(argv[i]);
    }

    // Detect test mode: first image arg is "test"
    bool testMode = (!imageArgs.empty() && imageArgs[0] == "test");
    // Detect eval mode: first image arg is "eval"
    bool evalMode = (!imageArgs.empty() && imageArgs[0] == "eval");
    // Detect headless CLI mode: image args present and not --interactive.
    // PHARO_HEADLESS forces it even with no args, so SUnit batch runs (which use
    // the SessionManager startup handler and pass no args) skip the Metal test
    // surface + GUI click injection and aren't poisoned by render-loop contention.
    bool headlessMode = (!imageArgs.empty() && imageArgs[0] != "--interactive")
                        || GET_DEBUG_BOOL(PHARO_HEADLESS);

    // Do NOT auto-disable JIT in test/eval mode.  Stock Pharo runs tests
    // with Cog JIT always on; auto-disabling would hide JIT-specific bugs
    // from the very suite meant to catch them.  If JIT breaks the test
    // harness, that's the bug to fix — not a case for a workaround.
    // Force JIT off explicitly with PHARO_NO_JIT=1 if needed.

    std::cout << "\nLoading image: " << imagePath << std::endl;

    // Do NOT change the process working directory.  We used to chdir to
    // the image's directory so Pharo's StartupPreferencesLoader would
    // find the startup.st we write next to the image — but the loader
    // looks in `FileSystem workingDirectory` (StartupPreferencesHandler
    // >>lookInImageFolder is misnamed), i.e. the PROCESS CWD, so the
    // startup script belongs in the CWD and the chdir was never needed
    // for it.  The chdir cost two image-visible divergences from stock
    // Cog, which leaves the CWD alone:
    //   - every CWD-relative lookup the image makes ('x' asFileReference,
    //     XML DTD SystemID resolution, ...) resolved against the image
    //     directory instead of the launch directory;
    //   - a RELATIVE image path stopped working entirely, because the
    //     image was opened after the chdir moved out from under it
    //     (`test_load_image harness/Pharo.image` → "Cannot open image
    //     file").
    // PHARO_CHDIR_IMAGE_DIR=1 restores the old behaviour for bisecting.
    if (GET_DEBUG_BOOL(PHARO_CHDIR_IMAGE_DIR)) {
        char* pathCopy = strdup(imagePath);
        const char* dir = dirname(pathCopy);
        if (chdir(dir) != 0) {
            std::cerr << "Warning: could not chdir to " << dir << std::endl;
        }
        free(pathCopy);
    }
    {
        char cwd[1024];
        if (getcwd(cwd, sizeof(cwd))) {
            std::cout << "Working directory: " << cwd << std::endl;
        }
    }

    // In eval mode, write a startup.st that evaluates the expression and exits.
    // Pharo's StartupPreferencesLoader automatically loads startup.st from the
    // image directory during session startup — no stock Pharo VM needed.
    //
    // Also touch /tmp/sunit_run_completed.txt so that if the image was
    // prepped via `pharo image eval --save "fileIn run_sunit_tests.st"`,
    // SUnitRunner>>startUp: sees the marker and returns early instead of
    // calling runAllTests (which would fork watchdog/test processes that
    // hang at high priority and block the eval).  Coupled to our runner
    // script's marker convention; harmless on images without it.
    std::string startupStPath;
    // A previous eval-mode run (or a crash during one) may have left its
    // startup.st in this directory.  Its preamble SUSPENDS every Morphic
    // process, so an interactive GUI run that auto-loads it renders a
    // desktop whose UI event loop is dead — clicks silently do nothing.
    // (Found 2026-07-01: this was why the on-screen Windows GUI ignored
    // all real clicks.  It also hijacks stock-VM preps — see the
    // "startup.st CWD trap" in CLAUDE.md.)  Ours carries an eval-only
    // marker, so we can tell it from a script the user wrote: remove
    // ours in BOTH modes, and never overwrite one that isn't ours.
    bool foreignStartupSt = false;
    if (std::ifstream f{"startup.st"}) {
        std::string contents((std::istreambuf_iterator<char>(f)),
                             std::istreambuf_iterator<char>());
        f.close();
        if (contents.find("[STARTUP-ST-FIRED]") != std::string::npos) {
            std::remove("startup.st");
            std::cout << "Removed stale eval-mode startup.st (would suspend the GUI's Morphic processes)" << std::endl;
        } else {
            foreignStartupSt = true;
        }
    }
    if (evalMode && foreignStartupSt) {
        std::cerr << "ERROR: refusing to overwrite an existing startup.st in "
                  << "the working directory — eval mode needs to write its own "
                  << "there (Pharo's StartupPreferencesLoader reads startup.st "
                  << "from the CWD).  Move it aside, or run from another "
                  << "directory." << std::endl;
        return 1;
    }
    if (evalMode) {
        // Touch /tmp/sunit_run_completed.txt so that if the image was
        // prepped via `pharo image eval --save "fileIn run_sunit_tests.st"`,
        // SUnitRunner>>startUp: sees the marker and returns early instead
        // of calling runAllTests (which forks watchdog/test processes that
        // hang at high priority and block the eval from completing).
        // Coupled to our runner-script's marker convention; harmless on
        // images without it.  2026-05-09 A3 fix.
        // The marker has the prefix of the runner state files (SUNIT_PREFIX,
        // /tmp/sunit when not set), because the runner looks for
        // <prefix>_run_completed.txt.  With a fixed /tmp/sunit path, an eval
        // on a runner image with a private prefix started the whole suite.
        const std::string markerPath = sunitStatePath("run_completed.txt");
        if (FILE* f = GET_DEBUG_BOOL(PHARO_EVAL_NO_SUNIT_MARKER) ? nullptr
                      : std::fopen(markerPath.c_str(), "w")) {
            std::fprintf(f, "eval-mode marker — set by test_load_image to skip SUnitRunner auto-restart\n");
            std::fclose(f);
        }
        std::string expr;
        for (size_t i = 1; i < imageArgs.size(); i++) {
            if (!expr.empty()) expr += ' ';
            expr += imageArgs[i];
        }
        // Escape single quotes for the Smalltalk string literal (double
        // them), and bangs for the chunk format StartupPreferencesLoader
        // reads startup.st in: a lone ! ends the chunk, so `'a!b' size` was
        // cut at the bang and failed as an unmatched string literal.
        std::string escaped;
        for (char c : expr) {
            escaped += c;
            if (c == '\'' || c == '!') escaped += c;
        }
        // Write startup.st into the working directory — that is where
        // StartupPreferencesHandler>>lookInImageFolder looks for it
        // (`FileSystem workingDirectory`, despite the name).  Removed
        // again on the way out; a leftover is detected by its marker
        // and deleted on the next run.
        // Stop the WorldMorph render loop before eval so its doOneCycle
        // doesn't compete with the eval and doesn't hit Morphic-related
        // DNUs (e.g. SpStyleEnvironmentColorProxy>>isTransparent).
        // 2026-05-08.
        startupStPath = "startup.st";
        {
            std::ofstream f(startupStPath);
            f << "| result evalSession |\n"
              << "Stdio stderr nextPutAll: '[STARTUP-ST-FIRED]'; lf; flush.\n"
              // Delete ourselves the moment we start running.  The C++
              // side removes this file on the way out too, but that path
              // is skipped by a crash or an external kill — and a leftover
              // startup.st in the CWD silently hijacks every subsequent
              // Pharo launch from this directory, including stock-VM
              // preps (the "startup.st CWD trap" in CLAUDE.md).  By now
              // the loader has read and compiled us, so unlinking is safe.
              << "[ 'startup.st' asFileReference ensureDelete ]\n"
              << "  on: Error do: [:e | ].\n"
              ;
            // Stock Cog runs the eval text in the forked command line handler
            // process, after every deferred startup action (ZnServer starts its
            // managed servers there, and packages start theirs).  This script
            // runs inside the first deferred action (CommandLineHandler>>activate
            // -> parseGeneralOptions -> runPreferences), so the other actions are
            // still in the list.  Run them now, as Cog has done by then.  An
            // error in one action is printed and does not stop the others or the
            // eval text (a failed action is already out of the list).  Measured
            // 2026-11-17 with a package whose tests use a server that its
            // deferred action starts: stock Cog 44 of 44, our VM 9 of 44 before.
            f
              << "[[ Smalltalk session executeDeferredStartupActions: true ]\n"
              << "    on: Error do: [:e |\n"
              << "      Stdio stderr nextPutAll: '[DEFERRED-ERR] ', e printString; lf; flush.\n"
              << "      e return ].\n"
              << "  (Smalltalk session instVarNamed: 'deferredStartupActions') isEmpty ] whileFalse.\n"
              ;
            // Suspending the Morphic processes before the eval is OPT-IN
            // (PHARO_EVAL_SUSPEND_MORPHIC).  Cog's `eval` suspends nothing,
            // and a suspended "Morphic UI Process" never runs `World defer:`
            // -- so every test that waits for a UI cycle (Spec's
            // SpMorphicBackendForTest>>waitUntilUIRedrawed) failed under
            // our package runner only: pharo-spec-spec 767 P / 16 E against
            // Cog's 786 P / 0 E (2026-10-12).
            if (GET_DEBUG_BOOL(PHARO_EVAL_SUSPEND_MORPHIC)) f
              << "[| active |\n"
              << "  active := Processor activeProcess.\n"
              << "  Process allInstances do: [:p | | ctx walk depth morphic |\n"
              << "    ctx := p suspendedContext.\n"
              << "    morphic := false. walk := ctx. depth := 0.\n"
              << "    [walk == nil or: [depth >= 30 or: [morphic]]] whileFalse: [\n"
              << "      | clsName |\n"
              << "      clsName := walk method methodClass name asString.\n"
              << "      ((clsName beginsWith: 'World') or: [\n"
              << "        (clsName beginsWith: 'MorphicRenderLoop') or: [\n"
              << "        (clsName beginsWith: 'HandMorph') or: [\n"
              << "        (clsName beginsWith: 'Morph') or: [\n"
              << "        (clsName beginsWith: 'EventSensor') or: [\n"
              << "        (clsName beginsWith: 'Sensor') or: [\n"
              << "        clsName beginsWith: 'NullWorldRenderer']]]]]])\n"
              << "        ifTrue: [morphic := true].\n"
              << "      walk := walk sender. depth := depth + 1].\n"
              << "    (morphic and: [p ~~ active])\n"
              << "      ifTrue: [[p suspend] on: Error do: [:e |]]]]\n"
              << "  on: Error do: [:e | Stdio stderr nextPutAll: '[PREAMBLE-ERR] ', e printString; lf; flush].\n"
              ;
            f
              << "[\n"
              << "  evalSession := Smalltalk session.\n"
              << "  result := OpalCompiler new evaluate: '" << escaped << "'.\n"
              // A saved image can resume this script on another VM. End
              // only the old command so the new session can run its own.
              << "  Smalltalk session == evalSession ifFalse: [ Processor activeProcess terminate ].\n"
              << "  Stdio stdout nextPutAll: result printString utf8Encoded asString; lf; flush.\n"
              // UTF-8, as Cog's eval prints: nextPutAll: of a WideString
              // wrote each character as one byte.
              << "  Stdio stderr nextPutAll: ('EVAL-RESULT=', result printString) utf8Encoded asString; lf; flush.\n"
              << "] on: Error do: [:e |\n"
              << "  Stdio stderr nextPutAll: 'Error: ', e printString; lf; flush].\n"
              << "Smalltalk exitSuccess.\n";
            f.close();
        }
    }

    // Initialize memory (4 GB virtual via mmap lazy commit)
    ObjectMemory memory;
    MemoryConfig config;
    config.oldSpaceSize = 4ULL * 1024 * 1024 * 1024;  // 4 GB virtual (mmap lazy commit)
    if (GET_DEBUG_INT(PHARO_MAX_OLD_SPACE_MB) > 0)
        config.oldSpaceSize =
            static_cast<size_t>(GET_DEBUG_INT(PHARO_MAX_OLD_SPACE_MB)) * 1024 * 1024;
    // 64 MB (2026-10-13).  Every scavenge tenures all survivors (no survivor
    // space), so a bigger eden gives short-lived objects longer to die:
    // lexicon's CodeAnalysisRunnerTest 2069 -> 1962 billion instructions
    // (128 MB: 1915), deeptraverser -1.4%.  An earlier 128 MB bump was
    // reverted for an arm SUnit wedge on ArrayTest (Delay-scheduler timing);
    // the scheduler fixes since then are what this default relies on.
    config.newSpaceSize = 64 * 1024 * 1024;
    if (GET_DEBUG_INT(PHARO_NEWSPACE_MB) > 0)
        config.newSpaceSize = static_cast<size_t>(GET_DEBUG_INT(PHARO_NEWSPACE_MB)) * 1024 * 1024;
    config.permSpaceSize = 8 * 1024 * 1024;   // 8 MB

    if (!memory.initialize(config)) {
        std::cerr << "ERROR: Failed to initialize memory" << std::endl;
        return 1;
    }
    std::cout << "Memory initialized successfully" << std::endl;

    // Load the image
    ImageLoader loader;
    LoadResult result = loader.load(imagePath, memory);

    if (!result.success) {
        std::cerr << "ERROR: Failed to load image: " << result.error << std::endl;
        return 1;
    }

    std::cout << "Image loaded successfully!" << std::endl;

    // Print information
    printHeader(loader.header());
    printSpecialObjects(memory);
    printMemoryStats(memory);
    countObjects(memory);

    // Check for iOS-specific classes
    std::cout << "\n=== Checking iOS Classes ===" << std::endl;
    const char* iOSClasses[] = {"OSWorldRenderer", "OSiOSDriver", "OSiOSBackendWindow",
                                 "NullWorldRenderer", "OSWindowDriver", "OSWindow",
                                 "WorldMorph", "WorldState", "Display"};
    for (const char* className : iOSClasses) {
        Oop cls = memory.findGlobal(className);
        std::cout << "  " << className << ": " << (cls.isNil() ? "NOT FOUND" : "found") << std::endl;
    }

    // Create test display surface for Morphic rendering (skip in headless mode
    // so Morphic's render loop detects no display and CLI handlers activate).
    // PHARO_GUI_WINDOW backs it with a real on-screen Win32 window instead.
    if (!headlessMode || GET_DEBUG_BOOL(PHARO_FORCE_DISPLAY) || GET_DEBUG_BOOL(PHARO_GUI_WINDOW)) {
        std::cout << "\n=== Display Surface Setup ===" << std::endl;
#ifdef _WIN32
        if (GET_DEBUG_BOOL(PHARO_GUI_WINDOW)) {
            gDisplaySurface = new pharo::Win32DisplaySurface(1024, 768);
            std::cout << "Created 1024x768 Win32 on-screen display surface" << std::endl;
        } else
#endif
        {
            gTestSurface = new TestDisplaySurface(1024, 768);
            gDisplaySurface = gTestSurface;
            std::cout << "Created " << gTestSurface->width() << "x" << gTestSurface->height()
                      << " test display surface" << std::endl;
        }
    } else {
        std::cout << "\n=== Headless Mode (no display) ===" << std::endl;
    }

    // Try to initialize interpreter
    std::cout << "\n=== Interpreter Initialization ===" << std::endl;
    auto interpreterPtr = std::make_unique<Interpreter>(memory);
    Interpreter& interpreter = *interpreterPtr;
    memory.setInterpreter(&interpreter);
    // Resolve image path to real path (resolves symlinks like /tmp -> /private/tmp)
    // so FileLocator imageDirectory matches the cwd after chdir.
    {
        char* resolved = realpath(imagePath, nullptr);
        interpreter.setImageName(resolved ? resolved : imagePath);
        if (resolved) free(resolved);
    }
    interpreter.setOriginalImageHeader(loader.header());
    // Let primitiveQuit tell a resumed image's leftover `exitSuccess` (from the
    // command the snapshot was taken inside) apart from this run's own.
    interpreter.setEvalStartupScript(startupStPath);
    // Resolve the *actual* executable path so Smalltalk vm fullPath is absolute
    // and exists on disk — the image's SystemResolverTest asserts both.
    // argv[0] is unreliable (can be "./build/test_load_image", different CWD,
    // or omitted by exec*); use the platform's exec-path query and realpath it.
    {
        std::string execPath;
#if defined(__APPLE__)
        {
            char buf[4096];
            uint32_t sz = sizeof(buf);
            if (_NSGetExecutablePath(buf, &sz) == 0) {
                execPath = buf;
            }
        }
#elif defined(__linux__)
        {
            char buf[4096];
            ssize_t n = readlink("/proc/self/exe", buf, sizeof(buf) - 1);
            if (n > 0) { buf[n] = '\0'; execPath = buf; }
        }
#elif defined(_WIN32)
        // argv[0] can be relative, and we already chdir'ed to the image dir
        // above — resolving it now would produce a wrong path. GetModuleFileName
        // is cwd-independent. `Smalltalk vm directory` must be right: the
        // image's FFIWindowsLibraryFinder probes it (e.g. the SDL2.dll marker
        // CMake stages next to the exe).
        {
            char buf[4096];
            DWORD n = GetModuleFileNameA(nullptr, buf, sizeof(buf));
            if (n > 0 && n < sizeof(buf)) execPath = buf;
        }
#endif
        if (execPath.empty()) execPath = argv[0];
        char* resolved = realpath(execPath.c_str(), nullptr);
        if (resolved) {
            interpreter.setVMPath(resolved);
            free(resolved);
        } else {
            interpreter.setVMPath(execPath);
        }
    }
    // Pass --headless to the VM (consumed via negative attribute indices).
    // PharoCommandLineHandler activates when --headless is set, then dispatches
    // image arguments (positive attribute indices) to subhandlers like
    // EvaluatingCommandLineHandler ("eval") or STCommandLineHandler ("test").
    interpreter.setVMParameters({"--headless"});
    // Forward argv[2+] verbatim. With no args, default to --interactive so the
    // Morphic GUI starts (matches the Cog VM's behavior when invoked bare).
    // In eval mode, don't forward args — startup.st handles everything, and
    // forwarding "eval" confuses Pharo's SessionAccessModeResolver.
    if (evalMode) {
        // Was: {"--interactive"} (matched Cog bare behavior).  But that
        // activates Morphic UI, whose World draw cycle DNUs on
        // SpStyleEnvironmentColorProxy>>isTransparent (image bug — the
        // class genuinely lacks isTransparent and inherits from
        // ProtoObject which doesn't either).  In eval mode we don't
        // want Morphic running; pass no args so startup.st's eval +
        // exitSuccess is the entire session.  2026-05-08.
        // PHARO_INTERACTIVE=1 asks for an interactive session the way stock
        // Cog gives one to a launch without --headless: the image sees
        // --interactive, so Smalltalk isInteractive is true.  The eval
        // expression itself still reaches the image through startup.st.
        if (GET_DEBUG_BOOL(PHARO_INTERACTIVE)) {
            interpreter.setImageArguments({"--interactive"});
        } else {
            interpreter.setImageArguments({});
        }
    } else if (imageArgs.empty()) {
        // Bare launches (the SUnit harness) must NOT claim an interactive
        // session: `Smalltalk isInteractiveGraphic` true made
        // MorphicWindowManagerTest open native windows headlessly (MNU on
        // MorphicNativeWindow) and its startupTaskbar hijacked Clipboard
        // Default to OSWindowClipboard, poisoning the later StDebugger
        // copy-to-clipboard tests (catalog singles, 2026-07-06).  GUI runs
        // opt back in with PHARO_INTERACTIVE=1 (or an explicit
        // --interactive arg); the runner prep reinstalls MorphicUIManager
        // at startUp: to keep cog-baseline parity for the fake-GUI suites.
        if (GET_DEBUG_BOOL(PHARO_INTERACTIVE)) {
            interpreter.setImageArguments({"--interactive"});
        } else {
            interpreter.setImageArguments({});
        }
    } else {
        std::vector<std::string> forwarded;
        forwarded.reserve(imageArgs.size());
        for (const auto& a : imageArgs) forwarded.push_back(a);
        interpreter.setImageArguments(forwarded);
    }

    // Set up event callback BEFORE initialization
    gTestInterpreter = &interpreter;
    gEventQueue.setEventCallback(testEventCallback, nullptr);
    std::cout << "Event callback registered" << std::endl;

    if (interpreter.initialize()) {
        std::cout << "Interpreter initialized successfully!" << std::endl;
        std::cout << "Active method: 0x" << std::hex
                  << interpreter.activeMethod().rawBits() << std::dec << std::endl;


        // All session handlers run normally — no patching or deferral.
        // If a handler fails, Pharo's SessionManager catches the error and continues.

        bool benchMode = GET_DEBUG_BOOL(PHARO_BENCH);

        // Create Display Form in all modes except bench/eval. MorphicRenderLoop
        // runs at P40 (userSchedulingPriority). Without a Display, it spins doing
        // empty cycles, dropping the step rate 10x. With Display, it renders and
        // sleeps via Delay, giving CPU to tests at the same priority.
        // Skip in bench mode (calls executeFromContext) and eval mode (exits early).
        if (!benchMode && !evalMode) {
            std::cout << "\n=== Creating Display ===" << std::endl;
            interpreter.ensureDisplayForm(1024, 768, 32);
        }

        if (!testMode && !benchMode) {
            // Verify Display was created
            Oop display = memory.findGlobal("Display");
            std::cout << "Display after ensureDisplayForm: "
                      << (display.isNil() ? "NOT FOUND" : "created!") << std::endl;

            // Direct BitBlt test - try to fill Display with a color
            if (!display.isNil() && display.isObject()) {
                std::cout << "\n=== Direct BitBlt Test ===" << std::endl;
                Oop bits = memory.fetchPointer(0, display);
                Oop width = memory.fetchPointer(1, display);
                Oop height = memory.fetchPointer(2, display);
                Oop depth = memory.fetchPointer(3, display);
                std::cout << "Display bits: " << (bits.isObject() ? "object" : bits.isSmallInteger() ? "int" : "other")
                          << " width: " << (width.isSmallInteger() ? width.asSmallInteger() : -1)
                          << " height: " << (height.isSmallInteger() ? height.asSmallInteger() : -1)
                          << " depth: " << (depth.isSmallInteger() ? depth.asSmallInteger() : -1) << std::endl;

                if (bits.isObject()) {
                    ObjectHeader* bitsHdr = bits.asObjectPtr();
                    std::cout << "Bitmap format: " << static_cast<int>(bitsHdr->format())
                              << " byteSize: " << bitsHdr->byteSize() << std::endl;
                    if (bitsHdr->format() == pharo::ObjectFormat::Indexable32 ||
                        bitsHdr->format() == pharo::ObjectFormat::Indexable64) {
                        size_t byteCount = bitsHdr->byteSize();
                        size_t pixels = byteCount / 4;
                        std::cout << "Filling display with gradient (" << pixels << " pixels)..." << std::endl;
                        uint32_t* pixelData = reinterpret_cast<uint32_t*>(bitsHdr->bytes());
                        for (size_t i = 0; i < pixels; i++) {
                            int x = i % 1024;
                            int y = i / 1024;
                            uint8_t r = static_cast<uint8_t>((x * 255) / 1024);
                            uint8_t g = static_cast<uint8_t>((y * 255) / 768);
                            uint8_t b = 128;
                            pixelData[i] = 0xFF000000 | (r << 16) | (g << 8) | b;
                        }
                        std::cout << "Wrote gradient to display bitmap" << std::endl;
                    }
                }
            }
        }

        // Delay heartbeat start - start it after 1.6M steps to avoid
        // timer preemption corrupting startup process state
        std::cout << "Heartbeat will start after startup completes..." << std::endl;
        bool heartbeatStarted = false;

        // Force a GC cycle before tests to verify compactor works.
        // Skip in bench mode — GC invalidates raw pointers set up by
        // executeFromContext for the benchmark context.
        if (!benchMode) {
            std::cout << "\n=== Forced GC Test ===" << std::endl;
            size_t usedBefore = (memory.oldSpaceFree() - memory.oldSpaceStart());
            size_t freeBefore = memory.freeOldSpaceBytes();
            std::cout << "Before GC: used=" << (usedBefore / (1024*1024)) << "MB free=" << (freeBefore / (1024*1024)) << "MB" << std::endl;

            // PHARO_GC_REPEAT=N runs the forced collection N times, walking the
            // heap after each.  Compaction is not idempotent — run 2 starts from
            // a differently laid out heap — so repeating is what catches damage
            // that only appears once objects have already moved.  Pair it with
            // PHARO_NEWSPACE_MB=1 to force the multi-pass path: the compactor's
            // scratch is carved out of new space, so shrinking new space is what
            // makes one pass insufficient on a real image.
            //
            // The integrity walk runs only when repeating, so a normal run pays
            // nothing for it and its [HEAPCHECK] lines stay out of the way of
            // the batch runners that parse this output.
            int gcRepeat = GET_DEBUG_INT(PHARO_GC_REPEAT);
            if (gcRepeat < 1) gcRepeat = 1;

            GCResult gcResult{};
            for (int gcRun = 1; gcRun <= gcRepeat; ++gcRun) {
                gcResult = memory.fullGC();
                if (gcRepeat > 1) {
                    std::cout << "GC run " << gcRun << "/" << gcRepeat
                              << ": moved=" << gcResult.objectsMoved
                              << " passes=" << gcResult.compactPasses
                              << " " << gcResult.milliseconds << "ms" << std::endl;
                    std::cout.flush();
                    if (!memory.checkHeapIntegrity("after forced GC")) {
                        std::cerr << "ERROR: full GC run " << gcRun
                                  << " left the heap invalid" << std::endl;
                        // Unlike this file's other `return 1`s, this one is
                        // past initialization, so it skips the xtcbShutdown /
                        // tffiWorkerShutdownAll / socketPluginShutdown tail.
                        // Safe here: the heartbeat thread has not started yet,
                        // no TFFI worker exists and the socket plugin is
                        // unused at this point, so nothing is left to hang.
                        return 1;
                    }
                }
            }

            size_t usedAfter = (memory.oldSpaceFree() - memory.oldSpaceStart());
            size_t freeAfter = memory.freeOldSpaceBytes();
            std::cout << "After GC: used=" << (usedAfter / (1024*1024)) << "MB free=" << (freeAfter / (1024*1024)) << "MB" << std::endl;
            std::cout << "Freed: " << ((freeAfter > freeBefore) ? (freeAfter - freeBefore) / 1024 : 0) << "KB" << std::endl;
            std::cout << "GC reclaimed: " << gcResult.bytesReclaimed << " bytes, moved: " << gcResult.objectsMoved << " objects, took: " << gcResult.milliseconds << "ms" << std::endl;
            std::cout << "Compaction passes: " << gcResult.compactPasses << std::endl;
        }


        // Run bytecode steps for testing
        std::cout << "\n=== Execution Test ===" << std::endl;
        auto execStart = std::chrono::steady_clock::now();
        // Use long execution for any command-line mode, short for GUI-only.
        // PHARO_MAX_STEPS overrides — the optimized build burns the 60G
        // default in ~4-5 min of busy-idle, which silently kills SUnit
        // suite runs (the runner produces output only near batch end).
        long long totalSteps = 60000000000LL;
        if (const char* ms = GET_DEBUG_STR(PHARO_MAX_STEPS)) {
            long long v = strtoll(ms, nullptr, 10);
            if (v > 0) totalSteps = v;
        }
        std::cout << "Running up to " << totalSteps << " bytecode steps..." << std::endl;
        if (!imageArgs.empty()) {
            std::cout << "Image args:";
            for (const auto& a : imageArgs) std::cout << " " << a;
            std::cout << std::endl;
        }
        long long activeSteps = 0;
        long long consecutiveIdle = 0;
        auto idleStartTime = std::chrono::steady_clock::now();
        bool clickInjected = false;

        // Start heartbeat immediately. The deferred timer semaphore signal
        // (fires at ~5M steps) prevents MorphicRenderLoop from monopolizing
        // startup, and aging-based preemption in the yield handler ensures
        // lower-priority processes get CPU time even when high-priority
        // processes (like FFI struct compilation at pri-79) run for minutes.
        // Skip in bench mode — heartbeat causes process switches that preempt benchFib.
        if (!heartbeatStarted && !benchMode && !GET_DEBUG_BOOL(PHARO_NO_HEARTBEAT)) {
            interpreter.startHeartbeat();
            heartbeatStarted = true;
        }

        // Monitoring thread: progress, stall detection, click injection.
        // Runs alongside interpret() which handles the fast bytecode loop.
        std::atomic<bool> monitorDone{false};
        // The monitor ticks once a second; monitorCv wakes it at exit, so the
        // join below does not wait out the rest of a 1 s sleep (it was up to
        // half of an eval run's wall time).
        std::mutex monitorMx;
        std::condition_variable monitorCv;
        std::thread monitor([&]() {
            auto startTime = std::chrono::steady_clock::now();
            bool clickInjected = false;
            long long lastSteps = 0;
            int stuckSeconds = 0;

            while (!monitorDone.load(std::memory_order_relaxed)) {
                {
                    std::unique_lock<std::mutex> lk(monitorMx);
                    monitorCv.wait_for(lk, std::chrono::seconds(1), [&] {
                        return monitorDone.load(std::memory_order_relaxed); });
                }
                if (monitorDone.load(std::memory_order_relaxed)) break;

                long long steps = g_watchdogSteps.load(std::memory_order_relaxed);
                auto elapsed = std::chrono::duration_cast<std::chrono::seconds>(
                    std::chrono::steady_clock::now() - startTime).count();

                // Progress report every ~10s
                if (elapsed % 10 == 0 && elapsed > 0) {
                    std::cout << "[PROGRESS] " << elapsed << "s: ~" << steps << " steps" << std::endl;
                    // Step-rate collapse (e.g. the post-suite exitSuccess
                    // wedge idles at ~800 steps/s): ask the VM thread to
                    // print its active process/method at its next periodic
                    // check.  lastSteps updates every 1s tick, so this is a
                    // per-second delta; healthy eval runs execute millions of
                    // steps/s.  Gated to eval/test runs — an idle interactive
                    // GUI image legitimately runs slow.
                    long long deltaPerSec = steps - lastSteps;
                    if (!imageArgs.empty() && elapsed >= 30 &&
                        deltaPerSec > 0 && deltaPerSec < 5000) {
                        interpreter.requestStateDump();
                    }
                }

                // Click injection after ~5s of execution (skip when headless:
                // the World-Menu morph creates render-loop churn that starves
                // the SUnit runner / wedges the scheduler).  Also skipped for
                // PHARO_INTERACTIVE=1: that run asks for the session stock Cog
                // gives, not a GUI demo, and the injected click opens the World
                // menu in the middle of a test (it took the keyboard and mouse
                // focus from SimulateMouseTest>>testSimulateClick).
                if (!clickInjected && elapsed >= 5 && imageArgs.empty() && !headlessMode
                    && !GET_DEBUG_BOOL(PHARO_INTERACTIVE)) {
                    std::cout << "\n=== Injecting Right-Click (World Menu) ===" << std::endl;
                    injectMouseClick(50, 300, 2);
                    clickInjected = true;
                }

                // Stall detection: if steps haven't advanced in 300s
                if (steps == lastSteps) {
                    stuckSeconds++;
                    if (stuckSeconds > 300) {
                        std::cout << "[STALL] VM stuck for " << stuckSeconds << "s, stopping." << std::endl;
                        interpreter.stop();
                        break;
                    }
                } else {
                    stuckSeconds = 0;
                }
                lastSteps = steps;

                // Check for test completion
                if (testMode) {
                    FILE* rf = fopen(sunitStatePath("test_results.txt").c_str(), "r");
                    if (rf) {
                        char buf[256];
                        bool complete = false;
                        while (fgets(buf, sizeof(buf), rf)) {
                            if (strstr(buf, "ALL TESTS COMPLETE")) {
                                complete = true;
                                break;
                            }
                        }
                        fclose(rf);
                        if (complete) {
                            std::cout << "[TEST] Results file complete! Stopping." << std::endl;
                            interpreter.stop();
                            break;
                        }
                    }
                }
            }
        });

        // Run the fast interpreter loop (blocks until VM stops)
        interpreter.interpret();
        if (GET_DEBUG_BOOL(PHARO_TRACE_EXIT)) {
            fprintf(stderr, "[EXIT-TRACE] interpret() returned\n");
        }

        {
            std::lock_guard<std::mutex> lk(monitorMx);
            monitorDone.store(true, std::memory_order_relaxed);
        }
        monitorCv.notify_all();
        if (monitor.joinable()) monitor.join();
        if (GET_DEBUG_BOOL(PHARO_TRACE_EXIT)) {
            fprintf(stderr, "[EXIT-TRACE] monitor joined\n");
        }

        activeSteps = g_watchdogSteps.load(std::memory_order_relaxed);

        pharo::eventRingDump();
        std::cout << "\n=== Execution Summary ===" << std::endl;
        std::cout << "Active bytecode steps: " << activeSteps << std::endl;
        interpreter.dumpJITStats();
        if (GET_DEBUG_BOOL(PHARO_TRACE_EXIT)) {
            fprintf(stderr, "[EXIT-TRACE] dumpJITStats done\n");
        }
        if (pharo::g_checkpoints)
            fprintf(stderr, "[DEPTH0] bytecode checkpoints at frame depth 0: %llu of %llu\n",
                    (unsigned long long)pharo::g_checkpointsAtDepth0,
                    (unsigned long long)pharo::g_checkpoints);
        {
            // Widow-site tallies (docs/vm-compat-bugs.md #28).  One line, only
            // when something actually widowed, so it costs a branch at exit.
            using pharo::g_contextsWidowedOnReturn;
            if (g_contextsWidowedOnReturn[0] || g_contextsWidowedOnReturn[1]
                    || g_contextsWidowedOnReturn[2] || g_contextsWidowedOnReturn[3])
                fprintf(stderr, "[WIDOW] contexts widowed on return: "
                        "returnValue=%llu popFrameForJIT=%llu ctx-return=%llu "
                        "jit-resume=%llu jit-resume-mismatch=%llu "
                        "owner-mismatch=%llu/%llu dead-reuse=%llu "
                        "fd0-mismatch=%llu/%llu/%llu/%llu\n",
                        (unsigned long long)g_contextsWidowedOnReturn[0],
                        (unsigned long long)g_contextsWidowedOnReturn[1],
                        (unsigned long long)g_contextsWidowedOnReturn[2],
                        (unsigned long long)g_contextsWidowedOnReturn[3],
                        (unsigned long long)g_contextsWidowedOnReturn[4],
                        (unsigned long long)pharo::g_widowOwnerMismatch[0],
                        (unsigned long long)pharo::g_widowOwnerMismatch[1],
                        (unsigned long long)pharo::g_deadContextReuse,
                        (unsigned long long)pharo::g_fd0WidowMismatch[0],
                        (unsigned long long)pharo::g_fd0WidowMismatch[1],
                        (unsigned long long)pharo::g_fd0WidowMismatch[2],
                        (unsigned long long)pharo::g_fd0WidowMismatch[3]);
        }

        // In test mode, print results file if it exists
        if (testMode) {
            FILE* rf = fopen(sunitStatePath("test_results.txt").c_str(), "r");
            if (rf) {
                std::cout << "\n=== SUnit Test Results ===" << std::endl;
                char line[256];
                while (fgets(line, sizeof(line), rf)) {
                    std::cout << line;
                }
                fclose(rf);
                std::cout << "=========================" << std::endl;
            } else {
                std::cout << "\n[TEST] No results file at " << sunitStatePath("test_results.txt") << std::endl;
                std::cout << "The image may not have completed test execution." << std::endl;
            }
        }

        // Check if Display form bits were modified
        {
            Oop display = interpreter.displayForm();
            if (display.isObject() && display.rawBits() > 0x10000) {
                Oop bits = memory.fetchPointer(0, display);
                if (bits.isObject() && bits.rawBits() > 0x10000) {
                    ObjectHeader* bitsHdr = bits.asObjectPtr();
                    uint32_t* pixels = (uint32_t*)bitsHdr->bytes();
                    size_t pixelCount = bitsHdr->byteSize() / 4;
                    // Sample some pixels to check if display was updated
                    std::cout << "\n=== Display Check ===" << std::endl;
                    std::cout << "Pixel count: " << pixelCount << std::endl;
                    // Check first row, middle, and bottom
                    if (pixelCount > 1024*384) {
                        std::cout << "pixel[0,0]   = 0x" << std::hex << pixels[0] << std::dec << std::endl;
                        std::cout << "pixel[512,0] = 0x" << std::hex << pixels[512] << std::dec << std::endl;
                        std::cout << "pixel[0,384] = 0x" << std::hex << pixels[1024*384] << std::dec << std::endl;
                        std::cout << "pixel[512,384]= 0x" << std::hex << pixels[1024*384+512] << std::dec << std::endl;
                    }
                    // Count non-gradient pixels (gradient was R=x%256, G=y%256, B=128)
                    int modified = 0;
                    for (size_t i = 0; i < pixelCount && i < 100; i++) {
                        int x = i % 1024;
                        int y = i / 1024;
                        uint32_t expected = 0xFF000000 | ((x & 0xFF) << 16) | ((y & 0xFF) << 8) | 128;
                        if (pixels[i] != expected) modified++;
                    }
                    std::cout << "First 100 pixels: " << modified << " modified from gradient" << std::endl;
                }
            }
        }

        // Stop the heartbeat thread
        std::cout << "Stopping heartbeat thread..." << std::endl;
        interpreter.stopHeartbeat();
    } else {
        std::cout << "Interpreter initialization failed (may need process setup)" << std::endl;
    }

    // Print display surface stats
    if (gTestSurface) {
        gTestSurface->printStats();
        delete gTestSurface;
        gTestSurface = nullptr;
        gDisplaySurface = nullptr;
    }

    // Clean up eval startup.st if we wrote one.
    //
    // The script deletes itself as its first statement, so by now it is
    // normally gone already.  If it is STILL on disk, StartupPreferencesLoader
    // never ran it and the eval silently did nothing — the exact shape that
    // made 152 of 223 custom-VM runs in the 2026-08-11 arm package sweep
    // report no result at all (N workers sharing one working directory, each
    // clobbering the others' startup.st).  Say so instead of exiting 0 in
    // silence.
    int exitCode = 0;
    if (!startupStPath.empty()) {
        if (std::ifstream leftover{startupStPath}) {
            leftover.close();
            std::cerr << "ERROR: eval never ran — " << startupStPath
                      << " was still on disk at exit, so Pharo's "
                         "StartupPreferencesLoader did not execute it. "
                         "Another process running from this same working "
                         "directory most likely overwrote or removed it; give "
                         "each concurrent run its own directory." << std::endl;
            exitCode = 70;
        }
        std::remove(startupStPath.c_str());
    }

    // An eval that never reached a quit primitive did not finish.  The command's
    // process can be killed outright -- a doesNotUnderstand in a forked Metacello
    // load terminates it with no exception reaching the top level -- and the VM
    // then runs out of runnable processes and falls through to here.  Reporting 0
    // for that is what let `XMLParser  load rc=0  54s  image=52MB DID-NOT-PERSIST`
    // be recorded as a successful load: every consumer downstream, this repo's own
    // package harness included, reads rc=0 as success.  Fail loudly instead.
    if (evalMode && !interpreter.evalReachedQuit()) {
        std::cerr << "ERROR: eval did not complete — the VM stopped without any "
                     "quit primitive being taken, so the expression never reached "
                     "its exitSuccess. The command's process was most likely "
                     "terminated (a doesNotUnderstand in a forked process does "
                     "this silently). Exit status is non-zero so callers do not "
                     "record this as a successful run." << std::endl;
        if (exitCode == 0) exitCode = 71;
    }

    // The status the image gave to its quit primitive (`Smalltalk exitFailure`
    // is quit: 1) is the process exit status, as on the stock VM.  The guards
    // above stay: they report a run that never quit.
    if (exitCode == 0) exitCode = interpreter.quitExitStatus();

    if (GET_DEBUG_BOOL(PHARO_TRACE_EXIT)) {
        fprintf(stderr, "[EXIT-TRACE] main returning %d\n", exitCode);
    }
    pharo_dumpPrimSeq();
    std::cout << "\n=== Test Complete ===" << std::endl;
    // Dump profile BEFORE Interpreter destructor runs (atexit's too
    // late — memory is torn down by then, selectorOf crashes).
    pharo::Profiler::dump();
    // Orderly thread shutdown BEFORE static destructors run: leaked TFFI
    // worker threads (image never sent #release) and the detached socket
    // I/O thread otherwise race the teardown of the very globals they use
    // — the post-"Test Complete" exit-139 segfault (2026-07-03, run #7).
    // Detached DNS lookup threads write into Interpreter members, so drain
    // them (bounded) too.  Parked TestLibrary callback threads can't be
    // joined; the xtcb statics they touch are immortal instead (see
    // Primitives.cpp xtcb namespace).
    // Each shutdown step is traced separately.  A full-suite run was observed
    // 2026-08-15 writing BATCH COMPLETE and "=== Test Complete ===", printing
    // every EXIT-TRACE line, then sitting at ~0% CPU indefinitely -- but the
    // single "main returning 0" trace fires BEFORE this sequence, so it could
    // not say WHICH of these five calls was blocking.  Name them individually.
#define PHARO_EXIT_STEP(name) \
    do { if (GET_DEBUG_BOOL(PHARO_TRACE_EXIT)) { \
             fprintf(stderr, "[EXIT-TRACE] -> %s\n", name); fflush(stderr); } } while (0)

    PHARO_EXIT_STEP("pharo_dnsLookupDrain");
    pharo_dnsLookupDrain(2000);
    // Unpark workers blocked on forwarded callbacks BEFORE joining them —
    // otherwise the join below serializes exit behind their 120s
    // last-resort timeouts (abandoned invocations after test errors).
    PHARO_EXIT_STEP("pharo_xtcbShutdown");
    pharo_xtcbShutdown();
    PHARO_EXIT_STEP("pharo_tffiWorkerShutdownAll");
    pharo_tffiWorkerShutdownAll();
    PHARO_EXIT_STEP("socketPluginShutdown");
    socketPluginShutdown();
    if (GET_DEBUG_BOOL(PHARO_PIN_STATS)) {
        fprintf(stderr, "[PIN-STATS] primitivePin calls=%zu newlyPinned=%zu "
                        "relocatedLow=%zu skip[notObj=%zu young=%zu pinned=%zu noChunk=%zu notLower=%zu]\n",
                g_pinCalls, g_pinNewlyPinned, g_pinRelocated,
                g_pinSkipNotObj, g_pinSkipYoung, g_pinSkipPinned,
                g_pinSkipNoChunk, g_pinSkipNotLower);
        fprintf(stderr, "[PIN-STATS] tenuredLow=%zu\n", g_pinTenuredLow);
    }

    PHARO_EXIT_STEP("all shutdown steps complete");
    return exitCode;
}
