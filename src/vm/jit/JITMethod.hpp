/*
 * JITMethod.hpp - JIT-compiled method representation
 *
 * Copyright (c) 2026 Aaron Wohl. Licensed under the MIT License.
 *
 * Defines the in-memory layout of JIT-compiled methods in the code zone.
 * Each JITMethod is a fixed header followed by variable-length machine code.
 *
 * LAYOUT IN CODE ZONE:
 *
 *     +---------------------------+  <-- JITMethod* (aligned to MethodAlignment)
 *     | JITMethod header (64 B)   |
 *     +---------------------------+  <-- codeStart()
 *     | Machine code              |
 *     | ...                       |
 *     +---------------------------+
 *     | Inline cache entries      |  (appended after code, each is an ICEntry)
 *     | ...                       |
 *     +---------------------------+  <-- codeStart() + totalSize_
 *
 * STATE MACHINE:
 *
 *     Interpreted ──(compile threshold)──> Compiled
 *     Compiled ──(invalidation)──> Invalidated ──(GC reclaim)──> (freed)
 *     Compiled ──(recompile/optimize)──> Compiled (new version)
 *
 * INLINE CACHE ENTRIES:
 *
 * Each send site in the compiled code has a corresponding ICEntry. The
 * machine code stencil references the ICEntry by offset. On a cache miss,
 * the runtime patches the ICEntry (monomorphic) or extends it to a PIC.
 */

#ifndef PHARO_JIT_METHOD_HPP
#define PHARO_JIT_METHOD_HPP

#include "JITConfig.hpp"
#include "../Oop.hpp"
#include <cstdint>
#include <cstring>
#include <vector>
#include "../DebugVars.hpp"
#include <cstddef>
#include <atomic>
#include <new>

#if PHARO_JIT_ENABLED

namespace pharo {
namespace jit {

// ===== METHOD STATE =====

enum class MethodState : uint8_t {
    Interpreted = 0,   // Not yet compiled; executing via interpreter
    Compiled    = 1,   // Machine code is valid and executable
    Invalidated = 2,   // Machine code exists but must not be entered
                       // (e.g., class hierarchy changed, become:, GC moved things)
};

// ===== INLINE CACHE ENTRY =====
//
// Each message send site has one ICEntry in the compiled method.
// Monomorphic: single (class, target) pair checked inline.
// Polymorphic: up to MaxPICEntries (class, target) pairs.
// Megamorphic: falls back to the global method cache.

struct ICEntry {
    enum class Kind : uint8_t {
        Empty       = 0,  // Not yet seen a send (will miss immediately)
        Monomorphic = 1,  // Single cached class
        Polymorphic = 2,  // Multiple cached classes (closed PIC)
        Megamorphic = 3,  // Too many classes, use global cache
    };

    struct CacheSlot {
        uint64_t classOop;   // Raw bits of the receiver class Oop
        uint64_t targetAddr; // Address of compiled target, or Oop of method
    };

    Kind     kind;
    uint8_t  numEntries;            // Number of valid entries (0-MaxPICEntries)
    uint16_t bytecodeOffset;        // Offset in source bytecodes (for deopt)
    uint32_t codeOffset;            // Offset from method codeStart() to this send's patch point
    CacheSlot slots[MaxPICEntries]; // Cache entries

    void reset() {
        kind = Kind::Empty;
        numEntries = 0;
        for (size_t i = 0; i < MaxPICEntries; i++) {
            slots[i].classOop = 0;
            slots[i].targetAddr = 0;
        }
    }
};

// ===== INLINE CACHE LAYOUT (shared between compiler, runtime, stencils, GC) =====
//
// Each IC site has IC_ENTRIES_PER_SITE entries laid out as:
//   [key0, method0, extra0, key1, method1, extra1, ..., selectorBits, hitCount]
// keys are classIndex (or tagged immediate marker, not an Oop).
// methods are CompiledMethod Oop (needs GC update).
// extras are flags + slot/address (not an Oop).
// selectorBits is the site's selector Symbol Oop (needs GC update),
// lives at slot IC_SELBITS_SLOT (immediately after all entries).
// hitCount is a per-site warm counter — incremented on each IC hit; when it
// crosses the recompile threshold the site's owner method is queued for
// recompile.  Lives at slot IC_HITCOUNT_SLOT (after selectorBits).  Added
// 2026-05-02 PM as the foundation for cross-path warm-IC detection (see
// docs/jit-multiweek-work.md item #2).
//
// These constants MUST match the stencil source (stencils.cpp) —
// changing them requires regenerating stencils via extract_stencils.py.
// Stencils only access icData[0..18] (the existing layout); the new
// hitCount slot at offset 152 is invisible to them in this initial
// step — counter increments will be wired in in a subsequent commit.
static constexpr uint32_t IC_ENTRIES_PER_SITE = 6;
static constexpr uint32_t IC_BYTES_PER_ENTRY  = 24;  // key(8) + method(8) + extra(8)
static constexpr uint32_t IC_BYTES_PER_SITE   =
    IC_ENTRIES_PER_SITE * IC_BYTES_PER_ENTRY + 16;   // +8 selectorBits, +8 hitCount
static constexpr uint32_t IC_SELBITS_SLOT     =
    IC_ENTRIES_PER_SITE * 3;                         // slot index of selectorBits
static constexpr uint32_t IC_HITCOUNT_SLOT    =
    IC_SELBITS_SLOT + 1;                             // slot index of hitCount

// IC extras primKind (bits 52:48) for prim 111 #class — the B6 inline
// snippet (classTable[classIndex] load, callee-less).  Shared by the
// inlinePrimKind writer, the upgradeICToJ2J classifier, and the T1
// dispatch compares (was a bare 24 at several sites).
static constexpr uint8_t kPrimKindClass = 24;

// ===== JIT METHOD STATS (side-table) =====
//
// Frequently-mutated per-method counters that USED to live inside JITMethod
// (in MAP_JIT) but were moved to a heap-allocated side-table on
// 2026-04-26 so the W^X discipline can move to default-X without
// per-write APRR flips.  Allocated once per JITMethod by CodeZone::
// allocate, freed by CodeZone::freeMethod.  Lives in regular heap
// (always writable) — no W^X management needed.
struct JITMethodStats {
    uint32_t executionCount;     // Incremented on each entry (for hot method detection)
    uint32_t lastUsedEpoch;      // Updated on entry; compared against global epoch for LRU
    uint8_t  j2jDepthLimit;      // Per-method stencil J2J depth limit (default 2, max 8)
    uint8_t  j2jCleanRuns;       // Consecutive no-bail stencil re-entries (promotes at 8)
    uint8_t  lateSpecCount;      // Specialization-bearing IC bits added since last recompile.
                                 // upgradeICToJ2J bumps this on a tier=2 caller method when
                                 // a previously-empty slot fills with classification bits;
                                 // when it crosses kLateSpecRecompileThreshold the method
                                 // is queued for a one-shot re-recompile so
                                 // applyICSpecialization can pick up the new bits.
    uint8_t  flags;              // bit 0 = LATE_SPEC_RECOMPILED_ONCE (one-shot cap)
                                 // bit 1 = RECOMPILE_FAILED (don't retry recompile)
};
static_assert(sizeof(JITMethodStats) == 12, "JITMethodStats layout");

// Threshold for late-spec re-recompile.  Weight scheme in upgradeICToJ2J:
//   +2 per high-value bit (BLOCK_VALUE_BIT / multi-slot / returnsLiteral)
//   +1 per plain J2J_ENTRY_BIT classification
// A single 2-arg block-value classification (sort's mergeFirst case) is enough
// to trip the threshold; plain J2J fills need ≥2 to avoid noise.
static constexpr uint8_t kLateSpecRecompileThreshold = 2;
static constexpr uint8_t kLateSpecRecompiledOnce     = 0x01;
// bit 1: the profile-guided recompile (compile() with `old` for IC data) bailed.
// Set when recompile() returns null so tryExecute's recompile trigger doesn't
// re-attempt the full asmjit pipeline on every subsequent activation — a method
// whose initial T1 compile succeeded but whose profile-guided recompile bails
// would otherwise re-run compile() (early-bail → compilationsFailed_++) forever
// (~5000/sec asmjit thrash on reflective/Fuel workloads).
static constexpr uint8_t kRecompileFailed            = 0x02;
// bit 2: this JITMethod has been REPLACED by a newer compile of the same
// CompiledMethod (recompile() succeeded).  Its code stays mapped and
// executable -- other methods' ICs may still hold a J2J entry address into
// it, and it may be live on the stack -- but it must no longer own the
// MethodMap entry for its oop.
//
// Without this, rebuildMethodMap() (run after every GC) re-inserts EVERY
// Compiled method keyed by compiledMethodOop, so the superseded tier-1
// version and its tier-2 replacement collide.  MethodMap::insert updates
// in place, and the zone list is ordered by ADDRESS, so the winner is
// whichever version sits higher in memory.  While the zone still
// bump-allocates that is always the new one (benign); once eviction starts
// filling the free list, a replacement can land BELOW the method it
// replaced and the stale tier-1 version silently reclaims the map entry,
// undoing the recompile at every subsequent GC.
//
// Latent until 2026-08-22: the free list is only reached after bump is
// exhausted, and nothing filled it until eviction was wired up.
static constexpr uint8_t kSuperseded                 = 0x04;

// ===== PMS SEND-SITE PATCH MAP RECORD =====
//
// Patched-monomorphic-send bookkeeping (docs/patched-ic-design.md §9).
// One record per IC site, in-zone after selBitsArray.  All other
// per-site link state is derived (heap IC slot 0 + decoding the patched
// words) — this record is the only second artifact, and it is
// write-once at compile except `flags`.
struct SendSitePatch {
    uint32_t keyMovzOffset;    // code offset of W0 (key movz); W1=+4, cmp=+8,
                               // b.ne=+12, W2=+16.  0 = site not patchable
                               // (emit fell back to the legacy shape)
    uint32_t tailOffset;       // T: start of the linked-J2J tail (W3=+0,
                               // W4=+4, W5=+8).  0 = no tail emitted
    uint32_t tailBranchOffset; // W6: the terminal direct `b` (varies with
                               // the nil-fill shape)
    uint32_t flags;            // bit 0 = linked (link truth readable
                               // without disassembly); bit 1 = machine-
                               // code-frames shape (W2 at tailBranchOffset
                               // -> callee's call entry; no tail); bits 8-11
                               // = the site's nArgs (MCF shape); bits 16-19
                               // = link attempts from exits (MCF shape)
};
static_assert(sizeof(SendSitePatch) == 16, "SendSitePatch layout");

// ===== JIT METHOD HEADER =====
//
// Lives at the start of each compiled method's allocation in the code zone.
// Immediately followed by the machine code bytes.

// Bumped whenever the answer of MethodMap::lookup can change for some method
// (insert, remove, clear, invalidate) and whenever the mega cache loses or
// rewrites entries.  Interpreter::sendSelector stamps each method-cache entry
// with it after filling the mega cache, and skips the refill (a method-map
// probe plus a 2 MB-table write per send, ~7% of a send-bound run) while the
// stamp still matches.
inline uint32_t g_jitStateEpoch = 1;

// Machine-code frames (docs/mc-frames-design.md, INV-3): bumped whenever
// code that a SavedFrame.mcReturn memo can point into may stop being the
// right code -- invalidate, map removal, cache flush, recompile, eviction.
// Not on insert: new code does not make old memos wrong.
inline uint32_t g_mcCodeEpoch = 1;

// Machine-code frames, phase 2: direct-mapped cache "CompiledMethod oop ->
// JITMethod" that T1 code probes at an inline-cache hit to call a compiled
// callee without leaving machine code, or to run a primitive that only
// touches the stack (prim != 0).  Filled only by mcfActivate, only for
// old-space methods T1 can call natively.  Cleared whenever code may change
// (mcfCodeChanged) and whenever objects move (rebuildMethodMap), so T1 code
// can trust every hit without an epoch check.
struct McfCallEntry {
    uint64_t methodBits;   // key (0 = empty)
    struct JITMethod* jm;
    // Packed (mcfPackBcInfo): bits 0-23 bytecodeEnd - method (for
    // SavedFrame.savedBytecodeEnd), bits 24-47 bytecode start - method,
    // bits 48-55 the callee's temp count.  The call stub reads them here,
    // in the entry the caller just probed, not from the JITMethod header
    // in the code zone (two cold data lines per call).
    uint64_t bcEndOff;
    uint64_t prim;         // != 0: call this primitive (pharo_mcf_prim); jm is null
};
static_assert(sizeof(McfCallEntry) == 32, "T1 indexes McfCallEntry with lsl #5");
constexpr size_t kMcfCallCacheSize = 16384;  // T1 masks with kMcfCallCacheSize - 2
inline McfCallEntry* g_mcfCallCache = nullptr;
// pharo_mcf_extsend answers, besides a call-cache entry or nullptr: the
// send is done (result on the stack, sp in the state), or a primitive
// switched process / pushed a frame (exit with ExitDeopt).
#define kMcfExtDone  (reinterpret_cast<void*>(uintptr_t(1)))
#define kMcfExtDeopt (reinterpret_cast<void*>(uintptr_t(2)))
// Two-way set associative: a method's set is entries 2k and 2k+1, k from
// its oop.  Direct-mapped, pairs that call each other (at:ifPresent: and
// findElementOrNil:) evicted each other at every call, and every call
// left machine code (lexicon, 2026-10-14).
inline McfCallEntry* mcfCallSet(uint64_t bits) {
    return &g_mcfCallCache[(bits >> 3) & (kMcfCallCacheSize - 2)];
}
inline McfCallEntry* mcfCallFind(uint64_t bits) {
    if (!g_mcfCallCache) return nullptr;
    McfCallEntry* s = mcfCallSet(bits);
    if (s[0].methodBits == bits) return &s[0];
    if (s[1].methodBits == bits) return &s[1];
    return nullptr;
}
// Entry to fill for `bits`: its own entry, else an empty one, else the
// most recent goes first and the other entry is dropped.
inline McfCallEntry* mcfCallSlotForCall(uint64_t bits) {
    McfCallEntry* s = mcfCallSet(bits);
    if (s[0].methodBits == bits) return &s[0];
    if (s[1].methodBits == bits) return &s[1];
    if (!s[0].methodBits) return &s[0];
    if (!s[1].methodBits) return &s[1];
    s[1] = s[0];
    return &s[0];
}
// Entry to fill for a primitive target, which never displaces a native-call
// entry (jm != nullptr); nullptr when both entries are native calls or the
// method already has an entry.
inline McfCallEntry* mcfCallSlotForPrim(uint64_t bits) {
    McfCallEntry* s = mcfCallSet(bits);
    if (s[0].methodBits == bits || s[1].methodBits == bits) return nullptr;
    if (!s[0].methodBits) return &s[0];
    if (!s[1].methodBits) return &s[1];
    if (!s[1].jm) return &s[1];
    if (!s[0].jm) return &s[0];
    return nullptr;
}
// A scavenge moved every young method and CompiledBlock: drop the entries
// keyed by their old addresses (inline caches are GC roots and now hold
// the new oops, so the next call misses and refills the entry).
inline void mcfPurgeCallCacheRange(uint64_t lo, uint64_t hi) {
    if (!g_mcfCallCache) return;
    for (size_t i = 0; i < kMcfCallCacheSize; i++) {
        McfCallEntry& e = g_mcfCallCache[i];
        if (e.methodBits >= lo && e.methodBits < hi) e = McfCallEntry{};
    }
}
// The perform: cache: (selector, receiver class key | argument count << 32)
// -> the performed method and its call-cache entry, filled by
// mcfPerformTarget, probed by T1's perform: site before it calls C.  Only
// old selectors and methods go in (a scavenge cannot reuse their
// addresses); the entry's methodBits is checked at each hit.
struct McfPerformEntry {
    uint64_t selector;
    uint64_t key;
    uint64_t method;
    McfCallEntry* entry;
};
static_assert(sizeof(McfPerformEntry) == 32, "T1 indexes McfPerformEntry with lsl #5");
constexpr size_t kMcfPerformCacheSize = 256;
inline McfPerformEntry* g_mcfPerformCache = nullptr;
inline void mcfClearPerformCache() {
    if (g_mcfPerformCache)
        std::memset(g_mcfPerformCache, 0, sizeof(McfPerformEntry) * kMcfPerformCacheSize);
}
inline uint64_t g_mcfCallCacheClears = 0;   // census (PHARO_MCF_CENSUS prints it)
inline void mcfClearCallCache() {
    ++g_mcfCallCacheClears;
    if (g_mcfCallCache)
        std::memset(g_mcfCallCache, 0, sizeof(McfCallEntry) * kMcfCallCacheSize);
    mcfClearPerformCache();
}
// Set by the interpreter: clear the return memos of the live frames.  The
// native return trusts a non-null memo, so memos into changed code must go.
inline void (*g_mcfClearMemosHook)() = nullptr;
// Code that a memo or a cache entry can point into may stop being right.
inline void mcfCodeChanged() {
    ++g_mcCodeEpoch;
    mcfClearCallCache();
    if (g_mcfClearMemosHook) g_mcfClearMemosHook();
}

// SavedFrame layout for T1's native call and return, filled by the
// interpreter at JIT initialization (SavedFrame is private to Interpreter).
struct McfFrameLayout {
    uint32_t size, savedIP, savedBytecodeEnd, savedMethod,
             savedReceiver, savedClosure, savedActiveContext,
             materializedContext, ctxSynced, savedFP, materializedRetSlot,
             savedArgCount, homeFramePlus1, mcReturn, mcJM;
    // Interpreter fields as byte offsets from the JITState (x0), or
    // kMcfNoDirect: reach them through the state's pointers instead.
    int32_t dirDepth, dirMatCtx, dirActCtx, dirCtdn;
    int32_t dirYield = INT32_MIN;   // forceYield_ (a byte), or kMcfNoDirect
    // frameDepth_ and currentFrameMaterializedCtx_ adjacent at dirDepth:
    // the native call and return move them with one ldp/stp.
    bool pairDepthCtx = false;
    // checkCountdown_ and Interpreter::mcfLimit_ (the process-relative depth
    // limit) 8 bytes apart at dirCtdn: the native call loads both with one ldp.
    bool pairCtdnLimit = false;
    // A null-memo record precedes savedFrames_[0] (Interpreter::mcfGuardFrame_).
    bool guardOk;
};
constexpr int32_t kMcfNoDirect = INT32_MIN;
inline McfFrameLayout g_mcfLayout{};
// JITRuntime::megaCache() (MegaCacheEntry[MegaCacheSize]); T1 code probes it
// at an inline-cache miss under machine-code frames.  Set by mcfInit.
inline void* g_mcfMegaCache = nullptr;
// Interpreter::fullBlockClosureClassIndex_, for T1's native block call at
// value / value: sites.  Set by mcfInit.
inline uint32_t g_mcfFbcClassIndex = 0;
// Context's class index (Interpreter::contextClassIndex_), read at run time
// by the primitive stub: a quick field primitive on a Context takes the C
// call (lazy contexts sync first).  0 = not known yet: always the C call.
inline uint32_t g_mcfContextClassIndex = 0;
// For the primitive stub's Semaphore signal/wait: the special objects array
// oop (the low-space semaphore takes the C call) and the interpreter's
// finalizationCheckAfterGC_ (a wait flushes it in C first).
inline const void* g_mcfSpecialObjectsAddr = nullptr;
inline const bool* g_mcfFinalizationFlagAddr = nullptr;
// McfCallEntry.prim for a CompiledBlock T1 code may call natively:
// kMcfBlockEntry | numArgs.  Never a primitive index (those are < 1024).
constexpr uint64_t kMcfBlockEntry = 0x10000;
// McfCallEntry.prim for a block-value method (primitive 207: value:value:
// and longer): T1 code calls the receiver closure's block natively.
constexpr uint64_t kMcfBlockValueMethod = 0x20000;
// A perform: / perform:with: ... method (primitive 83): T1 code asks
// pharo_mcf_perform for the target and calls it natively.
constexpr uint64_t kMcfPerformMethod = 0x40000;
// Or'ed into a block entry: the block has a non-local return, so the block
// stub has pharo_mcf_block_home find its home frame, as activateBlock does.
constexpr uint64_t kMcfBlockNLR = 0x40000;
// McfCallEntry.prim for a method whose whole body answers one constant
// (`^ $!`, `^ true`, `^ #sym`): T1 code puts entry.bcEndOff (the value's
// oop bits) in the receiver slot instead of calling.  jm stays set, so
// every other reader of the entry treats it as no native call.
constexpr uint64_t kMcfReturnsValue = 0x80000;
// McfCallEntry.prim low 24 bits for a unary method of a few field-reading
// bytecodes that T1 code answers at the call site through a shared stub
// (g_mcfTinyStub), with the method's own call as the fallback (jm and
// bcEndOff stay those of a native-call entry).  Above bit 24:
//   bits 24-27 shape: 1 `^ f ifNil: [...]` (answers a non-nil f),
//                     2 `^ fa OP fb`, 3 `^ (fa OP fb) and: [...]` (answers
//                     false when the comparison is false); fields are
//                     SmallIntegers for 2 and 3
//   bits 28-31 OP: 0 < 1 > 2 <= 3 >= 4 = 5 ~=
//   bits 32-47 field a, bits 48-63 field b
constexpr uint64_t kMcfTinyShape = 0x100000;
inline uint64_t g_mcfTinyStub = 0;
// The shared stub for a non-local return (^ in a block) in machine code:
// pharo_mcf_nlr returns from the home and continues the home's caller
// (docs/native-nlr-plan.md, case (a)).  0 until mcfBuildStubs builds it.
inline uint64_t g_mcfNlrStub = 0;
// Trim steps 7-8: native pushes/returns do not save or restore the closure
// and active context (C++ derives them).  Set by mcfBuildStubs.
inline bool g_mcfLazyCloAct = false;
// docs/mcf-record-trim-plan.md stage 3: SavedFrame::savedTB holds the frame's
// tempBase (fp + 1), which native code has in x22; read SavedFrame::fp().
inline bool g_mcfTbRecord = false;
// Stage 4: a native push's info word carries the ip as an offset from the
// caller's method (recFull 0); SavedFrame::ip() / argCount() derive.
inline bool g_mcfIpInInfo = false;
// &Interpreter::lazyCtxPending_ (a byte), for compiled Context methods.
inline uint64_t g_lazyCtxPendingAddr = 0;
// PHARO_MCF_COUNT_CALLS: native calls through the method / block stubs and
// native returns (diagnostic; printed with the JIT stats).
inline uint64_t g_mcfCountCalls = 0, g_mcfCountBlockCalls = 0, g_mcfCountRets = 0;
// Class indices for T1's inline String = (set by initializeClassIndexCache).
inline uint32_t g_byteStringClassIndex = 0;
inline uint32_t g_byteSymbolClassIndex = 0;
// FullBlockClosure>>value / value: are not the standard primitive-207
// methods (a method proxy or a user override is installed).  Compiled
// special #value sites then send with a full lookup, as Cog's JIT does;
// the interpreter keeps its shortcut, as Cog's interpreter does
// (OCSpecialSelectorTest pins that).  Set by recheckBlockValueOverride.
inline uint8_t g_blockValueOverridden = 0;
// 1 while Character>>#= is primitive 110 (identity): x86 T1 code then answers
// `=` with a Character receiver inline.  recheckBlockValueOverride keeps it
// current (every cache flush, which method installation makes).
inline uint8_t g_charEqualsIdentity = 0;
// The interpreter's block-home memo (mcfSetBlockHome): x86 T1 block calls
// test it before they call pharo_mcf_block_home.  Set by mcfInit.
inline const uint64_t* g_mcfNlrMemoBlockAddr = nullptr;
inline const uint64_t* g_mcfNlrMemoHomeAddr = nullptr;
inline const size_t* g_mcfNlrMemoFrameAddr = nullptr;
// Shared T1 stubs for the native method / block call (AsmjitT1.cpp).
inline uint64_t g_mcfCallStub = 0;
// MCF: shared inline fast paths for IC-site primitives, by arity 0-2.
inline uint64_t g_mcfPrimStub[3] = {0, 0, 0};
// MCF: per-site caches of the special = send (no inline cache of its own):
// {receiver class key, kind}.  Kind 1: that class's = is Object>>= (^self
// == anObject), answered inline.  Also the naked ExtSend sites' caches:
// {receiver class key, method oop} -- not GC roots, so they must be emptied
// whenever old objects move (full GC: recoverJITAfterGC).  Allocated at
// compile time, never freed; mcfClearSiteCaches empties them when methods
// change or move.
inline std::vector<uint64_t*>& mcfSiteCacheChunks() {
    static std::vector<uint64_t*> chunks;
    return chunks;
}
inline size_t g_mcfSiteCacheUsed = 0;
constexpr size_t kMcfSiteCacheChunk = 4096;   // slots of 2 words
inline uint64_t* mcfAllocSiteCache() {
    auto& ch = mcfSiteCacheChunks();
    if (ch.empty() || g_mcfSiteCacheUsed == kMcfSiteCacheChunk) {
        ch.push_back(new uint64_t[kMcfSiteCacheChunk * 2]());
        g_mcfSiteCacheUsed = 0;
    }
    return ch.back() + 2 * g_mcfSiteCacheUsed++;
}
inline void mcfClearSiteCaches() {
    auto& ch = mcfSiteCacheChunks();
    for (uint64_t* c : ch) std::memset(c, 0, kMcfSiteCacheChunk * 2 * sizeof(uint64_t));
}
inline uint64_t g_mcfBlockStub = 0;
// MCF: closure creation in machine code (emitMcfBlockCreateStub).
inline uint64_t g_mcfBlockCreateStub = 0;
void mcfBuildStubs();
void mcfFreeStubs();

struct JITMethod {
    // --- Identity (link back to Smalltalk objects) ---
    uint64_t  compiledMethodOop;  // The CompiledMethod this was compiled from (raw Oop bits)
    uint64_t  selectorOop;        // Cached selector (raw Oop bits) for debugging/profiling
    uint64_t  methodHeader;       // Cached method header bits (arg count, temps, etc.)

    // --- Code geometry ---
    // codeSize is misnamed for historical reasons.  It is the size of the
    // ENTIRE payload after this header (machine code + bcToCode table +
    // selBitsArray).  Used by `findMethodByPC` as the method's full
    // footprint.  Pre-2026-05-03 the payload also ended with the IC
    // zone (numICEntries * IC_BYTES_PER_SITE), but ICs are now in
    // heap-side `icBuffer` — do NOT compute icStart from codeSize.
    // Use icBuffer (or icZoneStart()) instead.
    uint32_t  codeSize;
    uint16_t  numICEntries;       // Number of inline cache entries
    uint16_t  numBytecodes;       // Source bytecode count (for sizing heuristics)

    // --- State ---
    MethodState state;
    uint8_t     tier;             // 0 = interpreter, 1 = copy-and-patch, 2 = optimizing
    uint8_t     argCount;         // Cached from method header
    uint8_t     tempCount;        // Cached from method header
    bool        hasSends;         // Contains actual send stencils (need deopt, can't execute)
    bool        hasHeapWrites;    // Writes to heap objects (need write barrier, can't execute)
    bool        hasRecvFieldAccess; // Reads/writes receiver instance variables
    bool        hasRecvFieldWrite;  // Writes to receiver instance variables
    bool        hasLitVarWrite;     // Writes to literal variables (Associations)
    bool        hasPrimPrologue;    // Has machine-code primitive fast path at entry
    bool        isBlock;            // Compiled from a CompiledBlock (FullBlockClosure)
    bool        pinned;             // Temporarily protect from eviction (live on stack / j2jPool)
    uint8_t     maxRecvFieldIndex;  // Max receiver slot index accessed (for bounds checking)
    bool        isSpliceTarget;     // SistaRuntime registered a splice for this method —
                                    // stencils must skip executionCount bumps to avoid the
                                    // T1-vs-Sista race (project_t1_vs_sista_race).
    bool        hasNLR;             // F3-NL3: contains 0x5D/0x5E (BlockReturnNil/Top).
                                    // Computed at JIT-compile time, checked by
                                    // jit_rt_inline_block_value_prep to refuse BV
                                    // inline for blocks with non-local return.
    bool        hasBlockCreate;     // Contains SistaV1::PushFullBlock / PushClosure.
                                    // A block created while inline-J2J saves are
                                    // pending captures an outerContext whose sender
                                    // chain is missing every J2J-hidden caller
                                    // (defect #23).  Gate for the xmethod J2J
                                    // admission chain, opt-in via
                                    // PHARO_T1_J2J_EXCLUDE_BLOCK_CREATE.  Same
                                    // reasoning the BV inline prep already applies
                                    // to nested closures one layer down -- see
                                    // hasNLR's PushFullBlock arm.
    bool        hasRemoteTemp;      // 2026-06-20: contains 0xFB/0xFC/0xFD
                                    // (push/store/popStore Temp inVectorAt) — i.e.
                                    // accesses a captured REMOTE temp vector.  The
                                    // BV inline copies the vector ref into a frame
                                    // temp, but the remote-temp inline-prim loads
                                    // the vector from a stale frame base when the
                                    // block runs in a FOREIGN frame (e.g. value'd
                                    // from OrderedCollection>>do:), so the store is
                                    // LOST (write to a captured var silently dropped
                                    // -> the BV-on runaway).  jit_rt_inline_block_
                                    // value_prep refuses BV inline when set.
    bool        canBailMidMethod;   // Emits ExitMustBool (and similar) mid-body.  The chain-loop
                                    // inline-activate path at Interpreter.cpp:18807-18809 invokes
                                    // a callee without pushing a C++ frame; a mid-method bail
                                    // through that path returns false into the caller's frame
                                    // and infinite-loops.  When this flag is set the chain loop
                                    // falls back to activateMethod-recursive activation, which
                                    // does push a frame.
    bool        isStubOnEntry;      // asmjit-T1 stub: the JIT code body is
                                    // just `mov [rdi+OFF_EXIT], ExitSend; ret`
                                    // (compiled when bytecodes are unsupported or
                                    // PHARO_ASMJIT_T1_STUB_ONLY).  Callers running
                                    // tryExecute on a stub block get a bogus
                                    // ExitSend with stale send-state from cull:'s
                                    // outer send → that's the (3+4) corruption.
                                    // The chain-loop block-resume path checks
                                    // this and bails to interp if set.
    bool        canSkipJ2JSave;     // Eδ.1 (2026-05-24): "no-bail tier-2"
                                    // callable.  Set true when the JIT-compiled
                                    // method neither bails mid-method nor performs
                                    // any send (numICEntries == 0).  Callers can
                                    // skip pushing a J2J save before calling such
                                    // a method — Eδ.2 will use this to emit a
                                    // direct br/ret pair at the IC HIT inline-J2J
                                    // site, saving ~12-15 instructions per call.
    bool        x86HasMidBail;      // x86-only: the body emits a MID-method bail
                                    // (an ExtSend(0xEA)/ExtSuperSend, or a non-tail
                                    // inline-arith special 0x60-0x6F that can
                                    // EXIT_ARITH_OVERFLOW before its return).  Such
                                    // a callee, if cross-method inline-J2J'd, can
                                    // re-enter the interp mid-body leaving its
                                    // caller's pushed J2J save un-popped -> runaway
                                    // re-execution.  canSkipJ2JSave already folds
                                    // this in (numIC==0 only); stored separately so
                                    // the SENDS-gate (numIC<=MAX_IC) can exclude
                                    // mid-bailing callees too.  Always false on arm64.

    // pad to 4-byte-align totalSize

    // --- Sizes / offsets ---
    uint32_t  totalSize;          // Total allocation size including header + code + IC entries
    uint32_t  bcToCodeTableOffset; // Offset from codeStart() to uint32_t[numBytecodes+1] table

    // --- Navigation ---
    JITMethod* nextInZone;        // Next method in code zone (for iteration/compaction)
    JITMethod* prevInZone;        // Previous method in code zone

    // --- Side-channel selectorBits ---
    // Task #41 (2026-04-23): out-of-band copy of each IC site's selector
    // Oop.  Lives after the IC data in the same allocation.  At IC miss,
    // the megacache lookup reads from here instead of icSlots[18] — which
    // is memset to zero on GC by recoverAfterGC for stencil-probe safety.
    // forEachRoot visits this array so the Oops are updated across GC.
    // Offset from codeStart() to uint64_t[numICEntries] array.  Zero if
    // the method has no send sites.
    uint32_t  selBitsArrayOffset;
    // --- PMS patch map (docs/patched-ic-design.md §9) ---
    // Offset from codeStart() to SendSitePatch[numICEntries], in-zone
    // after selBitsArray (same lifetime: written during compile's W
    // window, read-only after, NOT GC-visited — no oops).  Zero if the
    // method has no patchable sites.  Reuses the old _pad_76 padding —
    // zero layout growth.
    uint32_t  patchMapOffset;

    // --- Mutable stats (side-table) ---
    // Lives in regular heap so writes don't require W^X flips.
    // Allocated by CodeZone::allocate, freed by CodeZone::freeMethod.
    JITMethodStats* stats;

    // --- IC entries (heap-allocated side-table) ---
    // 2026-05-03: Moved out of MAP_JIT into regular heap so per-fill
    // pthread_jit_write_protect_np flips are no longer needed.  Lays
    // numICEntries × IC_BYTES_PER_SITE bytes at icBuffer.  Allocated
    // by CodeZone::allocate(), freed by freeMethod(), copied across
    // recompile (compile() with oldVersion).  selBitsArray stays in
    // MAP_JIT because it's read-only after compile (only zeroed by
    // GC).  See `jit_rt_fill_ic` re-enablement notes.
    uint64_t* icBuffer;

    // Cached bytecode start address (= compiledMethodOop + (2 + numLits) * 8).
    // Populated in compileViaAsmjit after construction.  Lets the inline-J2J
    // emit skip the 7-instruction computation per send site (load methodObj
    // + load methodHeader + mask numLits + add 1 + lsl 3 + add 8 + add).
    // Sourced from immutable fields (compiledMethodOop + methodHeader) so
    // no invalidation needed.
    uint64_t  bcStartCache;

    // --- V2 resume-override side table (send-resume fix, 2026-06-11) ---
    // Offset from codeStart() to: uint32_t count, then count pairs of
    // {bcOff, continuationCodeOff}.  The continuation (resumeAfterCall)
    // assumes the retval-in-x1 JIT_RESUME_CALL protocol; bcToCode now
    // stays PLAIN (next-bytecode labels) so non-retval resume entries
    // (tryResume, interp re-entry) are safe.  Only retval-carrying
    // consumers use codeOffsetForResume().  0 = no table.
    // APPENDED at struct end: the stencil-tier JITMethod_mirror
    // (stencils.cpp) models the first 96 bytes by fixed offsets —
    // never insert mid-struct.
    uint32_t  resumeOvOffset;
    // Machine-code frames: offset from this JITMethod (not codeStart) of
    // the method's own call entry, the shared call stub specialized to
    // this method (docs/linked-mcf-sends-plan.md, step 4).  0 = none.
    uint32_t  mcfEntryOffset;

    // --- FSR M0 (docs/frame-state-residency.md): literals cache ---
    // = compiledMethodOop + 16 (slots()+1, past the header word) —
    // the ONLY sanctioned source for state.literals once M4 deletes the
    // per-call literals mirror writes.  Maintained alongside
    // compiledMethodOop: set at compile finalize, refreshed wherever GC
    // rewrites compiledMethodOop (CodeZone root visit).  APPENDED at
    // struct end (stencils.cpp models the first 96 bytes by fixed
    // offsets — never insert mid-struct).
    uint64_t  literalsCache;

    void refreshLiteralsCache() {
        literalsCache = compiledMethodOop ? compiledMethodOop + 16 : 0;
    }

    // --- Accessors ---

    // Pointer to the start of machine code (immediately after header)
    uint8_t* codeStart() {
        return reinterpret_cast<uint8_t*>(this) + sizeof(JITMethod);
    }

    const uint8_t* codeStart() const {
        return reinterpret_cast<const uint8_t*>(this) + sizeof(JITMethod);
    }

    // Pointer to the inline cache entries (after machine code).
    // NOTE (2026-05-03): legacy accessor, kept for ICEntry-shape
    // consumers.  The actual flat IC layout used by stencils +
    // applyICSpecialization + upgradeICToJ2J + patchJITICAfterSend
    // lives in the heap-side `icBuffer` field; use
    // `icBuffer + sendIdx * (IC_BYTES_PER_SITE / 8)` for IC-slot access.
    ICEntry* icEntries() {
        return reinterpret_cast<ICEntry*>(icBuffer);
    }

    const ICEntry* icEntries() const {
        return reinterpret_cast<const ICEntry*>(icBuffer);
    }

    // Flat per-site IC pointer used by stencils and runtime IC code.
    uint8_t* icSiteAt(uint32_t siteIdx) {
        return reinterpret_cast<uint8_t*>(icBuffer)
             + siteIdx * IC_BYTES_PER_SITE;
    }
    const uint8_t* icSiteAt(uint32_t siteIdx) const {
        return reinterpret_cast<const uint8_t*>(icBuffer)
             + siteIdx * IC_BYTES_PER_SITE;
    }
    // First byte of the IC zone for this method.  Useful when iterating
    // sites via offset arithmetic.
    uint8_t* icZoneStart() {
        return reinterpret_cast<uint8_t*>(icBuffer);
    }
    const uint8_t* icZoneStart() const {
        return reinterpret_cast<const uint8_t*>(icBuffer);
    }

    // Pointer to the side-channel selectorBits array (Task #41).
    // numICEntries u64 slots; entry i is the selector Oop bits for IC site i.
    uint64_t* selBitsArray() {
        if (selBitsArrayOffset == 0) return nullptr;
        return reinterpret_cast<uint64_t*>(codeStart() + selBitsArrayOffset);
    }

    const uint64_t* selBitsArray() const {
        if (selBitsArrayOffset == 0) return nullptr;
        return reinterpret_cast<const uint64_t*>(codeStart() + selBitsArrayOffset);
    }

    // PMS per-site patch map (docs/patched-ic-design.md §9).
    // numICEntries records; offsets come from asmjit labels ONLY —
    // never fixed-offset arithmetic (debug emit knobs shift layout).
    SendSitePatch* patchMap() {
        if (patchMapOffset == 0) return nullptr;
        return reinterpret_cast<SendSitePatch*>(codeStart() + patchMapOffset);
    }
    const SendSitePatch* patchMap() const {
        if (patchMapOffset == 0) return nullptr;
        return reinterpret_cast<const SendSitePatch*>(codeStart() + patchMapOffset);
    }

    // Resume lookup for RETVAL-CARRYING re-entries (the J2J/chain pop
    // protocol): the per-site resumeAfterCall continuation if one was
    // recorded for this post-send bcOffset, else the plain label.
    uint32_t codeOffsetForResume(uint32_t bcOffset) const {
        if (resumeOvOffset != 0) {
            const uint32_t* t = reinterpret_cast<const uint32_t*>(
                codeStart() + resumeOvOffset);
            uint32_t n = t[0];
            for (uint32_t k = 0; k < n; k++) {
                if (t[1 + 2 * k] == bcOffset) return t[2 + 2 * k];
            }
        }
        return codeOffsetForBC(bcOffset);
    }

    // Pointer to the bcToCode re-entry table
    const uint32_t* bcToCodeTable() const {
        return reinterpret_cast<const uint32_t*>(codeStart() + bcToCodeTableOffset);
    }

    // Look up the code offset for a given bytecode offset.
    //
    // Returns 0 ("no valid entry point") in any of these cases:
    //   - bcOffset out of range (>= numBytecodes)
    //   - bcOffset == numBytecodes is the sentinel "one past last
    //     bytecode" — its slot holds codeSize (past the entire
    //     machine-code region into literal pool / IC area), which
    //     is NOT a valid BLR target.  Returning that as a resume
    //     point caused SIGILL (PC in IC area, ARM64 UDF on the
    //     zero word).  See bug 11b in docs/jit-uncovered-bugs.md.
    //   - the slot's offset is past the real machine code (sentinel
    //     value or compiler bug)
    //
    // ALL callers (tryResume, J2J trampoline, chain loop, asm
    // trampoline) treat 0 as "not a valid entry point" and bail to
    // interpreter, so this is a safe centralization of the bound
    // check that was previously duplicated in only some sites.
    // Reverted to pre-bug-11-layer-2 behavior: return codeSize when
    // bcOffset is out of range.  The prior "safer" variant (return 0 and
    // reject off >= machineCodeEnd) broke the chain-loop fast path —
    // legitimate resumes whose offset was exactly at or just under the
    // machine-code boundary were being rejected, forcing actChain=0.
    // All callers already guard `off == 0 || off >= jm->codeSize`, so
    // the old sentinel returns the correct "bail" signal.
    uint32_t codeOffsetForBC(uint32_t bcOffset) const {
        if (bcOffset >= numBytecodes) return codeSize;
        return bcToCodeTable()[bcOffset];
    }

    // Function pointer to compiled code entry point
    using EntryFunc = void(*)(void* interpreterState);

    EntryFunc entryPoint() const {
        return reinterpret_cast<EntryFunc>(
            const_cast<uint8_t*>(codeStart()));
    }

    // Check if this method is valid to execute
    bool isExecutable() const {
        return state == MethodState::Compiled;
    }

    // Mark for invalidation (e.g., class hierarchy change)
    void invalidate() {
        state = MethodState::Invalidated;
        ++g_jitStateEpoch;
        mcfCodeChanged();
    }

    // Total bytes consumed in the code zone
    size_t allocationSize() const {
        return totalSize;
    }

    // --- Derived from compiledMethodOop + methodHeader ---
    // Used by J2J return paths to recompute caller state without having to
    // save literals/bcStart redundantly. See docs/jit-j2j-reduction-plan.md.

    // Pointer to the method's literal frame (slots 1..numLits of the
    // CompiledMethod object). compiledMethodOop points at the ObjectHeader:
    //   +0  (8 bytes): ObjectHeader
    //   +8  (8 bytes): slot 0 = method header word (numLits|numArgs|...)
    //   +16 (8 bytes): slot 1 = first literal
    // So literals start at +16, not +8. Matches `methObj->slots() + 1` used
    // by tryJITActivation and every other literal-pointer setter.
    uint64_t* literals() const {
        return reinterpret_cast<uint64_t*>(compiledMethodOop + 16);
    }

    // Pointer to the first bytecode. Layout after the ObjectHeader:
    //   slot 0 = method header (1 uint64)
    //   slot 1..numLits = literals (numLits uint64s)
    //   byte 0 onward = bytecodes
    // So bcStart = compiledMethodOop + (1 + numLits + 1) * 8
    //            = compiledMethodOop + (2 + numLits) * 8
    uint8_t* bcStart() const {
        uint64_t numLits = methodHeader & 0x7FFFu;
        return reinterpret_cast<uint8_t*>(compiledMethodOop + (2 + numLits) * 8);
    }
};

// EXACT-size lock (2026-06-11): TrampolineAsm.S bakes JM_SIZE as a
// literal; a <= assert let the FSR-M0 append silently desync them
// (asm derived V2 save identities 8 bytes off — 10x benchFib).  If you
// grow JITMethod: bump BOTH this constant and TrampolineAsm.S JM_SIZE.
static constexpr size_t kJITMethodSizeAsm = 128;  // == TrampolineAsm JM_SIZE
static_assert(sizeof(JITMethod) == kJITMethodSizeAsm,
              "sizeof(JITMethod) must equal TrampolineAsm.S JM_SIZE — "
              "update both together");

// FSR M2 cursor-residency mode (DEFAULT-ON 2026-06-11): the emitted
// J2J push/pop shapes AND the PMS patcher's pack-word offset both
// depend on it — derive BOTH from this single helper so they can
// never disagree.  Opt-out PHARO_T1_NO_FSR_CURSOR; the VERIFY knob
// forces it on.  Defined here because AsmjitT1.cpp and JITRuntime.cpp
// both include this header.
inline bool fsrCursorMode() {
    return !GET_DEBUG_BOOL(PHARO_T1_NO_FSR_CURSOR)
        || GET_DEBUG_BOOL(PHARO_T1_FSR_CURSOR_VERIFY);
}

// ===== METHOD MAP =====
//
// Maps CompiledMethod Oops to their JIT-compiled versions.
// This is how the interpreter finds compiled code for a method.
//
// We use a simple open-addressing hash table. The Interpreter checks this
// table on method activation: if a compiled version exists and is valid,
// jump to it instead of interpreting.

class MethodMap {
public:
    static constexpr size_t DefaultCapacity = 8192;

    MethodMap() : entries_(nullptr), capacity_(0), count_(0) {}
    ~MethodMap() { delete[] entries_; }

    bool initialize(size_t capacity = DefaultCapacity) {
        capacity_ = capacity;
        entries_ = new(std::nothrow) Entry[capacity_];
        if (!entries_) return false;
        clear();
        return true;
    }

    // Look up the JIT method for a CompiledMethod Oop.
    // Returns nullptr if not compiled or invalidated.
    //
    // Defensive: also reject if the JITMethod's compiledMethodOop field
    // doesn't match the lookup key.  The map can hold stale entries
    // pointing to a slot that was reallocated to a different method
    // (free + alloc reuse).  In that case e.value->isExecutable() may
    // still be true (state byte happens to be Compiled) but
    // e.value->codeStart() points to a different method's code (or to
    // garbage if the slot is now in the free list and overwritten by
    // FreeBlock metadata).  Calling such a stale code pointer SIGILLs.
    JITMethod* lookup(uint64_t compiledMethodBits) const {
        if (!entries_) return nullptr;
        if (!presenceMaybe(compiledMethodBits)) return nullptr;
        size_t mask = capacity_ - 1;
        size_t idx = hash(compiledMethodBits) & mask;

        for (size_t probe = 0; probe < capacity_; probe++) {
            Entry& e = entries_[idx];
            if (e.key == 0) return nullptr;  // Empty slot
            if (e.key == compiledMethodBits
                && e.value
                && e.value->isExecutable()
                && e.value->compiledMethodOop == compiledMethodBits) {
                return e.value;
            }
            idx = (idx + 1) & mask;
        }
        return nullptr;
    }

    // Register a compiled method.
    // Tombstone REUSE added (2026-07-03 silent-cap audit): remove() keeps the
    // key for probe-chain integrity but count_ was never decremented, so a
    // long session's evict/invalidate churn marched count_ to the 75% load
    // limit and ALL further compiles were silently refused forever (the
    // "13774 failed compiles / code zone thrash" signature in long suite
    // runs).  Inserts now recycle the first tombstone on their probe path —
    // replacing a tombstone with a live key preserves every other chain, and
    // count_ (live + tombstoned keys) stops growing across churn.
    bool insert(uint64_t compiledMethodBits, JITMethod* jitMethod) {
        if (!entries_) return false;
        ++g_jitStateEpoch;
        presenceSet(compiledMethodBits);
        // 75% load: grow.  This returned false, and no caller checks: the
        // map held at most 6144 methods, and every method compiled after
        // that had machine code no lookup found, so it ran interpreted for
        // good (package test suites compile 7-10K methods: Vienna 4x, Smock
        // 6.5x slower than Cog).
        if (count_ * 4 >= capacity_ * 3 && !grow()) return false;

        size_t mask = capacity_ - 1;
        size_t idx = hash(compiledMethodBits) & mask;
        size_t tombstone = SIZE_MAX;

        for (size_t probe = 0; probe < capacity_; probe++) {
            Entry& e = entries_[idx];
            if (e.key == compiledMethodBits) {
                // Update in place (including reviving this key's own tombstone).
                e.value = jitMethod;
                return true;
            }
            if (e.key == 0) {
                if (tombstone != SIZE_MAX) {
                    // Recycle the tombstone; count_ unchanged (its key was
                    // already counted).
                    entries_[tombstone].key = compiledMethodBits;
                    entries_[tombstone].value = jitMethod;
                    return true;
                }
                e.key = compiledMethodBits;
                e.value = jitMethod;
                count_++;
                return true;
            }
            if (e.value == nullptr && tombstone == SIZE_MAX) tombstone = idx;
            idx = (idx + 1) & mask;
        }
        if (tombstone != SIZE_MAX) {
            entries_[tombstone].key = compiledMethodBits;
            entries_[tombstone].value = jitMethod;
            return true;
        }
        return false;
    }

    // Remove a method (on invalidation or eviction).
    void remove(uint64_t compiledMethodBits) {
        if (!entries_) return;
        ++g_jitStateEpoch;
        mcfCodeChanged();
        size_t mask = capacity_ - 1;
        size_t idx = hash(compiledMethodBits) & mask;

        for (size_t probe = 0; probe < capacity_; probe++) {
            Entry& e = entries_[idx];
            if (e.key == 0) return;
            if (e.key == compiledMethodBits) {
                // Tombstone: set value to null but keep key for probe chain
                e.value = nullptr;
                return;
            }
            idx = (idx + 1) & mask;
        }
    }

    void clear() {
        ++g_jitStateEpoch;
        std::memset(presence_, 0, sizeof(presence_));
        if (entries_) {
            for (size_t i = 0; i < capacity_; i++) {
                entries_[i].key = 0;
                entries_[i].value = nullptr;
            }
        }
        count_ = 0;
    }

    size_t count() const { return count_; }
    size_t capacity() const { return capacity_; }

private:
    struct Entry {
        uint64_t   key;    // CompiledMethod Oop raw bits (0 = empty)
        JITMethod* value;  // Compiled version (nullptr = tombstone)
    };

    // Double the table and re-insert the live entries (tombstones go).
    bool grow() {
        const size_t newCap = capacity_ * 2;
        Entry* ne = new(std::nothrow) Entry[newCap];
        if (!ne) return false;
        for (size_t i = 0; i < newCap; i++) { ne[i].key = 0; ne[i].value = nullptr; }
        size_t live = 0;
        const size_t mask = newCap - 1;
        for (size_t i = 0; i < capacity_; i++) {
            const Entry& e = entries_[i];
            if (e.key == 0 || e.value == nullptr) continue;
            size_t idx = hash(e.key) & mask;
            while (ne[idx].key != 0) idx = (idx + 1) & mask;
            ne[idx] = e;
            live++;
        }
        delete[] entries_;
        entries_ = ne;
        capacity_ = newCap;
        count_ = live;
        ++g_jitStateEpoch;
        return true;
    }

    Entry* entries_;
    size_t capacity_;
    size_t count_;

    // Presence filter, one bit per top-16-bit hash value.  Set by insert and
    // cleared only by clear(), so a clear bit proves the key absent and a
    // lookup miss costs one load instead of a probe chain.  Most lookups miss
    // (every interpreted activation asks canJITActivate, every return asks
    // tryJITResumeInCaller) since T1 compiles only code with loops.  Kept
    // after count_: nothing reads MethodMap by offset, but keep the old
    // fields where they were.
    uint64_t presence_[1024] = {};
    static size_t presenceIndex(uint64_t bits) { return hash(bits) >> 48; }
    bool presenceMaybe(uint64_t bits) const {
        size_t b = presenceIndex(bits);
        return (presence_[b >> 6] >> (b & 63)) & 1;
    }
    void presenceSet(uint64_t bits) {
        size_t b = presenceIndex(bits);
        presence_[b >> 6] |= 1ULL << (b & 63);
    }

    static size_t hash(uint64_t bits) {
        // Fibonacci hashing, with the high half folded in: callers mask the
        // LOW bits, and the low bits of a product depend only on the low
        // bits of the address, which aligned methods share (long probe
        // chains: one lookup took ~150 instructions on a return).
        const uint64_t h = (bits >> 3) * 11400714819323198485ULL;
        return static_cast<size_t>(h ^ (h >> 32));
    }
};

} // namespace jit
} // namespace pharo

#endif // PHARO_JIT_ENABLED
#endif // PHARO_JIT_METHOD_HPP
