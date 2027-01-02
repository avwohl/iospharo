/*
 * Interpreter.hpp - Bytecode Interpreter for Pharo VM
 *
 * This class implements the Smalltalk bytecode interpreter for Sista V1.
 *
 * EXECUTION MODEL:
 *
 *   The interpreter maintains execution state:
 *   - instructionPointer: Current bytecode position
 *   - stackPointer: Top of operand stack
 *   - framePointer: Current stack frame
 *   - method: Currently executing CompiledMethod
 *   - receiver: Current 'self'
 *
 *   Stack frames contain:
 *   - Saved frame pointer
 *   - Saved instruction pointer
 *   - Method
 *   - Receiver
 *   - Arguments
 *   - Temporaries
 *   - Operand stack
 *
 * SISTA V1 BYTECODES (256 bytecodes):
 *   See docs/SistaV1-Bytecode-Spec.md for the full spec.
 *
 *   0-15:    Push receiver variable 0-15
 *   16-31:   Push literal variable 0-15
 *   32-63:   Push literal constant 0-31
 *   64-75:   Push temp 0-11
 *   76-82:   Push special (receiver, true, false, nil, 0, 1, thisContext)
 *   83:      Dup top
 *   84-87:   Unused
 *   88-91:   Return (receiver, true, false, nil)
 *   92:      Return top
 *   93-95:   Unused
 *   96-111:  Send arithmetic selector 0-15
 *   112-127: Send special selector 16-31
 *   128-143: Send literal sel 0-15 with 0 args
 *   144-159: Send literal sel 0-15 with 1 arg
 *   160-175: Send literal sel 0-15 with 2 args
 *   176-183: Short unconditional jump
 *   184-191: Short jump if true
 *   192-199: Short jump if false
 *   200-207: Pop and store receiver variable 0-7
 *   208-215: Pop and store temp 0-7
 *   216:     Pop top
 *   217-223: Unused
 *   224+:    2-byte and 3-byte extended bytecodes (E0-FF)
 *
 * METHOD CACHE:
 *
 *   A hash table caching (selector, class) -> method lookups.
 *   Dramatically speeds up message sends.
 */

#ifndef PHARO_INTERPRETER_HPP
#define PHARO_INTERPRETER_HPP

#include "DebugSettings.hpp"
#include "DebugVars.hpp"
#include "ShadowSlots.hpp"
#include "jit/J2JSaveLayout.h"
#include "ObjectMemory.hpp"
#include "ImageLoader.hpp"
#include "../platform/EventQueue.hpp"
#include "WorldRenderer.hpp"
#if PHARO_JIT_ENABLED
#include "jit/JITRuntime.hpp"
#include "jit/sista/SistaIR.hpp"
#endif
#include <array>
#include <atomic>
#include <chrono>
#include <dlfcn.h>
#ifndef _WIN32
#include <execinfo.h>   // Windows: win_compat.h declares backtrace()
#endif
#include <csetjmp>
#include "../platform/win_compat.h"  // sigjmp_buf/backtrace shims on Windows (no-op elsewhere)
#include <cstdint>
#include <cstdio>
#include <functional>
#include <map>
#include <memory>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <thread>
#include <condition_variable>
#include <deque>
#include <vector>

// Forward declaration for FFI callback support (defined in vmCallback.h)
struct _VMCallbackContext;
typedef struct _VMCallbackContext VMCallbackContext;

// Forward declaration for friend access from j2j_call.
// Only meaningful when JIT is compiled in (iOS builds have JIT off).
#if PHARO_JIT_ENABLED
extern "C" void jit_rt_j2j_call(pharo::jit::JITState* state);
#endif

namespace pharo {

// PHARO_EVENT_RING=<path> (diag builds): an in-memory record of timer arms
// and fires, semaphore signals and waits, and process switches, written to
// <path> at exit.  Recording costs a few stores, so a timing bug that any
// printing hides can still be caught (the ProcessSpecificTest lost Delay).
// Objects are named by identity hash: a scavenge moves them.
struct EventRec { uint64_t t; uint64_t a; uint64_t b; uint32_t kind; uint32_t c; };
constexpr uint64_t kEventRingSize = 1ull << 22;
extern EventRec* g_eventRing;
extern uint64_t g_eventN;
extern std::string (*g_eventResolveMethod)(uint64_t methodBits);
void eventRingDump();
inline void eventRec(char kind, uint64_t a, uint64_t b, uint32_t c) {
    if (__builtin_expect(g_eventRing != nullptr, 0)) {
        EventRec& r = g_eventRing[g_eventN++ & (kEventRingSize - 1)];
#ifdef __APPLE__
        r.t = clock_gettime_nsec_np(CLOCK_UPTIME_RAW) / 1000;
#else
        r.t = (uint64_t)std::chrono::duration_cast<std::chrono::microseconds>(
            std::chrono::steady_clock::now().time_since_epoch()).count();
#endif
        r.a = a; r.b = b; r.kind = (uint32_t)kind; r.c = c;
    }
}


// Widow-site tallies for docs/vm-compat-bugs.md #28: how many materialized
// Contexts each RETURN path marked dead.  [0] popFrame, [1] popFrameForJIT,
// [2] the fd==0 context-return path.
extern uint64_t g_contextsWidowedOnReturn[5];
extern uint64_t g_widowOwnerMismatch[2];
extern uint64_t g_deadContextReuse;
extern uint64_t g_checkpoints;           // bytecode checkpoints taken (interpret())
extern uint64_t g_checkpointsAtDepth0;   // ... of which at frame depth 0 (context mode)
extern uint64_t g_fd0WidowMismatch[4];

// Cascade-hunt ring (2026-07-05, temporary diagnostic): last 32 prim-111
// (class-of) results so the DNU cascade dump can attribute a corpse class
// to the receiver it was fetched for.
struct Prim111Entry { uint64_t rcvr, cls, methodSel, seq; };
extern Prim111Entry g_prim111Ring[256];
extern uint64_t g_prim111Seq;


/// Thrown from primitiveCallbackReturn (and equivalent paths) when a
/// Smalltalk-side FFI callback handler has finished and we need control
/// to return to the libffi closure trampoline (`callbackClosureHandler`
/// in Primitives.cpp).  Replaces a former `siglongjmp(vmcc->trampoline)`
/// pair: with the exception, every C++ destructor between the throw and
/// the catch runs (including asmjit's `ProtectJitReadWriteScope` if any
/// is active), so MAP_JIT W^X mode is restored correctly on its own
/// instead of leaking into the post-callback execution.
///
/// libffi frames on macOS arm64 carry `__compact_unwind` so the
/// exception traverses them safely.
struct CallbackComplete {
    // true when thrown by the callback TIMEOUT path: Smalltalk never wrote
    // the return value, so the handler must ZERO the C return buffer instead
    // of handing the caller uninitialized memory (silent-cap audit 2026-07-03).
    bool timedOut = false;
};

/// Maximum stack depth.
///
/// Sized against the frame limit the VM actually enforces, not against
/// MaxFrameDepth: the limit is StackOverflowLimit (56000) in whole process depth,
/// rising to 56000 + StackOverflowSignalHeadroom = 64192 only while a
/// stack-overflow signal is being raised. Size against the larger number:
/// 2097152 / 64192 = 32.7 value-stack slots per frame (37.4 against the 56000
/// soft limit).
///
/// The ratio is the whole point. Exhausting the VALUE stack calls stopVM() and
/// kills the entire VM (see push(), below); exhausting FRAMES raises a proper
/// Smalltalk stack-overflow signal and at worst ends one process. So the frame
/// limit must be the one that trips first. This was 131072 — 2.0 slots per
/// frame against the effective limit — under a comment claiming it was "large
/// enough for MaxFrameDepth frames", which was false by a factor of ~16. At
/// that size the value stack was the binding constraint for every method with
/// more than a temp or two, and it is how the JIT came to write past the end of
/// stack_ into the members after it (docs/vm-compat-bugs.md #3).
///
/// Cost is not free and is worth knowing: Oop has a user-provided default
/// constructor, so stack_ is value-initialised and the whole array is zeroed at
/// construction. Resident 1.0 MiB -> 16.0 MiB, sizeof(Interpreter) ~9.5 MB ->
/// ~25 MB, plus a one-time ~16 MB memset per VM start. Both construction sites
/// are heap allocations (test_load_image.cpp, PlatformBridge.cpp), so there is
/// no thread-stack exposure. No loop is O(MaxStackDepth) -- every stack walk is
/// bounded by stackPointer_ -- but stack_ is a MEMBER, so every member declared
/// after it shifts by +15.7 MB, and one of those offsets is baked into JIT
/// codegen: closureFieldOffset() (Interpreter.cpp) feeds an LDR displacement in
/// AsmjitT1.cpp. That offset is already ~1.05 MB, already far outside AArch64
/// LDR imm12 (32760), and asmjit rejects rather than materialises an
/// out-of-range displacement -- so that path is already broken and is gated off
/// (PHARO_T1_RESUME_INTERNAL_J2J, "EXPERIMENT (v2, still corrupts)"). This
/// change moves it 16x further out. Anyone re-enabling that knob must first
/// give emitClosurePush an offset-materialising sequence. Measured baseline:
/// maximum resident for `eval "42"` is 282 MB, so +15.7 MB is +5.6%.
/// The one knob that scales with it is
/// PHARO_TRACE_STACK_ORIGIN, whose two parallel vectors resize to stack_.size()
/// at 16 bytes/slot (~32 MiB); it prints its own MB figure and is off by
/// default.
constexpr size_t MaxStackDepth = 2097152;

/// Method cache size (must be power of 2)
constexpr size_t MethodCacheSize = 16384;


// ===== PROCESS/SCHEDULER OBJECT SLOT INDICES =====

/// Process object slots
constexpr int ProcessNextLinkIndex = 0;         // nextLink (for LinkedList chain)
constexpr int ProcessSuspendedContextIndex = 1; // suspendedContext
constexpr int ProcessPriorityIndex = 2;         // priority (SmallInteger 1-80)
constexpr int ProcessMyListIndex = 3;           // myList (the list process is in)
/// Pharo 14 only: Process>>shouldOverflow, inserted before errorHandler
/// (Cog: StackInterpreter ProcessShouldOverflowIndex).  Pharo 13 has
/// errorHandler here, which is never the true object.
constexpr int ProcessShouldOverflowIndex = 9;

/// ProcessScheduler slots
constexpr int SchedulerProcessListsIndex = 0;   // quiescentProcessLists
constexpr int SchedulerActiveProcessIndex = 1;  // activeProcess

/// LinkedList/Semaphore slots
constexpr int LinkedListFirstLinkIndex = 0;     // firstLink
constexpr int LinkedListLastLinkIndex = 1;      // lastLink
constexpr int SemaphoreExcessSignalsIndex = 2;  // excessSignals (Semaphore only)

/// Primitive function result
enum class PrimitiveResult {
    Success,    // Primitive completed, result on stack
    Failure,    // Primitive failed, execute method body
    Error,      // Fatal error, stop execution
};

/// Detailed execution result (for debugging/tracing)
enum class ExecuteResult {
    Active,             // Executed a bytecode
    Idle,               // No active process
    PrimitiveExecuted,  // Executed a primitive
    MessageSent,        // Sent a message
    Error,              // Execution error
};

/// Forward declaration
class Interpreter;

/// Primitive function signature
using PrimitiveFunc = PrimitiveResult (Interpreter::*)(int argCount);

/// Method cache entry
struct MethodCacheEntry {
    Oop selector;
    Oop classOop;
    Oop method;
    PrimitiveFunc primitive;  // Cached primitive (if any)
    int primitiveIndex;       // Primitive number (0 = none)
    int16_t accessorIndex;    // >=0: getter (pushRecvVar N + returnTop)
                              // -1: not a trivial method
    int16_t setterIndex;      // >=0: setter (popStoreRecvVar N + returnSelf)
    bool returnsSelf;         // true: method is just returnReceiver (yourself)
    int8_t  evenOddKind;      // 0=even, 1=odd, -1=not trivial-evenOdd
    int8_t  returnsLiteralKind; // 1=nil, 2=true, 3=false, 4=SmI 0,
                              // 5=SmI 1, 6=SmI -1, 7=SmI 2; 0=not literal
    bool trivialShape;        // any of the five shortcuts above applies (cacheMethod)
    bool jitCounted;          // JITRuntime::entryCountMatters(method) (cacheMethod)
    uint32_t megaEpoch;       // jit::g_jitStateEpoch when this entry last filled
                              // the JIT mega cache; 0 = not yet (sendSelector)
};

/// Well-known selectors (cached for performance)
struct WellKnownSelectors {
    Oop doesNotUnderstand;
    Oop cannotInterpret;   // cannotInterpret: — nil-methodDict proxy protocol
    Oop mustBeBoolean;
    Oop cannotReturn;
    Oop aboutToReturn;
    Oop returnThrough;   // return:through: — image-protocol NLR unwind, sent to the C++-resolved home ctx
    Oop resumeThrough;   // resume:through: — third step of the image unwind protocol
    Oop add;           // +
    Oop subtract;      // -
    Oop lessThan;      // <
    Oop greaterThan;   // >
    Oop lessEqual;     // <=
    Oop greaterEqual;  // >=
    Oop equal;         // =
    Oop notEqual;      // ~=
    Oop multiply;      // *
    Oop divide;        // /
};

class Interpreter {
    // Allow j2j_call to access private interpreter state directly.
    // Only needed when JIT is compiled in.
#if PHARO_JIT_ENABLED
    friend void ::jit_rt_j2j_call(::pharo::jit::JITState* state);
#endif
public:
    explicit Interpreter(ObjectMemory& memory);
#if PHARO_JIT_ENABLED
    ~Interpreter();
#endif

    /// Initialize the interpreter with a loaded image
    bool initialize();

    /// Run the interpreter main loop
    void interpret();
    void stopVM(const char* reason);
    void dumpProcessQueues();

    /// Innermost frames of the ACTIVE process, selectors only.  The heap
    /// census says WHAT filled the heap; this says WHO.  Called from the
    /// old-space-exhaustion FATAL, where a class histogram on its own
    /// ("2.6M Contexts, 517K Errors") has twice failed to name the loop
    /// that made them.
    void dumpSendChain(const char* why, size_t maxFrames = 60);

    /// Rate-limit repeated cannotReturn: sends from ONE process, terminating
    /// it when the image's error handling demonstrably is not.  Returns true
    /// if the process was terminated (the caller must return immediately and
    /// NOT send cannotReturn:).
    bool cannotReturnStormGuard(const char* site);
    void dumpTimerWedgeState();  // one-shot at first [TIMER-NOT-REARMED]; see timer-scheduler-wedge
    // Pin every JIT method live in ANY process's Smalltalk stack (incl. SUSPENDED
    // processes like the Delay timer runner), so CodeZone LRU eviction can't free
    // a method a suspended process will resume into. Called during evictLRU.
    void pinLiveJITMethodsAcrossProcesses();
    bool reportStalledProcess();  // detection only; always returns false
    void traceExtentBytecode(uint8_t bc);  // PHARO_TRACE_EXTENT_SEL per-bytecode trace
    /// Verify the two inline-array overrun canaries; reports once each.
    void checkArrayCanaries(const char* where);
    void armDepthOracle(Oop method);       // PHARO_DEPTH_ORACLE: (re)point at a method
    void depthOracleCheck();               // PHARO_DEPTH_ORACLE: per-bytecode depth check
    void dumpCurrentMethod();
    void dumpJITStats();

    /// Execute a single bytecode (for debugging)
    bool step();

    /// Execute a single bytecode with detailed result
    ExecuteResult stepDetailed();

    /// Stop on the interpreter thread.
    void stop() { running_ = false; }
    /// Request shutdown from the host. A context switch can set running_
    /// back to true, so leave the request pending until the VM exits.
    void requestStop() {
        stopRequested_.store(true, std::memory_order_release);
        forceYield_.store(true, std::memory_order_release);
    }
    void triggerTestRunner() { pendingTestRun_.store(true, std::memory_order_release); }
    bool isRunning() const { return running_; }

    /// Start/stop the heartbeat thread (must be called from main thread)
    void startHeartbeat();
    void stopHeartbeat();

    /// Get current millisecond clock (30-bit wrapping counter since VM start)
    /// This is the time base for primitiveMillisecondClock and timer comparisons
    int64_t ioMSecs() const {
        auto now = std::chrono::steady_clock::now();
        auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(
            now - vmStartTime_).count();
        return ms & 0x3FFFFFFF;  // 30 bits, wraps every ~12 days
    }

    /// Get the object memory
    ObjectMemory& memory() { return memory_; }

    // ===== GC SUPPORT =====

    /// Convert raw IP pointers to offsets before GC (methods may move)
    void prepareForGC();

    /// Convert IP offsets back to pointers after GC (methods may have
    /// moved).  fullGC=false (the per-scavenge wrap) skips the
    /// full-GC-only tail (flushMethodCache + recoverJITAfterGC's IC
    /// flush) — the ip/J2J-pool rebuilds still run.
    void afterGC(bool fullGC = true);

    /// True between prepareForGC and the end of afterGC.  The scavenge
    /// wrap checks this so a scavenge nested inside fullGC (which
    /// already converted ips to offsets) doesn't re-run prepareForGC on
    /// the offset-ized state and destroy the saved offsets.
    bool gcPrepared() const { return gcPrepared_; }

    /// Log current method and bytecode for debugging
    void logCurrentMethod(FILE* out);

    /// Root-visit scope.  StrongOnly skips the VM cache slots — method
    /// cache entries, JITMethod header oops, inline-cache entries, and
    /// JIT count/failed/tier2 map keys — so a fullGC mark doesn't pin
    /// dead classes/methods through pure caches (the ObsoleteTest
    /// one-cycle pin, deferred.md).  The pointer-UPDATE pass after
    /// compaction keeps All so SURVIVING cache entries get their moved
    /// pointers; dead entries must be voided between mark and update by
    /// purgeDeadCacheRoots() or the update pass walks dead oops.
    // Young: a scavenge.  Like All, but the method cache and the JIT tables
    // are skipped unless a young object was stored into them since the last
    // scavenge (g_mcacheMayHoldYoung, g_jitMayHoldYoung; ObjectMemory.hpp).
    enum class RootScope { All, StrongOnly, Young };

    /// Visit every Oop root the interpreter holds.
    /// Visitor signature: void(Oop&) — visitor may update the Oop in-place.
    template<typename Visitor>
    void forEachRoot(Visitor&& visitor, RootScope scope = RootScope::All);

    /// Which root category forEachRoot is currently walking.  Only read by
    /// the PHARO_WATCH_ROOT_CLASS probe inside forEachRoot; the sections
    /// there set it as they go.
    const char* rootTag_ = nullptr;

    /// Optional extra context appended to a [ROOT-WATCH] line, set by the
    /// section that is walking when it can say something more specific than
    /// its category name.  "via operand-stack" only narrows the search to a
    /// few thousand slots; the operand-stack section fills this in with the
    /// owning frame and the slot's offset inside it, which is the datum that
    /// actually names the culprit.  Null for every other section.
    const char* rootDetail_ = nullptr;

    /// PHARO_WATCH_ROOT_CLASS helper: describe which activation owns an
    /// operand-stack slot — "slot 4711/5000 frame#312 #testFoo fp+3" — by
    /// finding the deepest saved frame whose savedFP is at or below it.
    /// Diagnostic only: called once per watched-class hit, never on the
    /// normal root walk.
    void describeOperandSlot(Oop* slot, char* buf, size_t bufSize);

    /// Store a Context's stackp and nil every slot above the new top.
    ///
    /// Spur never has to do this: `numPointerSlotsOf:` traces a MethodContext
    /// only up to `CtxtTempFrameStart + stackp`, so whatever sits above the
    /// stack pointer is invisible to its collector.  Ours traces the whole
    /// slot array on purpose (see ObjectMemory::pointerSlotsOf — a stale
    /// stackp would otherwise make compaction skip live pointers), which turns
    /// that same residue into a GC root.  Contexts are reused across
    /// materializations of one frame, so a re-sync at a shallower depth leaves
    /// the deeper run's operands behind and they keep dead objects alive for a
    /// collection.  Clearing them here restores the invariant our scan assumes.
    void storeContextStackp(Oop context, int stackp, bool tailKnownNil = false);

    /// Raise a Context's stackp so it covers `slots` temps/operands, if it
    /// does not already.  Companion to storeContextStackp for the paths that
    /// write a single slot (temp write-through) rather than re-syncing the
    /// whole activation: the GC traces only up to stackp, so an uncovered
    /// write is invisible to the mark and unpatched by compaction.
    void raiseContextStackpTo(Oop context, int slots);

    /// Free unregistered CallbackInfos whose in-flight window has closed
    /// (no callback frames on the C stack, no pending worker callbacks,
    /// entry >5s old).  Called from the periodic checkpoint; see the
    /// cbgrave namespace in Primitives.cpp for the use-after-free story.
    void drainCallbackGraveyard();

    /// Called by markPhase after the mark fixpoint (mark bits final,
    /// BEFORE compaction planning) when roots were visited StrongOnly:
    /// void every cache slot whose target object died this cycle —
    /// method-cache entries, IC entries, JITMethods (invalidated) whose
    /// CompiledMethod died, and count/failed/tier2 map keys.  Also
    /// rebuilds the JIT method map so no stale key can false-hit a
    /// recycled heap address (sweepGC has no recoverAfterGC pass).
    void purgeDeadCacheRoots();

    /// True when the last native mourn drain made no progress and the queue
    /// has not changed since — see the NO-PROGRESS GUARD in
    /// drainMournQueueNatively.
    bool mournDrainWouldNoOp() const {
        return mournNoProgressSize_ != 0
            && memory_.mournQueueSize() == mournNoProgressSize_;
    }
    size_t mournNoProgressSize_ = 0;

    // pinLiveJITMethodsAcrossProcesses cost counters — see its comment.
    size_t pinScanCalls_ = 0, pinScanObjects_ = 0, pinScanProcesses_ = 0;
    size_t pinScanChains_ = 0, pinScanSteps_ = 0, pinScanFullWalks_ = 0;
    // Process oops found by the last whole-heap walk, and the GC count it was
    // taken at.  Anything allocated since then is in eden and is re-walked.
    std::vector<uint64_t> pinScanProcCache_;
    size_t pinScanProcCacheGC_ = static_cast<size_t>(-1);

    /// Set/get system paths
    void setImageName(const std::string& name) { imageName_ = name; }
    void setVMPath(const std::string& path) { vmPath_ = path; }
    const std::string& imageName() const { return imageName_; }
    const std::string& vmPath() const { return vmPath_; }

    /// Set/get image arguments (passed to image via primitiveGetAttribute index 2+)
    void setImageArguments(const std::vector<std::string>& args) { imageArguments_ = args; }
    /// Path of the startup.st this run generated for `eval` mode, if any.
    /// primitiveQuit consults it: an image resumed from a snapshot taken
    /// mid-eval finishes the PREVIOUS command's script first, and that
    /// script's own `Smalltalk exitSuccess` would kill the VM before the
    /// command-line handler this run queued ever gets the CPU.
    void setEvalStartupScript(const std::string& path) { evalStartupScript_ = path; }
    // False at exit in eval mode means the eval never completed; see
    // evalReachedQuit_.
    bool evalReachedQuit() const { return evalReachedQuit_; }
    // The status the image passed to the quit primitive (`Smalltalk quit: n`,
    // `exitFailure`); 0 when none was passed.  main returns it as the process
    // exit status, as the stock VM does.
    int quitExitStatus() const { return quitExitStatus_; }
    const std::vector<std::string>& imageArguments() const { return imageArguments_; }

    /// Set/get VM parameters (returned by primitiveGetAttribute at negative indices)
    /// In the standard Cog VM, these are flags like --headless passed before the image path.
    /// Index -1 returns vmParameters_[0], index -2 returns vmParameters_[1], etc.
    void setVMParameters(const std::vector<std::string>& params) { vmParameters_ = params; }
    const std::vector<std::string>& vmParameters() const { return vmParameters_; }
    bool isHeadless() const {
        for (const auto& p : vmParameters_) { if (p == "--headless") return true; }
        return false;
    }

    /// Set a callback for relinquishProcessor to call instead of usleep.
    /// This allows the platform to process its native run loop (e.g., CFRunLoop)
    /// while the VM sleeps. The callback receives microseconds to sleep.
    using RelinquishCallback = std::function<void(int microseconds)>;
    void setRelinquishCallback(RelinquishCallback cb) { relinquishCallback_ = std::move(cb); }

    /// Set/get screen dimensions
    void setScreenSize(int width, int height) { screenWidth_ = width; screenHeight_ = height; }
    void setScreenDepth(int depth) { screenDepth_ = depth; }
    int screenWidth() const { return screenWidth_; }
    int screenHeight() const { return screenHeight_; }
    Oop displayForm() const { return displayForm_; }
    void setDisplayForm(Oop form) { displayForm_ = form; }
    void initializeDisplayForm();  // Create and set up display Form
    WorldRenderer& worldRenderer() { return worldRenderer_; }
    void processInputEvents();     // Process pending input events
    void dispatchMouseEventToMorph(int x, int y, int buttons, bool isMouseDown); // Direct mouse dispatch
    void handleMenuBarClick(Oop menuBar, int x, int y, int buttons); // Handle menu bar click
    void handleWorldMenuClick(Oop world, int x, int y); // Handle world menu on right-click
    void executeMenuItemAction(Oop itemMorph); // Execute a dropdown menu item's action
    void processPendingMenuAction(); // Process pending menu item action
    Oop lookupMethodByName(Oop classObj, const char* selectorName); // Find method by name
    void processPendingWorldMenu(); // Execute queued world menu invocation
    void drawClickIndicator(int x, int y, int buttons); // Draw visible click feedback
    void syncDisplayToSurface();   // Copy Display Form to platform surface
    void ensureDisplayForm(int width, int height, int depth);  // Create Form and bind to Display global
    int screenDepth() const { return screenDepth_; }

    /// Get error object from primFailCode_ (looks up PrimErrTable, clones for OS errors)
    Oop getErrorObjectFromPrimFailCode();

    /// Get current execution state
    Oop activeContext() const;
    Oop activeMethod() const { return method_; }
    Oop receiver() const { return receiver_; }

    // ===== STACK ACCESS (for primitives) =====
    // These are inline for performance — called millions of times per second.

    /// Push a value onto the stack.  The fast path is one bounds test and a
    /// store; every diagnostic (corpse trap, corrupt-sp and overflow dumps,
    /// push-origin recording) lives in the cold out-of-line pushSlow().  The
    /// checks used to be inline here, which made push() too large to inline
    /// and put a three-region heap-bounds test on every push: push() was the
    /// hottest frame of an interpreter-only profile (863 of ~6000 samples).
    inline void push(Oop value) {
        if (__builtin_expect(
                stackPointer_ < stack_.data()
                || stackPointer_ >= stack_.data() + MaxStackDepth
                || GET_DEBUG_BOOL(PHARO_CORPSE_PUSH_TRAP)
                || (GET_DEBUG_BOOL(PHARO_TRACE_STACK_ORIGIN) && stackOriginEnabled_), 0)) {
            pushSlow(value);
            return;
        }
        *stackPointer_++ = value;
    }
    /// The original push() with all its checks; see push().
    [[gnu::noinline, gnu::cold]] void pushSlow(Oop value);

    /// Pop a value from the stack
    inline Oop pop() {
        if (__builtin_expect(stackPointer_ <= stackBase_, 0))
            return memory_.nil();
        return *--stackPointer_;
    }

    /// Peek at stack top without popping
    inline Oop stackTop() const {
        if (__builtin_expect(stackPointer_ <= stackBase_, 0))
            return memory_.nil();
        return *(stackPointer_ - 1);
    }

    /// Get stack value at offset from top (0 = top)
    inline Oop stackValue(size_t offset) const {
        if (__builtin_expect(stackPointer_ - offset <= stackBase_, 0))
            return memory_.nil();
        return *(stackPointer_ - 1 - offset);
    }

    /// Write stack value at offset from top (0 = top)
    inline void stackValuePut(size_t offset, Oop value) {
        *(stackPointer_ - 1 - offset) = value;
    }

    /// Pop multiple values
    inline void popN(size_t n) {
        stackPointer_ -= n;
        if (__builtin_expect(stackPointer_ < stackBase_, 0))
            stackPointer_ = stackBase_;
    }

    /// Number of arguments in current activation
    int argumentCount() const { return argCount_; }

    // ===== METHOD ACCESS (for primitives) =====

    /// Get a literal from the current method
    /// Literal `index` of the executing method or block (each CompiledBlock
    /// has its own literal frame, so method_, never homeMethod_).  Inline:
    /// every send fetches its selector here.  Out-of-range and malformed
    /// methods answer nil, as before.
    Oop literal(size_t index) const {
        if (__builtin_expect(method_.isNil() || !method_.isObject(), 0))
            return memory_.nil();
        ObjectHeader* m = method_.asObjectPtr();
        Oop methodHeader = m->slotAt(0);
        if (__builtin_expect(!methodHeader.isSmallInteger()
                || index >= static_cast<size_t>(methodHeader.asSmallInteger() & 0x7FFF), 0))
            return memory_.nil();
        return m->slotAt(index + 1);   // index + 1 <= numLiterals < slotCount
    }

    /// Get the receiver's instance variable
    Oop receiverInstVar(size_t index) const;

    /// Set the receiver's instance variable
    void setReceiverInstVar(size_t index, Oop value);

    // ===== EXTERNAL SEMAPHORE SIGNALING =====

    /// Signal an external semaphore by index (for I/O events, timers, etc.)
    /// Called from outside the interpreter (e.g., event handlers)
    void signalExternalSemaphore(int index);

    /// Check if there are pending external semaphores to signal
    bool hasPendingSignals() const {
        return pendingSignalHead_.load(std::memory_order_acquire)
                   != pendingSignalTail_.load(std::memory_order_acquire)
               || !vmThreadOverflowSignals_.empty();
    }

    /// Process any pending external semaphore signals (called during interpret loop)
    void processPendingSignals();

    /// Check timer semaphore and signal if time has elapsed
    void checkTimerSemaphore();

    /// Signal a semaphore synchronously (wake first waiter or increment excess).
    /// If the woken process has higher priority, preempts the active process.
    void synchronousSignal(Oop semaphore);

    /// Walk all Process instances and signal the Semaphore of any process
    /// blocked in SessionManager>>snapshot:andQuit:.  Called at resume time
    /// and periodically from handleForceYield to break a fork/wait deadlock
    /// that our headless eval path can trigger.  See docs/fixed_priority_workarounds.md.
    void unblockStuckSnapshotCallers();

    /// Signal the finalization semaphore if any mourners were queued during GC.
    void signalFinalizationIfNeeded();
    /// Variant for primitiveWait: non-preempting (puts waiter on ready queue).
    void signalFinalizationIfNeededDeferred();

    /// Check if an object can be made immutable (per Cog VM's canBeImmutable:).
    /// Returns false for contexts, ephemerons, weak objects, semaphores,
    /// the processor scheduler, process lists, linked lists, and processes.
    bool canBeImmutable(Oop oop);

    // ===== PRIMITIVE SUPPORT =====

    /// Set the primitive result (success)
    /// Pop the receiver and arguments, push the result.  Inline: every
    /// primitive that succeeds ends here.
    void primitiveSuccess(Oop result) {
        if (__builtin_expect(traceSpCorrupt_, 0)) primitiveSuccessTrace(result);
        primitiveFailed_ = false;
        popN(argCount_ + 1);
        push(result);
    }
    void primitiveSuccessTrace(Oop result);

    /// Mark primitive as failed
    void primitiveFail();

    /// Check if primitive succeeded
    bool primitiveSucceeded() const { return !primitiveFailed_; }

    // External plugin primitive support (for B2DPlugin, etc.)
    // Return type must be sqInt (`long`, see plugins/sqMemoryAccess.h): that is what
    // every VMMaker-generated plugin entry point returns. Declaring it as `int` here
    // made every registration site cast between incompatible function types.
    // sqInt (intptr_t): `long` on LP64, `long long` on Win64 (LLP64).
    using ExternalPrimFunc = intptr_t (*)(void);
    void registerNamedPrimitive(const std::string& module, const std::string& name, ExternalPrimFunc func);
    PrimitiveResult callExternalPrimitive(ExternalPrimFunc fn);

private:
    ObjectMemory& memory_;

    // ===== EXECUTION STATE =====

    // Saved frame info for returns
    // Layout (docs/mcf-call-trim-plan.md step 5): the fields machine code
    // writes on a native push come in adjacent pairs, so the push is six
    // stp: (mcReturn, savedFP) (mcJM, materializedContext) (savedIP,
    // savedMethod) (savedReceiver, info word) (savedClosure,
    // savedActiveContext) (savedBytecodeEnd, materializedRetSlot).
    struct SavedFrame {
        // Machine-code frames (docs/mc-frames-design.md, INV-3): the address
        // in the caller's compiled code that continues the caller after this
        // frame returns.  A memo of "code entry for (savedMethod, savedIP)":
        // every push sets or clears it at savedIP, every change of savedIP
        // clears it, and mcfCodeChanged clears them all, so a non-null memo
        // is current.
        void* mcReturn;
        uint8_t* savedIPRaw;      // read ip() / write setIP()
        void* mcJM;            // jit::JITMethod* that mcReturn points into
        Oop materializedContext;  // Cached context from materializeFrameStack (nil if not yet materialized)
        // The frame's tempBase (fp + 1) under jit::g_mcfTbRecord, else its
        // fp: a native push stores x22 as it is (trim plan stage 3).  Read
        // and write it only through fp() / setFp().
        Oop* savedTB;
        Oop savedReceiver;
        Oop savedMethod;
        // The info word.  A native push stores the call site's w12
        // (callerArgCount | nArgs << 8, zero-extended): savedArgCount, a
        // siteNArgs nobody reads, ctxSynced false and no home marker.
        uint8_t savedArgCountRaw;  // read argCount()
        uint8_t siteNArgs;
        // True only if materializedContext's pc/temps/expr snapshot was
        // synced AFTER this frame last executed — gates the incremental
        // skip in materializeFrameStack.  Cleared whenever the frame's
        // logical state may have advanced (push, suspend-with-identity).
        bool ctxSynced = false;
        // 1 when a C++ push built this record: savedBytecodeEndRaw and
        // materializedRetSlotRaw are then valid.  A native push leaves both
        // unwritten and this 0 (byte 3 of its w12): read bcEnd() / retSlot()
        // (docs/mcf-record-trim-plan.md stage 2).
        uint8_t recFull;
        // For non-local block returns: the frame to return to, plus 1
        // (0 = none).  Use homeFrameDepth() / setHomeFrameDepth().
        uint32_t homeFramePlus1;
        // Raw fields: under the lazy scheme (trim steps 7-8, jit::g_mcfLazyCloAct)
        // native pushes do not write them; read recClosure(f) /
        // recActiveCtx(f), which derive them (fp[0] of a block frame;
        // activeContext_, INV-AC).
        Oop savedClosureRaw;     // FullBlockClosure for block frames, nil for method frames
        Oop savedActiveContextRaw;  // Active context at time of call (for proper return chain)
        uint8_t* savedBytecodeEndRaw;
        // jit-may20b Step 7 (recursive-safe materialize): when this SavedFrame
        // was pushed from a J2JSave by the chain-loop materialize-bail
        // fallback, materializedRetSlot points at the caller's "receiver slot"
        // (= J2JSave.sp - (nArgs+1)*8) where the eventual return value must
        // land.  Normal pushFrame paths leave this NULL.  returnValue (after
        // popFrame) writes the value to *materializedRetSlot when non-null,
        // sets stackPointer_ to materializedRetSlot+1, and skips the standard
        // push.  Deferred A6 iter N+30i root cause; bug presented as fib(N)
        // returning fib(N-2) for ~20% of runs with the inline-J2J gate off.
        Oop* materializedRetSlotRaw;
        // recFull: 1 = a C++ push (all raw fields valid); 0 = a native push
        // (stage 4: bytes 0-1 hold the ip offset from savedMethod under
        // jit::g_mcfIpInInfo); 2 = a native push from a site whose offset
        // needs more than 16 bits (raw ip and arg count, no tail fields).
        uint8_t* bcEnd() const { return recFull == 1 ? savedBytecodeEndRaw : nullptr; }   // null: derive
#if PHARO_JIT_ENABLED
        bool ipInInfo() const { return recFull == 0 && jit::g_mcfIpInInfo; }
#else
        bool ipInInfo() const { return false; }   // no native pushes: every record is interpreter-built
#endif
        uint8_t* ip() const {
            return ipInInfo() ? reinterpret_cast<uint8_t*>(savedMethod.rawBits())
                                    + (savedArgCountRaw | (siteNArgs << 8))
                              : savedIPRaw;
        }
        int argCount() const {
            return ipInInfo()
                ? (int)((savedMethod.asObjectPtr()->slotAt(0).asSmallInteger() >> 24) & 0xF)
                : savedArgCountRaw;
        }
        // A C++ change of the ip makes the record a full one.
        void setIP(uint8_t* p) {
            if (ipInInfo()) {
                savedArgCountRaw = (uint8_t)argCount();
                siteNArgs = 0;
                savedBytecodeEndRaw = nullptr;
                materializedRetSlotRaw = nullptr;
                recFull = 1;
            }
            savedIPRaw = p;
        }
#if PHARO_JIT_ENABLED
        Oop* fp() const {
            return jit::g_mcfTbRecord ? (savedTB ? savedTB - 1 : nullptr) : savedTB;
        }
        void setFp(Oop* f) { savedTB = jit::g_mcfTbRecord ? (f ? f + 1 : nullptr) : f; }
#else
        Oop* fp() const { return savedTB; }
        void setFp(Oop* f) { savedTB = f; }
#endif
        Oop* retSlot() const { return recFull == 1 ? materializedRetSlotRaw : nullptr; }
        // Which push built this frame (debug: PHARO_RESUME_EXIT_CHECK names
        // it when a popped frame's method and ip disagree).
        const char* pushSite;
        uint64_t spare[3];
        size_t homeFrameDepth() const {
            return homeFramePlus1 ? (size_t)homeFramePlus1 - 1 : SIZE_MAX;
        }
        void setHomeFrameDepth(size_t d) {
            homeFramePlus1 = d == SIZE_MAX ? 0u : (uint32_t)(d + 1);
        }
    };
    // 128 bytes: T1 indexes savedFrames_ with a shift.  The GC-time ip
    // offsets live in frameGCSide_.
    struct FrameGCSide {
        ptrdiff_t savedIPOffset;
        ptrdiff_t savedBytecodeEndOffset;
        uint64_t methodBits;    // savedMethod before the GC (did it move?)
        // GC verify (PHARO_GC_FRAME_VERIFY): byte at savedIP stashed by
        // prepareForGC, checked after afterGC rebuilds savedIP.
        uint8_t gcVerifyByte;
    };
    std::vector<FrameGCSide> frameGCSide_;
    static_assert(sizeof(SavedFrame) == 128, "T1 indexes savedFrames_ with lsl #7");
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Winvalid-offsetof"
    static_assert(offsetof(SavedFrame, savedIPRaw) == offsetof(SavedFrame, mcReturn) + 8
                  && offsetof(SavedFrame, materializedContext) == offsetof(SavedFrame, mcJM) + 8
                  && offsetof(SavedFrame, savedReceiver) == offsetof(SavedFrame, savedTB) + 8
                  && offsetof(SavedFrame, savedArgCountRaw) == offsetof(SavedFrame, savedMethod) + 8
                  && offsetof(SavedFrame, ctxSynced) == offsetof(SavedFrame, savedArgCountRaw) + 2
                  && offsetof(SavedFrame, homeFramePlus1) == offsetof(SavedFrame, savedArgCountRaw) + 4
                  && offsetof(SavedFrame, savedActiveContextRaw) == offsetof(SavedFrame, savedClosureRaw) + 8
                  && offsetof(SavedFrame, materializedRetSlotRaw) == offsetof(SavedFrame, savedBytecodeEndRaw) + 8
                  && offsetof(SavedFrame, mcReturn) % 16 == 0,
                  "native push pairs (docs/mcf-call-trim-plan.md step 5)");
#pragma GCC diagnostic pop
    static constexpr size_t MaxFrameDepth = 65536;
    // The MCF fused depth test (bit 15 of depth-1) needs depths below 2^16.
    static_assert(MaxFrameDepth <= 65536, "fused native depth test");
    // Soft recursion limit.  Raised 4096 -> 56000 (2026-06-19): the
    // savedFrames_ array already holds MaxFrameDepth=65536 frames, but the old
    // 4096 limit false-positived on LEGITIMATE deep recursion that fits the
    // array — e.g. ArrayTest>>testPrintingRecursive (printString of a self-ref
    // array fills the ~50000-char limit) and STON>>testDeepStructure (1024-deep
    // nested write).  Both hit the 4096 cap and the buggy ExitStackOverflow spill
    // corrupted the operand stack (NonBooleanReceiver / basicNew:) instead of
    // completing.  56000 leaves 65536-56000=9536 > StackOverflowSignalHeadroom
    // (8192) for the terminate/unwind to run.  This uses the already-allocated
    // capacity; it does NOT make truly-infinite recursion safe (the proper fix is
    // growable stack pages / spilling JIT frames to heap contexts like Cog) — it
    // just stops rejecting recursion the array can already hold.
    static constexpr size_t StackOverflowLimit = 56000;
    // Extra frame budget granted WHILE signaling a stack-overflow error, so the
    // image's exception machinery + ensure:/ifCurtailed: unwinds can run above
    // the soft limit (4096+8192=12288, still well under MaxFrameDepth). Without
    // this the #error: send re-hits the guard and we'd hard-kill again, leaking
    // any held critical: mutex -> timer-scheduler-wedge (blocker #2).
    static constexpr size_t StackOverflowSignalHeadroom = 8192;
    // Longest sender chain a resume measures.  The chain can be longer than
    // limit + headroom only if something other than this VM built it; the walk
    // then stops here and the process is already over the limit.
    static constexpr size_t ChainWalkCap = 2 * (StackOverflowLimit + StackOverflowSignalHeadroom);
    // Whole-depth cap while the process holds the signal headroom.  The signal
    // code (the handler search recurses once per enclosing on:do:, the unwind
    // blocks) may add as many frames as an ordinary process may hold: before
    // the limit counted the chain, that was the 64192 inline frames the
    // headroom allowed after the frame count restarted at 0.  Memory stays
    // bounded: the whole depth cannot pass this, and the inline frames cannot
    // pass StackOverflowLimit + StackOverflowSignalHeadroom.
    static constexpr size_t SignalWholeDepthCap =
        2 * StackOverflowLimit + StackOverflowSignalHeadroom;
    static_assert(ChainWalkCap > SignalWholeDepthCap, "a resume must see a chain over the cap");
    // Native (machine code) calls stop at this many inline frames at most.
    // The MCF call stubs read the limit from JITState::mcfDepthLimit, which
    // holds min(frameLimit_, this): the process-relative limit, see below.
    static constexpr size_t McfNativeDepthCap = 32768;
    // Bound of a walk along a Context sender chain that must find its target
    // wherever the target is: the home of a non-local return, an ensure: block
    // to run, a handler.  A process has no depth limit (see FlushFrameLimit),
    // so the chain can be millions of Contexts long.  The bound is a guard
    // against a cyclic chain (heap corruption) and no limit of depth: it is
    // larger than any chain that the old space can hold.
    static constexpr int ContextChainWalkCap = 1 << 27;
    // The inline-frame budget of a process that does not get #stackOverflow
    // (shouldOverflow not true), counted since the last flush or resume.  At
    // this count the frames move to heap Contexts (flushFramesAtLimit) and the
    // count restarts: no depth limit exists for such a process, as on Cog.  The
    // budget bounds savedFrames_ (MaxFrameDepth) and the operand stack
    // (MaxStackDepth / this = 64 slots for each frame).  It equals
    // McfNativeDepthCap, so machine code runs up to the flush point.
    static constexpr size_t FlushFrameLimit = 32768;
    static_assert(FlushFrameLimit <= McfNativeDepthCap, "machine code must reach the flush point");
    // How often (in cold-path trips) a process that holds the signal headroom
    // re-measures its depth to see whether the signal is over.
    static constexpr unsigned SignalRemeasureMask = 255;
    static constexpr unsigned SignalRemeasureDivisor = 4;
    // Resumes after an overflow signal during which a process resumed within
    // SignalGraceRoom frames below the limit gets the headroom.
    static constexpr size_t SignalGraceRoom = 1024;
    static constexpr unsigned SignalGraceResumes = 64;

    // J2J save frame — stencil-to-stencil call state saved during J2J execution.
    // Used by the ASM trampoline and chain loop J2J path.
    //
    // Previously held literals/argCount/bcStart as separate fields; those are
    // all derivable from `jitMethod` on return, so we dropped them. Saves 3
    // stores per send, shrinks from 72 to 56 bytes. See
    // docs/jit-j2j-reduction-plan.md for the derivation math.
    //
    // PUBLIC so jit_t2_send (JITRuntime.cpp) can push entries for A1
    // chain-loop continuation.  Only meaningful when JIT is compiled in.
public:
#if PHARO_JIT_ENABLED
#if PHARO_J2J_SAVE_V2
    // V2 packed save (J2JSaveLayout.h): the resumeAddr slot carries
    //   bits 0-47:  the resume code address
    //   bits 48-59: bcOffset of the resume point (post-send), GC-stable
    //   bits 60-63: the send's nArgs
    // jitMethod derives from the address via codeZone.findMethodByPC;
    // the resume continuation pops args + writes the x1 retval with
    // static offsets.
    struct J2JSave {
        Oop* sp;                  // 0
        Oop receiver;             // 8
        Oop* tempBase;            // 16
        uint64_t resumeAddr;      // 24  packed: addr | bcOff<<48 | nArgs<<60
        Oop closure;              // 32  executing frame's closure (nil for methods)
        static constexpr uint64_t kAddrMask = 0x0000FFFFFFFFFFFFULL;
        uint8_t* addr() const {
            return reinterpret_cast<uint8_t*>(resumeAddr & kAddrMask);
        }
        uint32_t bcOff() const { return (resumeAddr >> 48) & 0xFFF; }
        uint32_t nArgs() const { return resumeAddr >> 60; }
    };
    static_assert(sizeof(J2JSave) == 40, "V2 packed save is 40 bytes (incl. closure)");
#else
    struct J2JSave {
        Oop* sp;                  // 0
        Oop receiver;             // 8
        Oop* tempBase;            // 16  (pair with ip)
        uint8_t* ip;               // 24
        jit::JITMethod* jitMethod;// 32  (pair with resumeAddr)
        uint8_t* resumeAddr;      // 40  Precomputed JIT code to resume at
        int sendArgCount;         // 48
        int ipOffset;             // 52  prepareForGC stash: `ip` as an
                                  //     offset into the pushing method's
                                  //     bytecodes (-1 = not derivable).
                                  //     afterGC rebuilds the raw ip from
                                  //     it — GC moves CompiledMethods and
                                  //     forEachRoot only updates the
                                  //     receiver Oop, not raw ip.  Never
                                  //     written by emitted code (the push
                                  //     stores only bytes 0-51).
    };
    static_assert(sizeof(J2JSave) == 56, "J2JSave should be 56 bytes after reduction");
#endif
    // Tie the struct to the shared asm layout header (J2JSaveLayout.h)
    // — the .S used to carry a hand-synced duplicate of these offsets.
    static_assert(JSV_SP == offsetof(J2JSave, sp), "JSV_SP");
    static_assert(JSV_RECEIVER == offsetof(J2JSave, receiver), "JSV_RECEIVER");
    static_assert(JSV_TEMPBASE == offsetof(J2JSave, tempBase), "JSV_TEMPBASE");
#if !PHARO_J2J_SAVE_V2
    static_assert(JSV_IP == offsetof(J2JSave, ip), "JSV_IP");
    static_assert(JSV_JITMETHOD == offsetof(J2JSave, jitMethod), "JSV_JITMETHOD");
    static_assert(JSV_SENDARGCOUNT == offsetof(J2JSave, sendArgCount), "JSV_SENDARGCOUNT");
#endif
    static_assert(JSV_RESUMEADDR == offsetof(J2JSave, resumeAddr), "JSV_RESUMEADDR");
#if PHARO_J2J_SAVE_V2
    static_assert(JSV_CLOSURE == offsetof(J2JSave, closure), "JSV_CLOSURE");
#endif
    static_assert(JSV_SIZE == sizeof(J2JSave), "JSV_SIZE");
#endif
private:
    // Max J2J save depth per tryJITActivation entry.  At J2JSlotPerEntry
    // depth, the JIT-emitted inline-J2J push bails to ExitSendCached and
    // the C++ materialize creates SavedFrames_ for the inline-J2J saves.
    // After materialize, the outer switch activates the cached method.
    static constexpr int J2JSlotPerEntry = 32;  // max J2J depth per tryJITActivation
    static constexpr int MaxJ2JPoolSize = 1024; // shared pool across recursive entries

#if PHARO_JIT_ENABLED
    // Clear the GC-visible fields of a freshly RESERVED j2j-pool slice.
    // Reserving [base,end) under j2jPoolCursor_ makes it visible to
    // forEachRoot's receiver walk and prepareForGC's ip round-trip BEFORE the
    // entries are written, so stale content from an earlier (released) chain
    // must be wiped: a stale receiver oop pins dead objects across fullGC —
    // root cause of the JIT-only WeakSetTest>>testAddIncludesSizeReclaim
    // weak-reclaim failure (2026-07-03; stale '123' receiver in
    // j2jPool_[0].receiver of a reserved-but-unwritten slot).
    // rawBits(0) is the established empty-slot convention (visitors skip it);
    // matches the chain-loop resume-slice init that already did this.
    // Reserve [base,end) for a JIT entry: clear only what may be dirty.
    // Invariant: every slot at or above j2jPoolDirtyHW_ is already clear.
    // A leaf activation that makes no J2J call writes nothing into its
    // slice, and releaseJ2JSlice then lowers the mark again, so the next
    // reservation clears nothing.  Clearing all 32 slots on every entry was
    // ~3.4% of a send-bound run (2026-10-13).
    void reserveJ2JSlice(int base, int end) {
        int hi = end < j2jPoolDirtyHW_ ? end : j2jPoolDirtyHW_;
        if (base < hi) clearJ2JSlice(base, hi);
        if (end > j2jPoolDirtyHW_) j2jPoolDirtyHW_ = end;
    }
    // Release a slice reserved by reserveJ2JSlice.  Saves are pushed
    // contiguously from firstSlot, so a clear firstSlot means none were
    // written and the slice is still clear.  The mark is lowered only when
    // nothing above `end` is dirty either (j2jPoolDirtyHW_ == end): a slice
    // abandoned without release (a longjmp past its guard) keeps the mark
    // high, and the next reservation clears as before.
    void releaseJ2JSlice(int base, int end, int firstSlot) {
        if (j2jPoolDirtyHW_ == end
                && j2jPool_[firstSlot].receiver.rawBits() == 0
                && j2jPool_[firstSlot].resumeAddr == 0)
            j2jPoolDirtyHW_ = base;
    }
    void clearJ2JSlice(int base, int end) {
        if (end > (int)MaxJ2JPoolSize) end = (int)MaxJ2JPoolSize;
        for (int i = base; i < end; i++) {
            j2jPool_[i].receiver = Oop::fromRawBits(0);
#if PHARO_J2J_SAVE_V2
            j2jPool_[i].resumeAddr = 0;
            j2jPool_[i].closure = Oop::fromRawBits(0);
#else
            j2jPool_[i].ip = nullptr;
            j2jPool_[i].jitMethod = nullptr;
            j2jPool_[i].resumeAddr = nullptr;
#endif
        }
    }
#endif
    // Primitive error codes (matching PrimErrTable indices in the image).
    // Index is 1-based and matches Pharo's SpecialObjectsArray slot 52.
    //   1: nil
    //   2: #'bad receiver'
    //   3: #'bad argument'
    //   4: #'bad index'
    //   5: #'bad number of arguments'
    //   6: #'inappropriate operation'
    //   7: #'unsupported operation'
    //   8: #'no modification'
    //   9: #'insufficient object memory'  <-- OutOfMemory trigger
    //  10: #'insufficient C memory'
    //  ... (see Pharo SmalltalkImage>>initializePrimitiveErrors)
    // Trailing underscore is not a style choice: the VMMaker plugin headers
    // (src/include/interp.h, src/ios/vm/include/interp.h, src/ios/cointerp-cpp.c)
    // define object-like macros PrimErrBadArgument, PrimErrNoModification and
    // friends. Those headers are not on this target's include path today, but a
    // member named after one would break every translation unit that ever does
    // see both, so the whole family carries the underscore.
    static constexpr int PrimErrBadReceiver_    = 2;
    static constexpr int PrimErrBadArgument_    = 3;  // Argument is not what the primitive needs
    static constexpr int PrimErrBadIndex_       = 4;
    static constexpr int PrimErrBadNumArgs_     = 5;  // Wrong number of arguments
    static constexpr int PrimErrInappropriate_  = 6;
    static constexpr int PrimErrNotFound_      = 11; // Named primitive or its module not found
    static constexpr int PrimErrNoModification_ = 8;  // Attempt to modify immutable object
    static constexpr int PrimErrNoMemory_       = 9;  // Insufficient object memory
    static constexpr int PrimErrOSError         = 21; // Index in PrimErrTable for OS errors
    // Machine-code frames: the record "below" savedFrames_[0], never pushed
    // (mcReturn stays null).  T1's native return reads savedFrames_[depth-1]
    // without testing depth 0 first: at depth 0 it reads this record and
    // takes the interpreter's return.  Must stay right before savedFrames_
    // (mcfInit checks).
    SavedFrame mcfGuardFrame_{};
    std::array<SavedFrame, MaxFrameDepth> savedFrames_;
    // Overrun canary.  ~Interpreter aborts with
    // POINTER_BEING_FREED_WAS_NOT_ALLOCATED on some packages
    // (docs/vm-compat-bugs.md #3), which means a container member's data
    // pointer was overwritten — i.e. one of these two big inline arrays ran
    // past its end into the members after it.  A word after each says WHICH,
    // and the periodic check says WHEN (within 1024 bytecodes).
    uint64_t framesCanary_ = 0xF00DFACE5A7EDF00ULL;
    size_t frameDepth_;
    // Right after frameDepth_: a native call and return load and store the
    // pair with one ldp/stp (docs/mcf-record-trim-plan.md stage 1).
    Oop currentFrameMaterializedCtx_;  // Cached context for current frame (reused across materialize calls)
    // Machine-code frames: the state T1 code runs with (x0 points here).
    // It sits between the fields a native call and return touch, so the
    // machine code reaches them at fixed offsets from x0 instead of through
    // pointers in the state (mcfInit checks the offsets).
#if PHARO_JIT_ENABLED
    jit::JITState mcfStateStorage_{};
#endif
    Oop activeContext_;  // Current Smalltalk context (for sender chain)
    int checkCountdown_ = 1024;           // Periodic check countdown (shared with JIT for scheduling)
    // min(frameLimit_, McfNativeDepthCap), kept 8 bytes after checkCountdown_ so
    // the arm64 native call stub loads both with ONE ldp (a separate load of
    // the limit cost 2 instructions per native call).  Written only by
    // setFrameLimit(); JITState::mcfDepthLimit holds the same value for the
    // stubs that read it from the state.
    // The 64-bit pair (countdown + padding, limit) is one ldp x, x: the
    // countdown sits in the low 32 bits of the first register.
    int mcfLimitPad_ = 0;
    size_t mcfLimit_ = 0;
    // Any thread: make the next interrupt point a checkpoint.  Machine code
    // only reads the countdown (pharo::mcfCtdnReadOnly), so this is how it
    // learns of a heartbeat tick or a signal.  A racing interpreter
    // decrement can lose the store; the next heartbeat tick repeats it.
    void requestCheckpoint() {
        if (::pharo::mcfCtdnReadOnly()) __atomic_store_n(&checkCountdown_, 0, __ATOMIC_RELAXED);
    }
    std::atomic<bool> forceYield_{false};  // set by the heartbeat thread; polled at back jumps
    // jit-may24 Step 2: counter of SavedFrames currently on the stack
    // with materializedRetSlot != nullptr.  Used by canJITActivate's
    // fast-skip check.  Incremented at each materialize-bail push
    // (see Interpreter.cpp ~line 20861, 22367, etc.); decremented in
    // popFrame() when the popped frame had materializedRetSlot set.
    // popFrame is the only path that removes frames, so this stays
    // accurate across all return paths (returnValue + NLR + ensure).
    size_t materializedFrameCount_ = 0;

    // jit-may25 Step A — interp-side IC table for Sista hint extraction
    // when methods aren't JIT-compiled.  Populated by recordInterpSend()
    // from interp's send dispatch.  Read by extractInlineHintsForMethod()
    // as fallback when JITMethod doesn't exist.  Keyed by caller method
    // oop rawBits.  See docs/sista-ic-promotion-plan.md.
    struct InterpHintEntry {
        uint16_t bcOff;
        uint32_t classKey;     // receiver class index (low 22 bits) | (0x80000000 if immediate)
        uint64_t targetMethod;
        uint32_t hits;
    };
    std::unordered_map<uint64_t, std::vector<InterpHintEntry>> interpHints_;

    // Shared J2J save pool — heap-allocated once, carved into per-entry slices
    // by tryJITActivation via j2jPoolCursor_ to avoid per-call stack allocation.
#if PHARO_JIT_ENABLED
    std::array<J2JSave, MaxJ2JPoolSize> j2jPool_;
    int j2jPoolCursor_ = 0;
    int j2jPoolDirtyHW_ = MaxJ2JPoolSize;  // slots >= this are clear (reserveJ2JSlice)
public:
    // Session H side-stack for BV inline closure restore.  Lives in
    // Interpreter so forEachRoot can walk it during GC; the existing
    // thread_local in JITRuntime.cpp wasn't GC-walked, so closure Oops
    // saved across allocating sends inside the BV-inlined block went
    // stale after compaction.  Capacity matches the j2j save pool depth
    // (256) since BV inline pushes one entry per active save.
    std::array<Oop, 256> bvClosureSaveStack_;
    int bvClosureSaveDepth_ = 0;
    bool bvIsBvSaveAtJ2jDepth_[256] = {false};
private:
#endif

    // Stack (single stack for all frames)
    static constexpr size_t StackSafetyZone = 256;
    std::array<Oop, MaxStackDepth + StackSafetyZone> stack_;
    uint64_t stackCanary_ = 0x5747ACC0FFEE5747ULL;  // see framesCanary_
    Oop* stackPointer_;
    Oop* stackBase_;

    // 2026-05-06 A1: per-slot push-origin tracking.  TWO parallel arrays:
    // - stackOrigins_: 64-bit packed (method_hash:32, kind:16, bcOff:16).
    // - stackPushReturnAddr_: 64-bit return address from push()'s caller,
    //   resolvable via dladdr to a C++ symbol+offset.  This is the
    //   "source file/line" equivalent for stack pushes.
    std::vector<uint64_t> stackOrigins_;
    std::vector<void*> stackPushReturnAddr_;
    bool stackOriginEnabled_ = false;
    uint64_t makeOrigin(uint8_t kind) const {
        if (!stackOriginEnabled_) return 0;
        uint64_t methHash = method_.rawBits() >> 4;
        ObjectHeader* mObj = method_.isObject() ? method_.asObjectPtr() : nullptr;
        uint16_t bcOff = 0;
        if (mObj && instructionPointer_) {
            Oop hdr = mObj->slots()[0];
            int numLits = hdr.isSmallInteger() ? (hdr.asSmallInteger() & 0x7FFF) : 0;
            const uint8_t* bcBase = mObj->bytes() + (1 + numLits) * 8;
            ptrdiff_t off = instructionPointer_ - bcBase;
            if (off >= 0 && off < 0xFFFF) bcOff = (uint16_t)off;
        }
        return ((methHash & 0xFFFFFFFFull) << 32)
             | ((uint64_t)kind << 16)
             | bcOff;
    }
    void recordOrigin(Oop* slot, uint8_t kind, void* ra) {
        if (!stackOriginEnabled_) return;
        size_t idx = slot - stack_.data();
        if (idx < stackOrigins_.size()) {
            stackOrigins_[idx] = makeOrigin(kind);
            stackPushReturnAddr_[idx] = ra;
        }
    }

    // Current frame
    Oop* framePointer_;
    uint8_t* instructionPointer_;
    uint8_t* bytecodeEnd_;  // End of bytecodes in current method
    uint8_t lastBytecode_ = 0;  // Last bytecode dispatched (for stack overflow diagnosis)
    // GC: IP offsets for current frame (set by prepareForGC, read by afterGC)
    ptrdiff_t ipOffset_ = 0;
    ptrdiff_t bytecodeEndOffset_ = 0;
    bool gcPrepared_ = false;  // see gcPrepared()

    // GC: the live JITState currently driving JIT execution, or nullptr
    // when no JIT code is on the stack. forEachRoot scans its Oop fields
    // so GC compaction correctly updates state.receiver / state.method /
    // state.cachedTarget / state.returnValue. prepareForGC stashes
    // state.ip as an offset into state.method's bytecodes so afterGC can
    // restore the absolute pointer against the (possibly moved) method.
    // Only the innermost frame is tracked — tryJITActivation/tryResume
    // sync state back to interpreter fields on return, so outer states
    // aren't live once an inner one takes over. Push on entry, restore
    // previous on exit (supports recursion defensively).
#if PHARO_JIT_ENABLED
    jit::JITState* currentJITState_ = nullptr;
    ptrdiff_t jitStateIpOffset_ = 0;
#endif
    Oop method_;            // Current method or CompiledBlock being executed
    Oop newMethod_;         // Method about to be activated (for primitive 117 to read literals)
    Oop homeMethod_;        // Home CompiledMethod (for literal access in blocks)
    Oop receiver_;
    Oop closure_;        // Current FullBlockClosure if executing a block, nil for methods
    // Set when lazyOuterContext() made a context stub whose sender, temps
    // and stack are not filled in; cleared by a complete materializeFrameStack.
    // Bit 0: lazy context stubs may be incomplete (sync them before image
    // code reads a Context).  Value 2: only a frozen NLR segment is armed
    // (seg_; the mediation hooks must still run).  Machine code tests the
    // whole byte.
    uint8_t lazyCtxPending_ = 0;
    // The frames below a non-local return's home, kept when
    // nlrDelegateToImageProtocol collapses the frame stack into contexts
    // for the image's unwind protocol.  When the protocol returns into the
    // home's sender and those contexts are unchanged, the frames come back
    // (tryRestoreCollapsedFrames), so the callers below return natively
    // instead of one context resume each.  recs[0..n-1] are restorable;
    // recs[n] is the home's record (its savedFP is where the result goes).
    struct CollapsedFrames {
        bool armed = false;
        uint64_t epoch = 0;
        Oop process;
        std::vector<SavedFrame> recs;
        std::vector<Oop> ctxs;
        std::vector<int64_t> stackps;
        Oop baseSender;
    } collapsed_;
    void captureCollapsedFrames(size_t homeFrame, Oop homeCtx);
    // Frozen segment (docs/native-nlr-plan.md, design 3, copy-stash form):
    // a non-local return through ensure: materializes only the frames from
    // the home's sender b up; the records and stack of frames 0..b-1 are
    // stashed here while the image's unwind protocol runs at depth 0, and
    // ctx(b)'s sender (and the sender of any context of a frozen frame)
    // holds a SmallInteger marker.  When the protocol returns into ctx(b)
    // untouched, nlrSegmentPop puts the frames back; any access past the
    // boundary first runs nlrSegmentDeopt, which makes the frozen frames
    // contexts (today's state).
    struct NlrSegment {
        bool armed = false;
        size_t h = 0;                    // the home's record index; b = h - 1
        std::vector<SavedFrame> recs;    // records 0..h
        std::vector<ptrdiff_t> ipOff;    // savedIP - method bytes, per record
        std::vector<Oop> stack;          // words [base, end)
        Oop* base = nullptr;
        Oop* end = nullptr;              // the home's fp
        Oop boundaryCtx = Oop::fromRawBits(0);
        Oop baseActiveCtx = Oop::fromRawBits(0);
        Oop process = Oop::fromRawBits(0);
        std::vector<Oop> marked;         // contexts of frozen frames whose sender is the marker
        std::vector<Oop> markedSender;   // their senders before the marking
        // While nlrSegmentDeopt materializes the frozen frames (it allocates,
        // so a GC can run), the protocol's records, stack and registers wait
        // here: GC roots, with IPs held as offsets.
        bool deopting = false;
        bool freezing = false;           // the window materialize allocates: stash already a root
        std::vector<SavedFrame> protoRecs;
        std::vector<ptrdiff_t> protoIpOff;
        std::vector<Oop> protoStack;
        Oop protoRegs[6];
    } seg_;
    static Oop segMarker() { return Oop::fromSmallInteger(-0x5E6D0A); }
    bool segTagged(Oop c) const {
        return isContextObject(c) && c.asObjectPtr()->slotCount() > 0
            && c.asObjectPtr()->slotAt(0).rawBits() == segMarker().rawBits();
    }
    bool nlrSegmentFreeze(size_t homeFrame, Oop value);
    bool nlrSegmentPop();
    void nlrSegmentDeopt();
    // Would a sender walk from `from` cross the frozen boundary before
    // reaching `stop` (or nil)?  Deopt the segment if so.
    void segGuardWalk(Oop from, Oop stop);
    void segUnmark();
    Oop collapsedActiveCtx_ = Oop::fromRawBits(0);   // activeContext_ before the NLR collapse (raw: used at once)
    bool tryRestoreCollapsedFrames();
    // mcfSetBlockHome's memo (raw oops: cleared by afterGC).
    Oop nlrMemoBlock_ = Oop::fromRawBits(0);
    Oop nlrMemoHome_ = Oop::fromRawBits(0);
    size_t nlrMemoFrame_ = 0;
    bool matfsComplete_ = false;
    uint32_t contextClassIndex_ = 0;  // class index of Context, set by lazyOuterContext

    // Pending NLR through ensure: — tracks NLR continuation when ensure: runs cleanup.
    // Context-based path: nlrTargetCtx_ = home context, set by handleContextNLRUnwind.
    // Inline path safety net: nlrHomeMethod_ = home method, set by inline ensure: handler.
    // When ensure: returns, returnValue() at fd=0 checks these to continue the NLR.
    Oop nlrTargetCtx_;    // Home context for pending NLR (nil when no NLR pending)
    Oop nlrEnsureCtx_;    // The ensure: context being resumed (nil when no NLR pending)
    Oop nlrHomeMethod_;   // Home method for inline NLR safety net (nil when not active)
    Oop nlrValue_;        // Saved NLR value for safety net
    // Per-process saved NLR state: when a process switch occurs mid-NLR,
    // the outgoing process's NLR state is saved here and restored when it resumes.
    // Without this, process switches during NLR through ensure: would lose the NLR
    // (e.g., Symbol>>intern: returns Symbol class instead of the interned symbol).
    // Raised 8 -> 64 (2026-07-03 silent-cap audit): with 8 slots, the ninth
    // process to switch out mid-NLR-through-ensure: had its pending NLR
    // SILENTLY dropped (the save was skipped), so on resume its ^-return
    // became a normal return.  SUnit's forked watchdog battery can hold many
    // processes mid-unwind at once.  Overflow now also warns loudly.
    static constexpr int MAX_SAVED_NLR = 64;
    struct SavedNlrState {
        Oop process;       // The process that owns this NLR state
        Oop targetCtx;     // nlrTargetCtx_
        Oop ensureCtx;     // nlrEnsureCtx_
        Oop homeMethod;    // nlrHomeMethod_
        Oop value;         // nlrValue_
    };
    SavedNlrState savedNlrStates_[MAX_SAVED_NLR];
    int savedNlrCount_ = 0;

    Oop lastCannotReturnCtx_;      // Guard against cannotReturn: infinite loop (GC root)
    Oop lastCannotReturnProcess_;  // Process that triggered cannotReturn: (GC root)
    int cannotReturnCount_;        // Counter for cannotReturn: events per process
    uint64_t cannotReturnDeadline_; // Step deadline for cannotReturn: handling (0 = none)
    // Storm guard for the UNGUARDED cannotReturn: sites (see
    // cannotReturnStormGuard).  Separate from cannotReturnCount_ so it cannot
    // perturb the count-<=2 rule the top-of-chain site already runs.
    uint64_t cannotReturnStormCount_ = 0;
    uint64_t cannotReturnStormStep_ = 0;
    Oop      cannotReturnStormProcess_ = Oop::nil();
    int argCount_;

    // Sista V1 extension bytes (reset after each instruction)
    int extA_;  // Extension A - modifies literal/temp index
    int extB_;  // Extension B - modifies numArgs/other

    // Recent Pharo 15 images use Sista V1 even with the sign bit clear.
    bool primaryIsSistaV1_;

    // Execution control
    std::atomic<bool> stopRequested_{false};
    bool running_;
    bool primitiveFailed_;
    int primFailCode_ = 0;  // Primitive failure error code (stored in error: temp on failure)
    int64_t osErrorCode_ = 0;  // OS error code for PrimErrOSError (e.g., errno)
    // DNS resolver state (async)
    uint8_t resolverResult_[16] = {};      // DNS lookup result (IPv4=4 bytes, IPv6=16 bytes)
    int resolverResultSize_ = 0;           // 4 for IPv4, 16 for IPv6
    bool resolverResultValid_ = false;
    int resolverSemaIndex_ = 0;            // Semaphore to signal when lookup completes
    std::atomic<int> resolverStatus_{0};   // 0=Uninit, 1=Ready, 2=Busy, 3=Error
    std::string resolverAddressName_;      // reverse lookup result (StartAddressLookup)
    std::atomic<int> resolverErrorCode_{0};
    // vmParameterAt: 49 (maxExternalSemaphores) — pure bookkeeping for us:
    // the MPSC pendingSignals ring is index-agnostic (stock sizes a C-side
    // request table here); the image grows its own ExternalObjectsArray.
    int64_t vmMaxExternalSemaphores_ = 65536;
    bool suppressContextSwitch_ = false;  // Suppress forceYield after prim 198 (ensure:) activation
    // Entry address of the block that primitive 209 (valueNoContextSwitch)
    // activated last; atInterruptPoint() answers false there and clears it.
    mutable const uint8_t* noSwitchEntryIp_ = nullptr;

    // Sampling profiler state (primitiveProfileSemaphore/Start/Sample/Primitive).
    // Cog semantics: profileStart:'s argument is a HIGH-RES-CLOCK TICK DELTA
    // (same clock as primitiveHighResClock — ns for us; the image measures
    // ticksPerMSec itself, so the unit only has to be self-consistent).  It
    // arms a ONE-SHOT deadline; the profiler (AndreasSystemProfiler) re-arms
    // after consuming each sample.  The periodic check compares the clock
    // against the deadline, snapshots the active process + current method,
    // and signals profileSemaphore_.
    Oop profileSemaphore_ = Oop::nil();   // Semaphore to signal on each sample
    Oop profileSample_    = Oop::nil();   // Last active process at sample time
    Oop profilePrimitive_ = Oop::nil();   // Last primitive method at sample time
    int64_t profileDeadlineNs_ = 0;       // highResClock deadline; 0 = disarmed

    // The profiler deadline MUST use the same clock as primitiveHighResClock
    // (Time class>>primHighResClock) — the image divides the two to get
    // ticksPerMSec, so a unit mismatch silently starves the sampler.
    static int64_t highResClockNs() {
        return std::chrono::duration_cast<std::chrono::nanoseconds>(
            std::chrono::high_resolution_clock::now().time_since_epoch()).count();
    }

    // Fire the one-shot profiler sample if the armed deadline has passed.
    // Called from the periodic bytecode checkpoint AND from
    // primitiveRelinquishProcessor (the only path that runs while idle).
    // May context-switch via synchronousSignal — callers must be at a point
    // where a transfer is safe (both call sites already are).
    void checkProfileSampleTick() {
        if (profileDeadlineNs_ <= 0 || highResClockNs() < profileDeadlineNs_)
            return;
        profileDeadlineNs_ = 0;
        profileSample_ = getActiveProcess();
        // Current method is the primitive if any (method_ holds it during
        // its fallback; for non-prim methods it holds the bytecode method).
        // Approximate what "last primitive" means — stock Cog
        // distinguishes, we sample whichever method is currently executing.
        profilePrimitive_ = method_;
        if (profileSemaphore_.isObject() && !profileSemaphore_.isNil()) {
            synchronousSignal(profileSemaphore_);
        }
    }

    uint32_t perBcSistaCountdown_ = 0;    // tryPerBcSistaAtBackwardJump: back-jumps until the next look
    bool inExtension_ = false;  // True after extension byte (0xE0/0xE1), prevents forceYield from splitting extension+target
    static constexpr bool dispatchTraceLeakOn_ = false;
    // SP-corruption / per-bc sp-watermark diagnostics: investigation aids
    // for A1/A4 (resolved at root cause).  When PHARO_HOT_PATH_DIAG is
    // off, these are constexpr false — the 17+ `if (traceSpCorrupt_)`
    // checks throughout Interpreter.cpp dead-code-eliminate.  Re-enable
    // for similar future investigations with -DPHARO_HOT_PATH_DIAG=1.
#if PHARO_HOT_PATH_DIAG
    bool traceSpCorrupt_ = false;
    bool tracePerBcSp_ = false;
#else
    static constexpr bool traceSpCorrupt_ = false;
    static constexpr bool tracePerBcSp_ = false;
#endif
    bool finalizationCheckAfterGC_ = false;  // One-shot: signal finalization on next step after GC
    size_t finalizationSignalCount_ = 0;     // Diagnostic: total signalFinalizationIfNeeded firings
    size_t finalizationPendingTotal_ = 0;    // Diagnostic: sum of pending mourners across firings
    std::chrono::steady_clock::time_point lastFinalizationSignalTime_;  // Deferred #3: timestamp of last finalization signal, for pop-latency
    int lastPrimitiveIndex_ = 0;  // For stepDetailed() tracking

    // System paths and arguments
    std::string imageName_;
    std::string vmPath_;
    SpurImageHeader originalImageHeader_{};
public:
    void setOriginalImageHeader(const SpurImageHeader& h) { originalImageHeader_ = h; }
    const SpurImageHeader& originalImageHeader() const { return originalImageHeader_; }
#if PHARO_JIT_ENABLED
    // Used by JITCompiler eviction: live J2J entries are 0..j2jPoolLiveCount().
    const J2JSave* j2jPoolBase() const { return j2jPool_.data(); }
    int j2jPoolLiveCount() const { return j2jPoolCursor_; }
    // Set/get closure_ from JIT helpers (BV inline prep needs to sync
    // closure_ to the BV-inlined block so closure-relative ops like
    // PushTempAtInVec resolve the right captured tempVec).
    Oop currentClosure() const { return closure_; }
    void setCurrentClosure(Oop c) { closure_ = c; }
    // Byte offset of closure_ within Interpreter, for the JIT J2J
    // save-push to read interp->closure_ directly (the always-correct
    // running-frame closure; avoids the JITState.closure sync surface
    // for block frames).  Defined out-of-line where the type is complete.
    static size_t closureFieldOffset();
#endif
private:
    std::vector<std::string> imageArguments_;  // Command-line args for the image (index 2+)
    std::string evalStartupScript_;   // see setEvalStartupScript
    bool evalQuitDeferred_ = false;   // one-shot: the deferral already happened
    // Did a real quit (Smalltalk exitSuccess / snapshot:andQuit:) actually
    // fire?  An eval that dies some other way -- a DNU killing the command's
    // process, the idle-deadline guard, the script never being executed --
    // used to fall out of interpret() and reach main's unconditional
    // `return 0`.  A load that did nothing then reported success, which is
    // how XMLParser's x86_64 abort was recorded as `load rc=0` for weeks.
    bool evalReachedQuit_ = false;
    int quitExitStatus_ = 0;
    // Wall-clock bound on that deferral.  An idle image executes very few
    // bytecodes, so a step-count deadline would never arrive; and if nothing
    // ever consumes the script (no command-line handler was queued) the VM
    // must not sit until the step budget.  Zero = not armed.
    std::chrono::steady_clock::time_point evalDeferDeadline_{};
    /// g_stepNum when evalDeferDeadline_ was last armed. The deadline exists to
    /// stop the VM idling forever when no command-line handler picks up our
    /// startup.st; it must not kill an eval that is simply still working, so at
    /// the deadline we compare against this and re-arm if the VM has run.
    uint64_t evalDeferSteps_ = 0;
    std::vector<std::string> vmParameters_;    // VM flags like --headless (negative indices)

    // Screen dimensions (configurable, defaults for headless)
    int screenWidth_ = 1024;
    int screenHeight_ = 768;
    int screenDepth_ = 32;

    // Display Form (the Smalltalk Form that represents the screen)
    Oop displayForm_ = Oop::nil();
    bool displayFormReady_ = false;  // Set true on first primitiveForceDisplayUpdate


    // Pending world menu invocation (queued to avoid reentrant execution)
    int pendingWorldMenuX_ = -1;
    int pendingWorldMenuY_ = -1;
    Oop pendingWorldMenuMethod_ = Oop::nil();
    Oop pendingWorldMenuReceiver_ = Oop::nil();
    const char* pendingWorldMenuMethodName_ = nullptr;

    // Pending click info for Pharo
    int pendingClickX_ = 0;
    int pendingClickY_ = 0;
    int pendingClickButtons_ = 0;
    int pendingClickType_ = 0;
    bool hasPendingClick_ = false;

    // World renderer (menu bar, morphs, dropdowns — extracted to WorldRenderer.cpp)
    WorldRenderer worldRenderer_;

    // Pending menu item action (from dropdown click)
    Oop pendingMenuActionMorph_ = Oop::nil();  // Actually the target object
    Oop pendingMenuActionMethod_ = Oop::nil();
    Oop pendingMenuActionArgs_ = Oop::nil();
    std::string pendingMenuActionSelector_;

    // Pending OSiOSDriver install (scheduled for deferred execution)
    Oop pendingDriverInstallMethod_ = Oop::nil();
    Oop pendingDriverInstallReceiver_ = Oop::nil();
    bool hasPendingDriverInstall_ = false;
    bool pendingDriverMethodNeedsArg_ = false;  // True if method takes an argument (e.g., startUp:)

    // Second phase method (setupEventLoop after install)
    Oop pendingDriverSetupMethod_ = Oop::nil();
    Oop pendingDriverSetupReceiver_ = Oop::nil();
    bool hasPendingDriverSetup_ = false;
    bool enableDirectInputSignaling_ = false;  // True when VM should signal input semaphore directly
    bool relinquishSlept_ = false;       // Set by primitiveRelinquishProcessor when it sleeps
    RelinquishCallback relinquishCallback_;  // Platform callback for sleep (CFRunLoop etc.)

    // Debug: visual click indicator
    int debugClickX_ = -1;
    int debugClickY_ = -1;
    int debugClickFrame_ = 0;  // Frame counter for fade-out

    // Pass-through events (events not handled by processInputEvents, passed to Pharo)
    std::deque<pharo::Event> passThroughEvents_;

    // External semaphore signaling (for I/O events)
    // Ring buffer: stores up to 64 pending signal indices, lock-free producer/consumer
    // Raised 64 -> 1024 (2026-07-03 silent-cap audit): the ring drops
    // signals when full (documented; better than blocking the I/O thread),
    // but 64 events between drains is small under socket + threaded-FFI +
    // finalization load, and a dropped signal is a lost semaphore wakeup
    // (stuck ZnClient read / TFFI worker wait).  8 KB well spent.
    // NB: the array MUST be sized by the constant — during the 2026-07-03
    // capacity raise the array briefly stayed at a hardcoded 64 while the
    // index arithmetic used 1024; the socket I/O thread's signal writes then
    // scribbled past the array into adjacent members (deterministic SIGSEGV
    // ~1.1B steps into the socket suite, faultAddr 0xA0000000A).
    static constexpr int kPendingSignalCapacity = 1024;
    std::array<std::atomic<int>, kPendingSignalCapacity> pendingSignals_{};
    // MONOTONIC 64-bit head/tail (mod capacity ONLY when indexing) — the
    // value-comparing head CAS is ABA-proof this way (adversarial review
    // 2026-07-05: mod-N ints allowed a stale full-check to pair with a
    // CAS one whole lap later, stranding up to 1023 published signals).
    std::atomic<uint64_t> pendingSignalHead_{0};  // producers CAS-reserve
    std::atomic<uint64_t> pendingSignalTail_{0};  // consumer (VM thread) advances
    // VM-thread producer overflow: the VM thread IS the consumer, so it
    // must never sit in the full-ring retry loop waiting for itself
    // (adoptPendingWorkerCallbacks, socket close/connect prims, and
    // processInputEvents all signal from the VM thread).  Same-thread as
    // the consumer => no lock needed.
    std::vector<int> vmThreadOverflowSignals_;
    std::thread::id vmThreadId_{};

    // Force yield flag - set by heartbeat to preempt long-running processes
    // Cascade-#3 forensics: how the current activation was last
    // (re)entered.  1=savedResumeEntry JIT_CALL, 2=inline tryResume,
    // 3=JITRuntime tryResume, 4=fastResume, 5=yield re-entry,
    // 6=normal activation.  Read by the MUSTBOOL trap dump.
    int lastResumeKind_ = 0;

    // forceYield_ is declared next to checkCountdown_: T1 back jumps load it
    // at a fixed offset from the JIT state.
    // Diagnostic: set by the harness monitor thread when the step rate
    // collapses (e.g. the post-suite exitSuccess wedge); consumed at the
    // dispatch loop's periodic check, which prints the active process /
    // method from the VM thread (safe — no cross-thread object reads).
    std::atomic<bool> pendingStateDump_{false};
    // TFFI v2 cross-thread callback forwarding: set by a WORKER thread whose
    // native callout invoked a callback thunk.  Consumed at the dispatch
    // loop's periodic check (hastened by the same forceYield/ExitYield
    // machinery as the finalization one-shot): the VM thread adopts queued
    // VMCallbackContexts into callbackContextStack_ and signals the image's
    // callback semaphore, while the worker blocks on a condvar until
    // primitiveCallbackReturn completes it (see Primitives.cpp xtcb code).
    std::atomic<bool> pendingXtcbAdoption_{false};

    // Interruptible idle: prim 230's "nothing runnable" path used a raw
    // 10 ms Sleep(), so cross-thread events (worker completions, forwarded
    // callbacks, socket signals) waited out the full quantum — 42 forwarded
    // callbacks cost ~10 s (2026-07-03).  The idle sleep is now a condvar
    // wait that wakeIdleSleep() cuts short from any thread.
    std::mutex idleWakeMx_;
    std::condition_variable idleWakeCv_;
    std::atomic<bool> idleWakePending_{false};

    // Watchdog: terminate process stuck for too long (VM safety feature)
    std::atomic<int> stuckTicks_{0};       // Consecutive stuck ticks from watchdog thread
    std::atomic<bool> stallDetected_{false}; // Flag: main thread should terminate current process

    // Test runner trigger (set from monitor thread, checked by main loop)
    std::atomic<bool> pendingTestRun_{false};

    // Timer/delay semaphore (for Delay class)
    Oop timerSemaphore_ = Oop::nil();
    int64_t nextWakeupTime_ = 0;  // 0 means no timer set (in ioMSecs units)
    int64_t nextWakeupUsec_ = INT64_MAX;  // UTC microsecond wakeup (for primitive 242)

    // Deferred timer signal for headless mode

    // Delay scheduler death detector and recovery
    Oop lastKnownTimerSemaphore_ = Oop::nil();  // saved for recovery when scheduler dies
    std::chrono::steady_clock::time_point lastTimerSignalTime_{};
    bool timerWasArmed_ = false;  // true after primitive 136/242 arms the timer
    bool schedulerDeathLogged_ = false;  // only log once
    int schedulerRecoveryAttempts_ = 0;  // count recovery attempts
    // VM-core self-heal: an image-side recovery process registers a Semaphore here
    // (primitiveRegisterDelayRecoverySemaphore); on a futile wedge the VM signals it
    // so the image drives `Delay scheduler restartTimerEventLoop` (a fresh scheduler
    // process). Zero overhead — the process only wakes on a genuine [TIMER-NOT-REARMED].
    Oop delayRecoverySemaphore_ = Oop::nil();

    // GC-safe temporary storage for Oops that need to survive allocation.
    // Used in transferTo() to protect newProcess across materializeFrameStack().
    Oop gcTempOop_ = Oop::nil();

    // Low space threshold for GC (bytes) - signals TheLowSpaceSemaphore when free < threshold
    size_t lowSpaceThreshold_ = 0;

    /// True when `method` is a real CompiledMethod (not a CompiledBlock) whose
    /// literal slots hold `lit`.  Used by the non-local
    /// return to recognise a home method that is a TRAIT COPY: the copy is a
    /// different CompiledMethod from the trait's, but shares its CompiledBlock,
    /// so "holds the block we are returning from" is the identity that
    /// survives the copy where an oop compare against the block's outerCode
    /// cannot.  See defect #22 in docs/vm-compat-bugs.md.
    bool methodHoldsLiteral(Oop method, Oop lit);

    /// Deliver the image's low-space interrupt if ObjectMemory latched a
    /// threshold crossing.  Called from both interpreter loops; see the
    /// definition in Interpreter.cpp for why it is latched, not sampled.
    void checkLowSpaceSignal();

    /// How many times the low-space interrupt has been delivered this run.
    /// The image re-arms after handling (`lowSpaceWatcher` ends in
    /// `installLowSpaceWatcher`), so a hog that swallows the resulting
    /// OutOfMemory keeps re-crossing; the trace is bounded rather than
    /// per-crossing.
    uint64_t lowSpaceSignalCount_ = 0;

    // VM start time for ioMSecs() - millisecond clock base
    std::chrono::steady_clock::time_point vmStartTime_ = std::chrono::steady_clock::now();

    // Heartbeat thread
    std::atomic<bool> heartbeatRunning_{false};
    std::atomic<bool> pendingDisplaySync_{false};
    std::thread heartbeatThread_;

    // GC verification: saved bytecode at IP before GC to detect corruption
    uint8_t gcVerifyBytecodeAtIP_ = 0xFF;
    uint64_t gcVerifyMethodOop_ = 0;

    // ===== STEP / PERIODIC CHECK STATE =====
    // (Members, not static locals, so delete+new resets them for VM relaunch)
    int stepCheckCounter_ = 0;
    bool deferredPeriodicCheck_ = false;
    bool preemptCheckDeferred_ = false;   // step(): the 10000-bytecode preemption check came due off an interrupt point
    // B-1: set true while driving step() inside jitSistaCallSend so
    // step()'s periodic check skips process-switch-triggering work
    // (timer, signals, preemption).  Always false when JIT is
    // disabled.  Lives here (not in the JIT-only block) so the
    // periodic-check code can read it without #if PHARO_JIT_ENABLED
    // guards everywhere.
    bool inSyncSend_ = false;
    // THE DEPTH LIMIT.  The soft limit (StackOverflowLimit) applies to the
    // whole depth of the active process: the inline frames (frameDepth_) plus
    // the heap Context chain beneath them (chainDepthBase_).  frameDepth_
    // alone is not enough: every process switch (executeFromContext) restarts
    // it at 0 while the preempted frames live on as heap Contexts, so a
    // process preempted every few hundred sends never reached the limit and
    // ran an endless recursion into the heap until old space was exhausted.
    //
    // frameLimit_ is the one number every frame-pushing path compares with
    // frameDepth_ (pushFrame, the J2J chain loops, the J2J materialize loops,
    // tryJITActivation) and machine code reads as JITState::mcfDepthLimit
    // (min with McfNativeDepthCap): the inline-frame count at which this
    // process reaches the limit, i.e. StackOverflowLimit - chainDepthBase_.
    // It is 0 while the process holds the signal headroom, so that every push
    // reaches stackDepthExceeded().  Rule: frameLimit_ is only ever changed
    // by setFrameLimit(), which also publishes it to JITState.
    //
    // Two modes (wholeDepthLimited_).  A process whose shouldOverflow slot is
    // true keeps the whole-depth limit StackOverflowLimit and gets #stackOverflow
    // at it (as on Cog).  Each other process has no depth limit: its limit is
    // FlushFrameLimit counted from the last flush or resume, and chainDepthBase_
    // then counts only the frames that collapsed to Contexts since that point
    // (an upper bound, never a chain walk).  At the limit flushFramesAtLimit
    // moves the frames to heap Contexts, which also gives the operand stack back.
    size_t frameLimit_ = FlushFrameLimit;
    // Contexts in the active process's sender chain that frameDepth_ does not
    // count.  Exact when measured (process resume, stackDepthExceeded); after
    // that only ever too HIGH: a return or unwind makes the chain shorter and
    // the value stale, never too low.  A too-high value costs one chain walk
    // when frameLimit_ trips (stackDepthExceeded re-measures) and is never a
    // false overflow.  collapseFramesToChain() adds the inline frames that a
    // materialization turns into heap Contexts; executeFromContext adds the
    // inline frames it discards.
    size_t chainDepthBase_ = 0;
    // The active process changed (setActiveProcess, tryReschedule) and the
    // next executeFromContext must measure the new process's chain.
    bool chainBaseStale_ = true;
    // The active process holds shouldOverflow == true (read at each resume and
    // each limit trip): the whole depth is limited, see frameLimit_.
    bool wholeDepthLimited_ = false;
    // True while handleStackOverflow is driving a Smalltalk #error: signal so
    // the image can unwind (ensure:/ifCurtailed:) instead of a C++ hard-kill.
    // Grants StackOverflowSignalHeadroom extra inline frames and up to
    // SignalWholeDepthCap in whole depth.  Set by handleStackOverflow and by a resume
    // deeper than the soft limit; cleared by a process switch to a shallower
    // process and by stackDepthExceeded() when a re-measure shows the depth
    // below StackOverflowLimit - headroom.  See timer-scheduler-wedge memory /
    // blocker #2.
    bool inStackOverflowSignal_ = false;
    unsigned signalTrips_ = 0;   // cold-path trips until the next re-measure in signal mode
    unsigned signalGrace_ = 0;
    // Whole depth of each process that was switched out, so a resume need not
    // walk its sender chain (one cache miss per Context: 210 us at depth
    // 40000, paid at every resume of a deep process that a timer preempts).
    // transferTo records chainDepthBase_ + frameDepth_ of the outgoing process
    // before it materializes the frames: an upper bound of the true depth
    // (see chainDepthBase_).  The resume of that process takes the value
    // once (valid is cleared at use), so a value is only used when the last
    // switch-out of the process went through transferTo.  Every
    // kDepthRemeasureEvery-th resume walks the chain anyway, which bounds any
    // under-count a path that drops frames without counting them could cause.
    // The same entry says whether the process holds the overflow-signal
    // headroom: the headroom belongs to a process, not to whichever process
    // is resumed near the limit.  The key is the Process itself, held as a
    // WEAK root (see forEachRoot and purgeDeadCacheRoots, the same treatment
    // as the method cache): a GC moves the Oop with the object, and a Process
    // that died is voided, so the table keeps no dead Process alive
    // (weak-reference tests see the Process collected).  Two live processes
    // with the same identity hash (22 bits, so collisions exist among a few
    // thousand processes) have separate entries: the hash only picks the set.
    // The table is set-associative: kDepthSets sets of kDepthWays ways, the set
    // chosen from the identity hash (22 random bits from the LCG, folded so no
    // bit range is favoured).  A lookup or an insert touches one set (4 entries,
    // one or two cache lines) and no path scans the whole table.  A full set
    // evicts, in this order: a way not in use; a way with no headroom and no
    // valid depth; a way with no headroom (its owner then walks the chain once
    // at the next resume); and, only if all ways hold a process in
    // overflow-signal state, the way picked by the hash of the new process (that
    // old process loses its headroom, and its next overflow raises the
    // catchable signal again instead of running on the headroom).
    struct ProcessDepth {
        uint64_t procBits = 0;    // the Process (weak root); 0 = way not in use
        uint32_t depth = 0;
        uint32_t resumes = 0;     // resumes since the chain was last walked
        bool valid = false;       // depth was recorded by the last switch-out
        bool headroom = false;    // the process runs the overflow signal
        bool listed = false;      // index is in depthList_
    };
    static constexpr size_t kDepthSets = 2048;   // power of two
    static constexpr size_t kDepthWays = 4;
    static constexpr size_t kProcessDepthEntries = kDepthSets * kDepthWays;
    // A resume walks the chain again after kDepthRemeasureEvery resumes plus
    // one per kDepthRemeasureDivisor frames of recorded depth: the walk costs
    // one cache miss per Context, so a deep process walks less often and the
    // walks stay a small part of the switches.
    static constexpr unsigned kDepthRemeasureEvery = 256;
    static constexpr unsigned kDepthRemeasureDivisor = 1;
    std::array<ProcessDepth, kProcessDepthEntries> processDepth_{};
    // Indices of the ways that were ever in use, so a GC visits only those
    // and not the whole table.  A way a purge or a forget freed leaves the
    // list at the next visit.
    std::array<uint16_t, kProcessDepthEntries> depthList_{};
    size_t depthListCount_ = 0;
    ProcessDepth* depthEntry(Oop process, bool create);
    void forgetProcessDepth(Oop process);
    size_t* mcfDepthLimitPtr_ = nullptr;   // &JITState::mcfDepthLimit, once mcfRun made it
    void setFrameLimit();
    // True when `process` is a Process whose shouldOverflow slot is true.
    bool processShouldOverflow(Oop process);
    // The frame limit tripped in an activation of `keep` (a method or a block
    // that the caller pushes a frame for).  For a process that does not get
    // #stackOverflow: move all inline frames to Contexts, restart the frame
    // count and the operand stack from the top Context, and answer true: the
    // caller then runs the activation again.  `keep` is rooted on the operand
    // stack across the move and is answered back updated.
    // Answers NotApplicable, and changes nothing, for a process that gets
    // #stackOverflow and for a send that the Sista helper drives (inSyncSend_:
    // its loop counts frames and cannot take a restart of the frame table).
    // Answers Failed after stopVM (no memory for the Contexts): the caller
    // returns at once and does not signal anything.
    enum class FlushResult { NotApplicable, Flushed, Failed };
    FlushResult flushFramesAtLimit(Oop& keep);
    size_t senderChainLength(Oop context, size_t cap);
    // Cold part of every depth test: is `depth` inline frames (plus the chain)
    // at the limit?  Re-measures, repairs a stale base, manages the headroom.
    bool stackDepthExceeded(size_t depth);
    // The test for paths that must not refuse falsely (they drop frames or
    // fail a push): the cheap compare, then the cold re-measure.
    inline bool atFrameLimit(size_t depth) {
        return __builtin_expect(depth >= frameLimit_, 0) && stackDepthExceeded(depth);
    }
    // The inline frames now live on as heap Contexts (materializeFrameStack
    // made them): count them in the base and restart frameDepth_.
    inline void collapseFramesToChain() {
        chainDepthBase_ += frameDepth_;
        frameDepth_ = 0;
        setFrameLimit();
    }
    bool startupGracePeriod_ = true;
    uint64_t stepCountForDriver_ = 0;
    uint64_t bytecodeCount_ = 0;
    /// g_stepNum as of the most recent GC. Reported in the fatal crash dump so
    /// the distance from the last GC is visible. Deliberately not
    /// bytecodeCount_, which only step() increments — the computed-goto loop in
    /// interpret() is what actually runs the VM, and it counts g_stepNum.
    uint64_t stepCountAtLastGC_ = 0;
    int sendCount_ = 0;
    int dnuDepth_ = 0;

    // Nil-methodDict proxy protocol (Spur `cannotInterpret:`): lookupMethod
    // records the class whose methodDictionary slot was exactly nil; the
    // send-miss path then reifies the message and sends #cannotInterpret:
    // to the receiver, LOOKED UP FROM THAT CLASS'S SUPERCLASS (GHost/
    // Mocketry real-object stubs and Pharo proxies depend on this).
    // Transient: set by lookupMethod, consumed by sendDoesNotUnderstand's
    // head; never survives an allocation, so no GC rooting needed.
    Oop cannotInterpretClass_ = Oop::nil();
    void sendCannotInterpret(Oop selector, int argCount, Oop nilDictClass);
    int wakeLowerCount_ = 0;
    long long lastHeartbeatSteps_ = -1;

    // ===== BENCHMARK MODE =====
    bool benchMode_ = false; // Set when PHARO_BENCH is active
    int traceAtAllPut_ = 0;  // >0 = trace bytecodes inside atAllPut: (counts calls)
    int benchRunCount_ = 0;  // -1=warmup, 0-4=timed runs, 5=done
    std::chrono::high_resolution_clock::time_point benchStartTime_;
    // GC counter snapshots captured at setupBenchContext start, used to
    // compute per-run deltas for the [BENCH ... run N] line.  Without
    // these, the printed gcCount/gcTime is cumulative across all runs
    // and the user has to subtract previous-run's numbers manually.
    size_t benchStartGcCount_ = 0;
    size_t benchStartGcTime_ = 0;
    size_t benchStartScavCount_ = 0;
    size_t benchStartScavTime_ = 0;
    size_t benchStartFullCount_ = 0;
    size_t benchStartFullTime_ = 0;
    size_t benchStartSweepCount_ = 0;
    size_t benchStartSweepTime_ = 0;
    size_t benchStartBytesAllocated_ = 0;
    Oop findMethod(const char* className, const char* selector);
    Oop findMethodInHierarchy(Oop cls, const char* selector);  // walks superclass chain
    Oop allocateInstance(const char* className);  // allocate zero-slot instance
    Oop findBenchFibMethod();  // Re-lookups Integer>>benchFib (GC-safe)
    void handleBenchComplete(Oop returnValue = Oop::nil());  // Benchmark run completion handler
    // Multi-benchmark support
    struct BenchSpec {
        std::string name;
        const char* className;
        const char* selector;
        int64_t arg;  // SmallInteger argument to method
        int runs;     // number of timed runs
        bool instanceReceiver = false;  // true: allocate instance of className as receiver, pass arg separately
    };
    std::vector<BenchSpec> benchSpecs_;
    int benchSpecIdx_ = 0;
    void startBench(const BenchSpec& spec);
    void setupBenchContext();

    // ===== BOOTSTRAP STARTUP STATE =====
    bool imageBooted_ = false;
    int startupAttempt_ = 0;
    bool startupSucceeded_ = false;
    bool displayInitialized_ = false;
    bool uiManagerStarted_ = false;
    bool sensorStartAttempted_ = false;
    bool selectorsInitialized_ = false;

    // ===== STDIO / FFI INIT GATES =====
    bool stdioInitialized_ = false;
    int stdinId_ = 0, stdoutId_ = 1, stderrId_ = 2;
    bool ffiInitialized_ = false;

    // ===== DIAGNOSTIC COUNTERS =====
    int preemptCount_ = 0;
    int bitbltFailCount_ = 0;

    // Clipboard (simple in-memory storage for headless mode)
    std::string clipboardText_;

    // File handles (maps Smalltalk file IDs to FILE pointers).  The image
    // sees a Cog-shaped 24-byte SQFile ByteArray (sessionID @0, our fileId
    // in the padding @4, FILE* @8, flag bytes @16+) — image code introspects
    // the handle (`pointerAt: 9` -> FILE* for fileno/fcntl/fsync via FFI),
    // so the shape is ABI.  This table stays the validity oracle; see
    // makeFileHandle/fileFromHandle in Primitives.cpp.
    std::map<int, FILE*> openFiles_;
    int nextFileId_ = 3;  // 0,1,2 reserved for stdin/stdout/stderr
    int32_t fileSessionID_ = 0;  // per-boot tag baked into handles (lazy-init)
    Oop makeFileHandle(int fileId, FILE* file, bool writable);
    FILE* fileFromHandle(Oop handleOop, int* outFileId = nullptr);
    // A read-only file's position after a large read or a setPosition:
    // pread does not move the FILE, and an fseeko to catch up refilled
    // the stdio buffer (a read() per 64 KB block of the sources file).
    // fileFromHandle applies it before any other use of the FILE.
    std::unordered_map<int, int64_t> filePendingPos_;
    FILE* fileFromHandleNoSync(Oop handleOop, int* outFileId);
    // Would forwarding o leave the method cache or the JIT caches stale?  They
    // hold methods, classes (by index) and selectors.
    bool becomeAffectsCaches(Oop o) const {
        if (!o.isObject() || o.isNil()) return false;
        ObjectHeader* h = o.asObjectPtr();
        if (h->isCompiledMethod()) return true;
        const uint32_t ci = h->classIndex();
        if (ci == byteSymbolClassIndex_ || ci == compiledBlockClassIndex_
                || ci == compiledMethodClassIndex_) return true;
        if (h->isBytesObject() && memory_.classAtIndex(ci).isObject()
                && memory_.classNameOf(memory_.classAtIndex(ci)).find("Symbol") != std::string::npos)
            return true;   // WideSymbol and the like
        const uint32_t hash = h->identityHash();
        return hash != 0 && memory_.classAtIndex(hash).rawBits() == o.rawBits();   // a class
    }

    // ===== CLASS INDEX CACHE =====
    // These are looked up dynamically from the class table at init time.
    // Do NOT hardcode values — they vary between images.
    uint32_t compiledMethodClassIndex_ = 0;
    uint32_t compiledBlockClassIndex_ = 0;
    uint32_t byteSymbolClassIndex_ = 0;
    uint32_t fullBlockClosureClassIndex_ = 0;
    uint32_t boxedFloatClassIndex_ = 0;   // BoxedFloat64 (compare fast path)
    uint32_t lookupClassIndexByName(const char* name);
    void initializeClassIndexCache();
public:
    uint32_t compiledBlockClassIndex() const { return compiledBlockClassIndex_; }
    uint32_t fullBlockClosureClassIndex() const { return fullBlockClosureClassIndex_; }
#if PHARO_JIT_ENABLED
    /// Inline block-create helper (called from emitted T1 code via
    /// jit_rt wrapper): create the FullBlockClosure for a PushFullBlock
    /// WITHOUT a JIT exit/resume round trip.  Pushes the closure onto
    /// state.sp.  Caller emits the j2jDepth==0 guard (the exit path
    /// materializes J2J saves first; this helper cannot).
    uint64_t jitInlineBlockCreate(jit::JITState& state, uint64_t packed);
    /// Full-fidelity prim 60/61 for the JIT prologue's format-coverage
    /// miss (fmt 24-31 CompiledMethod, Strings, floats...).  Stages
    /// rcvr/idx(/val) above state.sp (GC-visible: both sp views bumped),
    /// runs the REAL primitive, returns 1 + *out on success, 0 on
    /// genuine failure (then the fallback body is semantically correct).
    uint64_t jitPrimAtFull(jit::JITState& state, uint64_t rcvBits,
                           uint64_t idxTagged, uint64_t* out,
                           bool isPut, uint64_t valBits);
#endif  // PHARO_JIT_ENABLED (jit::JITState-typed helpers)
    /// SmallFloat64 + - * / (primitives 541 542 549 550) on two oops, for
    /// T1's primitive prologue (jit_rt_float_arith): the interpreter's
    /// primitive exactly, a BoxedFloat64 result included.  false = the
    /// primitive fails (then the method body is the right fallback).
    bool jitFloatArith(uint64_t rcvBits, uint64_t argBits, int prim, uint64_t* out);
    /// Blocker #4 test: sync C++ interpreter globals from a live JITState (def
    /// in Interpreter.cpp where jit::JITState is fully visible).
#if PHARO_JIT_ENABLED
    void syncGlobalsFromJITState(jit::JITState& s);
#endif
private:

    // ===== CACHES =====

    std::array<MethodCacheEntry, MethodCacheSize> methodCache_;
    WellKnownSelectors selectors_;
    // The Context methods for aboutToReturn:through:, return:through: and
    // resume:through: as found at image start (a GC root; see
    // mcfUnwindProtocolIsStock).
    Oop stockUnwindMethods_[3];
    // Bumped by every method-cache or inline-cache flush (flushMethodCache,
    // flushJITCaches): the image's only way to make a changed method
    // dictionary visible, so the answer of mcfUnwindProtocolIsStock stays
    // valid until the epoch moves (three cache lookups per NLR through
    // ensure: cost 5.7% of that loop).
    uint64_t methodChangeEpoch_ = 1;
    uint64_t unwindCheckEpoch_ = 0;
    bool unwindProtocolIsStock_ = false;
    std::array<PrimitiveFunc, 700> primitiveTable_;  // Must be >= 661 for generated_primitives.inc

    // Named primitive registry - maps "moduleName:primitiveName" to function
    std::map<std::string, PrimitiveFunc> namedPrimitives_;

    // External plugin primitive registry (free C functions, not member functions)
    std::map<std::string, ExternalPrimFunc> externalPrimitives_;

    // primitiveExternalCall resolution cache.  Resolving a named primitive
    // scans the method's literals, builds std::strings and tries every
    // module:name pair -- per CALL.  Cog resolves once and caches the index in
    // the spec literal; this caches the resolved target per method instead.
    // Old-space methods only (a young method moves on every scavenge); keyed
    // by the method oop and the full-GC count (compaction moves old objects),
    // and cleared by flushMethodCache (become, method changes).
    struct ExtCallCacheEntry {
        uint64_t method = 0;
        size_t gcEpoch = 0;
        PrimitiveFunc named = nullptr;
        ExternalPrimFunc ext = nullptr;
        bool missing = false;    // no implementation: fail at once
    };
    static constexpr size_t kExtCallCacheSize = 256;
    std::array<ExtCallCacheEntry, kExtCallCacheSize> extCallCache_{};

    // Bytecode history for debugging
    std::array<uint8_t, 256> recentBytecodes_;
    size_t recentBytecodeIdx_ = 0;

    /// Clear the method cache (used when methods are modified or GC runs)
    void flushMethodCache() {
        methodChangeEpoch_++;
        if (__builtin_expect(GET_DEBUG_BOOL(PHARO_FLUSH_CENSUS), 0)) {
            static uint64_t nf = 0;
            if ((++nf & 63) == 0) {
                void* bt[6];
                int nb = backtrace(bt, 6);
                fprintf(stderr, "[FLUSH-CENSUS] method cache flushes=%llu:", (unsigned long long)nf);
                for (int k = 1; k < nb; k++) {
                    Dl_info di{};
                    dladdr(bt[k], &di);
                    fprintf(stderr, " <- %s", di.dli_sname ? di.dli_sname : "?");
                }
                fprintf(stderr, "\n");
            }
        }
        extCallCache_.fill(ExtCallCacheEntry{});
#if PHARO_JIT_ENABLED
        jit::mcfClearPerformCache();   // it caches lookups too
#endif
        for (auto& entry : methodCache_) {
            entry.selector = Oop::nil();
            entry.classOop = Oop::nil();
            entry.method = Oop::nil();
            entry.accessorIndex = -1;
            entry.setterIndex = -1;
            entry.returnsSelf = false;
        }
    }

    /// Flush JIT inline caches and mega cache.
    /// Must be called after GC (compaction moves objects, invalidating cached Oops),
    /// after become:, and after method changes.
    void recheckBlockValueOverride();
    // While FullBlockClosure>>value is overridden: must this special
    // #value send look the method up?  Yes in a method that has machine
    // code (Cog's JIT sends it), no in a cold one (Cog's interpreter takes
    // its shortcut, and OCSpecialSelectorTest pins that).
    bool specialValueNeedsLookup();
    void flushJITCaches() {
        methodChangeEpoch_++;
#if PHARO_JIT_ENABLED
        if (jitRuntime_.isInitialized()) {
            jitRuntime_.flushCaches();
        }
        jit::mcfClearSiteCaches();
        // It caches lookups (selector, class -> method): the selective
        // flushes (primitives 116, 119, 120) after a method changes come
        // through here, not through flushMethodCache.
        jit::mcfClearPerformCache();
#endif
    }

    /// Full JIT recovery after GC compaction: flush caches, rebuild MethodMap
    /// from updated JITMethod headers, update special Oops, clear count map.
    void recoverJITAfterGC() {
#if PHARO_JIT_ENABLED
        if (jitRuntime_.isInitialized()) {
            jitRuntime_.recoverAfterGC(memory_);
        }
        // ExtSend site caches hold method oops, and compaction moves
        // methods: a stale entry called whatever method moved to that
        // address (FormSet>>asForm for FormSet class>>extent:depth:forms:).
        jit::mcfClearSiteCaches();
        recoverSistaAfterGC();
#endif
    }
#if PHARO_JIT_ENABLED
    // Clears Sista's method→fn cache — raw oop keys go stale across
    // Spur compaction.  Defined in Interpreter.cpp so it can see the
    // file-scope Sista runtime pointer.
    void recoverSistaAfterGC();

#endif

public:
#if PHARO_JIT_ENABLED
    // jit-may22b Step 1: rekey Sista's cache during the compact's
    // pointer-update phase, while forwarders are still valid.
    // Caller passes a follow callback: `uint64_t newBits = follow(oldBits)`
    // (0 = drop entry).  Public because ObjectMemory calls it from
    // updatePointersAfterCompact.  Uses std::function to avoid pulling
    // SistaRuntime.hpp into ObjectMemory's translation unit.
    void rekeySistaCacheViaForwarders(
        const std::function<uint64_t(uint64_t)>& follow);
#endif

    // ===== JIT COMPILER =====
#if PHARO_JIT_ENABLED
    jit::JITRuntime jitRuntime_;
    bool jitInitialized_ = false;

    // Try to execute via JIT. Returns true if JIT handled the method
    // (caller should NOT proceed with interpreter execution).
    bool tryJITActivation(Oop method, int argCount);

    // Populate a SavedFrame from a J2JSave at materialize-bail time.
    // Returns false if both save.jitMethod and fallbackJM are null
    // (caller must bail).  See Interpreter.cpp for full semantics.
    bool materializeJ2JSaveIntoFrame(
        SavedFrame& frame, J2JSave& save, jit::JITMethod* fallbackJM,
        const char* siteTag);

    // Inline fast-reject for tryJITActivation (todo.md §2.9).
    // Returns true if the method has a chance of being JIT-compiled;
    // false means definitely not — caller should skip the
    // tryJITActivation call entirely, avoiding its prologue/epilogue.
    //
    // The full check is `jitRuntime_.methodMap().lookup(...)` +
    // executable check; we inline both here.  The call site pattern is:
    //   if (canJITActivate(method) && tryJITActivation(method, argCount))
    //       return;
    // Short-circuit `&&` avoids the call entirely on the miss path.
    inline bool canJITActivate(Oop method) {
#if PHARO_JIT_ENABLED
        if (!jitInitialized_) return false;
        if (!method.isObject() || method.rawBits() < 0x10000) return false;
        jit::JITMethod* jm = jitRuntime_.methodMap().lookup(method.rawBits());
        if (!jm || !jm->isExecutable()) return false;
        // jit-may24 Step 2: don't re-enter JIT while a materialize-bail
        // unwind is in progress.  Two-stage check: counter fast-path
        // (1 load) bails out when no mat frames exist; full 4-frame
        // scan verifies (mirrors original scan exactly — keeps the
        // safety of the proven-correct scan).  When counter is
        // accurate (default), no scan happens.  When counter
        // mismatches (some path missed an increment/decrement), the
        // scan catches the actual matRetSlot frame regardless.
        // PHARO_T1_ALLOW_NESTED_JIT_BAIL=1 opts out (legacy buggy
        // behavior, for bisection).
        if (__builtin_expect(materializedFrameCount_ > 0
                && !GET_DEBUG_BOOL(PHARO_T1_ALLOW_NESTED_JIT_BAIL), 0)) {
            // 2026-06-12: the scan was 4 frames deep, which refused JIT
            // for the ENTIRE call subtree under any materialize-bailed
            // frame — the dict loop keeps one around constantly, so
            // 99.9% of scanFor: activations (and everything nested)
            // ran INTERPRETED (the [SF-ACT] cascade).  Only the DIRECT
            // child matters: its return edge writes into the mat
            // frame's context slot, which only interp returnFromMethod
            // honors.  Deeper activations return into ordinary frames
            // first.  PHARO_JIT_MATGUARD_DEEP=1 restores the 4-deep
            // scan for bisection.
            // NOTE 2026-06-12: a rare startup DNU flickers under
            // DET_SCHED INDEPENDENT of this guard's depth (same binary
            // flips 0/5 vs 5/5 across reruns under load; an A/B that
            // first blamed the 1-deep narrowing was noise).  DET_SCHED
            // does not pin all timing (GC/startup Delay).  Flake hunt
            // = separate forensic session; capture-on-fire loop in
            // WIP checkpoint bbb.
            size_t scan = GET_DEBUG_BOOL(PHARO_JIT_MATGUARD_DEEP)
                ? ((frameDepth_ < 4) ? frameDepth_ : 4)
                : (frameDepth_ < 1 ? frameDepth_ : 1);
            for (size_t i = 0; i < scan; i++) {
                if (savedFrames_[frameDepth_ - 1 - i].retSlot()
                        != nullptr) {
                    return false;
                }
            }
        }
        return true;
#else
        (void)method;
        return false;
#endif
    }

    // On-stack replacement: at interpreter backward jumps, check if the
    // current method is JIT-compiled and transfer execution to JIT.
    void tryOSRAtBackwardJump();

    // Per-bytecode Sista hook (item #8 in jit-multiweek-work.md).
    // Called at backward-jump targets (loop headers).  Looks up the
    // per-(method, bcOffset) Sista cache; on hit, dispatches into
    // the lowered loop body.  On miss, bumps a counter and on
    // threshold queues a Sista compile of the loop body.
    void tryPerBcSistaAtBackwardJump();
#endif  // PHARO_JIT_ENABLED — finalization helpers below run regardless

    // Cog-spec interrupt check fired at backward branches.  Matches
    // cointerp-cpp.c:12236-12260 (backwardJumpCountByte mechanism).
    // Delivers pending finalization signals at a bytecode-safe point.
    // Under PHARO_FINALIZE_DEFERRED, drains the mourn queue natively
    // (bypassing P50/P51 FinalizationProcess) for deterministic timing.
    // Defined regardless of JIT — bytecode dispatch in Interpreter.cpp
    // calls this on every backward branch.
    void backwardBranchInterruptCheck();
    /// PHARO_WIDOW_TRACE_SEL diagnostic: name an activation widowed on return.
    void traceWidow(const char* site, Oop ctx);
    /// PHARO_WIDOW_TRACE_SEL diagnostic: name a RETURN and whether it had a context.
    void traceReturnPath(const char* site, Oop methodOop, Oop ctx);
    void checkMatCtxOwner(int line, Oop methodOop);
    void noteDeadReuse(const char* site, Oop ctx, Oop frameMethod);
    void liveWidowCheck(const char* site, Oop ctx);
    void noteFd0Widow(int site, Oop returningMethod);
    void checkActivation(int site, Oop ctx, const Oop* tempBase);
    void crossKillCheck(const char* site, Oop ctx);
    void crossResumeCheck(Oop sender, Oop returning);
    bool otherProcessOwns(Oop ctx, uint64_t* proc, size_t* depth);
    void classifyRehome(Oop oldCtx, Oop newCtx);
    void dumpCrashState();
    void checkIpCoherence(const char* site, bool walk = false);
    // PHARO_TRACE_JIT_BC: log JIT entries/resumes of one method chosen by
    // its bytecode prefix.  bcOff < 0 means a fresh activation.
    void traceJitBc(const char* site, Oop method, long bcOff);
    void ipRingStep(uint8_t bc);   // PHARO_IP_RING
    void checkPcBoundary(const char* site, Oop method, const uint8_t* ip, const char* detail);

    // Incremented by every transferTo().  The JIT chain loops compare it
    // around a primitive or activation: if it moved, the frame on top
    // belongs to another process and only the interpreter may continue it.
    // PHARO_NO_SWITCH_BAIL restores the old frameDepth_-only test (A/B).
    uint64_t processSwitchCount_ = 0;
    bool processSwitchedSince(uint64_t before) const {
        return processSwitchCount_ != before
            && !GET_DEBUG_BOOL(PHARO_NO_SWITCH_BAIL);
    }

    // Drain mournQueue_ synchronously in C++ by reimplementing
    // WeakKeyAssociation>>mourn + Dictionary>>removeKey:ifAbsent:
    // + fixCollisionsFrom: semantics.  Called from
    // backwardBranchInterruptCheck.  Avoids the P50/P51 scheduling
    // race in Pharo's FinalizationProcess.
    void drainMournQueueNatively();
    uint32_t weakKeyAssociationClassIndex_ = 0;
    uint32_t weakArrayClassIndex_ = 0;  // Used to drop WeakArray mourners (see drainMournQueueNatively)
    uint32_t weakValueAssociationClassIndex_ = 0;  // Processed natively like WKA (same Association layout)
#if PHARO_JIT_ENABLED  // re-open: tryJITResumeInCaller and below are JIT-only

    // After a send returns, try to re-enter JIT execution in the caller.
    // Called from returnValue() after push(result).
    /// After a return, resume the caller in emitted code when it has some.
    /// Inline gate for the common answer -- the caller is not compiled --
    /// so most returns skip the large out-of-line resume function and its
    /// register saves.  The slow function repeats every check.
    void tryJITResumeInCaller() {
#if PHARO_JIT_ENABLED
        if (inJITResume_) return;
        if (!method_.isObject() || method_.rawBits() < 0x10000) return;
        if (!jitRuntime_.methodMap().lookup(method_.rawBits())) return;
        tryJITResumeInCallerSlow();
#endif
    }
    void tryJITResumeInCallerSlow();

    // Compute the current bytecode offset (IP - method bytecode start).
    // Returns UINT32_MAX if it can't be computed.
    uint32_t computeCurrentBCOffset();

    // Patch the inline cache after the interpreter resolves a send.
    // Called from sendSelector() after method lookup succeeds.
    // Called after every send.  Almost always nothing is pending, so the
    // test is inline and the body (patchJITICAfterSendSlow) is only called
    // when there is a patch or one of its debug knobs wants every call.
    inline void patchJITICAfterSend(Oop resolvedMethod, Oop receiver, Oop selector) {
        if (pendingICPatch_
                || __builtin_expect(GET_DEBUG_BOOL(PHARO_T1_INLINE_J2J)
                                    || GET_DEBUG_BOOL(PHARO_IC_PATCH_DEBUG), 0))
            patchJITICAfterSendSlow(resolvedMethod, receiver, selector);
    }
    void patchJITICAfterSendSlow(Oop resolvedMethod, Oop receiver, Oop selector);
    // Re-resolve a cached IC method against the receiver's live class; returns
    // the fresh method on mismatch (stale-IC dispatch guard, blocker #4 T1).
    Oop validateICTarget(const char* tag, Oop cached, Oop* sp, int sendArgCount);

    // Phase 4 monomorphic inlining: read T1's IC table for this method
    // and return its monomorphic entries as Sista InlineHints.  Empty
    // if the method has no JITMethod or no monomorphic IC sites.
    std::vector<sista::InlineHint>
    extractInlineHintsForMethod(Oop method);

    // Initialize JIT on first use (lazy init after image is loaded)
    void initializeJIT();

    // Pending IC patch data (set during ExitSend when IC was empty)
    uint64_t* pendingICPatch_ = nullptr;
    int pendingICSendArgCount_ = 0;
    // Caller method that owns pendingICPatch_'s slot.  Captured at
    // set time so patchJITICAfterSend can call
    // sistaRuntime->invalidateIfHintless(method) once its IC patches.
    Oop pendingICOwnerMethod_;

    // Re-entrancy guard for JIT resume chaining
    bool inJITResume_ = false;

    // Machine-code frames (docs/mc-frames-design.md).  Set by mcfExit when
    // machine code leaves a send to the interpreter: the code address that
    // continues the caller after the send, keyed by the ip after the send.
    // pushFrame moves it into the callee's SavedFrame.
    // The ip after the send whose IC mcfRun left pending (pendingICPatch_);
    // patchJITICAfterSendSlow applies the patch only to that send.
    const uint8_t* pendingICOwnerIP_ = nullptr;
    void* pendingMcReturn_ = nullptr;
    // The memo of the record the last popFrame popped (cleared in the
    // record): see popFrame and mcfPoppedMemo.
    void* poppedMcReturn_ = nullptr;
    void* poppedMcJM_ = nullptr;
    size_t poppedMcDepth_ = SIZE_MAX;
    // The popped record's memo when `popped` is that record and it is
    // current; nullptr otherwise.
    void* mcfPoppedMemo(const SavedFrame* popped, void** jm) const {
        if (popped && poppedMcReturn_ && popped == &savedFrames_[poppedMcDepth_]
                && poppedMcDepth_ == frameDepth_
                && popped->ip() == instructionPointer_
                && !GET_DEBUG_BOOL(PHARO_MCF_NO_POP_MEMO_KEEP)) {
            *jm = poppedMcJM_;
            return poppedMcReturn_;
        }
        return nullptr;
    }
    const uint8_t* pendingMcKeyIP_ = nullptr;
    void* pendingMcJM_ = nullptr;
    uint32_t pendingMcEpoch_ = 0;
    // True while mcfRun runs machine code or handles its exit: the
    // activation and return hooks must not nest a second mcfRun.
    bool mcfActive_ = false;
    jit::JITState* mcfState_ = nullptr;   // reused by every mcfRun
    uint64_t mcfConstEpoch_ = 0;          // g_objectMotionEpoch when its oops were set
    // Is the current frame a method frame (not a block)?
    bool mcfIsMethodFrame() const;
    bool mcfIsBlockFrame() const;
    void mcfSyncRegisters(const jit::JITState& st);
    bool mcfBlockHasNLR(Oop compiledBlock);
    void mcfActivateBlock();
    // Run the compiled code of the frame just activated; false = not run.
    bool mcfActivate(Oop method);
    // After returnValue: continue the current frame in machine code, from
    // the popped frame's memo or a lookup.  popped may be null.
    void mcfResumeAfterReturn(const SavedFrame* popped);
    void mcfRun(jit::JITMethod* jm, void* entry);
    void mcfCensus(const jit::JITState& st);
    void mcfInit();
    bool mcfPrologueIsPrimitive(Oop method);
    void mcfNotePrimitiveTarget(Oop method, Oop receiver = Oop::fromRawBits(0));
    void* mcfExtSendTarget(jit::JITState* st, uint32_t desc);
    bool mcfPrimMethodCallable(Oop method, int p);
#endif  // PHARO_JIT_ENABLED — interpreter members below run regardless
    size_t findBlockHomeFrame(Oop& homeMethodOop, Oop outerContext, Oop methodToExecute);
    Oop lexicalHomeContextOf(Oop closure);
    Oop lexicalHomeFromContext(Oop outerContext);
    bool contextHasReturned(Oop context);
    bool lexicalHomeHasReturned();
    // Where a LIVE lexical home context is, by identity.  See homeSiteOf.
    enum class HomeSite { Unknown, Frame, Chain };
    HomeSite homeSiteOf(Oop home, size_t& frameIndex);
    Oop lexicalHomeOfRunningBlock();
    HomeSite runningBlockHomeSite(Oop& liveHome, size_t& frameIndex);
    Oop liveLexicalHomeOfRunningBlock();
    void nlrFallbackNote(const char* site, bool liveHome, Oop homeMethod);
    Oop blockHomeMethodForNLR(Oop compiledBlock);
#if PHARO_JIT_ENABLED  // re-open: JIT-only members below
    void mcfSetBlockHome(Oop closure);
    void mcfCtxSync(jit::JITState* st);
    void mcfCtxFields(jit::JITState* st);
#endif  // PHARO_JIT_ENABLED — interpreter members below run regardless
    std::string eventMethodName(Oop m);
    void eventRecMethods();
#if PHARO_JIT_ENABLED  // re-open: JIT-only members below
    uint64_t mcfBlockCreate(jit::JITState* st, uint64_t packed);
    void* mcfPerformTarget(jit::JITState* st, int nArgs, uint8_t* ipAfter);
    uint64_t mcfArrayCreate(jit::JITState* st, uint32_t desc);
    void mcfCallCensusDump();
    void mcfClearMemos();
    bool mcfIsIdentityEquals(Oop method);
    Oop mcfSelectorAtSend(const uint8_t* ip, Oop method);
    bool mcfCacheableOop(Oop m) const;
#endif  // PHARO_JIT_ENABLED — interpreter members below run regardless
    bool atInterruptPoint() const;
    bool isUnwindMarkerMethod(Oop method) const;   // primitive 198: ensure:, ifCurtailed:
    bool ensureFrameAtEntry() const;
#if PHARO_JIT_ENABLED  // re-open: JIT-only members below
    // Set by returnValue when a return resumed a sender context; mcfRun then
    // continues that context's method in machine code.
    bool mcfReturnedIntoContext_ = false;
    bool mcfConstantReturn(Oop method, Oop& value);
    jit::McfCallEntry* mcfPrimFailBodyEntry(Oop method, Oop rcv);
    bool mcfFastReplace(jit::JITState* st);
    bool mcfFastClone(jit::JITState* st);
    void* mcfPerformInPlace(jit::JITState* st, int nArgs, uint8_t* ipAfter, Oop selector, Oop target,
                            Oop rcv, jit::McfCallEntry*& e);
    // McfPerformEntry fill: entryWord is a call-cache entry pointer, or a
    // quick result: 1 = the constant in methodWord, 3 = self, idx << 3 | 5 =
    // instance variable idx; or prim << 3 | 7 = run primitive prim.
    void mcfPerformCachePut(Oop selector, Oop rcv, int nArgs, uint64_t methodWord, uint64_t entryWord);
    Oop mcfThisContext(jit::JITState* st);
    bool isContextResumeMethod(Oop m);
    bool mcfResumeShortcut();
    void* mcfNonLocalReturn(jit::JITState* st);
#endif  // PHARO_JIT_ENABLED — interpreter members below run regardless
    bool followForwardersDeep(Oop o, int depth);
    // Spur's primitive contract for forwarders (StackInterpreter
    // checkForAndFollowForwardedPrimitiveState; docs/pinned-forwarders.md):
    // a primitive sees no forwarder as receiver or argument, and an external
    // or named primitive (BitBlt, the plugins, FFI) that fails while
    // forwarders exist gets the fields of its operands followed (the slots
    // are rewritten, so the referrer is fixed for good) and runs once more.
    // Spur reads the follow depth from a per-primitive table.  With no
    // forwarder in the heap the cost is one flag test.
    // callPrimitive is the one entry for every dispatch that calls a
    // PrimitiveFunc directly.
    static constexpr int kPrimitiveFollowDepth = 2;   // BitBlt -> Form -> bits
    static constexpr int kPrimExternalCall = 117;
    bool followPrimitiveOperands(int argCount, int depth);
    [[gnu::always_inline]] PrimitiveResult callPrimitive(PrimitiveFunc prim, int primIndex, int argCount) {
        if (__builtin_expect(g_lazyForwarders, 0))
            return callPrimitiveWithForwarders(prim, primIndex, argCount);
        return (this->*prim)(argCount);
    }
    [[gnu::noinline]] PrimitiveResult callPrimitiveWithForwarders(PrimitiveFunc prim, int primIndex, int argCount);
#if PHARO_JIT_ENABLED  // re-open: JIT-only members below
    // The NLR through one ensure: frame without the image's unwind protocol
    // (docs/native-nlr-plan.md, "ensure shortcut").  e = the ensure: frame's
    // depth.  ensureShortcutOk is check-only; the commit runs after it.
    bool mcfEnsureShortcutOk(size_t h, size_t d, size_t e);
    // True while Context's aboutToReturn:through:, return:through: and
    // resume:through: are still the methods the image shipped with.  The
    // ensure shortcut replaces those three sends, so a tool that wraps one
    // (MethodProxies) must see the real protocol run instead.
    bool mcfUnwindProtocolIsStock();
    void* mcfEnsureShortcutCommit(jit::JITState* st, size_t h, size_t e, Oop value);
    // Trim steps 7-8 (docs/mcf-call-trim-plan.md): a record's closure is
    // fp[0] of a block frame (INV-FP0), nil for a method frame; its active
    // context is activeContext_ (INV-AC).  Native pushes no longer write
    // the raw fields.
#endif  // PHARO_JIT_ENABLED — interpreter members below run regardless
    Oop recClosure(const SavedFrame& f) const {
#if PHARO_JIT_ENABLED
        if (!jit::g_mcfLazyCloAct || !f.fp() || !f.savedMethod.isObject())
            return f.savedClosureRaw;
        return f.savedMethod.asObjectPtr()->classIndex() == compiledBlockClassIndex_
            ? f.fp()[0] : memory_.nil();
#else
        return f.savedClosureRaw;   // no native pushes: the record holds the raw field
#endif
    }
    Oop recActiveCtx(const SavedFrame& f) const {
#if PHARO_JIT_ENABLED
        return jit::g_mcfLazyCloAct ? activeContext_ : f.savedActiveContextRaw;
#else
        return f.savedActiveContextRaw;
#endif
    }
#if PHARO_JIT_ENABLED  // re-open: JIT-only members below
    // The state's closure under the lazy scheme: fp[0] of block code, else
    // nil (tempBase is current at every JIT -> C++ edge).
    void mcfDeriveClosure(jit::JITState& st) const {
        if (!jit::g_mcfLazyCloAct || !st.jitMethod || !st.tempBase) return;
        st.closure = st.jitMethod->isBlock ? st.tempBase[-1] : memory_.nil();
    }
#endif  // PHARO_JIT_ENABLED — interpreter members below run regardless
    // The home method of a frame running `method` with `closure` (nil for a
    // method frame): activateBlock's choice, as mcfSyncRegisters derives it.
    // homeMethod_ is only read by diagnostics; records no longer save it.
    Oop homeMethodFor(Oop method, Oop closure) {
        if (closure.isNil() || !closure.isObject()) return method;
        ObjectHeader* clo = closure.asObjectPtr();
        Oop cb = clo->slotAt(1);
        Oop home = cb.isObject() ? memory_.fetchPointer(2, cb) : Oop::nil();
        if (home.isObject()) return home;
        Oop outer = clo->slotAt(0);
        return outer.isObject() && !outer.isNil() ? memory_.fetchPointer(3, outer) : method;
    }
    // A slot store into a context being materialized: a raw store when the
    // context is young (no barrier needed), else storePointer.  Most
    // contexts a frame sync writes are young; storePointer's checks were
    // half of materializeFrameStack (a non-local return through ensure:
    // syncs ~60 slots).
    void ctxStore(size_t k, Oop ctx, Oop v) {   // storePointer's argument order
        if (memory_.isYoung(ctx) && !GET_DEBUG_BOOL(PHARO_SHADOW_SLOTS)
                && !GET_DEBUG_BOOL(PHARO_SENDER_TRIPWIRE)) {
            ObjectHeader* h = ctx.asObjectPtr();
            if (k < h->slotCount()) { h->slots()[k] = v; return; }
        }
        memory_.storePointer(k, ctx, v);
    }
    // Slots of a context made for a frame: 6 + the header's frame size, as
    // Cog sizes it (16, or 56 with the large-frame bit 17), or 6 + numTemps
    // + stackDepth + 8 when that is more.  (Was 6 + numTemps + 32 at least:
    // twice Cog's size for most methods, all of it nil-filled.)
    static size_t contextSlotsFor(Oop methodHeader, int numTemps, ptrdiff_t stackDepth) {
        size_t frame = (methodHeader.asSmallInteger() >> 17) & 1 ? 56 : 16;
        size_t need = (size_t)numTemps + (size_t)(stackDepth > 0 ? stackDepth : 0) + 8;
        return 6 + (need > frame ? need : frame);
    }
#if PHARO_JIT_ENABLED  // re-open: JIT-only members below
    bool mcfTinyShape(Oop method, uint64_t& prim);
    void mcfFillICAtExit(jit::JITState& st);
    int mcfSpecialSendPrim(jit::JITState& st, jit::JITMethod* jm, void** cont);
    void mcfDeriveView(jit::JITState& st);
#endif  // PHARO_JIT_ENABLED — interpreter members below run regardless
    static constexpr size_t kNlrHomeMemoSize = 64;
    struct NlrHomeMemo { uint64_t code = 0; uint64_t outer = 0; uint64_t home = 0; };
    NlrHomeMemo nlrHomeMemo_[kNlrHomeMemoSize];
    uint64_t nlrHomeMemoEpoch_ = ~0ULL;
    Oop nlrHomeCMOfMemo(Oop code);
    void killContextsThrough(Oop from, Oop homeCtx);
    static constexpr size_t kBcEndMemoSize = 256;
    struct BcEndMemo { uint64_t method = 0; uint64_t off = 0; };
    BcEndMemo bcEndMemo_[kBcEndMemoSize];
    uint64_t bcEndMemoEpoch_ = ~0ULL;
    uint8_t* bytecodeEndOf(Oop method) {
        ObjectHeader* mo = method.asObjectPtr();
        return mo->bytes() + mo->compiledCodeByteSize();
    }
#if PHARO_JIT_ENABLED  // re-open: JIT-only members below
    void mcfVerifyMemo(const SavedFrame& f, const char* site);
    int mcfCallPrimitive(jit::JITState* st, int primIndex, int nArgs);
    void mcfVerifyEq(jit::JITState* st, Oop rcv, Oop arg, Oop answer, uint64_t where);
    void mcfVerifyCall(jit::JITState* st, Oop method, uint64_t where);
    void mcfVerifyRet(jit::JITState* st, Oop value, void* frame);
    void mcfVerifyPush(jit::JITState* st);
    void mcfWatchStore(const char* site, int primIndex, int nArgs);
    void mcfVerifyReceiver(jit::JITState* st, const char* site);

    // B-1: depth of nested jitSistaCallSend frames.  When > 0, an outer
    // helper is driving step(), and nested sends (recursive Sista
    // callees) MUST bail to the interpreter rather than re-enter the
    // helper — otherwise fib-like recursive workloads blow the C
    // stack.  jit_rt_sista_call_send checks this and deopts (returns
    // 0) when depth would exceed the cap.
    int sistaHelperDepth_ = 0;

    // (inSyncSend_ moved outside the JIT block — see below; it's a
    // plain bool referenced from non-JIT-guarded periodic-check code.)

    // IC statistics
    size_t jitICHits_ = 0;        // ExitSendCached exits (IC hit, skip lookup)
    size_t jitICMisses_ = 0;      // ExitSend exits from sendMono (IC miss or empty)
    size_t jitICPatches_ = 0;     // Successful IC data patches
    size_t jitICStale_ = 0;       // Stale IC invalidations
    // Miss breakdown (why ExitSend fired):
    size_t jitICMissNoSelBits_ = 0;    // icData[18] was 0 — megacache path skipped
    size_t jitICMissCold_ = 0;         // IC had empty slots — first miss at this site
    size_t jitICMissPolymorphic_ = 0;  // IC had entries but none matched — true polymorphism
    size_t jitICMissNoICData_ = 0;     // state.icDataPtr was null (shouldn't happen for T1)
    size_t jitJ2JChains_ = 0;     // JIT-to-JIT chain hits (resume path)
    size_t jitJ2JFallbacks_ = 0;  // JIT-to-JIT fallbacks (resume path)
    size_t jitJ2JActChains_ = 0;  // JIT-to-JIT chain hits (activation path)
    size_t jitJ2JActFalls_ = 0;   // JIT-to-JIT fallbacks (activation path)
    size_t jitJ2JDirectPatches_ = 0;  // IC entries with J2J direct call bit set
    size_t jitJ2JStencilCalls_ = 0;   // Stencil-internal J2J pushFrame calls
    size_t jitJ2JStencilReturns_ = 0; // Stencil-internal J2J popFrame (successful return)
    size_t jitActivations_ = 0;       // tryJITActivation calls
    size_t jitActivationHits_ = 0;    // tryJITActivation entered JIT code

    // --- Chain loop path diagnostics ---
    size_t jitChainPrimChains_ = 0;      // Primitives that chained (no frame push)
    size_t jitChainPrimFalls_ = 0;       // Primitives that pushed frame → bail
    size_t jitPrimFallHisto_[600] = {};  // Per-primitive fall histogram (temp profiling)
    size_t jitPrimChainHisto_[600] = {};  // Per-primitive chain histogram (temp profiling)
    size_t jitMaterializeCount_ = 0;    // materializeJ2J with j2jDepth > 0 (temp diag)
    size_t jitMaterializeTotalDepth_ = 0; // cumulative j2jDepth materialized
    size_t jitChainActivateFalls_ = 0;   // activateMethod pushed frame → bail
    size_t jitChainActivateChains_ = 0;  // activateMethod completed in-place → chain
    // Stencil-J2J non-return exit breakdown
    size_t jitStencilFallSendCached_ = 0;
    size_t jitStencilFallSend_ = 0;
    size_t jitStencilFallJ2JCall_ = 0;
    size_t jitStencilFallOther_ = 0;
    size_t jitYieldCount_ = 0;  // ExitYield hits (backward-jump yield check)
    size_t jitOSREntries_ = 0;  // On-stack replacement entries from backward jumps
    int osrCountdown_ = 0;      // OSR sampling: only check every N backward jumps

    // Matches Cog's `backwardJumpCountByte` — interrupt check fires
    // when this hits 0 (every ~60 backward jumps).  Only consulted
    // when PHARO_FINALIZE_DEFERRED is set.  Used by
    // backwardBranchInterruptCheck regardless of JIT.
#endif  // PHARO_JIT_ENABLED — countdown is JIT-independent
    int backwardBranchCountdown_ = 0;
    static constexpr int kBackwardBranchCheckReload = 60;
#if PHARO_JIT_ENABLED  // re-open: remaining JIT-only fields below

    // Last JIT return tracker — for diagnosing wrong-value DNUs.
    // Updated on every ExitReturn from JIT. Checked in DNU handler.
    struct {
        uint64_t methodBits = 0;  // CompiledMethod oop of callee that returned
        uint64_t returnBits = 0;  // Return value raw bits
        size_t   frameDepth = 0;  // Frame depth at return time
        bool     wasResume = false; // true = tryJITResumeInCaller, false = tryJITActivation
    } lastJitReturn_;

    // J2J ban set: methods whose J2J calls always bail out (callee modifies
    // state before hitting a send, causing double-execution on re-entry).
    // Key = method oop raw bits. Checked in patchJITICAfterSend to avoid
    // setting the J2J entry bit for these methods.
    std::unordered_set<uint64_t> j2jBannedMethods_;
public:
    bool isJ2JBanned(uint64_t methodBits) const {
        return j2jBannedMethods_.count(methodBits) > 0;
    }
    size_t jitICHits() const { return jitICHits_; }
    size_t jitICMisses() const { return jitICMisses_; }
    size_t jitICPatches() const { return jitICPatches_; }
    size_t jitICStale() const { return jitICStale_; }
    size_t jitJ2JChains() const { return jitJ2JChains_; }
    size_t jitJ2JFallbacks() const { return jitJ2JFallbacks_; }
    size_t jitJ2JActChains() const { return jitJ2JActChains_; }
    size_t jitJ2JActFalls() const { return jitJ2JActFalls_; }
    size_t jitJ2JDirectPatches() const { return jitJ2JDirectPatches_; }
    size_t jitJ2JStencilCalls() const { return jitJ2JStencilCalls_; }
    size_t jitJ2JStencilReturns() const { return jitJ2JStencilReturns_; }
    void incJ2JStencilCalls() { jitJ2JStencilCalls_++; }
    void incJ2JStencilReturns() { jitJ2JStencilReturns_++; }
    size_t jitActivations() const { return jitActivations_; }
    size_t jitActivationHits() const { return jitActivationHits_; }
    void trackJ2JEntry(jit::JITState* state);
    void trackJ2JReturn(jit::JITState* state);

    /// J2J direct call: lightweight frame push/pop for GC root scanning.
    /// Called from jit_rt_push_frame / jit_rt_pop_frame during stencil execution.
    inline void pushFrameForJIT(jit::JITState* state) {
        // Entry-path census for the scanFor: bypass.
        if (__builtin_expect(GET_DEBUG_BOOL(PHARO_JIT_FAIL_REASONS), 0)) {
            static uint64_t pfj = 0;
            Oop m = newMethod_;
            (void)m;
            ++pfj;
            if ((pfj & 0x7FFFF) == 1)
                fprintf(stderr, "[SF-PUSHFRAMEJIT] n=%llu\n",
                    (unsigned long long)pfj);
        }
        // 2026-05-07 A1 hunt: log pushFrameForJIT for pollEvent:
        const bool a1TraceFJ = GET_DEBUG_BOOL(PHARO_A1_TRACE);
        if (__builtin_expect(a1TraceFJ, 0)) {
            Oop targetMethodCheck = Oop::fromRawBits(state->cachedTarget.rawBits());
            if (targetMethodCheck.isObject()
                && memory_.selectorOf(targetMethodCheck) == "pollEvent:") {
                static size_t cnt = 0;
                cnt++;
                if (cnt <= 30 || cnt % 5000 == 1) {
                    fprintf(stderr,
                        "[A1-PUSHFJ] #%zu pushFrameForJIT(#pollEvent:) "
                        "sp_in=%lld fp_in=%lld nArgs=%d fd=%zu\n",
                        cnt,
                        (long long)((Oop*)state->sp - stack_.data()),
                        (long long)(framePointer_ - stack_.data()),
                        state->sendArgCount, frameDepth_);
                }
            }
        }
        // Lightweight frame push for J2J direct calls.
        // Syncs interpreter state from JITState, pushes a frame, then sets up
        // callee state in both interpreter and JITState.
        //
        // Optimized: during J2J chains, closure_, activeContext_, and
        // currentFrameMaterializedCtx_ are always nil (set by previous
        // pushFrameForJIT, never changed by JIT code). We load nil once
        // and store it directly, avoiding 3 interpreter field reads.

        // 2026-05-06 A1 — sp-delta check at pushFrameForJIT.  Records
        // entry sp and validates exit sp = entry + (totalTemps - nArgs).
        Oop* spAtEntry = state->sp;
        Oop targetMethod = Oop::fromRawBits(state->cachedTarget.rawBits());
        int nArgs = state->sendArgCount;

        // 2026-05-06 A1 trace: detect SP-tag corruption in JIT state at
        // pushFrameForJIT entry — `state->sp` here is the JIT-side SP
        // that the stencil left behind.  If a stencil wrote a SmI-encoded
        // value (e.g., a primitive return) into state->sp by mistake,
        // pushFrameForJIT propagates it into stackPointer_ and then into
        // framePointer_ via fp = sp - (nArgs+1).
        if (__builtin_expect(traceSpCorrupt_, 0)) {
            uint64_t spB = (uint64_t)state->sp;
            if ((spB & 7) == 1) {
                static int n = 0;
                if (n++ < 5) {
                    fprintf(stderr,
                        "[SP-CORRUPT-pushFrameForJIT] state->sp=0x%llx "
                        "(SmI %lld) callee=#%s caller=#%s nArgs=%d fd=%zu "
                        "state->ip=%p state->method=0x%llx\n",
                        (unsigned long long)spB,
                        (long long)((int64_t)spB >> 3),
                        memory_.selectorOf(targetMethod).c_str(),
                        memory_.selectorOf(method_).c_str(),
                        nArgs, frameDepth_,
                        (void*)state->ip,
                        (unsigned long long)state->method.rawBits());
                }
            }
        }

        // Sync interpreter state from JITState (the stencil has been modifying sp)
        stackPointer_ = state->sp;
        instructionPointer_ = state->ip;

        // Overflow check.
        //
        // KNOWN GAP, narrowed but not formally closed (measured 2026-08-12,
        // re-sized 2026-08-17): this checks only the FRAME count.  That used to
        // be no bound on the operand stack at all — `MaxStackDepth` was 131072
        // Oops against an enforced limit of 56000 frames (64192 only while a
        // stack-overflow signal is being raised), 2.0 slots per frame,
        // so a method with more than a temp or two exhausted the OPERAND stack
        // first, which compiled code writes straight through `state->sp`,
        // unnoticed (docs/vm-compat-bugs.md #3).  `MaxStackDepth` is now
        // 2097152, ~32 slots per frame, so the frame count below is a sound
        // proxy for operand-stack safety for anything but a pathologically wide
        // frame — which is exactly why the reference shape gets away with only
        // the frame check.  Adding
        // `stackPointer_ >= stack_.data() + MaxStackDepth - StackSafetyZone`
        // here and returning ExitStackOverflow is CORRECT but catastrophically
        // slow: mutalk went from 5,439,488 sends to >2.8 BILLION and still
        // climbing, i.e. the bail is retried without forward progress rather
        // than converting into a Smalltalk stack-overflow signal.  Reverted;
        // the ENTRY guard in tryJITActivation is what ships.  Closing this one
        // properly means making ExitStackOverflow raise the image-side signal
        // (or unwind) instead of bouncing back into the same J2J call.
        // Refusing here only sends the call through the interpreter, whose
        // pushFrame re-measures: a stale-high chain base is no false overflow.
        if (__builtin_expect(frameDepth_ >= frameLimit_, 0)) {
            state->exitReason = jit::ExitStackOverflow;
            return;
        }

        // Load nil once for all nil stores
        Oop nil = memory_.nil();

        // Save current frame — GC-critical Oop fields + IP/bytecodeEnd
        SavedFrame& frame = savedFrames_[frameDepth_++];
        frame.mcReturn = nullptr;   // a slot reused from an older frame keeps its memo otherwise
        frame.savedIPRaw = instructionPointer_;
        frame.savedBytecodeEndRaw = bytecodeEnd_;
        frame.recFull = 1;
        frame.savedMethod = method_;
        frame.savedReceiver = receiver_;
        // closure_, activeContext_, materializedContext_ are always nil during J2J
        frame.savedClosureRaw = nil;
        frame.savedActiveContextRaw = nil;
        frame.materializedContext = nil;
        frame.ctxSynced = false;
        frame.setFp(framePointer_);
        // Step 7: not a materialize-bail frame; standard popFrame applies.
        // Without this, stale materializedRetSlot from a prior occupant of
        // this slot can leak into returnValue and corrupt fib results.
        frame.materializedRetSlotRaw = nullptr;
        frame.savedArgCountRaw = argCount_;
        frame.setHomeFrameDepth(SIZE_MAX);

        // Set up callee state in interpreter
        method_ = targetMethod;
        homeMethod_ = targetMethod;
        Oop calleeRecv = stackPointer_[-(nArgs + 1)];
        receiver_ = calleeRecv;
        argCount_ = nArgs;
        // closure_ and activeContext_ are already nil — skip writing

        // Frame pointer: base of the frame (receiver slot)
        Oop* fp = stackPointer_ - (nArgs + 1);
        framePointer_ = fp;

        // Derive JITMethod* from entry address
        jit::JITMethod* jm = reinterpret_cast<jit::JITMethod*>(
            reinterpret_cast<uint8_t*>(state->jitMethod) - sizeof(jit::JITMethod));

        // Compute bytecodeStart using cached methodHeader from JITMethod
        ObjectHeader* methObj = targetMethod.asObjectPtr();
        int numLits = static_cast<int>(jm->methodHeader & 0x7FFF);
        uint8_t* bytecodeStart = methObj->bytes() + (1 + numLits) * 8;
        instructionPointer_ = bytecodeStart;

        // Allocate temps (skipped for most methods where nArgs == tempCount)
        int totalTemps = jm->tempCount;
        if (__builtin_expect(nArgs < totalTemps, 0)) {
            for (int i = nArgs; i < totalTemps; i++) {
                if (__builtin_expect(stackOriginEnabled_, 0)) {
                    recordOrigin(stackPointer_, /*kind=*/2, __builtin_return_address(0));
                }
                *stackPointer_ = nil;
                stackPointer_++;
            }
        }

        // Update JITState for callee
        state->receiver = calleeRecv;
        state->literals = methObj->slots() + 1;
        state->tempBase = fp + 1;
        state->ip = bytecodeStart;
        state->method = targetMethod;
        state->argCount = nArgs;
        state->sp = stackPointer_;
        state->exitReason = jit::ExitNone;
        state->jitMethod = jm;

        // 2026-05-06 A1 — verify sp-delta is exactly (totalTemps - nArgs).
        // PHARO_TRACE_PUSHFRAME_DELTA=1 enables.
        if (__builtin_expect(traceSpCorrupt_, 0)) {
            ptrdiff_t actualDelta = state->sp - spAtEntry;
            ptrdiff_t expectedDelta = (ptrdiff_t)(totalTemps - nArgs);
            if (actualDelta != expectedDelta) {
                static int n = 0;
                if (n++ < 8) {
                    fprintf(stderr,
                        "[PUSHFRAME-DELTA] sel=#%s nArgs=%d totalTemps=%d "
                        "actual=%+lld expected=%+lld\n",
                        memory_.selectorOf(targetMethod).c_str(),
                        nArgs, totalTemps,
                        (long long)actualDelta, (long long)expectedDelta);
                }
            }
        }
    }
    void popFrameForJIT(jit::JITState* state);

    /// Minimal frame pop for J2J fast path (ExitReturn).
    /// Only decrements frameDepth and restores GC-critical interpreter fields.
    /// Caller is responsible for restoring JITState fields from C locals.
    // 2026-05-06 A1 diagnostic helper: restores stackPointer_ from a JIT
    // exit's state.sp.  Logs the call site (return address) when the
    // restored SP has SmI tag bits — proves WHICH JIT exit is leaking
    // a SmI-encoded value into stackPointer_.  Gated on
    // PHARO_TRACE_SP_CORRUPT=1 (zero overhead in production).
    inline void restoreSpFromState(jit::JITState& state, int siteId) {
        stackPointer_ = state.sp;
        if (__builtin_expect(traceSpCorrupt_, 0)) {
            uint64_t spB = (uint64_t)stackPointer_;
            if ((spB & 7) == 1) {
                static int n = 0;
                if (n++ < 8) {
                    void* ra = __builtin_return_address(0);
                    Dl_info info{};
                    int got = dladdr(ra, &info);
                    fprintf(stderr,
                        "[SP-CORRUPT-restore] siteId=%d sp=0x%llx "
                        "(SmI %lld) caller=%s+%lld method=#%s fd=%zu "
                        "state.sp=%p\n",
                        siteId, (unsigned long long)spB,
                        (long long)((int64_t)spB >> 3),
                        got && info.dli_sname ? info.dli_sname : "?",
                        got ? (long long)((uint8_t*)ra - (uint8_t*)info.dli_saddr) : 0LL,
                        memory_.selectorOf(method_).c_str(),
                        frameDepth_, (void*)state.sp);
                }
            }
        }
    }

    inline void j2jPopFrame(Oop callerMethod, Oop callerRecv) {
        --frameDepth_;
        SavedFrame& frame = savedFrames_[frameDepth_];
        frame.mcReturn = nullptr;   // a slot reused from an older frame keeps its memo otherwise
        method_ = callerMethod;
        homeMethod_ = callerMethod;
        receiver_ = callerRecv;
        framePointer_ = frame.fp();
        argCount_ = frame.argCount();
        bytecodeEnd_ = frame.bcEnd() ? frame.bcEnd() : bytecodeEndOf(frame.savedMethod);
    }

    /// Upgrade an IC entry to J2J direct call if the target is now JIT-compiled.
    /// Called from ExitSendCached handlers when an IC hit goes through C++.
    /// callerMethod is the JIT method whose IC is being filled (for debug only).
    void upgradeICToJ2J(uint64_t* icData, Oop cachedMethod, int sendArgCount,
                        Oop callerMethod = Oop::fromRawBits(0),
                        const Oop* sendSp = nullptr);

#endif  // PHARO_JIT_ENABLED — interpreter members below run regardless
    /// Method lookup for T2 inline send helper.
    /// Probes method cache first, falls back to full hierarchy lookup.
    inline Oop lookupMethodForSend(Oop selector, Oop rcvrClass) {
        MethodCacheEntry* ce = probeCache(selector, rcvrClass);
        if (ce) return ce->method;
        Oop resolved = lookupMethod(selector, rcvrClass);
        if (!resolved.isNil()) cacheMethod(selector, rcvrClass, resolved);
        return resolved;
    }
#if PHARO_JIT_ENABLED  // re-open: JIT-only members below

    uint32_t compiledMethodClassIdx() const { return compiledMethodClassIndex_; }

    // Native JIT back edges poll this flag (heartbeat preemption);

    // the address is baked into emitted code at compile time

    // (the Interpreter object is a session-stable singleton).

    void* forceYieldAddr() { return &forceYield_; }
#endif  // PHARO_JIT_ENABLED — interpreter members below run regardless
    void requestStateDump() { pendingStateDump_.store(true, std::memory_order_release); }
#if PHARO_JIT_ENABLED  // re-open: JIT-only members below


    jit::JITRuntime& jitRuntime() { return jitRuntime_; }

    /// Sista runtime helper: monomorphic Array basicSize.
    /// Returns the size as a SmallInteger Oop on success, or 0 if
    /// the receiver isn't an indexable object (which means the
    /// JIT-side guard was wrong — caller should treat 0 as deopt
    /// signal).  Doesn't allocate; cannot trigger GC.
    uint64_t jitSistaBasicSize(jit::JITState* state, uint64_t rcvBits);

    /// Sista runtime helper: monomorphic Array basicAt:.
    /// Returns the element as an Oop on success, or 0 if the index
    /// is out of bounds or the receiver isn't an Array (deopt).
    /// Doesn't allocate; safe to call without state sync.
    uint64_t jitSistaBasicAt(jit::JITState* state, uint64_t rcvBits,
                              uint64_t idxBits);

    /// Sista runtime helper for basicAt:put: (prim 61).  Returns the
    /// stored value (val) on success, 0 on guard miss / OOB / non-SmI
    /// index / immutable receiver / non-SmI byte value.  Mirrors
    /// jitSistaBasicAt for the at:put: side; lets the lifter emit
    /// kPrimAtPut for any `array at: i put: v` SpecialSend site.
    uint64_t jitSistaBasicAtPut(jit::JITState* state, uint64_t rcvBits,
                                 uint64_t idxBits, uint64_t valBits);

    /// Sista runtime helper: synchronously invoke a send and return
    /// its result.  This is what makes Sista compiled code able to
    /// continue past sends instead of bailing.
    ///
    /// JIT'd code has pushed receiver + nArgs args onto the interpreter
    /// stack at state->sp.  This helper:
    ///   1. Syncs interp stackPointer_ from state->sp.
    ///   2. Calls sendSelector(sel, nArgs) which activates the method.
    ///   3. Drives step() in a loop until frameDepth returns to the
    ///      saved value (the called method has returned).
    ///   4. Pops the result from the interp stack and returns it.
    ///   5. Restores caller JIT state (sp, ip, method).
    ///
    /// NLR detection: if step() pops frameDepth_ BELOW the saved
    /// value, a non-local return jumped past our frame.  Returns
    /// the sentinel `kSistaSendNLR` (= raw bits 0); JIT-side caller
    /// must check and bail to interpreter at the source bcOffset.
    /// (TODO: NLR / exception / GC / process-switch handling per
    ///  the design notes in docs/sista-plan-2026-04-27.md.)
    ///
    /// Returns the raw Oop bits of the send's result on success,
    /// 0 on NLR / abnormal exit (caller must deopt).
    uint64_t jitSistaCallSend(jit::JITState* state,
                                uint64_t selBits,
                                uint64_t nArgs);

    /// Sista runtime helper: create a FullBlockClosure from JIT'd code.
    ///
    /// JIT'd code has pushed `numCopied` (and possibly an extra
    /// receiver) operands onto the interpreter stack, then calls this
    /// helper.  The helper synchronizes our stackPointer_ to state->sp
    /// so that createFullBlockWithLiteral pops from the right place,
    /// invokes it, then pops the resulting block back off (the JIT'd
    /// caller takes the block via the return value, not the stack).
    ///
    /// state->sp is updated to the post-consume top.  Returns the new
    /// FullBlockClosure as raw oop bits.
    uint64_t jitSistaCreateFullBlock(jit::JITState* state,
                                       int litIndex,
                                       int numCopied,
                                       int flags);

    /// Allocate a fresh Array of the given size (initialized to nil).
    /// Mirrors the bytecode-level PushNewArray (0xE7) j=0 path.  No
    /// stack effect — the JIT-compiled caller takes the new Array as
    /// the helper's return value.  Returns 0 on alloc failure.
    uint64_t jitSistaAllocArray(jit::JITState* state, uint64_t size);

    /// JIT helper for kStoreInstVar: write `val` into `recv`'s instVar at
    /// `ivarIdx`.  Returns 1 on success, 0 if the store was refused
    /// (non-object / immutable / bytes / OOB).  See implementation
    /// comment for safety guarantees.
    uint64_t jitStoreInstVar(Oop recv, uint64_t ivarIdx, Oop val);

    /// jit-may20b Step 10: inline-prim 18 (basicNew:) helper for
    /// asmjit-T1's IC HIT path.  state.sp points PAST [rcvr=class,
    /// size].  On success: sets state.sp to post-op (rcvr slot now
    /// holds the new oop, args popped) and returns 1.  On failure:
    /// returns 0 (caller bails to chain-loop dispatch).
    uint64_t jitBasicNewWithArg(jit::JITState* state);
    /// jit-may23 T4: basicNew (0-arg) helper.  Same shape but for
    /// `Class basicNew` — receiver=class, no size arg.
    uint64_t jitBasicNew(jit::JITState* state);

    /// jit-may22b Step 2: asmjit-T1 IC-HIT → Sista dispatch.
    /// Allocates fresh JITState for the callee, sets it up, calls
    /// the Sista fn, propagates return value.  Returns 1 on success
    /// (caller's sp updated with result), 0 on bail.
    uint64_t jitT1SistaDispatch(jit::JITState* callerState,
                                  uint64_t fnPtr, uint64_t methodBits,
                                  uint64_t nArgs);

    /// jit-may22a B1: Sista self-recursive send helper.  Bypasses
    /// jit_rt_sista_call_send's sendSelector + step() machinery and
    /// directly invokes the cached Sista fn for state.method on
    /// itself.  Caller pushed [rcvr, args...] onto state.sp.  On
    /// success: writes the result at the receiver slot (state.sp
    /// adjusted to past the result), returns non-zero.  On failure
    /// (save pool full, no cached fn, or callee deopted): returns
    /// zero so the caller falls back to the standard helper path.
    uint64_t jitSistaSelfRecCall(jit::JITState* state, uint64_t nArgs,
                                   uint64_t bcOffset);

    /// Sista deopt-with-resume helper for kCountedLoopArrayDoAccum.
    /// Called from compiled code when an inlined SmI-fast-path iter
    /// hits a non-SmI element.  Continues the iteration in C++ from
    /// `startIdx`..size, applying the recognized arith op (0=+, 1=-,
    /// 2=*) with full coercion via Smalltalk-side sends for non-SmI
    /// elements.  On full success, writes the final accumulator into
    /// vec[slotByteOff/8] and returns the final accBits (always
    /// non-zero for a valid Oop).  On failure (NLR, depth overflow,
    /// non-fast-path receiver format), returns 0 and leaves vec[slot]
    /// untouched so the caller's conservative deopt to PushFullBlock
    /// can re-run the original do: from scratch with vec[slot] = s_0.
    uint64_t jitSistaCompleteArrayDoAccum(jit::JITState* state,
                                            uint64_t rcvBits,
                                            uint64_t vecBits,
                                            uint64_t slotByteOff,
                                            uint64_t startIdx,
                                            uint64_t accBits,
                                            uint64_t arithCode);

    /// Sista deopt-with-resume helper for kCountedLoopInjectInto.
    /// Called when a canonical-shape inject:into: splice's per-iter
    /// SmI tag check misses on a mixed-type Array.  Continues the
    /// iteration in C++ from `startIdx`..size, threading the
    /// accumulator through the recognized arith op (0=+, 1=-, 2=*).
    /// SmI/SmI iters use overflow-checked native arith; non-SmI or
    /// overflow dispatches via jitSistaCallSend (full image-side
    /// coercion).  Returns the final accumulator on success (always
    /// non-zero for a valid Oop), 0 on failure (NLR / depth overflow
    /// / bad receiver format).  Caller's conservative deopt path
    /// rebuilds [rcv, init] with original init, so a re-run is
    /// correct (just no faster than today).
    uint64_t jitSistaCompleteArrayInjectInto(jit::JITState* state,
                                               uint64_t rcvBits,
                                               uint64_t startIdx,
                                               uint64_t accBits,
                                               uint64_t arithCode);

    /// Sista deopt-with-resume helper for kCountedLoopArrayCollect with
    /// canonical-shape blocks `[:e | e OP const]`.  Compiled code has
    /// allocated `result` and populated result[0..startIdx-2]; helper
    /// finishes result[startIdx-1..size-1] = arr[startIdx..size] OP const.
    /// Returns resultBits on full success, 0 on failure.
    uint64_t jitSistaCompleteArrayCollect(jit::JITState* state,
                                            uint64_t rcvBits,
                                            uint64_t resultBits,
                                            uint64_t startIdx,
                                            uint64_t constBits,
                                            uint64_t arithCode);

private:
#endif

public:
    /// Get the class where a CompiledMethod is defined (from last literal).
    /// Available regardless of JIT — used by super-send paths.
    Oop methodClassOf(Oop method) const;
    bool isContextFieldMethod(Oop compiledCode);

    /// Return "ClassName" for a compiled method oop, using methodClassOf +
    /// ObjectMemory::nameOfClass.  Returns "?" when the method's class
    /// binding can't be resolved.  Diagnostic use only (B5/DNU traces).
    std::string classNameOfMethod(Oop method) const;

private:

    // ===== BYTECODE DISPATCH =====

    /// Main bytecode dispatch
    void dispatchBytecode(uint8_t bytecode);

    // Single-byte bytecodes
    void pushReceiverVariable(int index);
    void pushTemporary(int index);
    void pushLiteralConstant(int index);
    void pushLiteralVariable(int index);
    void storeReceiverVariable(int index);
    void storeTemporary(int index);
    void pushSpecial(int which);
    void returnValue(Oop value);
    void widowReturningContext();
    bool returnValueAtDepth0(Oop value);
    void returnFromMethod();
    [[gnu::noinline]] void returnFromMethodSlow(Oop value);
    void returnFromBlock();
    bool handleContextNLRUnwind(Oop value, Oop startCtx, Oop homeCtx);
    bool nlrDelegateToImageProtocol(Oop value, size_t homeFrame);

    // Extended bytecodes (2-3 bytes)
    void extendedPush();
    void extendedStore();
    void extendedSend();
    void extendedSuperSend();

    // Jumps
    void shortJump(int offset);
    void shortJumpIfTrue(int offset);
    void shortJumpIfFalse(int offset);
    void longJump();
    void longJumpIfTrue();
    void longJumpIfFalse();

    // Sends
    void arithmeticSend(int which);
    void commonSend(int which);
    void sendArithmetic(int which);
    void sendSpecial(int which);
    void sendLiteralZeroArgs(int literalIndex);
    void sendLiteralOneArg(int literalIndex);
    void sendLiteralTwoArgs(int literalIndex);
    void sendSelector(Oop selector, int argCount);
#if PHARO_JIT_ENABLED
    [[gnu::noinline]] void refillMegaCache(MethodCacheEntry* cached, Oop rcvr, Oop selector);
#endif
    void sendSelectorMiss(Oop selector, int argCount, Oop rcvr, Oop rcvrClass);

    // Special operations
    void duplicateTop();
    void popStack();
    void createBlock();
    void createFullBlock();
    void createFullBlockWithLiteral(int litIndex, int numCopied, bool receiverOnStack, bool ignoreOuterContext);
    void createBlockWithArgs(int numArgs, int numCopied, int blockSize);

    // ===== MESSAGE SENDING =====

    /// Look up a method in the class hierarchy
    Oop lookupMethod(Oop selector, Oop classOop);
    // Cog's perform-family check: the method `selector` finds for
    // `receiver` takes `numArgs` arguments.  True when it does, or when the
    // lookup finds no CompiledMethod (DNU, objects-as-methods), which the send
    // itself handles.  Read-only: no stack change, so a caller can fail after.
    bool performArityMatches(Oop receiver, Oop selector, int numArgs);
    // A Context's stack pointer as Cog's primitives see it (stackPointerOf:
    // on a married context reads the frame).  For the active context the
    // frame is live: items are framePointer_[1..stackp] and *frameBase is set
    // to framePointer_; otherwise slot 2 (nil -> 0) and *frameBase is null.
    int64_t contextStackp(Oop ctx, Oop** frameBase);

    // The two method-cache slots of (selector, class).  Object pointers are
    // 8-byte aligned: indexing by the raw XOR used 1/8 of the primary slots
    // and half of the secondary ones, so a scan over many (selector, class)
    // pairs (SoilCleanCodeTest's refersToLiteral: over every literal kind)
    // missed into a full lookup at every send.
    static size_t methodCacheIndex1(uint64_t selBits, uint64_t clsBits) {
        return static_cast<size_t>((selBits ^ clsBits) >> 3) & (MethodCacheSize - 1);
    }
    static size_t methodCacheIndex2(uint64_t selBits, uint64_t clsBits) {
        const uint64_t h = ((selBits >> 3) ^ (clsBits >> 4)) * 0x9E3779B97F4A7C15ULL;
        return static_cast<size_t>(h >> 40) & (MethodCacheSize - 1);   // high bits of the product
    }

    /// Check method cache
    /// Two-way set-associative method-cache probe.  Inline: every send.
    MethodCacheEntry* probeCache(Oop selector, Oop classOop) {
        if (__builtin_expect(GET_DEBUG_BOOL(PHARO_NO_METHOD_CACHE), 0)) {
            return nullptr;  // bisect knob: force full lookup every send
        }
        uint64_t selBits = selector.rawBits();
        uint64_t clsBits = classOop.rawBits();
        size_t mask = MethodCacheSize - 1;

        (void)mask;
        // Primary probe
        size_t h1 = methodCacheIndex1(selBits, clsBits);
        MethodCacheEntry& e1 = methodCache_[h1];
        if (e1.selector == selector && e1.classOop == classOop) {
            return &e1;
        }

        // Secondary probe (rotated hash reduces collision aliasing)
        size_t h2 = methodCacheIndex2(selBits, clsBits);
        MethodCacheEntry& e2 = methodCache_[h2];
        if (e2.selector == selector && e2.classOop == classOop) {
            return &e2;
        }

        return nullptr;
    }


    /// Add entry to method cache
    void cacheMethod(Oop selector, Oop classOop, Oop method);

    /// Activate a method (create new frame)
    void activateMethod(Oop method, int argCount);
    bool trySistaActivation(Oop method, int argCount, uint8_t* methodBytes,
                            size_t bytecodeStart, size_t totalBytes);

    /// Activate a block closure
    void activateBlock(Oop block, int argCount);

    /// Handle stack overflow by terminating the current process
    void handleStackOverflow(int argCount);

    /// Terminate current process and switch to next runnable one (safety net)
    void terminateAndSwitchProcess();

    /// Send doesNotUnderstand:
    /// lookupClass is the class the failed lookup started in (the superclass
    /// for a super send); nil means the receiver's class.  It becomes the
    /// Message's lookupClass slot, as in Cog's createActualMessageTo:.
    void sendDoesNotUnderstand(Oop selector, int argCount, Oop lookupClass = Oop::nil());

    /// Invoke a non-CompiledMethod object as a method (sends #run:with:in:)
    void invokeObjectAsMethod(Oop nonMethod, Oop selector, int argCount);

    /// True when a method-dictionary lookup answered something that is not a
    /// CompiledMethod (Reflectivity's ReflectiveMethod, metalink wrappers,
    /// any objectAsMethod proxy).  Such a result must be sent #run:with:in:
    /// via invokeObjectAsMethod, never activated.
    bool isObjectAsMethod(Oop method) const {
        return !method.isObject() || method.rawBits() < 0x10000
               || !method.asObjectPtr()->isCompiledMethod();
    }

    /// Send mustBeBoolean
    void sendMustBeBoolean(Oop value);

    // ===== FRAME MANAGEMENT =====

    /// Create a new stack frame
    bool pushFrame(Oop method, int argCount);
    [[noreturn]] __attribute__((noinline, cold)) void reportBadMethodHeader(Oop method, Oop newMethodHeader);
    __attribute__((noinline, cold)) void reportSpCorruptAtPush(Oop method, int argCount);
    void reportFrameOverflow(Oop method, int argCount);  // Returns false if recursion detected

    /// Pop the current stack frame. Returns false if this was the last frame
    /// (process completed) and the caller should NOT push a return value.
    bool popFrame();
    // NLR-marker validation (cascade-#3 residual): see Interpreter.cpp.
    Oop nlrHomeCMOf(Oop code);
    size_t validateNLRHomeFrame(size_t homeFrame, Oop expectedHome);
    size_t validateNLRHomeFrameSlow(size_t homeFrame, Oop expectedHome);

    /// Get temporary variable
    Oop temporary(int index) const;

    /// Check if currently executing a CompiledBlock (vs CompiledMethod)
    bool isExecutingBlock() const;

    /// Get temporary from outer context (for remote temp access in blocks)
    Oop outerTemporary(int index) const;

    /// Set temporary in outer context (for remote temp store in blocks)
    void setOuterTemporary(int index, Oop value);

    /// Set temporary variable
    void setTemporary(int index, Oop value);

    /// Get argument
    Oop argument(int index) const;

    // ===== PRIMITIVE DISPATCH =====

    /// Initialize the primitive table
    void initializePrimitives();

    /// Initialize named primitives (module:name -> function mapping)
    void initializeNamedPrimitives();

    /// Register a named primitive (member function)
    void registerNamedPrimitive(const std::string& module, const std::string& name, PrimitiveFunc func);

    /// Execute a primitive
    PrimitiveResult executePrimitive(int primitiveIndex, int argCount);
    PrimitiveResult executePrimitiveInner(int primitiveIndex, int argCount);

    // PHARO_T1_PRIM_OVERPOP: shared over-pop detector for the three in-place
    // chain primitive-send sites. spBefore = stackPointer_ captured BEFORE
    // executePrimitive; argCountBefore = argCount_ at that point. Flags when the
    // realized operand-sp delta != -argCountBefore (the cold-boot at: over-pop).
    void auditChainPrim(Oop* spBefore, int argCountBefore, int primIdx,
                        bool success, size_t callerDepth,
                        uint64_t callerBits, uint64_t targetBits,
                        const char* site);

public:
    /// Get primitive index from method (public so jit_rt_fill_ic can
    /// decode callee primitives during cold-IC mega-cache fill).
    int primitiveIndexOf(Oop method) const;
private:

    // ===== PRIMITIVE IMPLEMENTATIONS =====
    // (See Primitives.cpp for implementations)

    // Stub primitives (always fail or succeed with no-op)
    PrimitiveResult primitiveFailure(int argCount);
    PrimitiveResult primitiveNoop(int argCount);
    PrimitiveResult primitiveDebugPrint(int argCount);
    PrimitiveResult primitiveLowSpaceSemaphore(int argCount);
    PrimitiveResult primitiveDeferDisplayUpdates(int argCount);
    PrimitiveResult primitiveArrayBecome(int argCount);
    int becomeFailCode(Oop a1, Oop a2, bool twoWay, bool copyHash);
    void syncMarriedContextFields(Oop ctx);

    PrimitiveResult primitiveIncrementalGC(int argCount);
    PrimitiveResult primitiveSetInterruptKey(int argCount);
    PrimitiveResult primitiveClone(int argCount);
    PrimitiveResult primitiveDoPrimitiveWithArgs(int argCount);
    PrimitiveResult primitiveStringCompareWith(int argCount);
    PrimitiveResult primitiveFetchNextMourner(int argCount);
    PrimitiveResult primitiveExitCriticalSection(int argCount);
    PrimitiveResult primitiveEnterCriticalSection(int argCount);
    PrimitiveResult primitiveTestAndSetOwnershipOfCriticalSection(int argCount);
    PrimitiveResult primitiveExecuteMethodArgsArray(int argCount);
    PrimitiveResult primitiveExecuteMethod(int argCount);
    PrimitiveResult primitiveFloatArrayAt(int argCount);
    PrimitiveResult primitiveFloatArrayAtPut(int argCount);
    PrimitiveResult primitiveFloatArrayAddArray(int argCount);
    PrimitiveResult primitiveFloatArraySubArray(int argCount);
    PrimitiveResult primitiveFloatArrayMulArray(int argCount);
    PrimitiveResult primitiveFloatArrayDivArray(int argCount);
    PrimitiveResult primitiveFloatArrayAddScalar(int argCount);
    PrimitiveResult primitiveFloatArraySubScalar(int argCount);
    PrimitiveResult primitiveFloatArrayMulScalar(int argCount);
    PrimitiveResult primitiveFloatArrayDivScalar(int argCount);
    PrimitiveResult primitiveFloatArraySum(int argCount);
    PrimitiveResult primitiveFloatArrayDotProduct(int argCount);
    PrimitiveResult primitiveFloatArrayEqual(int argCount);
    PrimitiveResult primitiveFloatArrayHash(int argCount);

    // Arithmetic
    PrimitiveResult primitiveAdd(int argCount);
    PrimitiveResult primitiveSubtract(int argCount);
    PrimitiveResult primitiveMultiply(int argCount);
    PrimitiveResult primitiveDivide(int argCount);
    PrimitiveResult primitiveMod(int argCount);
    PrimitiveResult primitiveDiv(int argCount);
    PrimitiveResult primitiveQuo(int argCount);
    PrimitiveResult primitiveBitAnd(int argCount);
    PrimitiveResult primitiveBitOr(int argCount);
    PrimitiveResult primitiveBitXor(int argCount);
    PrimitiveResult primitiveBitShift(int argCount);

    // Comparison
    PrimitiveResult primitiveLessThan(int argCount);
    PrimitiveResult primitiveGreaterThan(int argCount);
    PrimitiveResult primitiveLessOrEqual(int argCount);
    PrimitiveResult primitiveGreaterOrEqual(int argCount);
    PrimitiveResult primitiveEqual(int argCount);
    PrimitiveResult primitiveNotEqual(int argCount);

    // Object access
    PrimitiveResult primitiveAt(int argCount);
    PrimitiveResult primitiveAtPut(int argCount);
    PrimitiveResult primitiveSize(int argCount);
    PrimitiveResult primitiveInstVarAt(int argCount);
    PrimitiveResult primitiveInstVarAtPut(int argCount);
    // Fast CompiledCode>>refersToLiteral: for Symbol args (the senders/implementors
    // scan hot path — allSendersOf: was 2.7s/query, ~19us/method, dominated by
    // block-per-literal activation).  Scans the code's literals (identity, since
    // symbols are interned) recursing into Array + nested CompiledBlock literals;
    // falls back to Smalltalk for non-Symbol args (value-equality via literalEqual:).
    PrimitiveResult primitiveRefersToLiteral(int argCount);
    bool codeRefersToSymbol(Oop code, uint64_t symBits, int depth);
    bool arrayRefersToSymbol(Oop arr, uint64_t symBits, int depth);
    // Fast CompiledCode>>scanFor: — bytecode-opcode scan for the special-selector
    // senders path (the ~2000ms/query chunk refersToLiteral: can't cover).
    PrimitiveResult primitiveScanForByte(int argCount);
    PrimitiveResult primitiveBasicAt(int argCount);
    PrimitiveResult primitiveBasicAtPut(int argCount);
    PrimitiveResult primitiveBasicSize(int argCount);
    PrimitiveResult primitiveObjectAt(int argCount);       // 68 - CompiledMethod literal access
    PrimitiveResult primitiveObjectAtPut(int argCount);    // 69 - CompiledMethod literal access

    // Object creation
    PrimitiveResult primitiveNew(int argCount);
    PrimitiveResult primitiveNewWithArg(int argCount);
    PrimitiveResult primitiveShallowCopy(int argCount);

    // Identity and class
    PrimitiveResult primitiveIdentityHash(int argCount);
    PrimitiveResult primitiveClass(int argCount);
    PrimitiveResult primitiveIdentical(int argCount);
    PrimitiveResult primitiveNotIdentical(int argCount);

    // Character conversion
    PrimitiveResult primitiveAsCharacter(int argCount);
    PrimitiveResult primitiveAsInteger(int argCount);

    // Stream primitives (65-67)
    PrimitiveResult primitiveNext(int argCount);                 // 65
    PrimitiveResult primitiveNextPut(int argCount);              // 66
    PrimitiveResult primitiveAtEnd(int argCount);                // 67

    // Behavior
    PrimitiveResult primitivePerform(int argCount);
    PrimitiveResult primitivePerformWithArgs(int argCount);

    // Control
    PrimitiveResult primitiveBlockValue(int argCount);
    PrimitiveResult primitiveBlockValueWithArgs(int argCount);
    PrimitiveResult primitiveBlockCopy(int argCount);            // 80
    PrimitiveResult primitiveValue(int argCount);                // 81
    PrimitiveResult primitiveValueWithArgs(int argCount);        // 82
    PrimitiveResult primitiveClosureCopyWithCopiedValues(int argCount); // 200
    PrimitiveResult primitiveFullClosureValue(int argCount);     // 207
    PrimitiveResult primitiveFullClosureValueWithArgs(int argCount); // 208
    PrimitiveResult primitiveFullClosureValueNoContextSwitch(int argCount); // 209

    // Process/Scheduler
    PrimitiveResult primitiveSuspend(int argCount);
    PrimitiveResult primitiveResume(int argCount);
    PrimitiveResult primitiveSignal(int argCount);
    PrimitiveResult primitiveWait(int argCount);

    // System
    PrimitiveResult primitiveQuit(int argCount);
    PrimitiveResult primitiveExitToDebugger(int argCount);
    PrimitiveResult primitiveVMParameter(int argCount);
    PrimitiveResult primitiveSnapshot(int argCount);
    PrimitiveResult primitiveImageName(int argCount);            // 121
    PrimitiveResult primitiveVMPath(int argCount);               // 142

    // File I/O primitives (90-99)
    PrimitiveResult primitiveFileAtEnd(int argCount);              // 90
    PrimitiveResult primitiveFileClose(int argCount);              // 91
    PrimitiveResult primitiveFileGetPosition(int argCount);        // 92
    PrimitiveResult primitiveFileOpen(int argCount);               // 93
    PrimitiveResult primitiveFileRead(int argCount);               // 94
    PrimitiveResult primitiveFileSetPosition(int argCount);        // 95
    PrimitiveResult primitiveFileDelete(int argCount);             // 96
    PrimitiveResult primitiveFileSize(int argCount);               // 97
    PrimitiveResult primitiveFileWrite(int argCount);              // 98
    PrimitiveResult primitiveFileRename(int argCount);             // 99

    // Directory primitives (122-124, 126-127)
    PrimitiveResult primitiveDirectoryCreate(int argCount);        // 122
    PrimitiveResult primitiveDirectoryDelimitor(int argCount);     // 123
    PrimitiveResult primitiveDirectoryLookup(int argCount);        // 124
    Oop directoryEntryArray(const std::string& name, const std::string& fullPath);
    PrimitiveResult primitiveDirectoryEntry(int argCount);
    PrimitiveResult primitiveFileSync(int argCount);
    PrimitiveResult primitiveConnectToFileDescriptor(int argCount);
    PrimitiveResult primitiveFileAttributesVersionString(int argCount);
    PrimitiveResult primitiveDisableModuleLoading(int argCount);
    PrimitiveResult primitiveDirectoryDelete(int argCount);        // 126
    PrimitiveResult primitiveDirectoryGetMacTypeAndCreator(int argCount); // 127
    PrimitiveResult primitiveGetCurrentWorkingDirectory(int argCount);  // named primitive

    // Additional file primitives (161-164)
    PrimitiveResult primitiveFileStdioHandles(int argCount);       // 161
    PrimitiveResult primitiveFileDescriptorType(int argCount);     // 162
    PrimitiveResult primitiveFileFlush(int argCount);              // 163
    PrimitiveResult primitiveFileTruncate(int argCount);           // 164

    // Display primitives (101-104, 107, 109)
    PrimitiveResult primitiveBeCursor(int argCount);             // 101
    PrimitiveResult primitiveBeDisplay(int argCount);            // 102
    PrimitiveResult primitiveScanCharacters(int argCount);       // 103
    PrimitiveResult primitiveDrawLoop(int argCount);             // 104
    PrimitiveResult primitiveShowDisplayRect(int argCount);      // 107
    void showDisplayBits(Oop destForm, int left, int top, int right, int bottom);
    PrimitiveResult primitiveSnapshotEmbedded(int argCount);     // 109

    // I/O (stubs - iOS-specific implementation elsewhere)
    PrimitiveResult primitiveMousePoint(int argCount);
    PrimitiveResult primitiveMouseButtons(int argCount);
    PrimitiveResult primitiveKeyboardNext(int argCount);
    PrimitiveResult primitiveScreenSize(int argCount);           // 106
    PrimitiveResult primitiveScreenDepth(int argCount);          // 108
    PrimitiveResult primitiveIsVMDisplayUsingSDL2(int argCount); // SDL2 detection for OSSDL2Driver
    PrimitiveResult primitiveSetVMSDL2Input(int argCount);       // Set SDL2 input semaphore
    PrimitiveResult primitiveBeep(int argCount);                 // 140
    PrimitiveResult primitiveClipboardText(int argCount);        // 141
    PrimitiveResult primitiveForceDisplayUpdate(int argCount);

    // System primitives (152-155)
    PrimitiveResult primitiveSetFullScreen(int argCount);          // 152
    PrimitiveResult primitiveInputSemaphore(int argCount);         // 153
    PrimitiveResult primitiveInputWord(int argCount);              // 154
    PrimitiveResult primitiveCompareString(int argCount);          // 155

    // FFI/External primitives (116-118, 147, 570-573)
    PrimitiveResult primitiveFlushExternalPrimitives(int argCount); // 116 (also 570)
    PrimitiveResult primitiveCalloutToFFI(int argCount);           // 117
    PrimitiveResult primitiveDLLCall(int argCount);                // 118
    PrimitiveResult primitiveExternalCall(int argCount);           // 147
    PrimitiveResult primitiveUnloadModule(int argCount);           // 571
    PrimitiveResult primitiveListBuiltinModule(int argCount);      // 572
    PrimitiveResult primitiveListExternalModule(int argCount);     // 573
    PrimitiveResult primitiveFloat64ArrayAdd(int argCount);        // 574

    // Socket primitive (133)
    PrimitiveResult primitiveSocket(int argCount);                 // 133

    // Image segment primitives (213-216)
    PrimitiveResult primitiveStoreImageSegment(int argCount);      // 213
    PrimitiveResult primitiveLoadImageSegment(int argCount);       // 214
    PrimitiveResult primitiveArraySwap(int argCount);              // 215
    PrimitiveResult primitiveFindRoots(int argCount);              // 216

    // Object/memory primitives (217-221)
    PrimitiveResult primitiveVMFunctionality(int argCount);        // 217
    PrimitiveResult primitiveIdentityHash32(int argCount);         // 218
    PrimitiveResult primitiveGrowMemoryByAtLeastByAtLeast(int argCount);    // 219
    PrimitiveResult primitiveImageFormatVersion(int argCount);     // 220
    PrimitiveResult primitiveClosureValueWithArgs(int argCount);   // 221

    // System primitives (528-530)
    PrimitiveResult primitiveGetExtraWordAt(int argCount);         // 528
    PrimitiveResult primitiveSetExtraWordAt(int argCount);         // 529
    PrimitiveResult primitiveImmediateAsInteger(int argCount);     // 530

    // String/encoding primitives (531-534)
    PrimitiveResult primitiveCharacterAsciiValue(int argCount);    // 533
    PrimitiveResult primitiveAllObjectsInMemory(int argCount);     // 534

    // Reflection primitives (535-538)
    PrimitiveResult primitiveObjectSlotAt(int argCount);           // 535
    PrimitiveResult primitiveObjectSlotAtPut(int argCount);        // 536
    PrimitiveResult primitiveObjectNumSlots(int argCount);         // 537
    PrimitiveResult primitiveObjectFormat(int argCount);           // 538

    // Advanced object primitives (539-550)
    PrimitiveResult primitiveObjectClass(int argCount);            // 539
    PrimitiveResult primitiveObjectClassIndex(int argCount);       // 540
    PrimitiveResult primitiveObjectIsPinned(int argCount);         // 541
    PrimitiveResult primitiveObjectSetPinned(int argCount);        // 542
    PrimitiveResult primitiveObjectIsReadOnly(int argCount);       // 543
    PrimitiveResult primitiveObjectSetReadOnly(int argCount);      // 544
    PrimitiveResult primitiveObjectBytesSize(int argCount);        // 545
    PrimitiveResult primitiveObjectWordsSize(int argCount);        // 546
    PrimitiveResult primitiveObjectPointersSize(int argCount);     // 547
    PrimitiveResult primitiveObjectHeader(int argCount);           // 548
    PrimitiveResult primitiveObjectHeaderPut(int argCount);        // 549
    PrimitiveResult primitiveIdentityHashSmallInteger(int argCount); // 550

    // Method and class primitives (551-560)
    PrimitiveResult primitiveCompiledMethodNumLiterals(int argCount); // 551
    PrimitiveResult primitiveCompiledMethodLiteralAt(int argCount);   // 552
    PrimitiveResult primitiveCompiledMethodLiteralAtPut(int argCount); // 553
    PrimitiveResult primitiveCompiledMethodBytecodeAt(int argCount);  // 554
    PrimitiveResult primitiveCompiledMethodBytecodeAtPut(int argCount); // 555
    PrimitiveResult primitiveCompiledMethodNumArgs(int argCount);     // 556
    PrimitiveResult primitiveCompiledMethodNumTemps(int argCount);    // 557
    PrimitiveResult primitiveCompiledMethodFrameSize(int argCount);   // 558
    PrimitiveResult primitiveCompiledMethodPrimitive(int argCount);   // 559
    PrimitiveResult primitiveCompiledMethodSelector(int argCount);    // 560

    // System and debug primitives (561-570)
    PrimitiveResult primitiveVMHeapStatistics(int argCount);       // 561
    PrimitiveResult primitiveVMGCStatistics(int argCount);         // 562
    PrimitiveResult primitiveVMStackDepth(int argCount);           // 563
    PrimitiveResult primitiveVMBytecodeCount(int argCount);        // 564
    PrimitiveResult primitiveVMSendCount(int argCount);            // 565
    PrimitiveResult primitiveVMPrimitiveCount(int argCount);       // 566
    PrimitiveResult primitiveVMContextSwitchCount(int argCount);   // 567
    PrimitiveResult primitiveVMUptime(int argCount);               // 568
    PrimitiveResult primitiveVMCPUTime(int argCount);              // 569
    PrimitiveResult primitiveVMIdleTime(int argCount);             // 570

    // Additional bit primitives (571-574)
    PrimitiveResult primitiveBitCount(int argCount);               // 571
    PrimitiveResult primitiveBitReverse(int argCount);             // 572
    PrimitiveResult primitiveByteSwap32(int argCount);             // 573
    PrimitiveResult primitiveByteSwap64(int argCount);             // 574

    // Platform primitives (500-513)
    PrimitiveResult primitiveGetEnvironment(int argCount);         // 500
    PrimitiveResult primitiveSetEnvironment(int argCount);         // 501
    PrimitiveResult primitiveGetCurrentDirectory(int argCount);    // 502
    PrimitiveResult primitiveSetCurrentDirectory(int argCount);    // 503
    PrimitiveResult primitiveGetPlatformName(int argCount);        // 504
    PrimitiveResult primitiveGetOSVersion(int argCount);           // 505
    PrimitiveResult primitiveGetProcessorCount(int argCount);      // 506
    PrimitiveResult primitiveGetPhysicalMemory(int argCount);      // 507
    PrimitiveResult primitiveGetHostName(int argCount);            // 508
    PrimitiveResult primitiveGetUserName(int argCount);            // 509
    PrimitiveResult primitiveGetHomeDirectory(int argCount);       // 510
    PrimitiveResult primitiveGetTempDirectory(int argCount);       // 511
    PrimitiveResult primitiveGetVMVersion(int argCount);           // 512
    PrimitiveResult primitiveGetSystemLocale(int argCount);        // 513

    // String primitives (157-158)
    PrimitiveResult primitiveCompareStringCollated(int argCount);  // 157
    PrimitiveResult primitiveCompareStringNoCase(int argCount);    // 158

    // Process/become primitives (197-198, 248-249)
    PrimitiveResult primitiveArrayBecomeOneWay(int argCount);           // 197
    PrimitiveResult primitiveArrayBecomeOneWayCopyHash(int argCount);   // 198 (also 249)
    PrimitiveResult primitiveArrayBecomeOneWayNoCopyHash(int argCount); // 248

    // Context primitive (203)
    PrimitiveResult primitiveValueUninterruptably(int argCount);   // 203

    // Process/system primitives (172, 179, 230, 231)
    // NOT primitive 172: generated_primitives.inc maps 172 to
    // primitiveFetchNextMourner, matching cointerp's /* 172 */ and the
    // image's `<primitive: 172>` in FinalizationProcess class>>
    // primitiveFetchMourner.  The old `// 172` here cost a wrong
    // root-cause guess on 2026-08-23.
    PrimitiveResult primitiveSetGCSemaphore(int argCount);
    PrimitiveResult primitiveRelinquishProcessor(int argCount);    // 230
    PrimitiveResult primitiveFormat(int argCount);                 // 231

    // Time
    PrimitiveResult primitiveMillisecondClock(int argCount);
    PrimitiveResult primitiveSecondsClock(int argCount);
    PrimitiveResult primitiveMicrosecondClock(int argCount);
    PrimitiveResult primitiveLocalMicrosecondClock(int argCount);
    PrimitiveResult primitiveHighResClock(int argCount);
    PrimitiveResult primitiveProcessCpuMicroseconds(int argCount);
    PrimitiveResult primitiveUtcWithOffset(int argCount);
    PrimitiveResult primitiveSignalAtMilliseconds(int argCount);

    // LargeIntegers plugin named primitives
    PrimitiveResult primDigitMultiplyNegative(int argCount);
    PrimitiveResult primDigitAddLargeIntegers(int argCount);
    PrimitiveResult primNormalizePositive(int argCount);
    PrimitiveResult primNormalizeNegative(int argCount);
    PrimitiveResult primDigitDivNegative(int argCount);
    PrimitiveResult primDigitSubtractLargeIntegers(int argCount);
    PrimitiveResult primDigitCompare(int argCount);
    PrimitiveResult primAnyBitFromTo(int argCount);
    PrimitiveResult primMontgomeryDigitLength(int argCount);
    PrimitiveResult primMontgomeryTimesModulo(int argCount);

    // Time/Timezone primitives (242-246)
    PrimitiveResult primitiveSignalAtUTCMicroseconds(int argCount);  // 242
    PrimitiveResult primitiveUpdateTimezone(int argCount);           // 243
    PrimitiveResult primitiveUtcAndTimezoneOffset(int argCount);     // 244
    PrimitiveResult primitiveCoarseUTCMicrosecondClock(int argCount); // 245
    PrimitiveResult primitiveCoarseLocalMicrosecondClock(int argCount); // 246
    PrimitiveResult primitiveProcessCPUTimeMicroseconds(int argCount); // 247

    // VM Profiling primitives (250-253)
    PrimitiveResult primitiveClearVMProfile(int argCount);           // 250
    PrimitiveResult primitiveControlVMProfiling(int argCount);       // 251
    // primitiveVMProfileSamplesInto is declared below (260) and reused for 252
    PrimitiveResult primitiveCollectCogCodeConstituents(int argCount); // 253 (Cog-specific)

    // Misc primitives (222-230)
    PrimitiveResult primitiveClosureValueNoContextSwitch2(int argCount); // 222
    PrimitiveResult primitiveClosureValueWithArgsNoContextSwitch(int argCount); // 223
    PrimitiveResult primitiveSetOrHasIdentityHash(int argCount);        // 224
    PrimitiveResult primitiveLoadInstVar(int argCount);            // 225
    PrimitiveResult primitiveStringCompare(int argCount);          // 226
    PrimitiveResult primitiveStringReplace(int argCount);          // 227
    PrimitiveResult primitiveScreenScale(int argCount);            // 228
    PrimitiveResult primitiveStringHash2(int argCount);            // 229
    PrimitiveResult primitiveShrinkMemory(int argCount);           // 230

    // Misc primitives (232-239) - 231 uses existing primitiveForceDisplayUpdate
    PrimitiveResult primitiveFormPrint(int argCount);              // 232
    PrimitiveResult primitiveBitmapDecompress(int argCount);       // 234
    // primitiveStringCompareWith is declared above (158)
    PrimitiveResult primitiveSampledSoundConvert(int argCount);    // 236
    PrimitiveResult primitiveSerialPortOp(int argCount);           // 237
    PrimitiveResult primitivePluginCallback(int argCount);         // 238
    PrimitiveResult primitiveLongRunningPrimitive(int argCount);   // 239

    // Profiling primitives (260-263)
    PrimitiveResult primitiveVMProfileSamplesInto(int argCount);   // 260
    PrimitiveResult primitiveVMProfileInfoInto(int argCount);      // 261
    PrimitiveResult primitiveVMProfileStart(int argCount);         // 262
    PrimitiveResult primitiveVMProfileStop(int argCount);          // 263

    // Event/input primitives (264-269)
    PrimitiveResult primitiveGetNextEvent(int argCount);           // 264
    PrimitiveResult primitiveInputSemaphore2(int argCount);
    PrimitiveResult primitiveSigChldNumber(int argCount);
    PrimitiveResult primitiveForwardSignalToSemaphore(int argCount);        // 265
    PrimitiveResult primitiveSemaIndexFor(int argCount);
    PrimitiveResult primitiveCreatePipe(int argCount);
    PrimitiveResult primitiveUnixFileNumber(int argCount);
    PrimitiveResult primitiveSQFileSetNonBlocking(int argCount);
    PrimitiveResult primitiveEventProcessingControl(int argCount); // 266
    PrimitiveResult primitiveSampledSound(int argCount);           // 267
    PrimitiveResult primitiveMixedSound(int argCount);             // 268
    PrimitiveResult primitiveControlOSProcess(int argCount);       // 269

    // SurfacePlugin named primitives (for OSSDL2ExternalForm and Athens/Cairo)
    PrimitiveResult primitiveCreateManualSurface(int argCount);
    PrimitiveResult primitiveDestroyManualSurface(int argCount);
    PrimitiveResult primitiveSetManualSurfacePointer(int argCount);
    PrimitiveResult primitiveRegisterSurface(int argCount);
    PrimitiveResult primitiveUnregisterSurface(int argCount);

    // BitBlt primitives (290-299)
    PrimitiveResult primitiveCopyBits(int argCount);               // 290
    // primitiveDrawLoop (291) - uses existing declaration at 104
    PrimitiveResult primitiveCompressToByteArray(int argCount);    // 292
    PrimitiveResult primitiveDecompressFromByteArray(int argCount); // 293
    PrimitiveResult primitiveFindFirstInString(int argCount);      // 294
    PrimitiveResult primitiveTranslateStringWithTable(int argCount); // 295
    PrimitiveResult primitiveFindSubstring(int argCount);          // 296
    PrimitiveResult primitivePixelValueAt(int argCount);           // 297
    PrimitiveResult primitivePixelValueAtPut(int argCount);        // 298
    PrimitiveResult primitiveWarpBits(int argCount);               // 299

    // Sound primitives (300-329)
    PrimitiveResult primitiveSoundStart(int argCount);             // 300
    PrimitiveResult primitiveSoundStartWithSemaphore(int argCount); // 301
    PrimitiveResult primitiveSoundStop(int argCount);              // 302
    PrimitiveResult primitiveSoundAvailableSpace(int argCount);    // 303
    PrimitiveResult primitiveSoundPlaySamples(int argCount);       // 304
    PrimitiveResult primitiveSoundPlaySilence(int argCount);       // 305
    PrimitiveResult primitiveSoundGetVolume(int argCount);         // 306
    PrimitiveResult primitiveSoundSetVolume(int argCount);         // 307
    PrimitiveResult primitiveSoundSetStereoBalance(int argCount);  // 308
    PrimitiveResult primitiveSoundGetSampleRate(int argCount);     // 309
    PrimitiveResult primitiveSoundSetSampleRate(int argCount);     // 310
    PrimitiveResult primitiveSoundRecordStart(int argCount);       // 311
    PrimitiveResult primitiveSoundRecordStop(int argCount);        // 312
    PrimitiveResult primitiveSoundRecordSamplesInto(int argCount); // 313
    PrimitiveResult primitiveSoundGetRecordLevel(int argCount);    // 314
    PrimitiveResult primitiveSoundSetRecordLevel(int argCount);    // 315
    PrimitiveResult primitiveSoundRecordSamplesAvailable(int argCount); // 316
    PrimitiveResult primitiveSoundCodecStatus(int argCount);       // 317
    PrimitiveResult primitiveSoundMixerStart(int argCount);        // 318
    PrimitiveResult primitiveSoundMixerStop(int argCount);         // 319
    PrimitiveResult primitiveSoundMixerPlayChannel(int argCount);  // 320
    PrimitiveResult primitiveSoundMixerSetVolume(int argCount);    // 321
    PrimitiveResult primitiveSoundMixerSetPan(int argCount);       // 322
    PrimitiveResult primitiveSoundMixerStopChannel(int argCount);  // 323
    PrimitiveResult primitiveSoundMixerChannelDone(int argCount);  // 324
    PrimitiveResult primitiveSoundMixerChannelPosition(int argCount); // 325
    PrimitiveResult primitiveSoundInsertSamples(int argCount);     // 326
    PrimitiveResult primitiveSoundStartBuffered(int argCount);     // 327
    PrimitiveResult primitiveSoundEnableAEC(int argCount);         // 328
    PrimitiveResult primitiveSoundSupportsAEC(int argCount);       // 329

    // MIDI primitives (330-349)
    PrimitiveResult primitiveMIDIGetPortCount(int argCount);       // 330
    PrimitiveResult primitiveMIDIGetPortName(int argCount);        // 331
    PrimitiveResult primitiveMIDIOpenPort(int argCount);           // 332
    PrimitiveResult primitiveMIDIClosePort(int argCount);          // 333
    PrimitiveResult primitiveMIDIRead(int argCount);               // 334
    PrimitiveResult primitiveMIDIWrite(int argCount);              // 335
    PrimitiveResult primitiveMIDIGetClock(int argCount);           // 336
    PrimitiveResult primitiveMIDISetClock(int argCount);           // 337
    PrimitiveResult primitiveMIDIParameterGet(int argCount);       // 338
    PrimitiveResult primitiveMIDIParameterSet(int argCount);       // 339
    PrimitiveResult primitiveMIDIDriverVersion(int argCount);      // 340
    PrimitiveResult primitiveMIDIPortType(int argCount);           // 341
    PrimitiveResult primitiveMIDIDeviceID(int argCount);           // 342
    PrimitiveResult primitiveMIDIFlushPort(int argCount);          // 343
    PrimitiveResult primitiveMIDISendNoteOn(int argCount);         // 344
    PrimitiveResult primitiveMIDISendNoteOff(int argCount);        // 345
    PrimitiveResult primitiveMIDISendController(int argCount);     // 346
    PrimitiveResult primitiveMIDISendProgramChange(int argCount);  // 347
    PrimitiveResult primitiveMIDISendPitchBend(int argCount);      // 348
    PrimitiveResult primitiveMIDISendSysEx(int argCount);          // 349

    // Serial port primitives (270-279)
    PrimitiveResult primitiveSerialPortCount(int argCount);         // 270
    PrimitiveResult primitiveSerialPortName(int argCount);          // 271
    PrimitiveResult primitiveSerialPortOpen(int argCount);          // 272
    PrimitiveResult primitiveSerialPortClose(int argCount);         // 273
    PrimitiveResult primitiveSerialPortRead(int argCount);          // 274
    PrimitiveResult primitiveSerialPortWrite(int argCount);         // 275
    PrimitiveResult primitiveSerialPortSetParams(int argCount);     // 276
    PrimitiveResult primitiveSerialPortGetParams(int argCount);     // 277
    PrimitiveResult primitiveSerialPortDataAvailable(int argCount); // 278
    PrimitiveResult primitiveSerialPortFlush(int argCount);         // 279

    // Joystick primitives (280-289)
    PrimitiveResult primitiveJoystickCount(int argCount);           // 280
    PrimitiveResult primitiveJoystickName(int argCount);            // 281
    PrimitiveResult primitiveJoystickOpen(int argCount);            // 282
    PrimitiveResult primitiveJoystickClose(int argCount);           // 283
    PrimitiveResult primitiveJoystickRead(int argCount);            // 284
    PrimitiveResult primitiveJoystickButtonCount(int argCount);     // 285
    PrimitiveResult primitiveJoystickAxisCount(int argCount);       // 286
    PrimitiveResult primitiveJoystickButtonState(int argCount);     // 287
    PrimitiveResult primitiveJoystickAxisValue(int argCount);       // 288
    PrimitiveResult primitiveJoystickHatValue(int argCount);        // 289

    // Socket primitives (350-359)
    PrimitiveResult primitiveSocketCreate(int argCount);            // 350
    PrimitiveResult primitiveSocketDestroy(int argCount);           // 351
    PrimitiveResult primitiveSocketConnect(int argCount);           // 352
    PrimitiveResult primitiveSocketListen(int argCount);            // 353
    PrimitiveResult primitiveSocketAccept(int argCount);            // 354
    PrimitiveResult primitiveSocketSend(int argCount);              // 355
    PrimitiveResult primitiveSocketReceive(int argCount);           // 356
    PrimitiveResult primitiveSocketStatus(int argCount);            // 357
    PrimitiveResult primitiveSocketError(int argCount);             // 358
    PrimitiveResult primitiveSocketLocalAddress(int argCount);      // 359

    // Clipboard/drag-drop primitives (360-369)
    // primitiveClipboardText is at 141, reused for 360
    PrimitiveResult primitiveClipboardTextStore(int argCount);      // 361
    PrimitiveResult primitiveClipboardHasText(int argCount);        // 362
    PrimitiveResult primitiveClipboardClear(int argCount);          // 363
    PrimitiveResult primitiveDragDropFileCount(int argCount);       // 364
    PrimitiveResult primitiveDragDropFileName(int argCount);        // 365
    PrimitiveResult primitiveDragDropRequestFile(int argCount);     // 366
    PrimitiveResult primitiveDragDropCancel(int argCount);          // 367
    PrimitiveResult primitiveClipboardFormats(int argCount);        // 368
    PrimitiveResult primitiveClipboardDataForFormat(int argCount);  // 369

    // Misc plugin primitives (370-379)
    PrimitiveResult primitiveUUIDGenerate(int argCount);            // 370
    PrimitiveResult primitiveUUIDParse(int argCount);               // 371
    PrimitiveResult primitiveUUIDToString(int argCount);            // 372
    PrimitiveResult primitiveSSLCreate(int argCount);               // 373
    PrimitiveResult primitiveSSLDestroy(int argCount);              // 374
    PrimitiveResult primitiveSSLConnect(int argCount);              // 375
    PrimitiveResult primitiveSSLAccept(int argCount);               // 376
    PrimitiveResult primitiveSSLSend(int argCount);                 // 377
    PrimitiveResult primitiveSSLReceive(int argCount);              // 378
    PrimitiveResult primitiveSSLStatus(int argCount);               // 379

    // SSL extended primitives (380-389)
    PrimitiveResult primitiveSSLSetCertificate(int argCount);       // 380
    PrimitiveResult primitiveSSLSetPrivateKey(int argCount);        // 381
    PrimitiveResult primitiveSSLGetPeerCertificate(int argCount);   // 382
    PrimitiveResult primitiveSSLGetCertificateName(int argCount);   // 383
    PrimitiveResult primitiveSSLSetVerifyMode(int argCount);        // 384
    PrimitiveResult primitiveSSLGetVerifyResult(int argCount);      // 385
    PrimitiveResult primitiveSSLSetSNI(int argCount);               // 386
    PrimitiveResult primitiveSSLGetVersion(int argCount);           // 387
    PrimitiveResult primitiveSSLGetCipher(int argCount);            // 388
    PrimitiveResult primitiveSSLClose(int argCount);                // 389

    // Locale primitives (390-399)
    PrimitiveResult primitiveLocaleLanguage(int argCount);          // 390
    PrimitiveResult primitiveLocaleCountry(int argCount);           // 391
    PrimitiveResult primitiveLocaleCurrencySymbol(int argCount);    // 392
    PrimitiveResult primitiveLocaleDecimalSeparator(int argCount);  // 393
    PrimitiveResult primitiveLocaleThousandsSeparator(int argCount);// 394
    PrimitiveResult primitiveLocaleDateFormat(int argCount);        // 395
    PrimitiveResult primitiveLocaleTimeFormat(int argCount);        // 396
    PrimitiveResult primitiveLocaleTimezone(int argCount);          // 397
    PrimitiveResult primitiveLocaleTimezoneOffset(int argCount);    // 398
    PrimitiveResult primitiveLocaleDaylightSaving(int argCount);    // 399
    PrimitiveResult primitiveLocaleLongDateFormat(int argCount);
    PrimitiveResult primitiveLocaleVMOffsetToUTC(int argCount);
    PrimitiveResult primitiveLocaleMeasurementMetric(int argCount);
    PrimitiveResult primitiveLocaleCurrencyNotation(int argCount);

    // CoreMotionPlugin named primitives
    PrimitiveResult primitiveMotionData(int argCount);
    PrimitiveResult primitiveMotionAvailable(int argCount);
    PrimitiveResult primitiveMotionStart(int argCount);
    PrimitiveResult primitiveMotionStop(int argCount);

    // SecurityPlugin named primitives
    PrimitiveResult primitiveCanWriteImage(int argCount);
    PrimitiveResult primitiveDisableImageWrite(int argCount);
    PrimitiveResult primitiveGetSecureUserDirectory(int argCount);
    PrimitiveResult primitiveGetUntrustedUserDirectory(int argCount);

    // Image/graphics primitives (400-409)
    PrimitiveResult primitiveImageReadHeader(int argCount);         // 400
    PrimitiveResult primitiveImageReadPixels(int argCount);         // 401
    PrimitiveResult primitiveImageWritePNG(int argCount);           // 402
    PrimitiveResult primitiveImageWriteJPEG(int argCount);          // 403
    PrimitiveResult primitiveImageScale(int argCount);              // 404
    PrimitiveResult primitiveImageRotate(int argCount);             // 405
    PrimitiveResult primitiveImageComposite(int argCount);          // 406
    PrimitiveResult primitiveImageColorConvert(int argCount);       // 407
    PrimitiveResult primitiveImageFilter(int argCount);             // 408
    PrimitiveResult primitiveImageGetMetadata(int argCount);        // 409

    // System info primitives (410-419)
    PrimitiveResult primitiveSystemBatteryLevel(int argCount);      // 410
    PrimitiveResult primitiveSystemBatteryState(int argCount);      // 411
    PrimitiveResult primitiveSystemScreenBrightness(int argCount);  // 412
    PrimitiveResult primitiveSystemSetScreenBrightness(int argCount);// 413
    PrimitiveResult primitiveSystemDeviceModel(int argCount);       // 414
    PrimitiveResult primitiveSystemDeviceUUID(int argCount);        // 415
    PrimitiveResult primitiveSystemAppVersion(int argCount);        // 416
    PrimitiveResult primitiveSystemAppBuild(int argCount);          // 417
    PrimitiveResult primitiveSystemAvailableMemory(int argCount);   // 418
    PrimitiveResult primitiveSystemDiskSpace(int argCount);         // 419

    // Hardware/sensor primitives (420-429)
    PrimitiveResult primitiveAccelerometerStart(int argCount);      // 420
    PrimitiveResult primitiveAccelerometerStop(int argCount);       // 421
    PrimitiveResult primitiveAccelerometerRead(int argCount);       // 422
    PrimitiveResult primitiveGyroscopeStart(int argCount);          // 423
    PrimitiveResult primitiveGyroscopeStop(int argCount);           // 424
    PrimitiveResult primitiveGyroscopeRead(int argCount);           // 425
    PrimitiveResult primitiveMagnetometerStart(int argCount);       // 426
    PrimitiveResult primitiveMagnetometerStop(int argCount);        // 427
    PrimitiveResult primitiveMagnetometerRead(int argCount);        // 428
    PrimitiveResult primitiveDeviceMotionRead(int argCount);        // 429

    // Location primitives (430-439)
    PrimitiveResult primitiveLocationStart(int argCount);           // 430
    PrimitiveResult primitiveLocationStop(int argCount);            // 431
    PrimitiveResult primitiveLocationRead(int argCount);            // 432
    PrimitiveResult primitiveLocationAccuracy(int argCount);        // 433
    PrimitiveResult primitiveLocationDistance(int argCount);        // 434
    PrimitiveResult primitiveHeadingStart(int argCount);            // 435
    PrimitiveResult primitiveHeadingStop(int argCount);             // 436
    PrimitiveResult primitiveHeadingRead(int argCount);             // 437
    PrimitiveResult primitiveGeocode(int argCount);                 // 438
    PrimitiveResult primitiveReverseGeocode(int argCount);          // 439

    // Camera primitives (440-449)
    PrimitiveResult primitiveCameraCount(int argCount);             // 440
    PrimitiveResult primitiveCameraOpen(int argCount);              // 441
    PrimitiveResult primitiveCameraClose(int argCount);             // 442
    PrimitiveResult primitiveCameraCapture(int argCount);           // 443
    PrimitiveResult primitiveCameraStartPreview(int argCount);      // 444
    PrimitiveResult primitiveCameraStopPreview(int argCount);       // 445
    PrimitiveResult primitiveCameraGetFrame(int argCount);          // 446
    PrimitiveResult primitiveCameraSetFlash(int argCount);          // 447
    PrimitiveResult primitiveCameraSetFocus(int argCount);          // 448
    PrimitiveResult primitiveCameraSetExposure(int argCount);       // 449

    // Notification primitives (450-459)
    PrimitiveResult primitiveNotificationSchedule(int argCount);    // 450
    PrimitiveResult primitiveNotificationCancel(int argCount);      // 451
    PrimitiveResult primitiveNotificationCancelAll(int argCount);   // 452
    PrimitiveResult primitiveNotificationGetPending(int argCount);  // 453
    PrimitiveResult primitiveNotificationRequestPermission(int argCount); // 454
    PrimitiveResult primitiveNotificationGetPermission(int argCount);     // 455
    PrimitiveResult primitiveNotificationSetBadge(int argCount);    // 456
    PrimitiveResult primitiveNotificationGetBadge(int argCount);    // 457
    PrimitiveResult primitiveNotificationRegisterPush(int argCount);// 458
    PrimitiveResult primitiveNotificationGetToken(int argCount);    // 459

    // In-app purchase primitives (460-469)
    PrimitiveResult primitiveIAPCanMakePayments(int argCount);      // 460
    PrimitiveResult primitiveIAPRequestProducts(int argCount);      // 461
    PrimitiveResult primitiveIAPGetProducts(int argCount);          // 462
    PrimitiveResult primitiveIAPPurchase(int argCount);             // 463
    PrimitiveResult primitiveIAPRestore(int argCount);              // 464
    PrimitiveResult primitiveIAPGetTransactions(int argCount);      // 465
    PrimitiveResult primitiveIAPFinishTransaction(int argCount);    // 466
    PrimitiveResult primitiveIAPGetReceipt(int argCount);           // 467
    PrimitiveResult primitiveIAPRefreshReceipt(int argCount);       // 468
    PrimitiveResult primitiveIAPGetSubscriptionStatus(int argCount);// 469

    // Sharing/social primitives (470-479)
    PrimitiveResult primitiveShareText(int argCount);               // 470
    PrimitiveResult primitiveShareImage(int argCount);              // 471
    PrimitiveResult primitiveShareURL(int argCount);                // 472
    PrimitiveResult primitiveShareFile(int argCount);               // 473
    PrimitiveResult primitiveOpenURL(int argCount);                 // 474
    PrimitiveResult primitiveCanOpenURL(int argCount);              // 475
    PrimitiveResult primitiveMailCompose(int argCount);             // 476
    PrimitiveResult primitiveMessageCompose(int argCount);          // 477
    PrimitiveResult primitiveSocialPost(int argCount);              // 478
    PrimitiveResult primitivePrint(int argCount);                   // 479

    // Keychain/security primitives (480-489)
    PrimitiveResult primitiveKeychainSet(int argCount);             // 480
    PrimitiveResult primitiveKeychainGet(int argCount);             // 481
    PrimitiveResult primitiveKeychainDelete(int argCount);          // 482
    PrimitiveResult primitiveKeychainHas(int argCount);             // 483
    PrimitiveResult primitiveBiometricAvailable(int argCount);      // 484
    PrimitiveResult primitiveBiometricAuthenticate(int argCount);   // 485
    PrimitiveResult primitiveCryptoRandomBytes(int argCount);       // 486
    PrimitiveResult primitiveCryptoHash(int argCount);              // 487
    PrimitiveResult primitiveCryptoHMAC(int argCount);              // 488
    PrimitiveResult primitiveCryptoEncrypt(int argCount);           // 489

    // Misc platform primitives (490-499)
    PrimitiveResult primitiveHapticFeedback(int argCount);          // 490
    PrimitiveResult primitiveVibrate(int argCount);                 // 491
    PrimitiveResult primitiveFlashlight(int argCount);              // 492
    PrimitiveResult primitiveIdleTimerDisable(int argCount);        // 493
    PrimitiveResult primitiveStatusBarHide(int argCount);           // 494
    PrimitiveResult primitiveStatusBarStyle(int argCount);          // 495
    PrimitiveResult primitiveOrientationLock(int argCount);         // 496
    PrimitiveResult primitiveOrientationGet(int argCount);          // 497
    PrimitiveResult primitiveAppReview(int argCount);               // 498
    PrimitiveResult primitiveAppSettings(int argCount);             // 499

    // String/Array
    PrimitiveResult primitiveStringAt(int argCount);
    PrimitiveResult primitiveStringAtPut(int argCount);
    PrimitiveResult primitiveReplaceFromTo(int argCount);

    // Float primitives (40-59)
    PrimitiveResult primitiveAsFloat(int argCount);           // 40
    PrimitiveResult primitiveFloatAdd(int argCount);          // 41
    PrimitiveResult primitiveFloatSubtract(int argCount);     // 42
    PrimitiveResult primitiveFloatLessThan(int argCount);     // 43
    PrimitiveResult primitiveFloatGreaterThan(int argCount);  // 44
    PrimitiveResult primitiveFloatLessOrEqual(int argCount);  // 45
    PrimitiveResult primitiveFloatGreaterOrEqual(int argCount); // 46
    PrimitiveResult primitiveFloatEqual(int argCount);        // 47
    PrimitiveResult primitiveFloatNotEqual(int argCount);     // 48
    PrimitiveResult primitiveFloatMultiply(int argCount);     // 49
    PrimitiveResult primitiveFloatDivide(int argCount);       // 50
    PrimitiveResult primitiveTruncated(int argCount);    // 51
    PrimitiveResult primitiveFractionalPart(int argCount);    // 52
    PrimitiveResult primitiveExponent(int argCount);          // 53
    PrimitiveResult primitiveTimesTwoPower(int argCount);     // 54
    PrimitiveResult primitiveSquareRoot(int argCount);   // 55
    PrimitiveResult primitiveSine(int argCount);          // 56
    PrimitiveResult primitiveArctan(int argCount);       // 57
    PrimitiveResult primitiveLogN(int argCount);           // 58
    PrimitiveResult primitiveExp(int argCount);          // 59

    // Point creation
    PrimitiveResult primitiveMakePoint(int argCount);

    // Large integers (20-37)
    PrimitiveResult primitiveRemLargeIntegers(int argCount);       // 20 - rem: (sign of dividend)
    PrimitiveResult primitiveAddLargeIntegers(int argCount);       // 21
    PrimitiveResult primitiveSubtractLargeIntegers(int argCount);  // 22
    PrimitiveResult primitiveLessThanLargeIntegers(int argCount);  // 23
    PrimitiveResult primitiveGreaterThanLargeIntegers(int argCount); // 24
    PrimitiveResult primitiveLessOrEqualLargeIntegers(int argCount); // 25
    PrimitiveResult primitiveGreaterOrEqualLargeIntegers(int argCount); // 26
    PrimitiveResult primitiveEqualLargeIntegers(int argCount);     // 27
    PrimitiveResult primitiveNotEqualLargeIntegers(int argCount);  // 28
    PrimitiveResult primitiveMultiplyLargeIntegers(int argCount);  // 29
    PrimitiveResult primitiveDivideLargeIntegers(int argCount);    // 30
    PrimitiveResult primitiveModLargeIntegers(int argCount);       // 31
    PrimitiveResult primitiveDivLargeIntegers(int argCount);       // 32
    PrimitiveResult primitiveQuoLargeIntegers(int argCount);       // 33
    PrimitiveResult primitiveBitAndLargeIntegers(int argCount);    // 34
    PrimitiveResult primitiveBitOrLargeIntegers(int argCount);     // 35
    PrimitiveResult primitiveBitXorLargeIntegers(int argCount);    // 36
    PrimitiveResult primitiveBitShiftLargeIntegers(int argCount);  // 37
    PrimitiveResult primDigitBitShiftMagnitude(int argCount);  // LargeIntegers plugin: sign-preserving magnitude shift

    // GC primitives
    PrimitiveResult primitiveFullGC(int argCount);

    // Utility primitives
    PrimitiveResult primitiveFlushCache(int argCount);       // 89
    PrimitiveResult primitiveBytesLeft(int argCount);        // 112
    PrimitiveResult primitiveSpecialObjectsOop(int argCount); // 129

    // Permanent space primitives (stubs - no perm space implementation)
    PrimitiveResult primitiveMoveToPermSpace(int argCount);           // 90
    PrimitiveResult primitiveMoveToPermSpaceInBulk(int argCount);     // 91
    PrimitiveResult primitiveIsInPermSpace(int argCount);             // 92
    PrimitiveResult primitiveMoveToPermSpaceAllOldObjects(int argCount); // 93

    // Object enumeration primitives
    PrimitiveResult primitiveSomeInstance(int argCount);     // 77
    PrimitiveResult primitiveNextInstance(int argCount);     // 78

    // Array/memory primitives
    PrimitiveResult primitiveConstantFill(int argCount);     // 145
    PrimitiveResult primitiveCompareBytes(int argCount);     // 156
    PrimitiveResult primitiveHashMultiply(int argCount);     // 159

    // Process primitives
    PrimitiveResult primitiveYield(int argCount);            // 167

    // Context primitives
    PrimitiveResult primitiveExceptionMarker(int argCount);  // 199 (exception handler marker, always fails)
    PrimitiveResult primitiveClosureNumArgs(int argCount);   // 206

    // Slot access primitives
    PrimitiveResult primitiveSlotAt(int argCount);           // 173
    PrimitiveResult primitiveSlotAtPut(int argCount);        // 174

    // Object enumeration primitives
    PrimitiveResult primitiveAllInstances(int argCount);     // 177
    PrimitiveResult primitiveAllObjects(int argCount);       // 178

    // Object reference primitives
    PrimitiveResult primitiveObjectPointsTo(int argCount);   // 132

    // Become primitives
    void scanStackReplace(Oop oldOop, Oop newOop);          // Helper for becomeForward (one-way)
    void scanStackSwap(Oop a, Oop b);                       // Helper for two-way become (one pass)
    // Lazy two-way become (docs/lazy-become-design.md).
    bool lazyBecomeEligible(Oop o);
    void followForwardersInRoots();

    // Bit operation primitives
    PrimitiveResult primitiveHighBit(int argCount);          // 575
    PrimitiveResult primitiveLowBit(int argCount);           // 576

    // Word array access primitives
    PrimitiveResult primitiveIntegerAt(int argCount);        // 165
    PrimitiveResult primitiveIntegerAtPut(int argCount);     // 166

    // Class/behavior primitives
    PrimitiveResult primitiveBehaviorHash(int argCount);     // 175
    PrimitiveResult primitiveChangeClass(int argCount);      // 115
    PrimitiveResult changeClassOf(Oop rcvr, Oop newClass);   // shared helper

    // 16-bit array access primitives
    PrimitiveResult primitiveShortAt(int argCount);          // 143
    PrimitiveResult primitiveShortAtPut(int argCount);       // 144

    // Raw object iteration primitives
    PrimitiveResult primitiveSomeObject(int argCount);       // 138
    PrimitiveResult primitiveNextObject(int argCount);       // 139

    // VM attribute primitive
    PrimitiveResult primitiveGetAttribute(int argCount);     // 149

    // Immutability primitives
    PrimitiveResult primitiveGetImmutability(int argCount);  // 150
    PrimitiveResult primitiveSetImmutability(int argCount);  // 151

    // Object copy primitive
    PrimitiveResult primitiveCopyObject(int argCount);       // 168

    // Compiled method creation primitive
    PrimitiveResult primitiveNewMethod(int argCount);        // 79

    // Instance adoption primitive
    PrimitiveResult primitiveAdoptInstance(int argCount);    // 160

    // Object pinning primitives
    PrimitiveResult primitiveIsPinned(int argCount);         // 183
    PrimitiveResult primitivePin(int argCount);              // 184
    PrimitiveResult primitiveUnpin(int argCount);            // 185

    // Memory management primitives
    PrimitiveResult primitiveMaxIdentityHash(int argCount);  // 176
    PrimitiveResult primitiveGrowMemoryByAtLeast(int argCount);       // 180
    PrimitiveResult primitiveSignalAtBytesLeft(int argCount); // 125

    // Interrupt semaphore primitive
    PrimitiveResult primitiveInterruptSemaphore(int argCount); // 134

    // Context termination primitive
    PrimitiveResult primitiveTerminateTo(int argCount);      // 196

    // Float bit access primitives
    PrimitiveResult primitiveFloatAt(int argCount);          // 38
    PrimitiveResult primitiveFloatAtPut(int argCount);       // 39

    // LargeInteger digit access primitives
    PrimitiveResult primitiveDigitAt(int argCount);          // 19
    PrimitiveResult primitiveDigitAtPut(int argCount);       // 20

    // Exception handler primitives
    PrimitiveResult primitiveMarkHandlerMethod(int argCount);    // 186
    PrimitiveResult primitiveMarkUnwindMethod(int argCount);     // 187
    PrimitiveResult primitiveFindHandlerContext(int argCount);   // 188
    PrimitiveResult primitiveFindNextUnwindContext(int argCount); // 189

    // Context inspection primitives
    PrimitiveResult primitiveContextAt(int argCount);            // 211
    PrimitiveResult primitiveContextAtPut(int argCount);         // 212

    // Context/VM Introspection primitives (213-218)
    PrimitiveResult primitiveContextXray(int argCount);          // 213
    PrimitiveResult primitiveVoidVMState(int argCount);          // 214
    PrimitiveResult primitiveVoidVMStateForMethod(int argCount); // 215
    PrimitiveResult primitiveMethodXray(int argCount);           // 216 (Cog-specific, fails)
    PrimitiveResult primitiveMethodProfilingData(int argCount);  // 217 (Cog-specific, fails)
    PrimitiveResult primitiveDoNamedPrimitiveWithArgs(int argCount); // 218

    // Cache flushing primitives
    PrimitiveResult primitiveFlushCacheByMethod(int argCount);   // 119
    PrimitiveResult primitiveFlushCacheBySelector(int argCount); // 120

    // Perform in superclass primitive
    PrimitiveResult primitivePerformInSuperclass(int argCount);  // 100

    // Closure value variant
    PrimitiveResult primitiveClosureValueNoContextSwitch(int argCount); // 204

    // Class structure primitives
    PrimitiveResult primitiveInstSize(int argCount);             // 254
    // primitiveSizeInBytesOfInstance declared below (181, also 255)
    PrimitiveResult primitiveSuperclass(int argCount);           // 253

    // Context size primitive
    PrimitiveResult primitiveContextSize(int argCount);          // 210

    // Object size primitives (181-182)
    PrimitiveResult primitiveSizeInBytesOfInstance(int argCount); // 181
    PrimitiveResult primitiveSizeInBytes(int argCount);           // 182

    // Context manipulation primitives (190-195)
    PrimitiveResult primitiveSetSender(int argCount);            // 190 - Context>>privSender:
    PrimitiveResult primitiveSetInstructionPointer(int argCount); // 191 - Context>>pc:
    PrimitiveResult primitiveSetStackPointer(int argCount);      // 192 - Context>>stackp:
    PrimitiveResult primitiveSetMethod(int argCount);            // 193 - Context>>method:
    PrimitiveResult primitiveSetReceiver(int argCount);          // 194 - Context>>receiver:
    PrimitiveResult primitiveSetClosureOrNil(int argCount);       // 195 - Context>>closureOrNil:

    // Quick return primitives (256-258)
    PrimitiveResult primitiveQuickReturnSelf(int argCount);      // 256
    PrimitiveResult primitiveQuickReturnTrue(int argCount);      // 257
    PrimitiveResult primitiveQuickReturnFalse(int argCount);     // 258
    PrimitiveResult primitiveQuickReturnNil(int argCount);       // 259

    // Object format query primitives
    PrimitiveResult primitiveIsBytes(int argCount);              // 15 (part of)
    PrimitiveResult primitiveIsWords(int argCount);              // 15 (part of)
    PrimitiveResult primitiveIsPointers(int argCount);           // 15 (part of)

    // String hash primitives
    PrimitiveResult primitiveStringHash(int argCount);           // not in standard table
    PrimitiveResult primitiveStringHashInitialHash(int argCount); // 146 - stringHash:initialHash:
    PrimitiveResult primitiveSHA256Message(int argCount);         // DSAPrims native SHA-256
    PrimitiveResult primitiveIndexOfAscii(int argCount);         // MiscPrimitivePlugin - indexOfAscii:inString:startingAt:

    // Class name primitive
    PrimitiveResult primitiveClassName(int argCount);            // 514

    // FFI and system primitives (515-527)
    PrimitiveResult primitiveVMInformation(int argCount);        // 515
    PrimitiveResult primitiveImageBaseAddress(int argCount);     // 516
    PrimitiveResult primitiveHighestAvailableAddress(int argCount); // 517
    PrimitiveResult primitiveIsContextPostMortem(int argCount);  // 518
    PrimitiveResult primitiveSandboxedArgs(int argCount);        // 519
    PrimitiveResult primitiveDebugHalt(int argCount);            // 520
    PrimitiveResult primitiveFlushExternalPrimitiveOf(int argCount); // 521
    PrimitiveResult primitivePrepareStackForNonLocalReturn(int argCount); // 522
    PrimitiveResult primitiveContextInstructionPointer(int argCount); // 523
    PrimitiveResult primitiveExternalObjectAccess(int argCount); // 524
    PrimitiveResult primitiveByteArrayToInt32(int argCount);     // 525
    PrimitiveResult primitiveInt32ToByteArray(int argCount);     // 526
    PrimitiveResult primitivePointerAddress(int argCount);       // 527

    // Old Space / Pinned Allocation Primitives (596-599)
    PrimitiveResult primitiveNewOldSpace(int argCount);          // 596
    PrimitiveResult primitiveNewWithArgOldSpace(int argCount);   // 597
    PrimitiveResult primitiveNewPinned(int argCount);            // 598
    PrimitiveResult primitiveNewWithArgPinned(int argCount);     // 599

    // FFI Byte Access Primitives (600-659)
    // Load from bytes (ByteArray, String, etc.)
    PrimitiveResult primitiveLoadBoolean8FromBytes(int argCount);    // 600
    PrimitiveResult primitiveLoadUInt8FromBytes(int argCount);       // 601
    PrimitiveResult primitiveLoadInt8FromBytes(int argCount);        // 602
    PrimitiveResult primitiveLoadUInt16FromBytes(int argCount);      // 603
    PrimitiveResult primitiveLoadInt16FromBytes(int argCount);       // 604
    PrimitiveResult primitiveLoadUInt32FromBytes(int argCount);      // 605
    PrimitiveResult primitiveLoadInt32FromBytes(int argCount);       // 606
    PrimitiveResult primitiveLoadUInt64FromBytes(int argCount);      // 607
    PrimitiveResult primitiveLoadInt64FromBytes(int argCount);       // 608
    PrimitiveResult primitiveLoadPointerFromBytes(int argCount);     // 609
    PrimitiveResult primitiveLoadChar8FromBytes(int argCount);       // 610
    PrimitiveResult primitiveLoadChar16FromBytes(int argCount);      // 611
    PrimitiveResult primitiveLoadChar32FromBytes(int argCount);      // 612
    PrimitiveResult primitiveLoadFloat32FromBytes(int argCount);     // 613
    PrimitiveResult primitiveLoadFloat64FromBytes(int argCount);     // 614

    // Store into bytes
    PrimitiveResult primitiveStoreBoolean8IntoBytes(int argCount);   // 615
    PrimitiveResult primitiveStoreUInt8IntoBytes(int argCount);      // 616
    PrimitiveResult primitiveStoreInt8IntoBytes(int argCount);       // 617
    PrimitiveResult primitiveStoreUInt16IntoBytes(int argCount);     // 618
    PrimitiveResult primitiveStoreInt16IntoBytes(int argCount);      // 619
    PrimitiveResult primitiveStoreUInt32IntoBytes(int argCount);     // 620
    PrimitiveResult primitiveStoreInt32IntoBytes(int argCount);      // 621
    PrimitiveResult primitiveStoreUInt64IntoBytes(int argCount);     // 622
    PrimitiveResult primitiveStoreInt64IntoBytes(int argCount);      // 623
    PrimitiveResult primitiveStorePointerIntoBytes(int argCount);    // 624
    PrimitiveResult primitiveStoreChar8IntoBytes(int argCount);      // 625
    PrimitiveResult primitiveStoreChar16IntoBytes(int argCount);     // 626
    PrimitiveResult primitiveStoreChar32IntoBytes(int argCount);     // 627
    PrimitiveResult primitiveStoreFloat32IntoBytes(int argCount);    // 628
    PrimitiveResult primitiveStoreFloat64IntoBytes(int argCount);    // 629

    // Load from ExternalAddress
    PrimitiveResult primitiveLoadBoolean8FromExternalAddress(int argCount);  // 630
    PrimitiveResult primitiveLoadUInt8FromExternalAddress(int argCount);     // 631
    PrimitiveResult primitiveLoadInt8FromExternalAddress(int argCount);      // 632
    PrimitiveResult primitiveLoadUInt16FromExternalAddress(int argCount);    // 633
    PrimitiveResult primitiveLoadInt16FromExternalAddress(int argCount);     // 634
    PrimitiveResult primitiveLoadUInt32FromExternalAddress(int argCount);    // 635
    PrimitiveResult primitiveLoadInt32FromExternalAddress(int argCount);     // 636
    PrimitiveResult primitiveLoadUInt64FromExternalAddress(int argCount);    // 637
    PrimitiveResult primitiveLoadInt64FromExternalAddress(int argCount);     // 638
    PrimitiveResult primitiveLoadPointerFromExternalAddress(int argCount);   // 639
    PrimitiveResult primitiveLoadChar8FromExternalAddress(int argCount);     // 640
    PrimitiveResult primitiveLoadChar16FromExternalAddress(int argCount);    // 641
    PrimitiveResult primitiveLoadChar32FromExternalAddress(int argCount);    // 642
    PrimitiveResult primitiveLoadFloat32FromExternalAddress(int argCount);   // 643
    PrimitiveResult primitiveLoadFloat64FromExternalAddress(int argCount);   // 644

    // Store into ExternalAddress
    PrimitiveResult primitiveStoreBoolean8IntoExternalAddress(int argCount);  // 645
    PrimitiveResult primitiveStoreUInt8IntoExternalAddress(int argCount);     // 646
    PrimitiveResult primitiveStoreInt8IntoExternalAddress(int argCount);      // 647
    PrimitiveResult primitiveStoreUInt16IntoExternalAddress(int argCount);    // 648
    PrimitiveResult primitiveStoreInt16IntoExternalAddress(int argCount);     // 649
    PrimitiveResult primitiveStoreUInt32IntoExternalAddress(int argCount);    // 650
    PrimitiveResult primitiveStoreInt32IntoExternalAddress(int argCount);     // 651
    PrimitiveResult primitiveStoreUInt64IntoExternalAddress(int argCount);    // 652
    PrimitiveResult primitiveStoreInt64IntoExternalAddress(int argCount);     // 653
    PrimitiveResult primitiveStorePointerIntoExternalAddress(int argCount);   // 654
    PrimitiveResult primitiveStoreChar8IntoExternalAddress(int argCount);     // 655
    PrimitiveResult primitiveStoreChar16IntoExternalAddress(int argCount);    // 656
    PrimitiveResult primitiveStoreChar32IntoExternalAddress(int argCount);    // 657
    PrimitiveResult primitiveStoreFloat32IntoExternalAddress(int argCount);   // 658
    PrimitiveResult primitiveStoreFloat64IntoExternalAddress(int argCount);   // 659

    // FFI Module/Symbol Loading Primitives (named primitives via primitive 117)
    PrimitiveResult primitiveLoadSymbolFromModule(int argCount);  // Named: load symbol address
    PrimitiveResult primitiveLoadModule(int argCount);            // Named: load module handle

    // FFI Memory Access Primitives (required by TFFIBackend)
    PrimitiveResult primitiveFFIAllocate(int argCount);           // Named: allocate external memory
    PrimitiveResult primitiveFFIFree(int argCount);               // Named: free external memory
    PrimitiveResult primitiveFFIIntegerAt(int argCount);          // Named: read integer at offset
    PrimitiveResult primitiveFFIIntegerAtPut(int argCount);       // Named: write integer at offset
    PrimitiveResult primitiveGetAddressOfOOP(int argCount);       // Named: get address of oop
    PrimitiveResult primitiveGetObjectFromAddress(int argCount);   // Named: inverse (PointerUtils primObjectForOop:)

    // ByteArray data access primitives (600-629)
    // Read/write typed data within byte-format objects
    PrimitiveResult primitiveBytesBoolean8Read(int argCount);     // 600
    PrimitiveResult primitiveBytesUint8Read(int argCount);        // 601
    PrimitiveResult primitiveBytesInt8Read(int argCount);         // 602
    PrimitiveResult primitiveBytesUint16Read(int argCount);       // 603
    PrimitiveResult primitiveBytesInt16Read(int argCount);        // 604
    PrimitiveResult primitiveBytesUint32Read(int argCount);       // 605
    PrimitiveResult primitiveBytesInt32Read(int argCount);        // 606
    PrimitiveResult primitiveBytesUint64Read(int argCount);       // 607
    PrimitiveResult primitiveBytesInt64Read(int argCount);        // 608
    PrimitiveResult primitiveBytesPointerRead(int argCount);      // 609
    PrimitiveResult primitiveBytesChar8Read(int argCount);        // 610
    PrimitiveResult primitiveBytesChar16Read(int argCount);       // 611
    PrimitiveResult primitiveBytesChar32Read(int argCount);       // 612
    PrimitiveResult primitiveFloat32Read(int argCount);           // 613
    PrimitiveResult primitiveFloat64Read(int argCount);           // 614
    PrimitiveResult primitiveBytesBoolean8Write(int argCount);    // 615
    PrimitiveResult primitiveBytesUint8Write(int argCount);       // 616
    PrimitiveResult primitiveBytesInt8Write(int argCount);        // 617
    PrimitiveResult primitiveBytesUint16Write(int argCount);      // 618
    PrimitiveResult primitiveBytesInt16Write(int argCount);       // 619
    PrimitiveResult primitiveBytesUint32Write(int argCount);      // 620
    PrimitiveResult primitiveBytesInt32Write(int argCount);       // 621
    PrimitiveResult primitiveBytesUint64Write(int argCount);      // 622
    PrimitiveResult primitiveBytesInt64Write(int argCount);       // 623
    PrimitiveResult primitiveBytesPointerWrite(int argCount);     // 624
    PrimitiveResult primitiveBytesChar8Write(int argCount);       // 625
    PrimitiveResult primitiveBytesChar16Write(int argCount);      // 626
    PrimitiveResult primitiveBytesChar32Write(int argCount);      // 627
    PrimitiveResult primitiveFloat32Write(int argCount);          // 628
    PrimitiveResult primitiveFloat64Write(int argCount);          // 629

    // ExternalAddress read primitives (numbered 631-639)
    // Read from external memory pointed to by ExternalAddress
    PrimitiveResult primitiveExternalUint8Read(int argCount);     // 631: uint8AtOffset:
    PrimitiveResult primitiveExternalUint16Read(int argCount);    // 633: uint16AtOffset:
    PrimitiveResult primitiveExternalUint32Read(int argCount);    // 635: uint32AtOffset:
    PrimitiveResult primitiveExternalInt32Read(int argCount);     // 636: int32AtOffset:
    PrimitiveResult primitiveExternalPointerRead(int argCount);   // 639: pointerAtOffset:

    // Write to external memory pointed to by ExternalAddress
    PrimitiveResult primitiveExternalUint8Write(int argCount);    // 646: uint8AtOffset:put:
    PrimitiveResult primitiveExternalUint16Write(int argCount);   // 648: uint16AtOffset:put:
    PrimitiveResult primitiveExternalUint32Write(int argCount);   // 650: uint32AtOffset:put:
    PrimitiveResult primitiveExternalInt32Write(int argCount);    // 651: int32AtOffset:put:
    PrimitiveResult primitiveExternalUint64Write(int argCount);   // 652: uint64AtOffset:put:
    PrimitiveResult primitiveExternalPointerWrite(int argCount);  // 654: pointerAtOffset:put:

    // ThreadedFFI (TFFI) Primitives - used by TFFIBackend in Pharo 13+
    PrimitiveResult primitiveFillBasicType(int argCount);            // Named: fill ffi_type* from typeCode
    PrimitiveResult primitiveTypeByteSize(int argCount);             // Named: return ffi_type->size
    PrimitiveResult primitiveDefineFunction(int argCount);           // Named: create ffi_cif via ffi_prep_cif
    PrimitiveResult primitiveFreeDefinition(int argCount);           // Named: free ffi_cif
    PrimitiveResult primitiveDefineVariadicFunction(int argCount);   // Named: create variadic ffi_cif
    PrimitiveResult primitiveGetSameThreadRunnerAddress(int argCount); // Named: return runner address
    PrimitiveResult primitiveSameThreadCallout(int argCount);        // Named: ffi_call via same-thread runner
    // Threaded FFI (TFWorker) — worker thread + task queue + external-semaphore completion
    PrimitiveResult primitiveCreateWorker(int argCount);             // Named: create worker thread, handle -> ivar 0
    PrimitiveResult primitiveWorkerCallout(int argCount);            // Named: enqueue callout, returns task address
    PrimitiveResult primitiveWorkerExtractReturnValue(int argCount); // Named: read completed task's return value
    PrimitiveResult primitiveReleaseWorker(int argCount);            // Named: stop + join + free worker
    PrimitiveResult primitiveRegisterDelayRecoverySemaphore(int argCount); // Named: register Delay-wedge recovery semaphore
    PrimitiveResult primitiveCopyFromTo(int argCount);               // Named: memcpy between addr/bytearray
    PrimitiveResult primitiveInitializeStructType(int argCount);     // Named: build ffi_type for struct
    PrimitiveResult primitiveFreeStruct(int argCount);               // Named: free struct ffi_type
    PrimitiveResult primitiveStructByteSize(int argCount);           // Named: struct ffi_type->size
    PrimitiveResult primitiveInitilizeCallbacks(int argCount);       // Named: init callback support (sic)
    PrimitiveResult primitiveReadNextCallback(int argCount);         // Named: read pending callback
    PrimitiveResult primitiveRegisterCallback(int argCount);         // Named: register FFI callback
    PrimitiveResult primitiveUnregisterCallback(int argCount);       // Named: unregister FFI callback
    PrimitiveResult primitiveCallbackReturn(int argCount);           // Named: callback return

    // Sampling profiler — named primitives used by AndreasSystemProfiler.
    PrimitiveResult primitiveProfileSemaphore(int argCount);         // Named: install sem
    PrimitiveResult primitiveProfileStart(int argCount);             // Named: start/stop
    PrimitiveResult primitiveProfileSample(int argCount);            // Named: last process
    PrimitiveResult primitiveProfilePrimitive(int argCount);         // Named: last primitive

    // TFFI helpers — public: also used by the file-local threaded-FFI worker
    // machinery in Primitives.cpp (tffiWorkerMarshalArg / tffiWorkerOf /
    // tffiConvertReturnValue are free functions taking Interpreter&).
public:
    void* tffi_readAddress(Oop externalAddress);
    void  tffi_writeAddress(Oop externalAddress, void* value);
    void* tffi_getHandler(Oop obj);
    void  tffi_setHandler(Oop obj, void* value);
    Oop   tffi_newExternalAddress(void* ptr);
    void* tffi_getAddressFromExternalAddressOrByteArray(Oop obj);
private:

    // VM info named primitives
    PrimitiveResult primitiveInterpreterSourceVersion(int argCount);  // Named: interpreter source version
    PrimitiveResult primitiveVMVersion(int argCount);                 // Named: #(major minor patch)
    PrimitiveResult primitiveFileMasks(int argCount);                 // Named: FileAttributesPlugin file masks
    PrimitiveResult primitiveFileAttribute(int argCount);             // Named: FileAttributesPlugin file attribute
    PrimitiveResult primitiveFileExists(int argCount);                // Named: FileAttributesPlugin file exists
    PrimitiveResult primitiveOpendir(int argCount);                   // Named: FileAttributesPlugin opendir
    PrimitiveResult primitiveReaddir(int argCount);                   // Named: FileAttributesPlugin readdir
    PrimitiveResult primitiveClosedir(int argCount);                  // Named: FileAttributesPlugin closedir
    PrimitiveResult primitiveRewinddir(int argCount);                 // Named: FileAttributesPlugin rewinddir
    PrimitiveResult primitiveChangeMode(int argCount);               // Named: FileAttributesPlugin changeMode
    PrimitiveResult primitiveChangeOwner(int argCount);              // Named: FileAttributesPlugin changeOwner
    PrimitiveResult primitiveSymlinkChangeOwner(int argCount);       // Named: FileAttributesPlugin symlinkChangeOwner
    PrimitiveResult primitiveFileAttributes(int argCount);           // Named: FileAttributesPlugin file attributes (batch)
    PrimitiveResult primitiveLogicalDrives(int argCount);            // Named: FileAttributesPlugin Windows logical-drive bitmask
    PrimitiveResult primitivePlatToStPath(int argCount);             // Named: FileAttributesPlugin platToStPath
    PrimitiveResult primitiveStToPlatPath(int argCount);             // Named: FileAttributesPlugin stToPlatPath
    PrimitiveResult primitivePathMax(int argCount);                  // Named: FileAttributesPlugin pathMax
    PrimitiveResult primitiveGetenv(int argCount);                    // Named: get environment variable

    // SocketPlugin stubs
    PrimitiveResult primitiveInitializeNetwork(int argCount);         // Named: SocketPlugin
    PrimitiveResult primitiveResolverStatus(int argCount);            // Named: SocketPlugin
    PrimitiveResult primitiveResolverLocalAddress(int argCount);      // Named: SocketPlugin
    PrimitiveResult primitiveResolverHostNameSize(int argCount);      // Named: SocketPlugin
    PrimitiveResult primitiveResolverHostNameResult(int argCount);    // Named: SocketPlugin
    PrimitiveResult primitiveResolverStartNameLookup(int argCount);   // Named: SocketPlugin
    PrimitiveResult primitiveResolverNameLookupResult(int argCount);  // Named: SocketPlugin
    PrimitiveResult primitiveResolverStartAddressLookup(int argCount);
    PrimitiveResult primitiveResolverAddressLookupResult(int argCount);
    PrimitiveResult primitiveResolverError(int argCount);
    PrimitiveResult primitiveResolverAbortLookup(int argCount);       // Named: SocketPlugin

    // UUIDPlugin
    PrimitiveResult primitiveMakeUUID(int argCount);                  // Named: UUIDPlugin

    // SmallFloat primitives (541-559)
    // These are optimized versions of Float primitives for SmallFloat immediates
    // Our Float primitives already handle SmallFloat via extractFloat(), so these delegate
    PrimitiveResult primitiveSmallFloatAdd(int argCount);          // 541
    PrimitiveResult primitiveSmallFloatSubtract(int argCount);     // 542
    PrimitiveResult primitiveSmallFloatLessThan(int argCount);     // 543
    PrimitiveResult primitiveSmallFloatGreaterThan(int argCount);  // 544
    PrimitiveResult primitiveSmallFloatLessOrEqual(int argCount);  // 545
    PrimitiveResult primitiveSmallFloatGreaterOrEqual(int argCount); // 546
    PrimitiveResult primitiveSmallFloatEqual(int argCount);        // 547
    PrimitiveResult primitiveSmallFloatNotEqual(int argCount);     // 548
    PrimitiveResult primitiveSmallFloatMultiply(int argCount);     // 549
    PrimitiveResult primitiveSmallFloatDivide(int argCount);       // 550
    PrimitiveResult primitiveSmallFloatTruncated(int argCount);    // 551
    PrimitiveResult primitiveSmallFloatFractionalPart(int argCount); // 552
    PrimitiveResult primitiveSmallFloatExponent(int argCount);     // 553
    PrimitiveResult primitiveSmallFloatTimesTwoPower(int argCount); // 554
    PrimitiveResult primitiveSmallFloatSquareRoot(int argCount);   // 555
    PrimitiveResult primitiveSmallFloatSine(int argCount);         // 556
    PrimitiveResult primitiveSmallFloatArctan(int argCount);       // 557
    PrimitiveResult primitiveSmallFloatLogN(int argCount);         // 558
    PrimitiveResult primitiveSmallFloatExp(int argCount);          // 559

    // ===== STARTUP SUPPORT =====

    /// Bootstrap startup when active process has nil suspendedContext.
    /// Looks up startup entry point and creates synthetic context.
    bool bootstrapStartup();

    /// Install OSiOSDriver to start the event loop.
    /// Called from step() after the image has had time to initialize.
    void installOSiOSDriver();

    /// Execute pending driver install if scheduled.
    /// Returns true if the install was executed.
    bool executePendingDriverInstall();


    /// Try to reschedule to another runnable process.
    /// Returns true if a process was found and execution continues.
    bool tryReschedule();

    /// Handle forced yield from heartbeat thread (process switching)
    void handleForceYield();

    /// Periodic preemption check - allow other processes to run
    void checkForPreemption();

    /// Mark the current process as terminated (clear suspendedContext)
    void terminateCurrentProcess();

    /// Find a selector symbol by name in global dictionaries.
    /// Returns nil if not found.
    Oop findSelector(const char* name);

    /// Set up interpreter execution state from a Context object.
    bool executeFromContext(Oop context);

    // ===== HELPER METHODS =====

    /// Fetch next bytecode
    inline uint8_t fetchByte() {
        if (__builtin_expect(instructionPointer_ >= bytecodeEnd_, 0))
            return 0x5C;  // returnTop — graceful recovery
        return *instructionPointer_++;
    }

    /// Fetch next 2 bytes as big-endian uint16
    inline uint16_t fetchTwoBytes() {
        uint8_t hi = fetchByte();
        uint8_t lo = fetchByte();
        return (hi << 8) | lo;
    }

    /// Check if value is true/false
    bool isTrue(Oop value) const;
    bool isFalse(Oop value) const;

    /// Get the superclass of a class
    Oop superclassOf(Oop classOop) const;

    /// Get the method dictionary of a class
    Oop methodDictOf(Oop classOop) const;

    /// Look up selector in method dictionary
    Oop lookupInMethodDict(Oop methodDict, Oop selector) const;

    /// Hash for method cache
    size_t cacheHash(Oop selector, Oop classOop) const;

    /// Initialize well-known selectors
    void initializeSelectors();

    // ===== PROCESS SCHEDULING HELPERS =====

    /// Get current active process from scheduler
    Oop getActiveProcess();

    /// Set the active process in scheduler
    void setActiveProcess(Oop process);

    /// Add process to end of a LinkedList
    void addLastLinkToList(Oop process, Oop list);
    void addFirstLinkToList(Oop process, Oop list);
    void putToSleepPreempted(Oop process);
    /// Cog's resume:preemptedYieldingIf:from: -- the ONLY three sites where Cog
    /// displaces the active process (CSSignal / CSResume /
    /// CSExitCriticalSection). Honours the image's preemptionYields flag.
    void putToSleepPreemptedYieldingIf(Oop process);
    bool preemptionYields() const {
        // Cog, setImageHeaderFlagsFrom: (src/ios/cointerp-cpp.c:14317):
        //   preemptionYields := (headerFlags bitAnd: 16) = 0
        // Every stock Pharo image ships flags 0x2, so bit 16 is clear and Cog
        // runs it with preemptionYields TRUE. We hardcoded FALSE.
        if (GET_DEBUG_BOOL(PHARO_PREEMPT_NO_YIELD)) return false;
        return (originalImageHeader_.imageHeaderFlags & 16) == 0;
    }

    /// Remove and return first process from a LinkedList
    Oop removeFirstLinkOfList(Oop list);

    /// Remove specific process from a LinkedList
    bool removeProcessFromList(Oop process, Oop list);

    /// Find and return highest priority runnable process
    Oop wakeHighestPriority();

    /// Find a runnable process at lower priority than the given priority
    Oop wakeLowerPriorityProcess(int currentPriority);

    /// Get process priority safely; returns -1 if corrupted
    int safeProcessPriority(Oop process);

    /// Add process to its priority queue
    void putToSleep(Oop process);

    /// Materialize inline frame stack into context objects
    Oop materializeFrameStack();
    Oop materializeFrameStackImpl();
    /// Lazy outer context (docs/lazy-contexts.md): the current frame's
    /// context for a new block, without walking or copying the frame stack.
    Oop lazyOuterContext();
    /// Bring every live frame's context up to date before image code reads
    /// a Context, if lazyOuterContext left any stub unsynced.
    void syncLazyContexts() {
        if (__builtin_expect(lazyCtxPending_ & 1, 0)) materializeFrameStack();
    }
    bool isContextObject(Oop o) const {
        return o.isObject() && !o.isNil() && contextClassIndex_ != 0 &&
               o.asObjectPtr()->classIndex() == contextClassIndex_;
    }
    // Primitives that read or write raw Context fields: instVarAt:,
    // stackp:, copy, become, pointsTo:, the unwind and context primitives.
    // Not 60-62: Context overrides at:, at:put:, size and their basic
    // forms with 210-212, so a Context reaches 60-62 only through an
    // explicit super send.  A bitmap, because this runs on every
    // primitive call while lazy context stubs exist.
    static constexpr uint64_t kCtxPrimBits[4] = {
        0,                                                          // 0-63
        (1ULL << (72 - 64)) | (1ULL << (73 - 64)) | (1ULL << (74 - 64))
            | (1ULL << (76 - 64)),                                  // 64-127
        (1ULL << (128 - 128)) | (1ULL << (132 - 128)) | (1ULL << (148 - 128))
            | (1ULL << (168 - 128)) | (1ULL << (173 - 128)) | (1ULL << (174 - 128)), // 128-191
        (1ULL << (195 - 192)) | (1ULL << (196 - 192)) | (1ULL << (197 - 192))
            | (1ULL << (210 - 192)) | (1ULL << (211 - 192)) | (1ULL << (212 - 192))
            | (1ULL << (213 - 192)) | (1ULL << (248 - 192)) | (1ULL << (249 - 192)), // 192-255
    };
    static bool primTouchesContextFields(int p) {
        return (unsigned)p < 256 && ((kCtxPrimBits[p >> 6] >> (p & 63)) & 1);
    }
    // With lazyCtxPending_ set: must primitive p, about to run with argc
    // arguments on the stack, see filled-in contexts first?
    bool lazyPrimNeedsSync(int p, int argc) {
        if (__builtin_expect(!primTouchesContextFields(p), 1)) return false;
        return lazyPrimNeedsSyncSlow(p, argc);
    }
    [[gnu::noinline]] bool lazyPrimNeedsSyncSlow(int p, int argc) {
        if (seg_.armed) lazyPrimSegment(p, argc);
        if (!(lazyCtxPending_ & 1)) return false;
        if (p == 72 || p == 128 || p == 248 || p == 249) return true;  // become
        for (int i = 0; i <= argc; i++)
            if (isContextObject(stackValue(i))) return true;
        return false;
    }
    // A Context primitive while a frozen segment is armed: deopt unless it
    // stays above the boundary (195/196 walks that stop before it; reads of
    // ctx(b)'s temps or size).
    void lazyPrimSegment(int p, int argc);
    // A non-local return discards the current frame: mark its context dead
    // (sender and pc nil), as a normal return does.
    void widowUnwoundContext() {
        if (__builtin_expect(currentFrameMaterializedCtx_.isObject()
                && !currentFrameMaterializedCtx_.isNil(), 0))
            widowReturningContext();
    }
    void syncLazyContextsIfContext(Oop o) {
        if (__builtin_expect(lazyCtxPending_, 0) && isContextObject(o)) {
            if (seg_.armed && segTagged(o)) nlrSegmentDeopt();
            if (lazyCtxPending_ & 1) materializeFrameStack();
        }
    }

    /// Context switch to a different process
    void transferTo(Oop newProcess);

public:
    // ===== FFI CALLBACK SUPPORT =====
    // sigsetjmp/siglongjmp mechanism for C-to-Smalltalk callbacks

    /// Enter interpreter from a C callback (called from callbackClosureHandler)
    /// Answers 1 when the callback returned, 2 when it timed out (no return
    /// value written), 0 when the interpreter stopped first.  (Was a C++
    /// exception thrown from the loop below: ~5% of a callback was the
    /// unwinder parsing load commands.)
    int enterInterpreterFromCallback(VMCallbackContext* vmcc);

    /// Drop @a vmcc from the active-callback stack without returning a value.
    /// Only for the path where enterInterpreterFromCallback returns instead of
    /// unwinding — the caller is about to free the context, and leaving it on
    /// the stack would leave a dangling pointer for primitiveReadNextCallback
    /// to hand out. Answers whether it was found.
    bool abandonCallback(VMCallbackContext* vmcc);

    /// TFFI v2: a WORKER thread queued a callback for VM-thread adoption.
    /// Sets the adoption flag and forces the next JIT back edge / periodic
    /// check to run promptly (same wake pattern as the finalization one-shot).
    void requestWorkerCallbackAdoption() {
        pendingXtcbAdoption_.store(true, std::memory_order_release);
        // forceYield_ hastens JIT-resident exits (the ExitYield bails also
        // test pendingXtcbAdoption_, but only fire when the JIT exits).
        // A no-forceYield experiment (2026-07-03) did NOT cure the
        // InLoop(UsingWorker) empty-wake stall, so the leftover-flag
        // hypothesis is out — see deferred.md for the remaining one.
        forceYield_.store(true, std::memory_order_release);
        wakeIdleSleep();
    }
    /// Consumes the queue on the VM thread (defined in Primitives.cpp with
    /// the rest of the callback machinery).
    void adoptPendingWorkerCallbacks();

    /// Cut short prim 230's idle sleep from any thread (worker completion,
    /// forwarded callback, socket signal).  Cheap when nobody is idling.
    void wakeIdleSleep() {
        idleWakePending_.store(true, std::memory_order_release);
        idleWakeCv_.notify_all();
    }

private:
    /// Re-entry point for callbacks (sigsetjmp target in interpret())
    sigjmp_buf reenterInterpreter_;

    /// Stack of active callback contexts (for nested callbacks)
    static constexpr int MaxCallbackDepth = 16;
    VMCallbackContext* callbackContextStack_[MaxCallbackDepth] = {};
    // Parallel flags: has primitiveReadNextCallback already handed this
    // entry to the image?  The image's TFCallbackQueue treats the callback
    // semaphore as a QUEUE (one signal == one item): re-handing a still-
    // executing invocation on a duplicate/early signal spawned duplicate
    // executor processes until livelock (repeat-run wedge, 2026-07-03).
    // Each entry is returned exactly once; extra reads answer nil.
    bool callbackHandedOut_[MaxCallbackDepth] = {};
    int callbackDepth_ = 0;

    /// Set when primitiveQuit fires while a callback is outstanding. The quit
    /// cannot be honoured there: C frames (the caller of the callback, e.g.
    /// qsort) are still live on the stack and must be allowed to unwind first.
    /// interpret() honours it once callbackDepth_ reaches zero.
    bool pendingQuit_ = false;
    /// g_stepNum when pendingQuit_ was first set.  The deferral has to be
    /// BOUNDED: a callback that never unwinds (TFCallbacksTest abandons one by
    /// design) otherwise pins the VM forever with the quit pending — see
    /// defect #26 in docs/vm-compat-bugs.md, 1800 s per sweep per arch.
    uint64_t pendingQuitStep_ = 0;
    /// Bytecodes of grace a deferred quit gives an outstanding callback to
    /// unwind before it is honoured anyway.  2M is roughly a few milliseconds
    /// of real work — long enough for a callback that IS going to return
    /// (qsort's comparator, a progress hook) and nothing at all next to the
    /// 1800 s the unbounded version cost.
    static constexpr uint64_t kQuitGraceSteps = 2000000;

    /// Deferred callback return: set by primitiveCallbackReturn, consumed by
    /// the nested interpret loop in enterInterpreterFromCallback.
    /// primitiveCallbackReturn returns true to Smalltalk so the image can
    /// release mutexes and clean up. The nested loop then detects this,
    /// restores the original process, and siglongjmps back to C.
    VMCallbackContext* pendingCallbackReturn_ = nullptr;

    /// Signal a semaphore directly by external index (synchronous, not via atomic)
    void signalSemaphoreDirectly(int externalIndex);
};

// ===== TEMPLATE IMPLEMENTATIONS =====

inline double g_rootTimeUs[3] = {0, 0, 0};   // PHARO_SCAV_STATS: method cache + code zone, maps, rest
template<typename Visitor>
void Interpreter::forEachRoot(Visitor&& rawVisitor, RootScope scope) {
    // PHARO_WATCH_ROOT_CLASS=<ClassName>: name which ROOT CATEGORY is
    // holding instances of that class alive.  "Why didn't this get
    // collected?" is otherwise unanswerable — you end up bisecting knobs.
    // Each section below sets rootTag_; the wrapper reports every visit
    // to an instance of the watched class, with its category and oop, so
    // one run tells you whether the culprit is the operand stack, a saved
    // frame, a JIT inline cache, the J2J save pool, ... Costs one
    // predictable branch per root visit when unset.
    const char* watchCls = GET_DEBUG_STR(PHARO_WATCH_ROOT_CLASS);
    bool verifyingSkipped = false;   // PHARO_SCAV_TABLE_VERIFY, below
    auto visitor = [&](Oop& o) {
        if (__builtin_expect(verifyingSkipped, 0) && isNewSpaceBits(o.rawBits())) {
            static int nv = 0;
            if (++nv <= 50)
                fprintf(stderr, "[SCAV-TABLE-VERIFY] young oop 0x%llx in %s, flag was clear\n",
                        (unsigned long long)o.rawBits(), rootTag_ ? rootTag_ : "?");
        }
        if (__builtin_expect(watchCls != nullptr, 0)
                && o.isObject() && o.rawBits() > 0x10000
                && memory_.classNameOf(o) == watchCls) {
            fprintf(stderr, "[ROOT-WATCH] %s oop=0x%llx via %s%s%s\n",
                    watchCls, (unsigned long long)o.rawBits(),
                    rootTag_ ? rootTag_ : "?",
                    rootDetail_ ? " " : "", rootDetail_ ? rootDetail_ : "");
        }
        rawVisitor(o);
    };
    rootTag_ = "vm-registers";
    // Pure VM caches (method cache, JIT headers/ICs/count-maps) are
    // WEAK roots: skipped when the fullGC mark visits StrongOnly, so
    // they can't pin otherwise-dead classes/methods.  Dead entries are
    // voided by purgeDeadCacheRoots() before the update pass (All)
    // walks the survivors.
    const bool visitCacheRoots = (scope == RootScope::All || scope == RootScope::Young);
    // PHARO_SCAV_TABLE_VERIFY: walk the tables anyway, and report any young
    // object in a table whose flag said it held none (a writer that does not
    // call noteJitOop).
    const bool tableVerify = GET_DEBUG_BOOL(PHARO_SCAV_TABLE_VERIFY) && scope == RootScope::Young;
    const bool youngOnly = scope == RootScope::Young
        && !GET_DEBUG_BOOL(PHARO_SCAV_WALK_ALL_TABLES) && !tableVerify;

    // Current frame Oops.  Each gets its OWN tag: "vm-registers" covers a
    // dozen unrelated fields, and when one of them is the reason a dead
    // activation is still reachable, the category name is not the answer —
    // the field name is.
#define PHARO_VISIT_REG(field) do { rootTag_ = #field; visitor(field); } while (0)
    PHARO_VISIT_REG(method_);
    PHARO_VISIT_REG(newMethod_);
    PHARO_VISIT_REG(homeMethod_);
    PHARO_VISIT_REG(receiver_);
    PHARO_VISIT_REG(closure_);
    PHARO_VISIT_REG(activeContext_);
    PHARO_VISIT_REG(currentFrameMaterializedCtx_);

    // Pending NLR state (must survive GC during ensure: cleanup)
    PHARO_VISIT_REG(nlrTargetCtx_);
    PHARO_VISIT_REG(nlrEnsureCtx_);
    PHARO_VISIT_REG(nlrHomeMethod_);
    PHARO_VISIT_REG(nlrValue_);
    PHARO_VISIT_REG(lastCannotReturnCtx_);
    PHARO_VISIT_REG(lastCannotReturnProcess_);
#undef PHARO_VISIT_REG
    rootTag_ = "vm-registers";

    rootTag_ = "nlr-saved-states";
    // Per-process saved NLR states (all entries, including process Oops)
    for (int i = 0; i < savedNlrCount_; ++i) {
        visitor(savedNlrStates_[i].process);
        visitor(savedNlrStates_[i].targetCtx);
        visitor(savedNlrStates_[i].ensureCtx);
        visitor(savedNlrStates_[i].homeMethod);
        visitor(savedNlrStates_[i].value);
    }

    // VM state Oops
    visitor(displayForm_);
    visitor(timerSemaphore_);
    visitor(lastKnownTimerSemaphore_);
    visitor(delayRecoverySemaphore_);
    visitor(gcTempOop_);
    visitor(pendingWorldMenuMethod_);
    visitor(pendingWorldMenuReceiver_);
    visitor(pendingMenuActionMorph_);
    visitor(pendingMenuActionMethod_);
    visitor(pendingMenuActionArgs_);
    visitor(pendingDriverInstallMethod_);
    visitor(pendingDriverInstallReceiver_);
    visitor(pendingDriverSetupMethod_);
    visitor(pendingDriverSetupReceiver_);

    // Profiler state (may hold Process/Semaphore/Method Oops while
    // primitiveProfileStart is active).
    visitor(profileSemaphore_);
    visitor(profileSample_);
    visitor(profilePrimitive_);

    rootTag_ = "world-renderer";
    // World renderer roots (menu bar items, dropdown items)
    worldRenderer_.forEachOopRoot(visitor);

    rootTag_ = "operand-stack";
    // Operand stack (only the live portion)
    // stackPointer_ points one past the last live value (post-increment push),
    // so use < not <= to avoid scanning the dead slot at stackPointer_.
    // Two loops on purpose: this is the largest root category (thousands of
    // slots, every GC), so the un-watched path stays exactly the bare visit it
    // was — not even a per-slot store to clear rootDetail_.
    if (__builtin_expect(watchCls == nullptr, 1)) {
        for (Oop* p = stackBase_; p < stackPointer_; ++p) {
            visitor(*p);
        }
        // DIAGNOSTIC (PHARO_SCAV_SCAN_ABOVE_SP=N): also root N slots ABOVE
        // stackPointer_.  A value that is logically live but sits above sp --
        // e.g. args popped by a primitive that then allocates -- is invisible
        // to this scan AND to the post-scavenge dangle check, which walks the
        // same set.  If a use-after-collect vanishes with this set, the missed
        // holder is exactly that.  Only slots that pass isValidPointer are
        // visited, so garbage above sp is never handed to the collector.
        // NOT A FIX: it conservatively pins dead slots and can retain garbage.
        if (int aboveN = GET_DEBUG_INT(PHARO_SCAV_SCAN_ABOVE_SP)) {
            Oop* hi = stackPointer_ + aboveN;
            Oop* end = stack_.data() + stack_.size();
            if (hi > end) hi = end;
            for (Oop* p = stackPointer_; p < hi; ++p) {
                if (p->isObject() && p->rawBits() > 0x10000
                        && memory_.isValidPointer(*p)) {
                    visitor(*p);
                }
            }
        }
    } else {
        char slotDetail[192];
        for (Oop* p = stackBase_; p < stackPointer_; ++p) {
            // Name the owning activation for a watched-class hit: "via
            // operand-stack" alone leaves thousands of candidate slots.
            if (p->isObject() && p->rawBits() > 0x10000
                    && memory_.classNameOf(*p) == watchCls) {
                describeOperandSlot(p, slotDetail, sizeof slotDetail);
                rootDetail_ = slotDetail;
            } else {
                rootDetail_ = nullptr;
            }
            visitor(*p);
        }
        rootDetail_ = nullptr;
    }

    rootTag_ = "saved-frames";
    // Saved frames
    for (size_t i = 0; i < frameDepth_; ++i) {
        SavedFrame& frame = savedFrames_[i];
        visitor(frame.savedMethod);
        visitor(frame.savedReceiver);
        // Under the lazy scheme (trim steps 7-8) native pushes leave these
        // stale; fp[0] (the stack scan) and activeContext_ are the truth.
#if PHARO_JIT_ENABLED
        if (!jit::g_mcfLazyCloAct)
#endif
        {
            visitor(frame.savedClosureRaw);
            visitor(frame.savedActiveContextRaw);
        }
        visitor(frame.materializedContext);
    }
    // A frozen NLR segment: its records (raw fields fixed at the freeze)
    // and the stack words of the frozen frames.
    if (seg_.armed || seg_.deopting || seg_.freezing) {
        rootTag_ = "nlr-segment";
        for (SavedFrame& frame : seg_.recs) {
            visitor(frame.savedMethod);
            visitor(frame.savedReceiver);
            visitor(frame.savedClosureRaw);
            visitor(frame.savedActiveContextRaw);
            visitor(frame.materializedContext);
        }
        for (Oop& w : seg_.stack) visitor(w);
        for (Oop& c : seg_.marked) visitor(c);
        for (Oop& c : seg_.markedSender) visitor(c);
        visitor(seg_.boundaryCtx);
        visitor(seg_.baseActiveCtx);
        visitor(seg_.process);
    }
    if (seg_.deopting) {
        rootTag_ = "nlr-segment-deopt";
        for (SavedFrame& frame : seg_.protoRecs) {
            visitor(frame.savedMethod);
            visitor(frame.savedReceiver);
            visitor(frame.savedClosureRaw);
            visitor(frame.savedActiveContextRaw);
            visitor(frame.materializedContext);
        }
        for (Oop& w : seg_.protoStack) visitor(w);
        for (Oop& w : seg_.protoRegs) visitor(w);
    }

    const bool rootTimed = GET_DEBUG_BOOL(PHARO_SCAV_STATS);
    auto rootNow = [] { return std::chrono::steady_clock::now(); };
    auto rtA = rootTimed ? rootNow() : std::chrono::steady_clock::time_point{};
    rootTag_ = "process-depth";
    if (visitCacheRoots) {
        for (size_t i = 0; i < depthListCount_; ) {
            ProcessDepth& pd = processDepth_[depthList_[i]];
            if (pd.procBits == 0) {
                pd.listed = false;
                depthList_[i] = depthList_[--depthListCount_];
                continue;
            }
            visitor(*reinterpret_cast<Oop*>(&pd.procBits));
            i++;
        }
    }
    rootTag_ = "method-cache";
    // Method cache (weak cache root — see visitCacheRoots above)
    verifyingSkipped = tableVerify && !g_mcacheMayHoldYoung;
    if (visitCacheRoots && (!youngOnly || g_mcacheMayHoldYoung)) {
        for (auto& entry : methodCache_) {
            visitor(entry.selector);
            visitor(entry.classOop);
            visitor(entry.method);
        }
    }


    rootTag_ = "jit-code-zone";
    // JIT code zone: compiledMethodOop + selectorOop in each JITMethod header,
    // AND method Oops + selector Oops in inline cache entries.
    // These must be GC roots so (a) referenced objects aren't collected
    // and (b) Oops are updated in-place when compaction moves objects.
    // This keeps IC entries valid across GC, avoiding a full IC flush.
#if PHARO_JIT_ENABLED
    if (jitRuntime_.isInitialized()) {
      // JIT caches (method headers, ICs, count/failed maps) are weak
      // cache roots — skipped under StrongOnly (fullGC mark), voided by
      // purgeDeadCacheRoots(), survivors updated by the All pass.
      verifyingSkipped = tableVerify && !g_jitMayHoldYoung;
      if (visitCacheRoots && (!youngOnly || g_jitMayHoldYoung)) {
        // Ensure the whole code zone is writable before updating Oop fields.
        // updatePointersAfterCompact rewrites method header and IC Oops in
        // place; if the zone is left executable after a JIT call path that
        // didn't flip it back, the store here crashes with SIGSEGV inside
        // fullGC. See docs/deferred.md A1.
        jit::makeWritable(jitRuntime_.codeZone().rawStart(),
                          jitRuntime_.codeZone().totalBytes());
        jit::JITMethod* m = jitRuntime_.codeZone().firstMethod();
        while (m) {
            if (m->compiledMethodOop != 0) {
                Oop& methodOop = *reinterpret_cast<Oop*>(&m->compiledMethodOop);
                visitor(methodOop);
                // Refresh the bcStart cache from the (possibly moved) oop.
                // The xmethod inline-J2J emit loads state.ip from
                // JITMethod::bcStartCache (AsmjitT1 callee-setup + push
                // paths); the cache was set once at compile time, so a
                // scavenge/compaction that moves the CompiledMethod (e.g.
                // a fresh eden DoIt) left it pointing at the OLD address
                // — materialized frames then resumed interpreting garbage
                // bytes.  Recompute is idempotent (mark phases leave the
                // oop unchanged) and the zone is writable here (above).
                m->bcStartCache = m->compiledMethodOop
                    + (2 + (m->methodHeader & 0x7FFF)) * 8;
                // FSR M0: literalsCache tracks compiledMethodOop the same
                // way (= oop + 16; see JITMethod::refreshLiteralsCache).
                m->refreshLiteralsCache();
            }
            if (m->selectorOop != 0) {
                Oop& selOop = *reinterpret_cast<Oop*>(&m->selectorOop);
                visitor(selOop);
            }
            // Visit IC entries. Layout from JITMethod.hpp IC_BYTES_PER_SITE:
            //   [key, method, extra] * IC_ENTRIES_PER_SITE + selectorBits
            //   key = classIndex (stable, not an Oop)
            //   method = CompiledMethod Oop (needs GC update)
            //   extra = flags + slot/address (not an Oop)
            //   selectorBits = Symbol Oop (needs GC update)
            // `numICEntries` is the SITE count (yes, misnamed), sized as
            // numSites * IC_BYTES_PER_SITE in the code zone.
            if (m->numICEntries > 0 && m->icBuffer) {
                // 2026-05-03: IC zone moved out of MAP_JIT to heap-side
                // `m->icBuffer` (calloc'd by CodeZone::allocate).  The
                // previous code computed icStart as
                // `m->codeStart() + m->codeSize - numICEntries*IC_BYTES_PER_SITE`
                // — that formula matched the OLD in-codezone IC layout
                // but now reads stray bytes from the machine-code tail,
                // not the IC.  Worse, GC writes (visitor updates oop
                // bits in place) corrupted the selBitsArray that lives
                // at the end of the JIT method's payload, producing
                // bogus sendSel reads at chain-loop ExitSend dispatch
                // (the f138 #linkTo:-instead-of-#push bug, root-caused
                // 2026-05-13).
                uint8_t* icStart = reinterpret_cast<uint8_t*>(m->icBuffer);
                for (uint32_t i = 0; i < m->numICEntries; i++) {
                    uint64_t* slots = reinterpret_cast<uint64_t*>(
                        icStart + i * jit::IC_BYTES_PER_SITE);
                    for (uint32_t e = 0; e < jit::IC_ENTRIES_PER_SITE; e++) {
                        uint64_t& methodBits = slots[e * 3 + 1];
                        if (methodBits != 0) {
                            Oop& mOop = *reinterpret_cast<Oop*>(&methodBits);
                            visitor(mOop);
                        }
                    }
                    uint64_t& selBits = slots[jit::IC_SELBITS_SLOT];
                    if (selBits != 0) {
                        Oop& sOop = *reinterpret_cast<Oop*>(&selBits);
                        visitor(sOop);
                    }
                }
                // Task #41: side-channel selBits array.  Each u64 is a
                // selector Oop that needs GC update so the megacache miss
                // path sees live pointers after compaction.
                uint64_t* sba = m->selBitsArray();
                if (sba) {
                    for (uint32_t i = 0; i < m->numICEntries; i++) {
                        if (sba[i] != 0) {
                            Oop& sOop = *reinterpret_cast<Oop*>(&sba[i]);
                            visitor(sOop);
                        }
                    }
                }
            }
            m = m->nextInZone;
        }

        if (rootTimed) {
            auto rtB = rootNow();
            g_rootTimeUs[0] += std::chrono::duration<double, std::micro>(rtB - rtA).count();
            rtA = rtB;
        }
        rootTag_ = "jit-count-map";
        // Count map: keys are CompiledMethod Oop bits (needs GC update).
        // Preserving counts across GC lets methods accumulate toward the
        // compile threshold instead of resetting to zero every GC.
        for (size_t i = 0; i < jit::CountMapSize; i++) {
            auto& entry = jitRuntime_.countMapEntry(i);
            if (entry.key != 0) {
                Oop& keyOop = *reinterpret_cast<Oop*>(&entry.key);
                visitor(keyOop);
            }
        }

        // Initial-compile-failed negative cache: same treatment as the
        // count map (keys are CompiledMethod/Block oop bits; updated here,
        // rehashed in recoverAfterGC).  Persisting entries across GC is
        // what stops the per-GC asmjit-pipeline retry thrash on
        // un-compilable methods (1.4M+ failed attempts per SUnit batch
        // before 2026-06-10).
        for (size_t i = 0; i < jit::JITRuntime::FailedMapSize; i++) {
            uint64_t& key = jitRuntime_.initialCompileFailedKey(i);
            if (key != 0) {
                Oop& keyOop = *reinterpret_cast<Oop*>(&key);
                visitor(keyOop);
            }
        }

        rootTag_ = "jit-compile-queues";
        // Pending-compile queues: raw CompiledMethod oop bits that sit
        // here ACROSS a safe point, so a GC in between moves the methods
        // and every entry goes stale.  Nothing walked them until
        // 2026-08-22 -- see the declaration comment in JITRuntime.hpp for
        // the x86_64 test_relaunch SIGSEGV that finally named it.  Same
        // weak-root treatment as the two maps above: updated here,
        // zeroed by purgeDeadCacheRoots when the method is dead.
        for (size_t i = 0, n = jitRuntime_.initialCompileQueueCount(); i < n; i++) {
            uint64_t& key = jitRuntime_.initialCompileQueueSlot(i);
            if (key != 0) visitor(*reinterpret_cast<Oop*>(&key));
        }
        for (size_t i = 0, n = jitRuntime_.recompileQueueCount(); i < n; i++) {
            uint64_t& key = jitRuntime_.recompileQueueSlot(i);
            if (key != 0) visitor(*reinterpret_cast<Oop*>(&key));
        }
        for (size_t i = 0, n = jitRuntime_.initialCompileDrainingCount(); i < n; i++) {
            uint64_t& key = jitRuntime_.initialCompileDrainingSlot(i);
            if (key != 0) visitor(*reinterpret_cast<Oop*>(&key));
        }
      }  // visitCacheRoots (JIT weak cache roots)

        // Shadow-slot detector (PHARO_SHADOW_SLOTS): entry obj keys and
        // tracked values are oops — GC must update them or every moved
        // object would false-positive on its next verified read.
        // Positions rehash in afterGC.
        if (GET_DEBUG_BOOL(PHARO_SHADOW_SLOTS)) {
            for (size_t i = 0; i < kShadowSize; i++) {
                ShadowEntry& e = g_shadowSlots[i];
                if (e.obj == 0) continue;
                visitor(*reinterpret_cast<Oop*>(&e.obj));
                // Values can be immediates — visitor implementations
                // skip non-objects themselves.
                visitor(*reinterpret_cast<Oop*>(&e.value));
            }
        }

        // Tier 2 map: keys are CompiledMethod Oop bits (needs GC update).
        // Weak cache root like the count map.
        if (visitCacheRoots && (!youngOnly || g_jitMayHoldYoung)) {
            for (size_t i = 0; i < jit::JITRuntime::Tier2MapSize; i++) {
                auto& entry = jitRuntime_.tier2Entry(i);
                if (entry.key != 0) {
                    Oop& keyOop = *reinterpret_cast<Oop*>(&entry.key);
                    visitor(keyOop);
                }
            }
        }
    }

    if (rootTimed) {
        g_rootTimeUs[1] += std::chrono::duration<double, std::micro>(rootNow() - rtA).count();
        rtA = rootNow();
    }
    verifyingSkipped = false;
    rootTag_ = "jit-state";
    // Live JITState: its Oop fields aren't reachable any other way while
    // JIT code is on the C stack. Without this, GC compaction would move
    // state.receiver/method/cachedTarget out from under the JIT, leaving
    // stale pointers that crash on next dereference.
    // Walk the WHOLE JITState chain (2026-07-05): parked OUTER states
    // (nested tryJITActivation behind interpreter re-entries) hold live
    // method/receiver oops too — leaving them unvisited let a scavenge
    // move their CompiledMethod while state.method stayed stale and
    // ip/literals dangled into recycled eden (the cold-context
    // simulation-family corpse cascade).
    for (jit::JITState* jitSt = currentJITState_; jitSt;
         jitSt = jitSt->prevState) {
        // FSR M4: re-derive the (possibly stale) method/literals mirrors
        // from state.jitMethod before visiting — otherwise the visitor
        // pins/updates a DEAD method oop while the live one moves.
        // Idempotent; jitMethod is published at every helper-call/exit.
        jit::fsrLazyRefresh(*jitSt);
        visitor(jitSt->receiver);
        visitor(jitSt->method);
        visitor(jitSt->returnValue);
        visitor(jitSt->cachedTarget);
        mcfDeriveClosure(*jitSt);   // trim step 8: the field is derived
        visitor(jitSt->closure);
        // trueOop/falseOop are visited via specialObjects_ already.

        // J2J pool: pending save structs hold caller-side Oops (receiver)
        // that the GC must update.  Without this scan, xmethod-pushed
        // saves accumulate stale receiver refs across GC; pop later
        // restores a stale oop, leading to nil-receiver DNUs.  Root-
        // caused 2026-05-19 (deferred A6 iter N+15): the sharp 32K
        // xmethod corruption threshold corresponded to the cumulative
        // GC frequency × bench's xmethod fire rate.
        // JSV_CLOSURE (2026-06-13): only the resume-internal (asmjit)
        // push writes the closure slot, and only when its FULL predicate
        // holds — the PHARO_RESUME_J2J chain-loop is a SEPARATE pusher
        // that leaves .closure uninitialized, so the walk gate must match
        // resumeInternalJ2J EXACTLY (esp. !resumeJ2J), not just the knob,
        // or GC visits garbage Oops in the rj2j slice (adversarial review
        // 2026-06-13).  Hoisted: one read per GC.
#if PHARO_J2J_SAVE_V2
        const bool walkClosure =
            ::pharo::resumeInternalJ2JEnabled()
            && g_debug.useAsmjitT1
            && !GET_DEBUG_BOOL(PHARO_RESUME_J2J)
            && !GET_DEBUG_BOOL(PHARO_T1_FSR_NODEPTH);
#endif
        // NB: visits the FULL reservation [0, j2jPoolCursor_).  A 2026-07-03
        // experiment bounding this by the in-JIT save cursor (to unpin stale
        // receivers in vacated slots) REGRESSED the TFFI callback suites —
        // during cross-thread callback adoption the innermost JITState's
        // cursor does NOT cover saves of suspended outer chains, so live
        // receivers were collected.  The stale-slot pin this conservatism
        // causes is a one-chain-lifetime cosmetic (see deferred.md,
        // WeakAnnouncer cold-iteration note).
        rootTag_ = "j2j-save-pool";
        for (int i = 0; i < j2jPoolCursor_; i++) {
            visitor(j2jPool_[i].receiver);
#if PHARO_J2J_SAVE_V2
            if (walkClosure) visitor(j2jPool_[i].closure);
#endif
        }

        // Session H: BV-inline closure side-stack must be walked so
        // saved closure Oops survive a GC that fires inside the
        // BV-inlined block's body (e.g., on an allocating send).
        rootTag_ = "bv-closure-stack";
        for (int i = 0; i < bvClosureSaveDepth_; i++) {
            visitor(bvClosureSaveStack_[i]);
        }

        // jit-may22a B1 Sub-step 5: Sista inline-self save pool also
        // holds caller-side receivers across recursive calls.  Live
        // save-stack lives in stack-local memory of tryJITActivation
        // — reachable via currentJITState_'s sistaSaveCursor.
        // Per-STATE pool: each chain entry owns a stack-local pool in its
        // tryJITActivation frame (part of the 2026-07-05 chain fix —
        // parked outer states' pools were unvisited too).
        rootTag_ = "sista-save-pool";
        if (jitSt->sistaSaveCursor && jitSt->sistaSaveLimit) {
            // The pool extends from base to sistaSaveCursor (one past
            // last live entry).  We don't have the base pointer
            // directly, but sistaSaveLimit - 256*56 gives it.
            jit::SistaSave* poolEnd = reinterpret_cast<jit::SistaSave*>(
                jitSt->sistaSaveLimit);
            jit::SistaSave* poolBase = poolEnd - jit::MaxSistaSavePoolSize;
            jit::SistaSave* poolTop = reinterpret_cast<jit::SistaSave*>(
                jitSt->sistaSaveCursor);
            for (jit::SistaSave* s = poolBase; s < poolTop; s++) {
                visitor(s->receiver);
            }
        }
        // sp/tempBase/literals are recomputed in afterGC from updated method.
    }
#endif

    // Well-known selectors
    visitor(selectors_.doesNotUnderstand);
    visitor(selectors_.cannotInterpret);
    visitor(cannotInterpretClass_);        // set by a lookup, used by the send that follows
    visitor(selectors_.mustBeBoolean);
    visitor(selectors_.cannotReturn);
    visitor(selectors_.aboutToReturn);
    visitor(selectors_.returnThrough);
    visitor(selectors_.resumeThrough);
    for (Oop& m : stockUnwindMethods_) visitor(m);
    visitor(selectors_.add);
    visitor(selectors_.subtract);
    visitor(selectors_.lessThan);
    visitor(selectors_.greaterThan);
    visitor(selectors_.lessEqual);
    visitor(selectors_.greaterEqual);
    visitor(selectors_.equal);
    visitor(selectors_.notEqual);
    visitor(selectors_.multiply);
    visitor(selectors_.divide);

#if PHARO_JIT_ENABLED
    // Restore MAP_JIT to executable for this thread.  Apple Silicon
    // `pthread_jit_write_protect_np` is a per-thread toggle that affects
    // every MAP_JIT page; leaving it writable here means JIT entry after
    // GC faults with SIGBUS (fault_addr == PC in code zone).  The earlier
    // `makeWritable` in this function must be balanced.
    if (jitRuntime_.isInitialized()) {
        jit::makeExecutable(jitRuntime_.codeZone().rawStart(),
                            jitRuntime_.codeZone().totalBytes());
    }
#endif
}

} // namespace pharo

#endif // PHARO_INTERPRETER_HPP
