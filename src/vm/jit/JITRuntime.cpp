/*
 * JITRuntime.cpp - Runtime support for JIT-compiled code
 *
 * Copyright (c) 2026 Aaron Wohl. Licensed under the MIT License.
 */

#include "JITRuntime.hpp"
#include "SendSitePatcher.hpp"

// Defined in AsmjitT1.cpp; the native back-edge yield poll's target.
extern "C" { extern uint8_t* g_t1ForceYieldAddr; }
#include "J2JSaveLayout.h"
#include "PlatformJIT.hpp"
#include "../DebugSettings.hpp"
#include "../DebugVars.hpp"
#include "../ObjectMemory.hpp"
#include "../Interpreter.hpp"
#include "sista/SistaRuntime.hpp"
#include "TrampolineAsm.hpp"
#include "SistaV1.hpp"
#include <cstring>
#include <cstdio>
#include <algorithm>
#include <set>

// Defined in Interpreter.cpp; nullptr until Sista hook fires for the
// first time.  JITRuntime peeks at it to skip counting methods Sista
// has compiled with a splice (avoids T1-vs-Sista race —
// memory/project_t1_vs_sista_race.md).
namespace pharo {
namespace sista { class Runtime; }
extern sista::Runtime* sistaRuntimeForGCHook_;
}

namespace pharo { extern uint64_t g_stepNum; }
using pharo::g_stepNum;

// JIT_CALL is now defined in JITState.hpp (shared with Interpreter.cpp)

#if PHARO_JIT_ENABLED

// JIT trampoline JM_SIZE sentinel — arch-specific impl lives in
// src/platform/jit_jmsize_{arm64,other}.cpp (selected by CMake).

namespace pharo {
}

namespace pharo {
namespace jit {

// 2026-05-08 image-init-complete signal — declared in JITRuntime.hpp.
// Definition here so it can link against both Interpreter and the
// JIT stencil helpers (via jit_rt_resolver_check_helper).
volatile bool g_resolverClassVarSet = false;
volatile uint64_t g_resolverSetAtStep = 0;

void noteLitVarStore(uint64_t assocBits, ObjectMemory& memory) {
    Oop assoc = Oop::fromRawBits(assocBits);
    if (!assoc.isObject() || assoc.rawBits() < 0x10000) return;
    if (!memory.isValidPointer(assoc)) return;
    ObjectHeader* aHdr = assoc.asObjectPtr();
    if (aHdr->slotCount() < 2) return;
    Oop value = aHdr->slots()[1];
    Oop key = aHdr->slots()[0];
    if (!key.isObject() || key.rawBits() < 0x10000) return;
    if (!memory.symbolEquals(key, "Resolver")) return;
    // Only flip flag for non-nil stores.
    if (g_resolverClassVarSet) return;
    if (value.isNil()) return;
    g_resolverClassVarSet = true;
    g_resolverSetAtStep = g_stepNum;
    static int n = 0;
    if (g_debug.traceVM && n++ < 3) {
        fprintf(stderr,
            "[INIT-RESOLVER] #%d Resolver class var set non-nil at "
            "step %llu (value=0x%llx) — defer will lift after buffer\n",
            n, (unsigned long long)g_stepNum,
            (unsigned long long)value.rawBits());
    }
}

// JIT-side helper called from stencil_popStoreLitVar when
// g_resolverClassVarSet is false.  Wraps noteLitVarStore so the
// stencil only needs to know about JITState.
extern "C" void jit_rt_check_resolver_store(JITState* state, uint64_t assocBits) {
    if (g_resolverClassVarSet) return;
    if (!state || !state->interp) return;
    noteLitVarStore(assocBits, state->interp->memory());
}

// ===== RUNTIME HELPER IMPLEMENTATIONS =====

// These are the C functions that JIT stencils branch to when they
// can't handle something inline. They simply return — the JIT entry
// point checks exitReason after the call chain unwinds.

extern "C" void jit_rt_send(JITState* state) {
    // The exitReason is already set by the stencil.
    // Control returns to the JIT entry point (tryExecute), which
    // returns to the interpreter to handle the send.
    (void)state;
}

// B5 diagnostic: ring buffer capturing last N J2J save/restore events.
// Dump to stderr on request (via dumpB5Trace) or periodically.
struct B5Event {
    uint64_t count;
    uint64_t sp;
    uint64_t extra1;
    uint64_t extra2;
    int32_t depth;
    uint32_t eventType;  // 1=save, 2=return
};
static constexpr size_t B5_RING = 512;
static B5Event g_b5Ring[B5_RING];
static size_t g_b5Head = 0;
static size_t g_b5Count = 0;

extern "C" void jit_b5_dump_ring(const char* tag) {
    if (g_b5Count == 0) return;
    fprintf(stderr, "=== B5 ring dump (%s, %zu total events, last %zu) ===\n",
            tag ? tag : "?", g_b5Count, std::min(g_b5Count, B5_RING));
    size_t n = std::min(g_b5Count, B5_RING);
    size_t start = g_b5Count >= B5_RING ? g_b5Head : 0;
    for (size_t i = 0; i < n; i++) {
        const B5Event& e = g_b5Ring[(start + i) % B5_RING];
        uint64_t callerCM, nArgs;
        if (e.eventType == 1) {
            callerCM = e.extra2;
            nArgs = e.extra1;
        } else {
            callerCM = e.extra2 & 0x0000FFFFFFFFFFFFULL;
            nArgs = (e.extra2 >> 48) & 0xFF;
        }
        if (e.eventType == 1) {
            fprintf(stderr, "[B5] #%llu SAVE sp=0x%llx depth=%d nArgs=%llu callerCM=0x%llx\n",
                    (unsigned long long)e.count, (unsigned long long)e.sp,
                    e.depth, (unsigned long long)nArgs,
                    (unsigned long long)callerCM);
        } else {
            fprintf(stderr, "[B5] #%llu RET  sp=0x%llx depth=%d retVal=0x%llx "
                           "callerCM=0x%llx savedArgs=%llu\n",
                    (unsigned long long)e.count, (unsigned long long)e.sp,
                    e.depth, (unsigned long long)e.extra1,
                    (unsigned long long)callerCM, (unsigned long long)nArgs);
        }
    }
    fprintf(stderr, "=== end B5 dump ===\n");
}

// True no-op for the J2J trace fast path.  When B5 / primAtOob diagnostic
// flags are off (the production case), the stencil's _HOLE_RT_J2J_TRACE
// pointer can target this empty function instead of jit_rt_j2j_trace
// — saves the conditional load + branch on every J2J save/return.
// The function-call overhead remains (caller-saved register spills around
// the call site) but the body is a single ret.
extern "C" void jit_rt_j2j_trace_noop(JITState*, uint64_t,
                                       uint64_t, uint64_t) {
    // intentionally empty
}

// B5 diagnostic: called from stencils at J2J save-push and J2J return.
// event=1: save-push.  extra1 = nArgs, extra2 = caller compiledMethod oop.
// event=2: return.  extra1 = retVal.bits, extra2 = callerCM | args<<48.
extern "C" void jit_rt_j2j_trace(JITState* state, uint64_t event,
                                 uint64_t extra1, uint64_t extra2) {
    // event=99: stencil_primAt OOB fall-through (Array/Byte path).
    // event=100: stencil_primAt unsupported-format fall-through.
    //   extra2 layout for event 99: limit/byteSize.
    //   extra2 layout for event 100: (fmt << 32) | classIdx.
    // events 201/202: previously used for SYMCLS investigation; the
    // stencil-side calls have been removed but keep the placeholder so
    // unexpected re-introductions from old stencils get cleanly ignored.
    if (event == 201 || event == 202) {
        return;
    }
    if (event == 103) {
        // J2J descent trace.  extra1 = (nArgs<<56) | (arg1.bits & ...),
        // extra2 = arg2.bits.  Only fires for nArgs>=2.
        if (GET_DEBUG_BOOL(PHARO_PRIMSIZE_STENCIL_DBG)) {
            static int log103 = 0;
            uint64_t nA = (extra1 >> 56) & 0xFF;
            // Only log 3- or 4-arg descents (likely translate:from:to:table:).
            if ((nA == 3 || nA == 4) && ++log103 <= 100) {
                uint64_t a1 = extra1 & 0x00FFFFFFFFFFFFFFULL;
                fprintf(stderr,
                    "[J2J-DESCEND #%d] nArgs=%llu arg1=0x%llx arg2=0x%llx\n",
                    log103, (unsigned long long)nA,
                    (unsigned long long)a1, (unsigned long long)extra2);
            }
        }
        return;
    }
    if (event == 102) {
        // primSize stencil debug.  extra1 = retVal.bits, extra2 = (fmt<<48) | (slots<<32) | rcvBits&0xFFFFFFFF (low 32 of rcvBits).
        if (GET_DEBUG_BOOL(PHARO_PRIMSIZE_STENCIL_DBG)) {
            static int psLog = 0;
            // Print: first 30, then every 100th up to 200, then every 1000th.
            psLog++;
            bool emit = (psLog <= 30) ||
                        (psLog <= 200 && (psLog % 100 == 0)) ||
                        (psLog % 1000 == 0);
            // Also: emit any case where fmt is byte format with small slot count
            // (potential ByteString of small size — what translateWith: uses).
            uint64_t fmt_ = (extra2 >> 48) & 0xFF;
            uint64_t slots_ = (extra2 >> 32) & 0xFFFF;
            bool smallBS = (fmt_ >= 16 && fmt_ <= 23) && slots_ < 4;
            if (emit || smallBS) {
                uint64_t rcvLow = extra2 & 0xFFFFFFFFu;
                fprintf(stderr,
                    "[PRIMSIZE-STENCIL #%d] retVal=0x%llx fmt=%llu slots=%llu rcvLow=0x%llx j2jDepth=%d%s\n",
                    psLog, (unsigned long long)extra1,
                    (unsigned long long)fmt_, (unsigned long long)slots_,
                    (unsigned long long)rcvLow,
                    state ? state->j2jDepth : -1,
                    smallBS ? " smallBS" : "");
            }
        }
        return;
    }
    if (event == 99 || event == 100) {
        if (GET_DEBUG_BOOL(PHARO_PRIMAT_OOB)) {
            static int oobCount = 0;
            if (++oobCount <= 30) {
                if (event == 99) {
                    fprintf(stderr,
                        "[STENCIL-PRIMAT OOB #%d] i=%lld limit=%llu\n",
                        oobCount, (long long)extra1,
                        (unsigned long long)extra2);
                } else {
                    uint64_t fmt = (extra2 >> 32) & 0xFF;
                    uint64_t classIdx = extra2 & 0x3FFFFF;
                    Oop classOop = (state && state->interp)
                        ? state->interp->memory().classAtIndex((uint32_t)classIdx)
                        : Oop::nil();
                    std::string cname = (state && state->interp && classOop.isObject())
                        ? state->interp->memory().classNameOf(classOop) : "(idx?)";
                    fprintf(stderr,
                        "[STENCIL-PRIMAT BAD-FMT #%d] i=%lld fmt=%llu "
                        "rcvClassIdx=%llu (%s)\n",
                        oobCount, (long long)extra1,
                        (unsigned long long)fmt,
                        (unsigned long long)classIdx, cname.c_str());
                }
            }
        }
        return;
    }
    static bool trace = GET_DEBUG_BOOL(PHARO_B5_TRACE);
    if (!trace) return;
    // Always record to ring; filter only controls live stderr print.
    g_b5Count++;
    B5Event& slot = g_b5Ring[g_b5Head];
    slot.count = g_b5Count;
    slot.sp = (uint64_t)(uintptr_t)state->sp;
    slot.extra1 = extra1;
    slot.extra2 = extra2;
    slot.depth = state->j2jDepth;
    slot.eventType = (uint32_t)event;
    g_b5Head = (g_b5Head + 1) % B5_RING;
    // Only trace when the caller-oop matches one of the target methods in
    // the atEnd chain to limit output: decodeBytes:, readStream, and
    // PositionableStream class>>on: / PositionableStream>>on:.
    static uint64_t focusOops[8] = {0};
    static int focusCount = 0;
    static bool focusInit = false;
    if (!focusInit) {
        focusInit = true;
        if (const char* env = g_debug.b5Focus) {
            // Comma-separated hex oops
            const char* p = env;
            while (*p && focusCount < 8) {
                char* endp;
                uint64_t v = strtoull(p, &endp, 0);
                if (endp == p) break;
                focusOops[focusCount++] = v;
                p = endp;
                if (*p == ',') p++;
            }
        }
    }
    // Auto-trigger dump on suspicious return: callerCM is one of the 4
    // focus methods AND retVal is a SmallInteger (tag bit 0 set).  This
    // is the exact signature of the B5 bug — the return places a
    // SmallInt where a stream object should be.
    if (event == 2 && (extra1 & 0x7) == 1) {
        uint64_t callerCM = extra2 & 0x0000FFFFFFFFFFFFULL;
        for (int i = 0; i < focusCount; i++) {
            if (focusOops[i] == callerCM) {
                static int autoDumped = 0;
                if (autoDumped < 3) {
                    autoDumped++;
                    fprintf(stderr, "=== B5 AUTO-TRIGGER: SmallInt retVal=0x%llx "
                                    "to focus method 0x%llx ===\n",
                            (unsigned long long)extra1,
                            (unsigned long long)callerCM);
                    jit_b5_dump_ring("auto-smallint-return");
                }
                break;
            }
        }
    }
    // Event-specific decoding:
    // event=1 (save-push): extra1 = nArgs, extra2 = callerCM (unpacked).
    // event=2 (return):    extra1 = retVal.bits, extra2 = callerCM | nArgs<<48.
    uint64_t callerCM, nArgs;
    if (event == 1) {
        callerCM = extra2;
        nArgs = extra1;
    } else {
        callerCM = extra2 & 0x0000FFFFFFFFFFFFULL;
        nArgs = (extra2 >> 48) & 0xFF;
    }
    if (focusCount > 0) {
        bool hit = false;
        for (int i = 0; i < focusCount; i++) {
            if (focusOops[i] == callerCM) { hit = true; break; }
        }
        if (!hit) return;
    }
    static size_t count = 0;
    static size_t skipEarly = (size_t)g_debug.b5Skip;
    static size_t maxEvents = g_debug.b5Max > 0 ? (size_t)g_debug.b5Max : 800;
    count++;
    if (count <= skipEarly) return;
    if (count - skipEarly > maxEvents) return;
    if (event == 1) {
        std::string sel;
        std::string cls;
        if (state->interp && callerCM > 0x10000) {
            Oop cm = Oop::fromRawBits(callerCM);
            sel = state->interp->memory().selectorOf(cm);
            cls = state->interp->classNameOfMethod(cm);
        }
        // Also log state.receiver (caller's self at save time) — useful
        // for tracking down the bug-14 corrupted-receiver chain.
        std::string rcvrKind = state->receiver.isSmallInteger() ? "SmI"
            : state->receiver.isObject()
              ? state->interp->memory().classNameOf(state->receiver).c_str()
              : "other";
        // The stencil emits this trace BEFORE bumping j2jSaveCursor, so the
        // freshly-written save slot sits at the current cursor.  Read its
        // resumeAddr so we can correlate against bcToCodeTable entries.
        void* savedResume = nullptr;
        if (state->j2jSaveCursor) {
            Interpreter::J2JSave* sv = reinterpret_cast<Interpreter::J2JSave*>(
                state->j2jSaveCursor);
#if PHARO_J2J_SAVE_V2
            savedResume = sv->addr();
#else
            savedResume = sv->resumeAddr;
#endif
        }
        fprintf(stderr, "[B5] #%zu SAVE sp=%p depth=%d "
                        "nArgs=%llu rcvr=0x%llx(%s) resume=%p "
                        "callerCM=0x%llx cls=%s sel=#%s\n",
                count, state->sp, state->j2jDepth,
                (unsigned long long)nArgs,
                (unsigned long long)state->receiver.rawBits(),
                rcvrKind.c_str(), savedResume,
                (unsigned long long)callerCM,
                cls.empty() ? "?" : cls.c_str(),
                sel.c_str());
    } else if (event == 2) {
        // Lookup selector + defining class of callerCM so the trace tells
        // you `ClassName>>selector` directly, no manual bisection needed.
        std::string sel;
        std::string cls;
        if (state->interp && callerCM > 0x10000) {
            Oop cm = Oop::fromRawBits(callerCM);
            sel = state->interp->memory().selectorOf(cm);
            cls = state->interp->classNameOfMethod(cm);
        }
        fprintf(stderr, "[B5] #%zu RET  sp=%p depth=%d "
                        "retVal=0x%llx callerCM=0x%llx savedArgs=%llu "
                        "cls=%s sel=#%s\n",
                count, state->sp, state->j2jDepth,
                (unsigned long long)extra1,
                (unsigned long long)callerCM, (unsigned long long)nArgs,
                cls.empty() ? "?" : cls.c_str(),
                sel.c_str());
    } else if (event == 3) {
        // Diagnostic event added 2026-04-22 to chase bug 14:
        // extra1 = resumeAddr (the tail-call target after J2J return)
        // extra2 = _sv->sp    (caller's sp captured at save time)
        fprintf(stderr, "[B5] #%zu TAIL resumeAddr=0x%llx savedSp=0x%llx\n",
                count, (unsigned long long)extra1, (unsigned long long)extra2);
    } else if (event == 4 || event == 5) {
        // Bug-14 event=4: returnReceiver detected SmallInt receiver.
        // Bug-14 event=5: returnTop detected SmallInt on TOS.
        // extra1 = retVal.bits (SmallInt)
        // extra2 = (uintptr_t)s->jitMethod
        uint64_t jmRaw = extra2;
        uint64_t cmOop = 0;
        std::string cls = "?", sel = "?";
        if (jmRaw && state->interp) {
            cmOop = *(uint64_t*)(uintptr_t)jmRaw;
            if (cmOop > 0x10000) {
                Oop cm = Oop::fromRawBits(cmOop);
                sel = state->interp->memory().selectorOf(cm);
                cls = state->interp->classNameOfMethod(cm);
            }
        }
        const char* tag = (event == 4) ? "RCVR" : "TOP";
        fprintf(stderr, "[B5-SMI-%s] #%zu retVal=0x%llx "
                        "jitMethod=0x%llx cmOop=0x%llx cls=%s sel=#%s "
                        "j2jDepth=%d sp=%p\n",
                tag, count, (unsigned long long)extra1,
                (unsigned long long)jmRaw, (unsigned long long)cmOop,
                cls.c_str(), sel.c_str(),
                state->j2jDepth, state->sp);
    } else {
        fprintf(stderr, "[B5] #%zu evt=%llu e1=0x%llx e2=0x%llx\n",
                count, (unsigned long long)event,
                (unsigned long long)extra1, (unsigned long long)extra2);
    }
}

extern "C" void jit_rt_return(JITState* state) {
    // exitReason and returnValue already set by the stencil.
    (void)state;
}

// Bug-14 diagnostic: called from the ASM trampoline's return path
// (TrampolineAsm.S, Ltramp_return) right before the save is popped.
// Logs the retVal being written + the popped save's key fields.
// Rate-limited and gated by PHARO_B5_TRACE.
extern "C" void pharo_jit_b5_tramp_ret(JITState* state, Interpreter::J2JSave* save) {
    if (!GET_DEBUG_BOOL(PHARO_B5_TRACE)) return;
    static size_t count = 0;
    count++;
    if (count > 3000) return;
    Oop retVal = state->returnValue;
    std::string kind = retVal.isSmallInteger() ? "SmI"
        : retVal.isObject() && state->interp
            ? state->interp->memory().classNameOf(retVal).c_str()
            : "other";
    // Decode the caller's method.
    uint64_t cmOop = 0;
    std::string cls = "?", sel = "?";
#if PHARO_J2J_SAVE_V2
    fprintf(stderr, "[B5-TRAMP-RET-ASM] #%zu retVal=0x%llx(%s) "
                    "save.sp=%p save.nArgs=%u save.resume=%p (V2)\n",
            count, (unsigned long long)retVal.rawBits(), kind.c_str(),
            save->sp, save->nArgs(), (void*)save->addr());
    (void)cmOop; (void)cls; (void)sel;
#else
    if (save->jitMethod && state->interp) {
        cmOop = save->jitMethod->compiledMethodOop;
        if (cmOop > 0x10000) {
            Oop cm = Oop::fromRawBits(cmOop);
            sel = state->interp->memory().selectorOf(cm);
            cls = state->interp->classNameOfMethod(cm);
        }
    }
    fprintf(stderr, "[B5-TRAMP-RET-ASM] #%zu retVal=0x%llx(%s) "
                    "save.sp=%p save.nArgs=%d save.resume=%p "
                    "callerCM=0x%llx cls=%s sel=#%s\n",
            count, (unsigned long long)retVal.rawBits(), kind.c_str(),
            save->sp, (int)save->sendArgCount, save->resumeAddr,
            (unsigned long long)cmOop, cls.c_str(), sel.c_str());
#endif
}

extern "C" void jit_rt_arith_overflow(JITState* state) {
    // Arithmetic overflow: restore entry SP and re-execute the whole method.
    // The interpreter will handle LargeInteger arithmetic.
    state->exitReason = ExitArithOverflow;

    // Diagnostic: count how often the fallback fires per method. Enabled by
    // JIT_ARITH_OFLOW_TRACE=1. Prints a periodic summary at 10k firings.
    if (g_debug.jitArithOflowTrace) {
        static size_t totalFirings = 0;
        totalFirings++;
        if (totalFirings <= 20 || (totalFirings % 100) == 0) {
            uint64_t methodOop = state->jitMethod ? state->jitMethod->compiledMethodOop : 0;
            std::string sel = state->interp ?
                state->interp->memory().selectorOf(Oop::fromRawBits(methodOop)) : "?";
            fprintf(stderr, "[ARITH-OFLOW] #%zu sel=#%s method=0x%llx sp=%p ip=%p\n",
                    totalFirings, sel.c_str(), (unsigned long long)methodOop,
                    (void*)state->sp, (void*)state->ip);
            fflush(stderr);
        }
    }
}

// Full-startup cross-method admit trace (PHARO_T1_XM_TRACE).  Called from the
// x86 cross-method inline-J2J admit just before the jmp to the callee, with the
// send receiver in recvBits.  Logs ONLY class receivers (the startup-corruption
// shape) — caller + callee selector + receiver class — rate-limited.  The last
// few before the ShouldNotImplement/cannot-have-variable-instances error name
// the corrupting caller/callee.
extern "C" void jit_rt_xm_fire_trace(uint64_t statep, uint64_t calleeEntryAddr,
                                     uint64_t recvBits) {
    if (!GET_DEBUG_BOOL(PHARO_T1_XM_TRACE)) return;
    JITState* state = reinterpret_cast<JITState*>(statep);
    Oop recv = Oop::fromRawBits(recvBits);
    if (!recv.isObject() || recv.rawBits() < 0x10000) return;
    Interpreter* interp = state->interp;
    if (!interp) return;
    std::string recvCls = interp->memory().classNameOf(recv);
    bool classLike = recvCls.size() > 6
        && recvCls.compare(recvCls.size() - 6, 6, " class") == 0;
    if (!classLike) return;
    static size_t n = 0;
    if (++n > 8000) return;
    auto* calleeJM = reinterpret_cast<jit::JITMethod*>(
        calleeEntryAddr - sizeof(jit::JITMethod));
    std::string calleeSel = interp->memory().selectorOf(
        Oop::fromRawBits(calleeJM->compiledMethodOop));
    std::string callerSel = state->method.isObject()
        ? interp->memory().selectorOf(state->method) : std::string("?");
    fprintf(stderr, "[XM-FIRE #%zu] caller=#%s callee=#%s recvCls=%s\n",
            n, callerSel.c_str(), calleeSel.c_str(), recvCls.c_str());
    fflush(stderr);
}

// Save-stack debug trace for the cross-method-send-bearing (Increment 2) bug.
// kind: 0=admit-PUSH 1=prelude-POP 2=resumeAfterCall.  Logs the save cursor
// delta (number of live saves) + depth + sp/receiver so a push/pop imbalance
// (the runaway-loop signature) is visible.  Gated on PHARO_T1_X86_J2J_DBG.
extern "C" void jit_rt_j2j_dbg(uint64_t statep, uint64_t kind, uint64_t id) {
    if (!GET_DEBUG_BOOL(PHARO_T1_X86_J2J_DBG)) return;
    static size_t n = 0;
    if (++n > 200) return;
    auto rdU = [&](int off) -> uint64_t {
        return *reinterpret_cast<uint64_t*>(statep + off); };
    uint64_t cursor = rdU(144);          // OFF_J2J_SAVE_CURSOR
    uint64_t entry  = rdU(312);          // OFF_J2J_ENTRY_CURSOR
    int32_t  depth  = *reinterpret_cast<int32_t*>(statep + 160);  // OFF_J2J_DEPTH
    uint64_t sp     = rdU(0);            // OFF_SP
    uint64_t recv   = rdU(8);            // OFF_RECEIVER
    long saves = (cursor >= entry && entry) ? (long)((cursor - entry) / 40) : -1;
    JITState* state = reinterpret_cast<JITState*>(statep);
    std::string sel = (state->interp && state->method.isObject())
        ? state->interp->memory().selectorOf(state->method) : std::string("?");
    const char* k = kind == 0 ? "PUSH" : kind == 1 ? "POP " : kind == 2 ? "RSUM" : "?";
    fprintf(stderr, "[J2J-DBG #%zu %s id=%llu] saves=%ld depth=%d cursor=%#llx "
                    "sp=%#llx recv=%#llx in=#%s\n",
            n, k, (unsigned long long)id, saves, depth,
            (unsigned long long)cursor, (unsigned long long)sp,
            (unsigned long long)recv, sel.c_str());
    fflush(stderr);
}

extern "C" void jit_rt_push_frame(JITState* state) {
    // J2J direct call: push an interpreter frame for GC root scanning.
    // Reads cachedTarget (method Oop), sendArgCount, ip from state.
    Interpreter* interp = state->interp;
    interp->incJ2JStencilCalls();
    interp->pushFrameForJIT(state);
}

extern "C" void jit_rt_pop_frame(JITState* state) {
    // J2J direct call: pop the interpreter frame after callee returns.
    Interpreter* interp = state->interp;
    interp->incJ2JStencilReturns();
    interp->popFrameForJIT(state);
}

// jit-may20b Step 10 followup: inline-prim 18 (basicNew:) — call
// primitiveNewWithArg directly from asmjit-T1 IC HIT instead of
// going through the chain-loop's prim path.  Skips IC dispatch +
// activateMethod + tryPrimitive setup; just does the alloc.
extern "C" uint64_t jit_rt_basic_new_with_arg(JITState* state) {
    if (!state || !state->interp) return 0;
    return state->interp->jitBasicNewWithArg(state);
}

// jit-may23 T4: basicNew 0-arg helper for asmjit-T1's primKind 17
// inline dispatch.
extern "C" uint64_t g_primBasicNewZero_hits = 0;
extern "C" uint64_t g_primBasicNewZero_bails = 0;
extern "C" uint64_t jit_rt_basic_new(JITState* state) {
    if (!state || !state->interp) return 0;
    return state->interp->jitBasicNew(state);
}

// jit-may22b Step 2: asmjit-T1 IC-HIT → Sista dispatch.  Allocates
// a fresh JITState on the C stack, sets it up for the callee
// method, calls the Sista fn, and propagates the return value back
// to the caller's state.sp.  Returns 1 on success, 0 on bail.
//
// state    = asmjit-T1's caller JITState.
// fnPtr    = Sista's compiled fn (bits 47:0 of caller's IC extras).
// methodBits = the cached method oop bits (icData[1]).
// nArgs    = number of args for the send.
extern "C" uint64_t g_t1SistaDispatch_attempts = 0;
extern "C" uint64_t g_t1SistaDispatch_hits     = 0;
extern "C" uint64_t jit_rt_t1_sista_dispatch(JITState* state,
                                              uint64_t fnPtr,
                                              uint64_t methodBits,
                                              uint64_t nArgs) {
    g_t1SistaDispatch_attempts++;
    if (!state || !state->interp || !fnPtr) return 0;
    return state->interp->jitT1SistaDispatch(state, fnPtr, methodBits, nArgs);
}

// jit-may22a B1: Sista self-recursive call helper.  Called from
// kSendInlineSelf lowering instead of jit_rt_sista_call_send.
// Skips sendSelector + step() machinery; directly recurses into
// the cached Sista fn for state.method.
extern "C" uint64_t g_sistaSelfRec_attempts = 0;
extern "C" uint64_t g_sistaSelfRec_hits     = 0;
extern "C" uint64_t jit_rt_sista_self_rec_call(JITState* state,
                                                 uint64_t nArgs,
                                                 uint64_t bcOffset) {
    g_sistaSelfRec_attempts++;
    if (!state || !state->interp) return 0;
    uint64_t r = state->interp->jitSistaSelfRecCall(state, nArgs, bcOffset);
    if (r) g_sistaSelfRec_hits++;
    return r;
}

// Safe-point recompile queue.  stencil_sendJ2J's inline path bumps
// callee count; when threshold crossed, calls this helper to enqueue
// the callee for recompile.  Drained by Interpreter::drainRecompileQueue
// at periodic safe points (preemption check, ~every 64K interp steps).
//
// Single-threaded VM — no atomic.  Bounded ring buffer of 32 slots;
// overflow is silently dropped (worst case: missed recompile, no
// correctness issue).
constexpr size_t kRecompileQueueSize = 32;
static uint64_t g_recompileQueue[kRecompileQueueSize] = {0};
static size_t g_recompileQueueHead = 0;  // next free slot
static size_t g_recompileQueueDrained = 0;  // total processed (diag)

extern "C" void jit_rt_recompile_queue(void* calleeJM) {
    if (!calleeJM) return;
    // PHARO_NO_J2J_INLINE_BUMP=1: kill switch — if set, the helper is
    // a no-op so any latent regression caused by the inline-bump path
    // can be bisected away without re-extracting stencils.
    if (GET_DEBUG_BOOL(PHARO_NO_J2J_INLINE_BUMP)) return;
    JITMethod* jm = reinterpret_cast<JITMethod*>(calleeJM);
    uint64_t methBits = jm->compiledMethodOop;
    if (methBits == 0) return;
    // Push to ring buffer.  If full, drop (caller can re-trigger by
    // bumping past threshold again — eventual consistency).
    size_t head = g_recompileQueueHead;
    if (head < kRecompileQueueSize) {
        // Dedup: skip if same method already queued.
        for (size_t i = 0; i < head; i++) {
            if (g_recompileQueue[i] == methBits) return;
        }
        g_recompileQueue[head] = methBits;
        noteJitOop(methBits);
        g_recompileQueueHead = head + 1;
    }
}

void JITRuntime::noteLateSpecBit(JITMethod* callerJM, uint64_t newExtra) {
    if (!callerJM || !callerJM->stats) return;
    // Only meaningful once the method has been recompiled at least once
    // and is now tier=2 (initial compile already missed this bit).
    if (callerJM->tier != 2) return;
    // One-shot cap: each method can only be re-recompiled once via this
    // path.  Without it, repeat IC fills could trigger an unbounded
    // recompile loop.
    if (callerJM->stats->flags & kLateSpecRecompiledOnce) return;
    // Already at-or-past threshold: queued (or about to drain).  Don't
    // pay the ring-buffer dedup scan on every subsequent IC fill while
    // we wait for the safe-point drain.
    if (callerJM->stats->lateSpecCount >= kLateSpecRecompileThreshold) return;

    // Default-on after bench-suite validation 2026-05-03 (parity with
    // and without across 5+ runs of sort/sieve/fib/dict/sum/factorial).
    // PHARO_NO_LATE_SPEC_RECOMPILE=1 to opt out.
    if (GET_DEBUG_BOOL(PHARO_NO_LATE_SPEC_RECOMPILE)) return;

    // Weight by classification value.  High-value bits (block-value,
    // multi-slot, returnsLiteral) unlock dedicated specialized stencils
    // worth a re-recompile on a single fill.  Plain J2J_ENTRY_BIT only
    // unlocks MonoJ2J spec (modest gain) — needs at least two fills to
    // be worth it.
    uint8_t weight = 0;
    if (newExtra & (1ULL << 59)) weight = 2;       // BLOCK_VALUE_BIT
    else if (newExtra & (1ULL << 57)) weight = 2;  // MULTI_SLOT
    else if (newExtra & (1ULL << 58)) weight = 2;  // RETURNS_LITERAL
    else if (newExtra & (1ULL << 60)) weight = 1;  // J2J_ENTRY_BIT
    if (weight == 0) return;

    uint16_t newCount = (uint16_t)callerJM->stats->lateSpecCount + weight;
    if (newCount > 0xFF) newCount = 0xFF;
    callerJM->stats->lateSpecCount = (uint8_t)newCount;

    if (callerJM->stats->lateSpecCount < kLateSpecRecompileThreshold) return;

    // Threshold crossed — queue for re-recompile.  Same ring buffer used
    // by the J2J inline-bump path (drained at safe points by Interpreter).
    uint64_t methBits = callerJM->compiledMethodOop;
    if (methBits == 0) return;
    size_t head = g_recompileQueueHead;
    if (head < kRecompileQueueSize) {
        for (size_t i = 0; i < head; i++) {
            if (g_recompileQueue[i] == methBits) return;  // already queued
        }
        g_recompileQueue[head] = methBits;
        noteJitOop(methBits);
        g_recompileQueueHead = head + 1;
    }
}

// T2 monomorphic IC counters
int g_t2ICHits = 0;
int g_t2ICMisses = 0;

// Tier 2 inline send helper.
// Called from MIR-generated code at each send site.
//
// Pre-conditions (set by MIR code before the CALL):
//   state->cachedTarget  = selector Oop
//   state->sendArgCount  = nArgs
//   state->sp             = stack pointer (vstack flushed, args pushed)
//   state->ip             = send bytecode address (for chain-loop fallback)
//
// Post-conditions on success (ExitNone):
//   state->sp adjusted (receiver+args popped, retval pushed)
//   state->exitReason = ExitNone
//
// Post-conditions on fallback:
//   state->exitReason = ExitSend (chain loop handles from scratch)
//   OR callee's non-ExitReturn reason (SavedFrame pushed for T2 caller)
extern "C" void jit_t2_send(JITState* state) {
    using namespace pharo;
    using namespace pharo::jit;

    static int t2SendDepth = 0;
    // A1 chain-loop continuation is implemented but gated behind
    // PHARO_T2_A1=1 because T2 itself is currently disabled by default
    // (MIR holds stale oops across GC — see commit b18e71e). Once the T2
    // GC issue is resolved, flip A1 on to replace the correctness-safe
    // always-bail with the chain-loop callee invocation.
    static bool a1Enabled = GET_DEBUG_BOOL(PHARO_T2_A1);

    Interpreter* interp = state->interp;
    ObjectMemory* mem = state->memory;

    // Depth guard: prevent unbounded C-stack growth from recursive T2 sends.
    if (t2SendDepth >= 200) {
        state->exitReason = ExitSend;
        return;
    }

    // Always-bail unless A1 is explicitly enabled. Correctness-safe default.
    if (!a1Enabled) {
        state->exitReason = ExitSend;
        return;
    }

    // A1: need J2J save slot for the caller so the chain loop can
    // materialize it on callee bail.
    if (!state->j2jSaveCursor || !state->j2jSaveLimit ||
        (uintptr_t)state->j2jSaveCursor + sizeof(Interpreter::J2JSave)
          > (uintptr_t)state->j2jSaveLimit) {
        state->exitReason = ExitSend;
        return;
    }
    Interpreter::J2JSave* saveEntry =
        reinterpret_cast<Interpreter::J2JSave*>(state->j2jSaveCursor);

    Oop selector = state->cachedTarget;
    int nArgs = state->sendArgCount;
    uint32_t bcLen = state->sendBCLength;
    Oop rcvr = state->sp[-(nArgs + 1)];

    t2SendDepth++;

    // --- T2 monomorphic IC: skip method lookup if receiver class matches ---
    Oop resolved;
    uint64_t* ic = reinterpret_cast<uint64_t*>(state->icDataPtr);
    if (ic && ic[0] != 0) {
        uint64_t bits = rcvr.rawBits();
        uint32_t classIdx = 0;
        if ((bits & 7) == 0 && bits != 0) {
            classIdx = static_cast<uint32_t>(
                *reinterpret_cast<uint64_t*>(bits) & 0x3FFFFFULL);
        } else if ((bits & 7) == 1) {
            classIdx = interp->jitRuntime().smallIntClassIdx;
        }
        if (classIdx != 0 && classIdx == static_cast<uint32_t>(ic[0])) {
            resolved = Oop::fromRawBits(ic[1]);
            g_t2ICHits++;
            goto ic_hit;
        }
    }

    {
        Oop rcvrClass = mem->classOf(rcvr);
        resolved = interp->lookupMethodForSend(selector, rcvrClass);
        if (!resolved.isObject() || resolved.rawBits() < 0x10000) {
            state->exitReason = ExitSend;
            t2SendDepth--;
            return;
        }
        g_t2ICMisses++;
        if (ic) {
            uint64_t bits = rcvr.rawBits();
            uint32_t classIdx = 0;
            if ((bits & 7) == 0 && bits != 0) {
                classIdx = static_cast<uint32_t>(
                    *reinterpret_cast<uint64_t*>(bits) & 0x3FFFFFULL);
            } else if ((bits & 7) == 1) {
                classIdx = interp->jitRuntime().smallIntClassIdx;
            }
            if (classIdx != 0) {
                ic[0] = classIdx;
                ic[1] = resolved.rawBits();
                noteJitOop(ic[1]);
            }
        }
    }

ic_hit:
    // Callee must be JIT-compiled to run here.
    MethodMap* mm = reinterpret_cast<MethodMap*>(state->methodMapPtr);
    JITMethod* jm = mm->lookup(resolved.rawBits());
    if (!jm || !jm->isExecutable()) {
        state->exitReason = ExitSend;
        t2SendDepth--;
        return;
    }

    // Primitive methods need the T1 prim prologue path; if neither tier has
    // one, bail so the interpreter runs the primitive cleanly.
    bool hasPrim = (jm->methodHeader >> 16) & 1;
    if (hasPrim && !jm->hasPrimPrologue) {
        state->exitReason = ExitSend;
        t2SendDepth--;
        return;
    }
    if (resolved.asObjectPtr()->classIndex() != interp->compiledMethodClassIdx()) {
        state->exitReason = ExitSend;
        t2SendDepth--;
        return;
    }

    // === Push J2JSave for CALLER before setting up callee state ===
    // On non-ExitReturn bail, we leave this entry in the pool and the chain
    // loop materializes it as a SavedFrame. On ExitReturn we pop it.
    // Use post-send IP so resume (via T2 dispatch table) lands at continueLabel.
    JITMethod* callerJM = state->jitMethod;
    saveEntry->sp           = state->sp;
    saveEntry->receiver     = state->receiver;
    saveEntry->tempBase     = state->tempBase;
#if PHARO_J2J_SAVE_V2
    {
        // Pack codeStart-resume with the post-send bcOffset + nArgs;
        // oversize bcOff falls to the materialize-only sentinel.
        uint64_t packed = 0;
        if (callerJM) {
            uint64_t bcOff = (uint64_t)((state->ip + bcLen)
                                        - callerJM->bcStart());
            if (bcOff <= 0xFFF && (unsigned)nArgs <= 15) {
                packed = reinterpret_cast<uint64_t>(callerJM->codeStart())
                       | (bcOff << 48)
                       | ((uint64_t)nArgs << 60);
            }
        }
        saveEntry->resumeAddr = packed;
    }
#else
    saveEntry->ip           = state->ip + bcLen;
    saveEntry->jitMethod    = callerJM;
    saveEntry->resumeAddr   = callerJM ? callerJM->codeStart() : nullptr;
    saveEntry->sendArgCount = nArgs;
#endif
    state->j2jSaveCursor += sizeof(Interpreter::J2JSave);
    state->j2jDepth++;
    state->j2jTotalCalls++;

    // === Set up CALLEE state ===
    ObjectHeader* methObj = resolved.asObjectPtr();
    Oop* fp = state->sp - (nArgs + 1);

    state->receiver = rcvr;
    state->literals = methObj->slots() + 1;
    state->tempBase = fp + 1;
    state->argCount = nArgs;
    state->jitMethod = jm;
    state->method = resolved;
    state->icDataPtr = nullptr;
    state->sendArgCount = 0;

    int numLits = static_cast<int>(jm->methodHeader & 0x7FFF);
    state->ip = methObj->bytes() + (1 + numLits) * 8;

    int totalTemps = jm->tempCount;
    if (__builtin_expect(nArgs < totalTemps, 0)) {
        Oop nil = mem->nil();
        for (int i = nArgs; i < totalTemps; i++) {
            *state->sp = nil;
            state->sp++;
        }
    }

    // Keep j2jSaveCursor/limit — callee may push deeper entries.
    state->yieldCountdown = 1000;

    // Prefer T2 code; fall back to T1 stencil for leaf / prim-prologue callees.
    JITRuntime& rt = interp->jitRuntime();
    void* t2code = hasPrim ? nullptr : rt.lookupTier2(resolved.rawBits());
    size_t gcBefore = mem->statistics().gcCount;
    if (t2code && t2code != (void*)1) {
        state->exitReason = ExitNone;
        state->returnValue = Oop::fromRawBits(0xDEAD0001ULL);
        ((void(*)(JITState*))t2code)(state);
    } else {
        JIT_CALL(jm->codeStart(), state);
        fsrLazyRefresh(*state);  // FSR M4
    }

    // GC during callee invalidates C-stack oops (selector, rcvr, etc.).
    // Our pushed save has GC-reachable oops (receiver, jitMethod-derived
    // compiledMethodOop) via the pool, which tryJITActivation scans.
    // State reflects callee — chain loop re-derives from Smalltalk stack.
    if (__builtin_expect(mem->statistics().gcCount != gcBefore, 0)) {
        state->exitReason = ExitSend;
        t2SendDepth--;
        return;
    }

    if (__builtin_expect(state->exitReason == ExitReturn, 1)) {
        // Fast path: pop our save, restore caller, return value on stack.
        state->j2jSaveCursor -= sizeof(Interpreter::J2JSave);
        state->j2jDepth--;
        // Session H: also pop BV-inline closure side-stack if this
        // J2JSave was a BV save.  Without this, BV-inlined blocks that
        // exit via this fast path (vs J2J_INLINE_RETURN_IMPL) leave
        // their saved closure on the stack — bvDepth grows and
        // closure_ stays wrong for subsequent interp execution.
        if (state->interp->bvIsBvSaveAtJ2jDepth_[state->j2jDepth]) {
            state->interp->bvIsBvSaveAtJ2jDepth_[state->j2jDepth] = false;
            if (state->interp->bvClosureSaveDepth_ > 0) {
                state->interp->setCurrentClosure(
                    state->interp->bvClosureSaveStack_[
                        --state->interp->bvClosureSaveDepth_]);
            }
            state->closure = state->interp->currentClosure();  // JSV_CLOSURE restore
        }

        Oop retVal = state->returnValue;
        state->sp = saveEntry->sp;
        state->receiver = saveEntry->receiver;
        state->tempBase = saveEntry->tempBase;
#if PHARO_J2J_SAVE_V2
        // V2: callerJM is still in scope (this is the same call frame
        // that pushed the save); restore identity from it and derive ip
        // from the packed bcOffset.
        state->jitMethod = callerJM;
        if (callerJM) {
            state->ip = callerJM->bcStart()
                + (saveEntry->resumeAddr ? saveEntry->bcOff() : 0);
            state->argCount = callerJM->argCount;
            // +16, NOT +8 (cascade-#3 root bug, found via the FSR
            // fact-check and confirmed by DNU forensics: with +8 the
            // literal frame is one slot off, so every literal send in
            // a resumed method dispatches a NEIGHBORING literal as its
            // selector — '#+' failing lookup on a SmallInteger).  All
            // other literals writers (incl. TrampolineAsm Lcall) use
            // compiledMethodOop + 16 = slots()+1 past the header word.
            state->literals = reinterpret_cast<Oop*>(
                callerJM->compiledMethodOop + 16);
            state->method = Oop::fromRawBits(callerJM->compiledMethodOop);
        }
#else
        state->jitMethod = saveEntry->jitMethod;
        state->ip = saveEntry->ip;
        if (saveEntry->jitMethod) {
            state->argCount = saveEntry->jitMethod->argCount;
            state->literals = reinterpret_cast<Oop*>(
                saveEntry->jitMethod->compiledMethodOop + 16);   // +16 not +8 (see V2 arm)
            state->method = Oop::fromRawBits(
                saveEntry->jitMethod->compiledMethodOop);
        }
#endif

        state->sp[-(nArgs + 1)] = retVal;
        state->sp -= nArgs;

        state->exitReason = ExitNone;
        t2SendDepth--;
        return;
    }

    // Callee bailed (ExitSend / ExitSendCached / ExitYield / etc.).
    // LEAVE our save in the pool; the chain loop will materialize it and
    // any deeper saves the callee pushed. State reflects callee — that's
    // the correct current frame for the interpreter to resume from.
    state->exitReason = ExitSend;
    t2SendDepth--;
    return;
}

// Out-of-line IC-miss megacache probe + exit-state setup.
// todo.md §2.5: factoring this out of stencil_sendJ2J's rarely-
// taken ic_miss branch shrinks the hot stencil body.  The branch
// executes only on IC miss (~1-2% of sends on warm code), so the
// call + indirection cost here is amortised.
//
// Returns:
//   0 = megacache miss, state already set for EXIT_SEND
//   1 = megacache hit, state set for EXIT_SEND_CACHED
//   2 = megacache hit with J2J entry — caller does inline
//       j2j_direct_call with *out_extra / *out_methodBits.
// Cold-IC fill helper for stencil's mega-cache-hit path.
//
// CURRENTLY DEAD — wired up but the stencil call site was reverted on
// 2026-05-03.  Even with a tier=2 + slot-0-empty inline gate, the
// per-fill W^X flip (pthread_jit_write_protect_np ~few hundred
// cycles) caused sieve x100 to regress 44ms → 87ms (2×) and sort
// 100K to drift 214ms → 220ms.  Same root cause as the prior failed
// attempt at full out-of-lining (todo.md §2.5).
//
// Kept in tree as scaffolding: the helper, _HOLE_RT_FILL_IC,
// helpers.fillIC, extract_stencils ID 18, and the JITCompiler
// wire-up are all in place.  To activate: re-add a call to
// _HOLE_RT_FILL_IC in stencils.cpp's mega-hit branch (and re-extract
// stencils).  Future approaches that could make activation viable:
//   1. Move IC entries out of MAP_JIT into a separate RW zone so
//      the W^X flip becomes free (matches Linux behaviour today).
//   2. Batch IC fills in a deferred queue, drained at safe points.
//   3. Reduce per-flip cost by switching to per-page mprotect on
//      Linux/x86 only (Apple Silicon has no per-region toggle).
//
// Helper itself is correct: handles W^X, decodes primitive index for
// BLOCK_VALUE_BIT (207/209), and bumps late-spec count via
// noteLateSpecBit.  Gated by PHARO_NO_MEGAHIT_IC_FILL=1 kill switch.
extern "C" void jit_rt_fill_ic(JITState* s, uint64_t* icData,
                                uint64_t lookupKey, uint64_t extra,
                                uint64_t methodBits) {
    fsrLazyRefresh(*s);  // FSR M4
    // PHARO_NO_MEGAHIT_IC_FILL=1: kill switch.  Set if the mega-cache
    // hit IC fill regresses a workload.
    if (GET_DEBUG_BOOL(PHARO_NO_MEGAHIT_IC_FILL)) return;
    if (!icData || methodBits == 0) return;
    if (!s || !s->interp) return;
    // PMS TRIPWIRE (design §6.1): this helper writes IC slot 0 with NO
    // link hook.  It is dead today (the emit never calls it).  If it is
    // ever reactivated while sites are linked, the patch mirror goes
    // stale -> silent wrong execution.  Reactivation must add a
    // linkSendSite call with the ownership-guard pattern first.
    if (s->interp->jitRuntime().numPatchedSites() > 0) {
        fprintf(stderr, "[PMS] FATAL: jit_rt_fill_ic called with %zu linked "
                "sites and no link hook — see docs/patched-ic-design.md §6.1\n",
                s->interp->jitRuntime().numPatchedSites());
        std::abort();
    }
    JITRuntime* jr = &s->interp->jitRuntime();
    if (!jr) return;
    constexpr uint64_t BLOCK_VALUE_BIT = 1ULL << 59;
    // Find first empty slot — re-check because another path may have
    // filled slot 0 between the stencil's check and this call (no
    // synchronization on single-threaded VM, but defense-in-depth).
    int firstEmpty = -1;
    for (int e = 0; e < 6; e++) {
        if (icData[e * 3] == 0) { firstEmpty = e; break; }
        if (icData[e * 3] == lookupKey) return;  // already classified
    }
    if (firstEmpty < 0) return;

    // Decode callee primitive to add BLOCK_VALUE_BIT for prim 207/209.
    Oop methodOop = Oop::fromRawBits(methodBits);
    if (methodOop.isObject() && methodBits > 0x10000) {
        ObjectHeader* mh = methodOop.asObjectPtr();
        Oop hdr = mh->slotAt(0);
        if (hdr.isSmallInteger()
                && ((hdr.asSmallInteger() >> 16) & 1)) {
            int primIdx = s->interp->primitiveIndexOf(methodOop);
            if (primIdx == 207 || primIdx == 209) {
                extra |= BLOCK_VALUE_BIT;
            }
        }
    }
    // SELF_REC_BIT (bit 56): callee CM == caller CM (self-recursive).
    // asmjit-T1's inline-J2J uses this to skip the runtime CM-oop compare.
    // Caller CM is at state.jitMethod->compiledMethodOop.
    constexpr uint64_t SELF_REC_BIT = 1ULL << 56;
    if (s->jitMethod) {
        JITMethod* callerJM = reinterpret_cast<JITMethod*>(s->jitMethod);
        if (callerJM->compiledMethodOop == methodBits) {
            extra |= SELF_REC_BIT;
        }
    }

    // 2026-05-03: IC entries are heap-allocated (RW always); no W^X
    // flip needed.
    if (GET_DEBUG_BOOL(PHARO_SP_DEPTH_TRAP) && s->interp) {
        pharo::Oop so18 = pharo::Oop::fromRawBits(icData[18]);
        pharo::Oop mo = pharo::Oop::fromRawBits(methodBits);
        std::string siteSel = (so18.isObject() && so18.rawBits() > 0x10000)
            ? s->interp->memory().oopToString(so18) : "?";
        std::string mSel = s->interp->memory().selectorOf(mo);
        if (siteSel != "?" && mSel != "?" && siteSel != mSel) {
            static int mm3 = 0;
            if (++mm3 <= 40)
                fprintf(stderr, "[IC-FILL-MM@rt1022] site=#%s cached=#%s\n",
                        siteSel.c_str(), mSel.c_str());
        }
    }
    icData[firstEmpty * 3]     = lookupKey;
    icData[firstEmpty * 3 + 1] = methodBits;
    noteJitOop(methodBits);
    icData[firstEmpty * 3 + 2] = extra;

    // Account for late-spec opportunity on tier=2 callers.  Same hook
    // used by upgradeICToJ2J / patchJITICAfterSend.
    if (s->jitMethod) {
        jr->noteLateSpecBit(reinterpret_cast<JITMethod*>(s->jitMethod), extra);
    }
}

// NOTE (2026-05-03): this helper is currently DEAD CODE.  Stencils
// inline the mega-cache probe themselves (stencils.cpp:1715-1762)
// because out-of-lining regressed array-fill 15-20% (todo.md §2.5).
// Kept for future experiments.  Any IC-fill changes that need to fire
// on the mega-cache hot path must be added inline in the stencil
// (or via a new _HOLE_RT_* runtime call invoked from there) — adding
// them to this function does nothing.
extern "C" int jit_rt_ic_miss(
    JITState* s, uint64_t* icData, uint64_t lookupKey,
    int nArgs, int bcOffset,
    uint64_t* out_extra, uint64_t* out_methodBits)
{
    fsrLazyRefresh(*s);  // FSR M4
    // Constants matching stencils.cpp
    constexpr uint64_t J2J_ENTRY_BIT  = 1ULL << 60;
    constexpr uint64_t J2J_ADDR_MASK  = 0x0000FFFFFFFFFFFFULL;
    // JITMethod header size used by stencils to find the methodObj
    // immediately before jitEntry (codeStart).
    constexpr int JM_SIZE_STENCIL = sizeof(JITMethod);
    constexpr int JM_STATE_OFFSET = 32;

    uint64_t selectorBits = icData[18];
    // Task #41: icData[18] is memset to zero on GC (stencil-probe safety —
    // the stencil IC loop derefs it as part of entry-slot iteration).
    // Recover the selector from the JIT method's side-channel array so the
    // megacache lookup doesn't bail out on every post-GC miss.  Don't
    // write the recovered value back into slot 18 — that would make the
    // stencil's null-check fall through to a crashing deref.
    if (selectorBits == 0 && s->jitMethod && s->jitMethod->numICEntries > 0) {
        JITMethod* jm = s->jitMethod;
        uint8_t* icStart = jm->icZoneStart();
        ptrdiff_t offset = reinterpret_cast<uint8_t*>(icData) - icStart;
        if (offset >= 0 && (offset % IC_BYTES_PER_SITE) == 0) {
            uint32_t siteIdx = static_cast<uint32_t>(offset / IC_BYTES_PER_SITE);
            if (siteIdx < jm->numICEntries) {
                if (uint64_t* sba = jm->selBitsArray()) {
                    selectorBits = sba[siteIdx];
                }
            }
        }
    }
    JITRuntime* jr = s->interp ? &s->interp->jitRuntime() : nullptr;
    if (selectorBits != 0 && jr) {
        MegaCacheEntry* cache = jr->megaCache();
        MegaCacheEntry* megaHit = nullptr;

        size_t hash = (size_t)(selectorBits ^ lookupKey) & (MegaCacheSize - 1);
        MegaCacheEntry* entry = &cache[hash];
        if (entry->selectorBits == selectorBits && entry->classIndex == lookupKey) {
            megaHit = entry;
        } else {
            size_t hash2 = (size_t)((selectorBits >> 3) ^ (lookupKey << 2) ^ lookupKey)
                           & (MegaCacheSize - 1);
            entry = &cache[hash2];
            if (entry->selectorBits == selectorBits && entry->classIndex == lookupKey) {
                megaHit = entry;
            }
        }
        if (megaHit) {
            if (megaHit->jitEntry != 0) {
                uint8_t* jm = reinterpret_cast<uint8_t*>(megaHit->jitEntry) - JM_SIZE_STENCIL;
                if (*(jm + JM_STATE_OFFSET) == 1) {
                    *out_extra = J2J_ENTRY_BIT | (megaHit->jitEntry & J2J_ADDR_MASK);
                    *out_methodBits = megaHit->methodBits;
                    return 2;
                }
            }
            s->cachedTarget = Oop::fromRawBits(megaHit->methodBits);
            s->icDataPtr = icData;
            s->sendArgCount = nArgs;
            s->ip = s->ip + bcOffset;
            s->exitReason = ExitSendCached;
            return 1;
        }
    }
    // Megacache miss
    s->icDataPtr = icData;
    s->sendArgCount = nArgs;
    s->ip = s->ip + bcOffset;
    s->exitReason = ExitSend;
    return 0;
}

// Pointer-object basicAt: for unhandled stencil_primAt formats
// (3 IndexableWithFixed, 4 Weak, 5 WeakWithFixed).  Computes
// fixedFieldCount via the receiver's class, validates the index,
// returns the slot oop.  Returns 1 on success (out written), 0 on
// OoB / bad receiver.  Stencil passes JITState* so we can reach
// memory via state->memory.
extern "C" int jit_rt_primat_ptr(JITState* s, uint64_t rcvBits,
                                  uint64_t i, uint64_t* out) {
    if (__builtin_expect(GET_DEBUG_BOOL(PHARO_JIT_FAIL_REASONS), 0)) {
        static int phn = 0;
        if (++phn <= 24)
            fprintf(stderr, "[PRIMAT-PTR-ENTRY] rcv=0x%llx i=%llu\n",
                (unsigned long long)rcvBits, (unsigned long long)i);
    }
    if ((rcvBits & 7) != 0 || rcvBits < 0x10000) return 0;
    auto* rh = reinterpret_cast<pharo::ObjectHeader*>(rcvBits);
    uint32_t fmt = (uint32_t)rh->format();
    size_t slotCount = rh->slotCount();

    // Format-coverage miss (anything but the fast fmt 3/4/5/9 paths
    // below): run the FULL primitive in C++.  Entering the Smalltalk
    // fallback body without a real attempt raises spurious
    // SubscriptOutOfBounds (Object>>at:'s body CANNOT retry — for
    // variable classes it unconditionally errors).  The 2026-05-19
    // sieve-gate bug, root-caused 2026-06-12.
    if (!(fmt == 9 || (fmt >= 3 && fmt <= 5))) {
        int fr16 = (int)s->interp->jitPrimAtFull(*s, rcvBits, (i << 3) | 1,
                                                 out, false, 0);
        if (__builtin_expect(GET_DEBUG_BOOL(PHARO_JIT_FAIL_REASONS), 0)
                && fmt >= 12 && fmt <= 15) {
            static int w16a = 0;
            if (++w16a <= 50)
                fprintf(stderr,
                    "[W16-AT] rcv=0x%llx fmt=%u slots=%zu i=%llu -> %d "
                    "out=0x%llx sp=%p sp[-3]=0x%llx sp[-2]=0x%llx "
                    "sp[-1]=0x%llx jm=%p ip=%p\n",
                    (unsigned long long)rcvBits, fmt, slotCount,
                    (unsigned long long)i, fr16, (unsigned long long)*out,
                    (void*)s->sp,
                    (unsigned long long)s->sp[-3].rawBits(),
                    (unsigned long long)s->sp[-2].rawBits(),
                    (unsigned long long)s->sp[-1].rawBits(),
                    (void*)s->jitMethod, (void*)s->ip);
        }
        return fr16;
    }

    // fmt 9: Indexable64 (DoubleWordArray, BoxedFloat64).  Each slot
    // holds one 64-bit word.  If the word fits in SmallInteger return
    // inline; otherwise allocate a LargePositiveInteger.
    if (fmt == 9) {
        if (i < 1 || i > slotCount) return 0;
        if (!s || !s->memory) return 0;
        pharo::ObjectMemory* mem = static_cast<pharo::ObjectMemory*>(s->memory);
        uint64_t bits = mem->fetchWord64((size_t)(i - 1),
            pharo::Oop::fromRawBits(rcvBits));
        if (bits <= (uint64_t)pharo::Oop::smallIntegerMax()) {
            *out = ((uint64_t)bits << 3) | 1;  // SmI tag
            return 1;
        }
        // Allocate LargePositiveInteger as 8-byte object.
        // Note: alloc may trigger GC.  We've already captured `bits`
        // locally, so the receiver moving doesn't affect us.  After
        // return, the stencil's J2J return path uses j2jSave entries
        // (already on the J2J pool which the GC walks) — safe.
        pharo::Oop intClass = mem->specialObject(
            pharo::SpecialObjectIndex::ClassLargePositiveInteger);
        uint32_t classIndex = mem->indexOfClass(intClass);
        pharo::Oop newOop = mem->allocateBytes(classIndex, 8);
        if (!newOop.isObject()) return 0;
        auto* nh = newOop.asObjectPtr();
        // Write little-endian
        for (int b = 0; b < 8; b++) {
            nh->bytes()[b] = (uint8_t)(bits >> (b * 8));
        }
        *out = newOop.rawBits();
        return 1;
    }

    // fmt 3/4/5: IndexableWithFixed / Weak.
    uint32_t classIdx = rh->classIndex();
    if (!s || !s->memory) return 0;
    pharo::ObjectMemory* mem = static_cast<pharo::ObjectMemory*>(s->memory);
    pharo::Oop classOop = mem->classAtIndex(classIdx);
    if (!classOop.isObject()) return 0;
    auto* classHdr = classOop.asObjectPtr();
    if (classHdr->slotCount() < 3) return 0;
    pharo::Oop instSpec = classHdr->slotAt(2);
    if (!instSpec.isSmallInteger()) return 0;
    size_t fixedFields = (size_t)(instSpec.asSmallInteger() & 0xFFFF);
    if (fixedFields > slotCount) return 0;
    size_t indexableSize = slotCount - fixedFields;
    if (i < 1 || i > indexableSize) return 0;
    size_t actualSlot = fixedFields + (i - 1);
    *out = rh->slots()[actualSlot].rawBits();
    return 1;
}

// SmallFloat64 + - * / (prims 541 542 549 550) for T1's primitive prologue
// when its inline path cannot answer: a BoxedFloat64 argument or result,
// or an argument that is no Float.  The interpreter's primitive exactly;
// 1 = state.returnValue holds the result oop (four arguments: Win64 passes
// no fifth in a register), 0 = the primitive fails, so the method body
// runs as its failure code.  Before this the prologue fell into the
// body for any of these, and the body (`^ aNumber adaptToFloat: self
// andSend: #*`) performed the same selector natively again: a recursion
// ~250 deep per seed that only the countdown stopped.
extern "C" int jit_rt_float_arith(JITState* s, uint64_t rcvBits, uint64_t argBits,
                                  uint64_t prim) {
    uint64_t result;
    if (!s->interp->jitFloatArith(rcvBits, argBits, (int)prim, &result)) return 0;
    s->returnValue = pharo::Oop::fromRawBits(result);
    return 1;
}

// Pointer-object basicSize helper for fmt 3/4/5/9.  Returns 1 on
// success with `*out` = untagged indexable size, 0 on bad receiver.
extern "C" int jit_rt_primsize_ptr(JITState* s, uint64_t rcvBits,
                                    uint64_t* out) {
    if ((rcvBits & 7) != 0 || rcvBits < 0x10000) return 0;
    auto* rh = reinterpret_cast<pharo::ObjectHeader*>(rcvBits);
    uint32_t fmt = (uint32_t)rh->format();
    size_t slotCount = rh->slotCount();

    // fmt 9: Indexable64 — slotCount IS the indexable size.
    if (fmt == 9) {
        *out = (uint64_t)slotCount;
        return 1;
    }
    // fmt 3/4/5: IndexableWithFixed / Weak.
    if (fmt != 3 && fmt != 4 && fmt != 5) return 0;
    if (!s || !s->memory) return 0;
    pharo::ObjectMemory* mem = static_cast<pharo::ObjectMemory*>(s->memory);
    uint32_t classIdx = rh->classIndex();
    pharo::Oop classOop = mem->classAtIndex(classIdx);
    if (!classOop.isObject()) return 0;
    auto* classHdr = classOop.asObjectPtr();
    if (classHdr->slotCount() < 3) return 0;
    pharo::Oop instSpec = classHdr->slotAt(2);
    if (!instSpec.isSmallInteger()) return 0;
    size_t fixedFields = (size_t)(instSpec.asSmallInteger() & 0xFFFF);
    if (fixedFields > slotCount) return 0;
    *out = (uint64_t)(slotCount - fixedFields);
    return 1;
}

// Pointer-object basicAt:put: for fmt 3/4/5.  Returns 1 on success,
// 0 on OoB / bad receiver / immutable.
extern "C" int jit_rt_primatput_ptr(JITState* s, uint64_t rcvBits,
                                     uint64_t i, uint64_t valBits) {
    if ((rcvBits & 7) != 0 || rcvBits < 0x10000) return 0;
    auto* rh = reinterpret_cast<pharo::ObjectHeader*>(rcvBits);
    uint64_t header = *reinterpret_cast<uint64_t*>(rcvBits);
    if (header & (1ULL << 23)) return 0;  // immutable (genuine fail -> body)

    // Format-coverage miss: this helper's body math assumes pointer
    // formats 3/4/5.  Anything else (fmt 24-31 CompiledMethod, byte
    // formats the prologue's value-range pretests rejected, fmt 9)
    // runs the FULL primitive — entering the Smalltalk fallback body
    // without a real attempt raises spurious errorImproperStore (the
    // 2026-05-19 sieve-gate bug, root-caused 2026-06-12).
    {
        uint32_t fmtPut = (uint32_t)rh->format();
        if (!(fmtPut >= 3 && fmtPut <= 5)) {
            uint64_t fullOut = 0;
            int fr = (int)s->interp->jitPrimAtFull(*s, rcvBits,
                (i << 3) | 1, &fullOut, true, valBits);
            if (__builtin_expect(GET_DEBUG_BOOL(PHARO_JIT_FAIL_REASONS), 0)
                    && fmtPut >= 12 && fmtPut <= 15) {
                static int w16p = 0;
                if (++w16p <= 50)
                    fprintf(stderr,
                        "[W16-ATPUT] rcv=0x%llx fmt=%u slots=%zu i=%llu "
                        "val=0x%llx -> %d\n",
                        (unsigned long long)rcvBits, fmtPut,
                        rh->slotCount(), (unsigned long long)i,
                        (unsigned long long)valBits, fr);
            }
            return fr;
        }
    }

    if (!s || !s->memory) return 0;
    pharo::ObjectMemory* mem = static_cast<pharo::ObjectMemory*>(s->memory);
    uint32_t classIdx = rh->classIndex();
    pharo::Oop classOop = mem->classAtIndex(classIdx);
    if (!classOop.isObject()) return 0;
    auto* classHdr = classOop.asObjectPtr();
    if (classHdr->slotCount() < 3) return 0;
    pharo::Oop instSpec = classHdr->slotAt(2);
    if (!instSpec.isSmallInteger()) return 0;
    size_t fixedFields = (size_t)(instSpec.asSmallInteger() & 0xFFFF);
    size_t slotCount = rh->slotCount();
    if (fixedFields > slotCount) return 0;
    size_t indexableSize = slotCount - fixedFields;
    if (i < 1 || i > indexableSize) return 0;
    size_t actualSlot = fixedFields + (i - 1);
    // storePointerUnchecked does the old→young write barrier
    // (remembered-set entry) as well as the store, so a young value
    // stored into an old array isn't collected by the next scavenge.
    // Prior code wrote the slot directly without the barrier, relying
    // on GC's full scan — correct but wasteful, and only safe because
    // the scavenge's promotion path also enumerated old objects.
    mem->storePointerUnchecked(actualSlot,
                               pharo::Oop::fromRawBits(rcvBits),
                               pharo::Oop::fromRawBits(valBits));
    return 1;
}

// Audit-gap closer for the JIT-emitted T1 inline setter (AsmjitT1.cpp:
// arm64 line 4431, x86 line 1929).  The setter writes recv->slot[i] = arg
// inline without the old→young remembered-set entry.  When opt-in via
// PHARO_T1_SETTER_BARRIER=1, the JIT emits a BLR to this helper right
// after the inline store; it records the receiver in rememberedSet_ when
// the write would cross an old→young boundary.
//
// Currently rememberedSet_ is dead infrastructure (see
// memory/jit_remembered_set_dead.md) — scavenge does an O(oldSpace) full
// scan instead.  Wiring this helper in is the first step to closing the
// audit gap so the scan can eventually be replaced with a remembered-set
// consume.
// Diagnostic counters for the setter-barrier audit.  Reported in the
// end-of-bench summary when PHARO_T1_SETTER_BARRIER=1.
extern "C" {
    size_t g_setterBarrier_calls = 0;       // total invocations
    size_t g_setterBarrier_skipImm = 0;     // value not an Oop, no-op
    size_t g_setterBarrier_skipSameGen = 0; // both same generation
    size_t g_setterBarrier_remembered = 0;  // actually marked
}

// Blocker #4 diagnostic: verify an inline at: read against the correct value.
// Called from the inline at: path (PHARO_T1_VERIFY_AT=1) with the receiver,
// tagged index, and the value the inline asm computed.  Recomputes the read in
// C++ and logs any mismatch.  Pure observation — does NOT change the result.
extern "C" void jit_rt_verify_inline_at(JITState* s, uint64_t rcvBits,
                                        uint64_t idxBits, uint64_t inlineVal) {
    static size_t reach = 0, mism = 0;
    reach++;
    if ((rcvBits & 7) != 0 || rcvBits < 0x10000) return;
    if ((idxBits & 7) != 1) return;
    uint64_t header = *reinterpret_cast<uint64_t*>(rcvBits);
    uint64_t fmt = (header >> 24) & 0x1F;
    if (fmt != 2) return;
    uint64_t slotCount = (header >> 56) & 0xFF;
    if (slotCount == 255) {
        uint64_t raw = *reinterpret_cast<uint64_t*>(rcvBits - 8);
        slotCount = (raw << 8) >> 8;
    }
    int64_t i = (int64_t)idxBits >> 3;
    if (i < 1 || (uint64_t)i > slotCount) return;
    uint64_t correct =
        reinterpret_cast<uint64_t*>(rcvBits + 8)[i - 1];
    if (correct != inlineVal && mism < 40) {
        mism++;
        fprintf(stderr,
            "[INLINE-AT-MISMATCH #%zu/%zu] rcv=0x%llx idx=%lld "
            "slotCount=%llu inline=0x%llx correct=0x%llx\n",
            mism, reach, (unsigned long long)rcvBits, (long long)i,
            (unsigned long long)slotCount,
            (unsigned long long)inlineVal, (unsigned long long)correct);
    }
    // Log the DISTINCT caller methods that do inline at: on small arrays
    // (blocker #4 culprit-hunt).  Gated separately so it can be left on.
    if (s && s->memory && GET_DEBUG_BOOL(PHARO_T1_LOG_AT_CALLERS)) {
        static std::set<std::string> seen;
        auto* mem = static_cast<pharo::ObjectMemory*>(s->memory);
        pharo::Oop meth = s->method;
        std::string sel = mem->selectorOf(meth);
        pharo::Oop rcvClassOop = mem->classOf(pharo::Oop::fromRawBits(rcvBits));
        std::string rcls = mem->nameOfClass(rcvClassOop);
        std::string key = sel + " | rcvCls=" + rcls
            + " | slots=" + std::to_string(slotCount);
        if (seen.insert(key).second) {
            fprintf(stderr, "[INLINE-AT-CALLER] caller=#%s %s\n",
                    sel.c_str(), key.c_str());
        }
    }
}

// Blocker #4 diagnostic: detect an inline-setter store whose slot index is
// OUT OF BOUNDS for the receiver's actual slot count (a wild heap write that
// would clobber an adjacent object).  The inline setter has no bounds check;
// a stale/wrong IC slot index would corrupt the heap.  Logs (does not fix).
extern "C" void jit_rt_check_setter_bounds(JITState* s, uint64_t rcvBits,
                                           uint64_t slotIdx, uint64_t valBits) {
    static size_t reach = 0, oob = 0;
    reach++;
    if ((rcvBits & 7) != 0 || rcvBits < 0x10000) return;
    uint64_t header = *reinterpret_cast<uint64_t*>(rcvBits);
    uint64_t slotCount = (header >> 56) & 0xFF;
    if (slotCount == 255) {
        uint64_t raw = *reinterpret_cast<uint64_t*>(rcvBits - 8);
        slotCount = (raw << 8) >> 8;
    }
    if (slotIdx >= slotCount && oob < 60) {
        oob++;
        const char* cn = "?";
        if (s && s->memory) {
            auto* mem = static_cast<pharo::ObjectMemory*>(s->memory);
            static thread_local std::string nm;
            nm = mem->classNameOf(pharo::Oop::fromRawBits(rcvBits));
            cn = nm.c_str();
        }
        fprintf(stderr,
            "[SETTER-OOB #%zu/%zu] rcv=0x%llx rcvCls=%s slotIdx=%llu "
            "slotCount=%llu val=0x%llx (WILD WRITE to recv+0x%llx)\n",
            oob, reach, (unsigned long long)rcvBits, cn,
            (unsigned long long)slotIdx, (unsigned long long)slotCount,
            (unsigned long long)valBits,
            (unsigned long long)((slotIdx + 1) * 8));
    }
}

// Blocker #4 trace: inline identityHash receiver + raw hash.
extern "C" void jit_rt_trace_idh(uint64_t recvBits, int64_t rawHash, JITState* s) {
    static size_t n = 0;
    if (n >= 4000) return;
    if (!s || !s->memory) return;
    auto* mem = static_cast<pharo::ObjectMemory*>(s->memory);
    pharo::Oop r = pharo::Oop::fromRawBits(recvBits);
    std::string cn = mem->classNameOf(r);
    std::string str = mem->oopToString(r);
    if (str.find("DefinedIn") != std::string::npos || str == "SystemOrganization") {
        n++;
        fprintf(stderr, "[IDH-INLINE] recv=%s(%s) recvBits=0x%llx rawHash=%lld\n",
                cn.c_str(), str.substr(0,16).c_str(), (unsigned long long)recvBits, (long long)rawHash);
    }
}

// Blocker #4 trace: log inline \\ (modulo) operands+result when the dividend is
// hash-sized (>1e6).  scanFor:'s probe start is (key hash \\ array size)+1; this
// reveals whether the hash dividend or the size divisor is wrong at the actual
// JIT computation.  a,b,result are UNTAGGED integers.
extern "C" void jit_rt_trace_mod(int64_t a, int64_t b, int64_t result, JITState* s) {
    static size_t n = 0;
    if ((b==11||b==7||b==5||b==13||b==17) && n < 50000) {
        n++;
        // Read the executing JIT method's selector + arg0 (scanFor:'s anObject).
        std::string sel = "?", recv = "?", arg = "?";
        if (s && s->memory && s->method.isObject()) {
            auto* mem = static_cast<pharo::ObjectMemory*>(s->memory);
            sel = mem->selectorOf(s->method);
            recv = mem->classNameOf(s->receiver);
            if (s->tempBase) {
                pharo::Oop a0 = s->tempBase[0];
                if (a0.isSmallInteger())
                    arg = "SmI:" + std::to_string(a0.asSmallInteger());
                else { arg = mem->classNameOf(a0) + ":" + mem->oopToString(a0).substr(0,16); }
            }
        }
        fprintf(stderr, "[MOD-inline] %lld \\\\ %lld = %lld  meth=#%s recvCls=%s arg0=%s\n",
                (long long)a, (long long)b, (long long)result,
                sel.c_str(), recv.c_str(), arg.c_str());
    }
}

// Blocker #4 test: sync C++ interpreter globals from the JITState at an inline-
// spec continuation point.
extern "C" void jit_rt_prim_body_entry(JITState* s, uint64_t primIdx) {
    // Diagnostic (PHARO_JIT_FAIL_REASONS): the prim prologue fell into
    // the Smalltalk fallback body — log what arrived.
    static int n = 0;
    if (++n > 24) return;
    uint64_t rcv = s->receiver.rawBits();
    uint64_t t0 = s->tempBase ? reinterpret_cast<uint64_t*>(s->tempBase)[0] : 0;
    int fmt = -1;
    if ((rcv & 7) == 0 && rcv >= 0x10000)
        fmt = (int)reinterpret_cast<pharo::ObjectHeader*>(rcv)->format();
    fprintf(stderr, "[PRIM-BODY-ENTRY] prim=%llu rcv=0x%llx fmt=%d temp0=0x%llx cls=%s\n",
        (unsigned long long)primIdx, (unsigned long long)rcv, fmt,
        (unsigned long long)t0,
        (rcv & 7) == 0 && rcv >= 0x10000 && s->interp
            ? s->interp->memory().classNameOf(pharo::Oop::fromRawBits(rcv)).c_str() : "?");
}

extern "C" void jit_rt_sync_globals(JITState* s) {
    if (s && s->interp) {
        static_cast<pharo::Interpreter*>(s->interp)->syncGlobalsFromJITState(*s);
    }
}

extern "C" void jit_rt_setter_write_barrier(JITState* s,
                                             uint64_t rcvBits,
                                             uint64_t valBits) {
    g_setterBarrier_calls++;
    if (!s || !s->memory) return;
    pharo::Oop rcv = pharo::Oop::fromRawBits(rcvBits);
    pharo::Oop val = pharo::Oop::fromRawBits(valBits);
    if (!rcv.isObject() || !val.isObject()) {
        g_setterBarrier_skipImm++;
        return;
    }
    auto* mem = static_cast<pharo::ObjectMemory*>(s->memory);
    if (mem->isOldObject(rcv.asObjectPtr())
        && mem->isYoungObject(val.asObjectPtr())) {
        mem->rememberObjectPublic(rcv);
        g_setterBarrier_remembered++;
    } else {
        g_setterBarrier_skipSameGen++;
    }
}

// Out-of-line array primitive handler for IC hit path.
// Called from sendJ2J stencil when primKind >= 14 (at:/at:put:/size).
// info = (primKind << 8) | nArgs
// Returns 1 on success (result written to sp), 0 on failure.
//
// Note: JITState uses pharo::Oop but stencils define their own Oop
// with public .bits field. We work with rawBits() here and use
// Oop::fromRawBits() to write back.
extern "C" uint64_t jit_rt_array_prim(JITState* s, uint64_t info) {
    uint8_t primKind = (uint8_t)(info >> 8);
    int nArgs = (int)(info & 0xFF);

    uint64_t rcvBits = s->sp[-(nArgs + 1)].rawBits();

    // PHARO_INLINE_PRIM_DEBUG=1: log every inline at: failure with the
    // index and the receiver's slot count.  Needed because primitive 60
    // is called inline from JIT code, bypassing Interpreter::primitiveAt.
    const bool inlineDbg = GET_DEBUG_BOOL(PHARO_INLINE_PRIM_DEBUG);
    static int inlineLog = 0;

    // Receiver must be an object pointer (tag == 0, not immediate)
    if ((rcvBits & 7) != 0 || rcvBits < 0x10000)
        return 0;

    uint64_t header = *reinterpret_cast<uint64_t*>(rcvBits);
    uint64_t fmt = (header >> 24) & 0x1F;
    uint64_t slotCount = (header >> 56) & 0xFF;
    if (slotCount == 255) {
        uint64_t raw = *reinterpret_cast<uint64_t*>(rcvBits - 8);
        slotCount = (raw << 8) >> 8;
    }

    if (primKind == 14) {
        // at: — read from Array or byte object
        uint64_t idxBits = s->sp[-nArgs].rawBits();
        if ((idxBits & 7) != 1) {
            if (inlineDbg && ++inlineLog <= 30) {
                fprintf(stderr,
                    "[INLINE-AT BADIDX #%d] idxBits=0x%llx (not SmI) "
                    "rcvFmt=%llu slots=%llu\n",
                    inlineLog, (unsigned long long)idxBits,
                    (unsigned long long)fmt, (unsigned long long)slotCount);
            }
            return 0;
        }
        int64_t i = (int64_t)idxBits >> 3;
        if (fmt == 2) {
            if (i < 1 || (uint64_t)i > slotCount) {
                if (inlineDbg && ++inlineLog <= 30) {
                    fprintf(stderr,
                        "[INLINE-AT OOB #%d] fmt=2 i=%lld slots=%llu rcv=0x%llx\n",
                        inlineLog, (long long)i,
                        (unsigned long long)slotCount,
                        (unsigned long long)rcvBits);
                }
                return 0;
            }
            Oop* slots = reinterpret_cast<Oop*>(rcvBits + 8);
            s->sp[-(nArgs + 1)] = slots[i - 1];
            s->sp -= nArgs;
            return 1;
        }
        if (fmt >= 16 && fmt <= 23) {
            uint64_t byteSize = slotCount * 8 - (fmt - 16);
            if (i < 1 || (uint64_t)i > byteSize) {
                if (inlineDbg && ++inlineLog <= 30) {
                    fprintf(stderr,
                        "[INLINE-AT OOB #%d] fmt=%llu(byte) i=%lld byteSize=%llu rcv=0x%llx\n",
                        inlineLog, (unsigned long long)fmt,
                        (long long)i, (unsigned long long)byteSize,
                        (unsigned long long)rcvBits);
                }
                return 0;
            }
            uint8_t byte = reinterpret_cast<uint8_t*>(rcvBits + 8)[i - 1];
            s->sp[-(nArgs + 1)] = Oop::fromRawBits(((uint64_t)byte << 3) | 1);
            s->sp -= nArgs;
            return 1;
        }
        if (fmt == 3 || fmt == 4 || fmt == 5 || fmt == 9) {
            // IndexableWithFixed / Weak / Indexable64 — delegate to the
            // class-lookup helper that the method-prologue path also uses.
            uint64_t out = 0;
            if (jit_rt_primat_ptr(s, rcvBits, (uint64_t)i, &out)) {
                s->sp[-(nArgs + 1)] = Oop::fromRawBits(out);
                s->sp -= nArgs;
                return 1;
            }
            return 0;
        }
        return 0;
    }

    if (primKind == 15) {
        // at:put: — write to Array or byte object
        uint64_t idxBits = s->sp[-nArgs].rawBits();
        Oop val = s->sp[-(nArgs - 1)];
        if ((idxBits & 7) != 1) return 0;
        if (header & (1ULL << 23)) return 0;  // immutable
        int64_t i = (int64_t)idxBits >> 3;
        if (fmt == 2) {
            if (i < 1 || (uint64_t)i > slotCount) return 0;
            Oop* slots = reinterpret_cast<Oop*>(rcvBits + 8);
            slots[i - 1] = val;
            s->sp[-(nArgs + 1)] = val;
            s->sp -= nArgs;
            return 1;
        }
        if (fmt >= 16 && fmt <= 23) {
            uint64_t valBits = val.rawBits();
            if ((valBits & 7) != 1) return 0;
            int64_t byteVal = (int64_t)valBits >> 3;
            if (byteVal < 0 || byteVal > 255) return 0;
            uint64_t byteSize = slotCount * 8 - (fmt - 16);
            if (i < 1 || (uint64_t)i > byteSize) return 0;
            reinterpret_cast<uint8_t*>(rcvBits + 8)[i - 1] = (uint8_t)byteVal;
            s->sp[-(nArgs + 1)] = val;
            s->sp -= nArgs;
            return 1;
        }
        if (fmt == 3 || fmt == 4 || fmt == 5) {
            // IndexableWithFixed / Weak — delegate to helper.
            if (jit_rt_primatput_ptr(s, rcvBits, (uint64_t)i, val.rawBits())) {
                s->sp[-(nArgs + 1)] = val;
                s->sp -= nArgs;
                return 1;
            }
            return 0;
        }
        return 0;
    }

    if (primKind == 16) {
        // size — return slot count or byte size
        uint64_t size;
        if (fmt == 2 || fmt == 9) {
            size = slotCount;
        } else if (fmt >= 16 && fmt <= 23) {
            size = slotCount * 8 - (fmt - 16);
        } else if (fmt == 3 || fmt == 4 || fmt == 5) {
            // IndexableWithFixed / Weak: size = slotCount - fixedFields.
            // Bug was: stencil_primSize and this inline path both fell
            // through for fmt 3, so basicSize on SparseLargeTable (and
            // every other fmt-3 class) JIT-compiled to ^0 (the source-
            // level fallback for "primitive failed").  That made
            // SparseLargeTable>>at: return defaultValue (0) because
            // noCheckAt:'s `chunkIndex > self basicSize` test thought
            // 1 > 0, dropping every Unicode lookup, isLetter, numArgs,
            // etc.  Interpreter::primitiveSize handled fmt 3 fine —
            // only the JIT inline path didn't.
            if (!s || !s->memory) return 0;
            auto* rh = reinterpret_cast<pharo::ObjectHeader*>(rcvBits);
            uint32_t classIdx = rh->classIndex();
            pharo::ObjectMemory* mem =
                static_cast<pharo::ObjectMemory*>(s->memory);
            pharo::Oop classOop = mem->classAtIndex(classIdx);
            if (!classOop.isObject()) return 0;
            auto* classHdr = classOop.asObjectPtr();
            if (classHdr->slotCount() < 3) return 0;
            pharo::Oop instSpec = classHdr->slotAt(2);
            if (!instSpec.isSmallInteger()) return 0;
            size_t fixedFields = (size_t)(instSpec.asSmallInteger() & 0xFFFF);
            if (fixedFields > slotCount) return 0;
            size = slotCount - fixedFields;
        } else {
            static int sizeFailLog = 0;
            if (GET_DEBUG_BOOL(PHARO_PRIMSIZE_DEBUG) && ++sizeFailLog <= 20) {
                fprintf(stderr,
                    "[INLINE-SIZE-FAIL #%d] rcvBits=0x%llx fmt=%llu slots=%llu\n",
                    sizeFailLog, (unsigned long long)rcvBits,
                    (unsigned long long)fmt, (unsigned long long)slotCount);
            }
            return 0;
        }
        static int sizeLog = 0;
        if (GET_DEBUG_BOOL(PHARO_PRIMSIZE_DEBUG) && ++sizeLog <= 30) {
            fprintf(stderr,
                "[INLINE-SIZE #%d] rcvBits=0x%llx fmt=%llu slots=%llu -> size=%llu sp[-1] was 0x%llx now=0x%llx\n",
                sizeLog, (unsigned long long)rcvBits,
                (unsigned long long)fmt, (unsigned long long)slotCount,
                (unsigned long long)size,
                (unsigned long long)s->sp[-(nArgs + 1)].rawBits(),
                (unsigned long long)((size << 3) | 1));
        }
        s->sp[-(nArgs + 1)] = Oop::fromRawBits((size << 3) | 1);
        s->sp -= nArgs;
        return 1;
    }

    return 0;
}

// Out-of-line new/new: primitive handler for IC hit path.
// Called from sendJ2J stencil when primKind == 17 (new) or 18 (new:).
// info = (primKind << 8) | nArgs
// Returns 1 on success (new object pushed to sp), 0 on failure.
extern "C" uint64_t jit_rt_new_prim(JITState* s, uint64_t info) {
    uint8_t primKind = (uint8_t)(info >> 8);
    int nArgs = (int)(info & 0xFF);

    // Receiver is the class (at sp[-(nArgs+1)])
    uint64_t classBits = s->sp[-(nArgs + 1)].rawBits();
    if ((classBits & 7) != 0 || classBits < 0x10000)
        return 0;  // Not an object

    // For new: (primKind 18), size arg must be a SmallInteger
    int64_t indexableSize = 0;
    if (primKind == 18) {
        uint64_t sizeBits = s->sp[-nArgs].rawBits();
        if ((sizeBits & 7) != 1) return 0;
        indexableSize = (int64_t)sizeBits >> 3;
        if (indexableSize < 0) return 0;
    }

    // Read class format (slot 2 of the class object)
    // Slot layout: [superclass, methodDict, format, ...]
    // format encodes: bits 0-15 = fixedSize, bits 16-20 = instSpec
    Oop* classSlots = reinterpret_cast<Oop*>(classBits + 8);  // skip header
    uint64_t fmtBits = classSlots[2].rawBits();  // format is slot 2
    if ((fmtBits & 7) != 1) return 0;  // format must be SmallInteger
    int64_t format = (int64_t)fmtBits >> 3;

    int instSpec = (int)((format >> 16) & 0x1F);
    size_t fixedSize = format & 0xFFFF;

    if (primKind == 17) {
        // new: fixed-size class only (instSpec 0 or 1)
        if (instSpec >= 2) return 0;
        indexableSize = 0;
    } else {
        // new:: variable-size class required (instSpec >= 2)
        if (instSpec < 2) return 0;
    }

    // Compute slot count based on instance specification
    size_t slotCount;
    bool isBytes = instSpec >= 16;
    if (isBytes) {
        // Byte-indexed (ByteString, ByteArray, etc.)
        slotCount = ((size_t)indexableSize + 7) / 8;
    } else if (instSpec >= 10 && instSpec <= 11) {
        // 32-bit words
        slotCount = ((size_t)indexableSize * 4 + 7) / 8;
    } else if (instSpec >= 12 && instSpec <= 15) {
        // 16-bit words
        slotCount = ((size_t)indexableSize * 2 + 7) / 8;
    } else if (instSpec == 9) {
        // 64-bit words
        slotCount = (size_t)indexableSize;
    } else {
        // Pointer-indexed (Array, etc.) or fixed+variable
        slotCount = fixedSize + (size_t)indexableSize;
    }

    // Limit: don't inline huge allocations
    if (slotCount > 1024) return 0;

    // Compute object format for header
    uint8_t objFormat;
    if (isBytes) {
        size_t padding = slotCount * 8 - (size_t)indexableSize;
        objFormat = (uint8_t)(16 + padding);  // ObjectFormat::Indexable8 + padding
    } else if (instSpec >= 12 && instSpec <= 15) {
        size_t padding = slotCount * 8 / 2 - (size_t)indexableSize;
        objFormat = (uint8_t)(12 + padding);
    } else if (instSpec >= 10 && instSpec <= 11) {
        size_t padding = slotCount * 8 / 4 - (size_t)indexableSize;
        objFormat = (uint8_t)(10 + padding);
    } else if (instSpec == 9) {
        objFormat = 9;
    } else if (slotCount == 0 && fixedSize == 0) {
        objFormat = 0;  // zero-size
    } else if (instSpec >= 2) {
        objFormat = 2;  // variable pointer (Array)
    } else {
        objFormat = 1;  // fixed pointer
    }

    // Need overflow slot for > 254 slots
    bool hasOverflow = slotCount >= 255;
    size_t headerSize = 8 + (hasOverflow ? 8 : 0);
    size_t totalSize = headerSize + slotCount * 8;
    totalSize = (totalSize + 7) & ~7ULL;
    if (totalSize < 16) totalSize = 16;

    // Get class index
    ObjectMemory& mem = s->interp->memory();
    uint32_t classIndex = mem.indexOfClass(Oop::fromRawBits(classBits));
    if (classIndex == 0) return 0;

    // Allocate: prefer EDEN (young, scavengeable); fall back to old space.
    // Overflow objects (>=255 slots) stay in old space — scavenge copy isn't
    // validated against the overflow-word layout (see allocateSlots).  Eden-full
    // sets needsScavenge_ (deferred to a safe point, never mid-call -> GC-safe),
    // and this allocation falls back to old space.  Was old-space-only, so
    // short-lived JIT-allocated objects skipped the young generation -> full-GC
    // pressure (the shallowCopy old-space trap).  Opt-out PHARO_T1_NO_EDEN_NEW.
    ObjectHeader* obj = nullptr;
    if (!hasOverflow && !GET_DEBUG_BOOL(PHARO_T1_NO_EDEN_NEW)) {
        obj = mem.allocateRawYoung(totalSize);  // commits edenFree_ on success
    }
    if (!obj) {
        uint8_t* freePtr = mem.oldSpaceFree();
        uint8_t* endPtr = freePtr + totalSize;
        if (endPtr > mem.oldSpaceEnd()) return 0;
        if (hasOverflow) {
            uint64_t* overflow = reinterpret_cast<uint64_t*>(freePtr);
            *overflow = slotCount | (0xFFULL << 56);
            obj = reinterpret_cast<ObjectHeader*>(freePtr + 8);
        } else {
            obj = reinterpret_cast<ObjectHeader*>(freePtr);
        }
        mem.setOldSpaceFreePointer(endPtr);  // commit old-space allocation
    }

    // Build header: slotCount | hash | format | classIndex | flags
    uint8_t headerSlots = hasOverflow ? 255 : (uint8_t)slotCount;
    uint64_t header = ObjectHeader::makeHeader(headerSlots, 0,
        static_cast<ObjectFormat>(objFormat), classIndex);
    *reinterpret_cast<uint64_t*>(obj) = header;

    // Zero-fill all slots (includes nil for pointer objects, 0 for bytes)
    if (slotCount > 0) {
        std::memset(reinterpret_cast<uint8_t*>(obj) + 8, 0, slotCount * 8);
    }

    // For pointer objects, fill with nil instead of zero
    if (!isBytes && instSpec < 9) {
        uint64_t nilBits = mem.nil().rawBits();
        if (nilBits != 0) {  // nil is Oop(0) in our encoding, so skip if 0
            Oop* slots = reinterpret_cast<Oop*>(reinterpret_cast<uint8_t*>(obj) + 8);
            for (size_t i = 0; i < slotCount; i++) {
                slots[i] = Oop::fromRawBits(nilBits);
            }
        }
    }

    // (allocation already committed above: eden via allocateRawYoung, or old space)

    // Convert to Oop
    Oop newObj = mem.oopFromPointer(obj);

    // PHARO_MNU_ALLOC_DBG=1: trace JIT-fast-path allocations of MNU.
    if (GET_DEBUG_BOOL(PHARO_MNU_ALLOC_DBG) && classIndex == 4307) {
        static int n = 0;
        n++;
        if (n <= 200 || (n % 1000 == 0)) {
            uint64_t methOop = s->jitMethod ? s->jitMethod->compiledMethodOop : 0;
            std::string sel = s->interp ?
                s->interp->memory().selectorOf(Oop::fromRawBits(methOop)) : "?";
            fprintf(stderr,
                "[MNU-JIT-NEW] #%d oop=0x%llx classIdx=%u in JIT method=#%s\n",
                n, (unsigned long long)newObj.rawBits(), classIndex, sel.c_str());
        }
    }

    // Push result: replace receiver (and arg for new:) with new object
    s->sp[-(nArgs + 1)] = newObj;
    s->sp -= nArgs;
    return 1;
}

// Inline block-value entry-prep helper for asmjit-T1.
//
// Called from the IC HIT path when BLOCK_VALUE_BIT (bit 59) is set
// on the IC extras.  Validates the closure structure, does a
// methodMap lookup for the compiledBlock's JM, then pushes the J2J
// save + sets up callee state + copies captured values.  Returns the
// block JIT-entry address on success (asmjit emit issues `br x0` to
// it); nullptr to bail to the chain loop.
//
// Gates applied (same as xmethod inline-J2J):
//   - receiver must be a heap object (not immediate, not nil)
//   - closure.numArgs (slot 2 SmI) must equal nArgs
//   - compiledBlock (slot 1) must be a heap object
//   - blockJM must be Compiled (state == 1)
//   - blockJM->numICEntries must be 0 (leaf, no chain-break risk)
//   - blockJM->isStubOnEntry must be false (would skip return prelude)
//   - blockJM->canBailMidMethod must be false (mid-bail corrupts caller)
//   - block must not have a primitive declared
//   - save stack must have room
//
// On success: a J2J save is pushed with save.resumeAddr = resumeAddr
// (caller's asmjit-T1 `afterSend` label).  state.{sp, receiver,
// tempBase, ip, literals, jitMethod, method, argCount} are updated
// for the callee.  state.j2jDepth and state.j2jTotalCalls are bumped.
// The asmjit emit just needs to `br x0` to enter the block's compiled
// code; the block's return prelude pops the save and tail-calls back
// to resumeAddr.
//
// Mirrors stencils.cpp:1642-1722 inline-block-value path, but uses
// the asmjit BR-prelude protocol instead of the stencil's C-call
// recursion model.
// Per-gate bail counters for debugging.
extern "C" uint64_t g_bvBail_rcv  = 0;
extern "C" uint64_t g_bvBail_slot = 0;
extern "C" uint64_t g_bvBail_cb   = 0;
extern "C" uint64_t g_bvBail_args = 0;
extern "C" uint64_t g_bvBail_lookup = 0;
extern "C" uint64_t g_bvBail_stub = 0;
extern "C" uint64_t g_bvBail_canBail = 0;
extern "C" uint64_t g_bvBail_prim = 0;
extern "C" uint64_t g_bvBail_savefull = 0;

extern "C" void jit_rt_pop_bv_closure(pharo::Interpreter*, int);  // fwd decl
// State-taking wrapper so the asm BV-return resume can pop the closure
// side-stack with a single x0=state arg (no OFF_INTERP/OFF_J2J_DEPTH in asm).
// j2jDepth is read AFTER the prelude popped the save (= the popped save's depth).
extern "C" void jit_rt_pop_bv_closure_state(JITState* s) {
    if (s && s->interp) jit_rt_pop_bv_closure(s->interp, (int)s->j2jDepth);
}

extern "C" void jit_rt_pop_bv_closure(pharo::Interpreter* interp,
                                      int callerJ2jDepth) {
    // Called from J2J_INLINE_RETURN_IMPL when popping a J2J save that
    // was a BV-inline.  callerJ2jDepth is the depth AFTER popping
    // (i.e., the save we just popped was at callerJ2jDepth).
    // Uses Interpreter's GC-walked side-stack (was thread_local global
    // pre-Session H, but those Oops weren't GC roots — saved closures
    // went stale after a GC inside the BV-inlined block).
    if (callerJ2jDepth >= 0 && callerJ2jDepth < 256
        && interp->bvIsBvSaveAtJ2jDepth_[callerJ2jDepth]) {
        interp->bvIsBvSaveAtJ2jDepth_[callerJ2jDepth] = false;
        if (interp->bvClosureSaveDepth_ > 0) {
            interp->setCurrentClosure(
                interp->bvClosureSaveStack_[--interp->bvClosureSaveDepth_]);
        }
    }
}

extern "C" { volatile void* g_bvDbgBlockEntry = nullptr; }  // TEMP: block codeStart for lldb (volatile: survive -O2)
extern "C" __attribute__((noinline)) void bvLldbHook(void* e) { __asm__ __volatile__("" :: "r"(e)); }  // TEMP lldb anchor (e=block entry in x0)
extern "C" __attribute__((noinline)) void bvEntryTrace(void* state, void* spReg, void* entry) {
    // TEMP: called from the BV emit right before `br x9` (block entry), gated PHARO_BV_DUMP_REAL.
    // Logs the corrupted entries (tempBase[0] is a heap obj -> block will read it as `a`).
    auto* s = reinterpret_cast<JITState*>(state);
    uint64_t t0 = s->tempBase[0].rawBits(), t1 = s->tempBase[1].rawBits();
    static void* cmpat2Entry = nullptr;
    if (t1 == 0x7a11f9 && t0 == 0x29 && !cmpat2Entry) cmpat2Entry = entry;  // record cmpat2:'s block
    if (entry == cmpat2Entry && cmpat2Entry && t0 != 0x29) {  // cmpat2:'s block, CORRUPTED entry
        static int n = 0;
        if (n++ < 8)
            fprintf(stderr, "[BVentry-BAD] state=%p spReg(x25)=%p entry=%p  s->tempBase=%p "
                    "t0=0x%llx t1=0x%llx  s->sp=%p s->sp[-2]=0x%llx s->sp[-1]=0x%llx\n",
                    state, spReg, entry, (void*)s->tempBase,
                    (unsigned long long)t0, (unsigned long long)t1,
                    (void*)s->sp, (unsigned long long)s->sp[-2].rawBits(),
                    (unsigned long long)s->sp[-1].rawBits());
    }
}
extern "C" void* jit_rt_inline_block_value_prep(JITState* s, int nArgs,
                                                 void* resumeAddr) {
    if (GET_DEBUG_BOOL(PHARO_BV_FORCE_BAIL)) return nullptr;  // BISECT: force always-bail (no HIT)
    {   // TEMP: isolate one controlled BV hit — gate on the last value: arg,
        // or (nArgs==0) the block's home receiver (closure.slot[3]).
        int onlyArg = GET_DEBUG_INT(PHARO_BV_ONLY_ARG);
        if (onlyArg != 0) {
            bool pass = false;
            if (nArgs >= 1) {
                pharo::Oop a0 = s->sp[-1];
                pass = a0.isSmallInteger() && a0.asSmallInteger() == onlyArg;
            } else {
                uint64_t rb = s->sp[-1].rawBits();   // closure at sp[-1] for nArgs==0
                if ((rb & 7) == 0 && rb >= 0x10000) {
                    auto* clo = reinterpret_cast<pharo::ObjectHeader*>(rb);
                    if (clo->slotCount() >= 4) {
                        pharo::Oop hr = clo->slotAt(3);
                        pass = hr.isSmallInteger() && hr.asSmallInteger() == onlyArg;
                    }
                }
            }
            if (!pass) return nullptr;
        }
    }
    if (GET_DEBUG_INT(PHARO_BV_ONLY_ARG) != 0) {   // TEMP UPDATE 20: log isolated call's input
        static int bvin = 0;
        if (bvin++ < 6) {
            fprintf(stderr, "[BVIN %d] nArgs=%d rcv(sp[-%d])=0x%llx a(sp[-2])=0x%llx "
                    "b(sp[-1])=0x%llx  [5=0x29 999999=0x7a11f9]\n",
                    bvin, nArgs, nArgs + 1,
                    (unsigned long long)s->sp[-(nArgs + 1)].rawBits(),
                    (unsigned long long)s->sp[-2].rawBits(),
                    (unsigned long long)s->sp[-1].rawBits());
        }
    }
    void* callerJM = s->jitMethod;
    // Receiver is at sp[-(nArgs+1)] — same as a regular send.
    uint64_t rcvBits = s->sp[-(nArgs + 1)].rawBits();
    if ((rcvBits & 7) != 0 || rcvBits < 0x10000) { g_bvBail_rcv++; return nullptr; }

    auto* closureObj = reinterpret_cast<pharo::ObjectHeader*>(rcvBits);
    if (closureObj->slotCount() < 4) { g_bvBail_slot++; return nullptr; }

    uint64_t compiledBlockBits = closureObj->slotAt(1).rawBits();
    if ((compiledBlockBits & 7) != 0 || compiledBlockBits < 0x10000)
        { g_bvBail_cb++; return nullptr; }

    uint64_t numArgsBits = closureObj->slotAt(2).rawBits();
    if ((numArgsBits & 7) != 1) { g_bvBail_args++; return nullptr; }
    int64_t closureNumArgs = (int64_t)numArgsBits >> 3;
    if (closureNumArgs != nArgs) { g_bvBail_args++; return nullptr; }

    if (GET_DEBUG_BOOL(PHARO_BV_TRACE_HITS) && nArgs == 2) {  // TEMP: cmpat2: leak probe
        static uint64_t cmpat2Block = 0;
        uint64_t aa = s->sp[-2].rawBits(), bb = s->sp[-1].rawBits();
        if (bb == 0x7a11f9 && aa == 0x29 && cmpat2Block == 0) cmpat2Block = compiledBlockBits;
        if (compiledBlockBits == cmpat2Block && cmpat2Block != 0) {
            static int c = 0; c++;
            int clodep = (int)s->interp->bvClosureSaveDepth_;
            if (c <= 3 || (c % 15000) == 0 || clodep > 1 || aa != 0x29)
                fprintf(stderr, "[BVleak c=%d] a=0x%llx j2jDepth=%d clodep=%d cursor=%p limit=%p\n",
                        c, (unsigned long long)aa, (int)s->j2jDepth, clodep,
                        (void*)s->j2jSaveCursor, (void*)s->j2jSaveLimit);
        }
    }

    auto* mm = reinterpret_cast<MethodMap*>(s->methodMapPtr);
    if (!mm) { g_bvBail_lookup++; return nullptr; }
    JITMethod* blockJM = mm->lookup(compiledBlockBits);
    if (!blockJM) {
        // Block not JIT-compiled yet.  Queue for initial compile at
        // the next safe-point drain.  Subsequent calls hit the cache.
        // The strict leaf-only gate below protects against chain-
        // break corruption that affected the earlier non-leaf attempts.
        extern JITRuntime* g_jitRuntimeForBlockValue;
        if (g_jitRuntimeForBlockValue) {
            pharo::Oop blockOop = pharo::Oop::fromRawBits(compiledBlockBits);
            g_jitRuntimeForBlockValue->queueInitialCompile(blockOop);
        }
        g_bvBail_lookup++;
        return nullptr;
    }
    if (GET_DEBUG_INT(PHARO_BV_ONLY_ARG) != 0 && nArgs == 2) {  // TEMP: dump cmpat block code
        static int blkd = 0;
        if (blkd++ == 0) {
            if (FILE* f = std::fopen("/tmp/jit_block.bin", "wb")) {
                std::fwrite(blockJM->codeStart(), 1, 256, f);
                std::fclose(f);
            }
            fprintf(stderr, "[BLKDUMP] block codeStart=%p numIC=%d tempCount=%d argCount=%d\n",
                    (void*)blockJM->codeStart(), (int)blockJM->numICEntries,
                    (int)blockJM->tempCount, (int)blockJM->argCount);
            if (GET_DEBUG_BOOL(PHARO_BV_DBGTRAP)) bvLldbHook(blockJM->codeStart());
        }
    }
    // Leaf-only gate: opt-in via PHARO_T1_INLINE_BLOCK_VALUE_NONLEAF=1.
    // Relaxed gate previously crashed after ~820 fires (iter N+16,
    // 2026-05-19 morning); the post-send-IP + splitPool + receiver-
    // sync + GC-J2J landings later that day may have resolved it.
    // F3-NL4: tighter non-leaf gate.  Allow blocks with up to N IC
    // entries (PHARO_T1_INLINE_BLOCK_VALUE_NONLEAF=1 currently means
    // "up to 1 IC entry by default").  Larger blocks have IC churn
    // and frequent chain-loop bails that make BV inline net-negative.
    // PHARO_T1_BV_MAX_IC=N tunes the threshold.
    if (!GET_DEBUG_BOOL(PHARO_T1_INLINE_BLOCK_VALUE_NONLEAF)
        && blockJM->numICEntries != 0) { g_bvBail_lookup++; return nullptr; }
    if (GET_DEBUG_BOOL(PHARO_T1_INLINE_BLOCK_VALUE_NONLEAF)
        && g_debug.t1BvMaxIC >= 0
        && blockJM->numICEntries > (uint16_t)g_debug.t1BvMaxIC) {
        g_bvBail_lookup++; return nullptr;
    }
    // F3-NL5: cap j2jDepth for non-leaf BV.  Nested BV inlines compound
    // save-push/restore overhead (~50ns × depth × calls).  For
    // collect 10x100K = 1M iterations × 2 nested BVs = 2M extra ops.
    // PHARO_T1_BV_MAX_DEPTH=N caps depth.  -1 = no cap.
    if (GET_DEBUG_BOOL(PHARO_T1_INLINE_BLOCK_VALUE_NONLEAF)
        && g_debug.t1BvMaxDepth >= 0
        && s->j2jDepth > g_debug.t1BvMaxDepth) {
        g_bvBail_savefull++; return nullptr;
    }
    if (blockJM->isStubOnEntry)    { g_bvBail_stub++; return nullptr; }
    if (blockJM->canBailMidMethod) { g_bvBail_canBail++; return nullptr; }
    if ((blockJM->methodHeader >> 16) & 1) { g_bvBail_prim++; return nullptr; }

    // F3-NL3: refuse BV inline when the block contains BlockReturnTop
    // (0x5E) or BlockReturnNil (0x5D) — those are non-local returns,
    // and the BV inline doesn't push a savedFrame for the block, so
    // interp's NLR chain walk can't find the home method's frame.
    // Pre-computed at JIT-compile time in blockJM->hasNLR; one bit
    // check at the call site, no per-call bytecode scan.
    if (blockJM->hasNLR) { g_bvBail_canBail++; return nullptr; }

    // 2026-06-20: refuse blocks that access a captured REMOTE temp vector
    // (0xFB/0xFC/0xFD).  When such a block is BV-inlined in a FOREIGN frame
    // (value'd from do:/collect:/etc.), the remote-temp store is loaded from a
    // stale frame base and the write to the captured variable is LOST -> the
    // BV-on startup runaway.  Pre-computed in blockJM->hasRemoteTemp.
    if (blockJM->hasRemoteTemp) { g_bvBail_canBail++; return nullptr; }

    {   // FIX 2026-06-20: bail multi-capture blocks (numCopied > PHARO_BV_MAX_CAP,
        // default 1).  cap>=2 blocks corrupt under BV inline in a foreign frame —
        // the JIT block mis-accesses the 2nd+ copied value (the C++ capture-copy
        // here matches activateBlock, so the defect is in the block's emitted
        // multi-copied-value reads).  MAX_CAP<=1 stops the BV-on startup runaway.
        int mc = GET_DEBUG_INT(PHARO_BV_MAX_CAP);
        if (mc >= 0) {
            int nc = (int)closureObj->slotCount() - 4;
            if (nc > mc) { g_bvBail_canBail++; return nullptr; }
        }
    }

    // Save stack space check.
    if ((uintptr_t)s->j2jSaveCursor >= (uintptr_t)s->j2jSaveLimit)
        { g_bvBail_savefull++; return nullptr; }

    // F3-NL3 bisection: PHARO_T1_INLINE_BLOCK_VALUE_MAX=N caps non-leaf
    // fires to the first N inlines.  N=0 disables non-leaf entirely;
    // higher N bisects to find the first inline that triggers the
    // hang.  Counted by g_blockValue_nonleaf_fires; only applied when
    // we'd be in the non-leaf gate path (blockJM->numICEntries != 0).
    static uint64_t g_blockValue_nonleaf_fires = 0;
    if (GET_DEBUG_BOOL(PHARO_T1_INLINE_BLOCK_VALUE_NONLEAF)
        && blockJM->numICEntries != 0) {
        if (g_debug.t1InlineBlockValueMax >= 0
            && g_blockValue_nonleaf_fires
               >= (uint64_t)g_debug.t1InlineBlockValueMax) {
            g_bvBail_lookup++;
            return nullptr;
        }
        g_blockValue_nonleaf_fires++;
    }

    // Push J2J save.  Layout per Interpreter::J2JSave (56 bytes):
    //   [0]=sp, [8]=receiver, [16]=tempBase, [24]=ip,
    //   [32]=jitMethod, [40]=resumeAddr, [48]=sendArgCount
    auto* save = reinterpret_cast<Interpreter::J2JSave*>(s->j2jSaveCursor);
    save->sp = s->sp;
    save->receiver = s->receiver;
    save->tempBase = s->tempBase;
#if PHARO_J2J_SAVE_V2
    {
        // BV-inline push: pack the resume with bcOff (pre-send ip, the
        // V1 convention for this path) + nArgs.
        auto* cjm = reinterpret_cast<JITMethod*>(callerJM);
        uint64_t packed = 0;
        if (cjm && resumeAddr) {
            uint64_t bcOff = (uint64_t)(s->ip - cjm->bcStart());
            if (bcOff <= 0xFFF && (unsigned)nArgs <= 15) {
                packed = reinterpret_cast<uint64_t>(resumeAddr)
                       | (bcOff << 48) | ((uint64_t)nArgs << 60);
            }
        }
        save->resumeAddr = packed;
        // JSV_CLOSURE (2026-06-13, Phase 2): the saved frame is the CALLER,
        // whose closure is the current one (s->closure, kept in sync with
        // interp->closure_).  The block being activated gets its own
        // s->closure below.
        save->closure = s->closure;
        // FIX 2026-06-20: the asm return prelude's DYNAMIC arg-pop (taken
        // whenever staticJ2JArgCount<0, which block-value forces) loads nArgs
        // from save[offset 48] (sendArgCount) — the same slot the x86 J2J push
        // writes (AsmjitT1.cpp:3349). The 40-byte V2 struct has no such field,
        // so this C++ helper never wrote it -> BV returns popped a GARBAGE
        // nArgs -> wrong sp -> the runaway. Write it here too. (Leaf-only BV
        // blocks => no nested save overwrites this overflow slot before the
        // return reads it; the pool has the same headroom the x86 push uses.)
        *reinterpret_cast<int32_t*>(
            reinterpret_cast<char*>(save) + 48) = nArgs;
    }
#else
    save->ip = s->ip;  // pre-send; matches xmethod default
    save->jitMethod = reinterpret_cast<JITMethod*>(callerJM);
    save->resumeAddr = reinterpret_cast<uint8_t*>(resumeAddr);
    save->sendArgCount = nArgs;
#endif
    s->j2jSaveCursor += sizeof(Interpreter::J2JSave);
    s->j2jDepth++;
    s->j2jTotalCalls++;

    // Session H 2026-05-25: sync interp's closure_ to this block.
    // activateBlock does `closure_ = block` at Interpreter.cpp:10568;
    // BV inline skips that, so the block ran with caller's closure_.
    // Side-stack the prior value so the BV-paired return path can
    // restore it.  Pop happens in a paired helper invoked from the
    // T1 resume continuation (see jit_rt_inline_block_value_post).
    pharo::Oop blockClosureOop = pharo::Oop::fromRawBits(rcvBits);
    int j2jDepthBefore = s->j2jDepth - 1;  // depth of THIS save
    if (j2jDepthBefore >= 0 && j2jDepthBefore < 256
        && s->interp->bvClosureSaveDepth_ < 256) {
        s->interp->bvClosureSaveStack_[s->interp->bvClosureSaveDepth_++] =
            s->interp->currentClosure();
        s->interp->bvIsBvSaveAtJ2jDepth_[j2jDepthBefore] = true;
        s->interp->setCurrentClosure(blockClosureOop);
        s->closure = blockClosureOop;  // JSV_CLOSURE: block's frame closure
    } else {
        // Guard tripped: the inlined block will run with the CALLER's
        // closure_ — silent state corruption if this ever fires (needs
        // 256-deep nested BV-inlined activations).  Loud, never silent
        // (silent-cap audit residue, closed 2026-07-04).
        static int bvGuardLog = 0;
        if (bvGuardLog++ < 20) {
            fprintf(stderr, "[BV-SAVE-GUARD] closure side-stack full "
                    "(j2jDepth=%d bvDepth=%d) — inlined block runs with "
                    "caller closure\n",
                    j2jDepthBefore, s->interp->bvClosureSaveDepth_);
        }
    }

    // Set up callee state.  Block's outer receiver is at closure[3].
    pharo::Oop blockRecv = closureObj->slotAt(3);
    Oop* fp = s->sp - (nArgs + 1);
    s->receiver = blockRecv;
    s->tempBase = fp + 1;
    if (GET_DEBUG_INT(PHARO_BV_ONLY_ARG) != 0 && nArgs == 2) {  // TEMP UPDATE 21
        static int td = 0;
        if (td++ < 24)
            fprintf(stderr, "[TBASE %d] t[0]=0x%llx t[1]=0x%llx  j2jDepth=%d cursor=%p "
                    "clodep=%d sp=%p\n", td,
                    (unsigned long long)s->tempBase[0].rawBits(),
                    (unsigned long long)s->tempBase[1].rawBits(),
                    (int)s->j2jDepth, (void*)s->j2jSaveCursor,
                    (int)s->interp->bvClosureSaveDepth_, (void*)s->sp);
    }

    auto* blockMethObj =
        reinterpret_cast<pharo::ObjectHeader*>(compiledBlockBits);
    s->literals = blockMethObj->slots() + 1;
    s->jitMethod = blockJM;
    s->method = pharo::Oop::fromRawBits(compiledBlockBits);
    s->argCount = blockJM->argCount;
    int numLits = (int)(blockJM->methodHeader & 0x7FFF);
    s->ip = reinterpret_cast<uint8_t*>(compiledBlockBits)
            + 8 + (1 + numLits) * 8;

    // Copy captured values from closure slots 4..N into the temp area
    // above the args, then nil-fill any remaining temps.
    uint64_t closureSlots = closureObj->slotCount();
    int numCopied = (closureSlots > 4) ? (int)(closureSlots - 4) : 0;
    // Get the REAL nil oop from ObjectMemory (rawBits is typically
    // 0x300000000, NOT 0).  Bug discovered 2026-05-19 iter N+16:
    // writing raw 0 as nil left temp slots with bits=0 which Pharo
    // image code reads as a different invalid value than nil.
    auto* mem = reinterpret_cast<pharo::ObjectMemory*>(s->memory);
    pharo::Oop nilOop = mem ? mem->nil() : pharo::Oop::fromRawBits(0);
    uint8_t totalTemps = blockJM->tempCount;
    Oop* spOut = s->sp;
    for (int t = nArgs; t < (int)totalTemps; t++) {
        if (t - nArgs < numCopied) {
            *spOut = closureObj->slotAt(4 + (t - nArgs));
        } else {
            *spOut = nilOop;
        }
        spOut++;
    }
    s->sp = spOut;

    if (GET_DEBUG_BOOL(PHARO_BV_TRACE_HITS)) {   // TEMP: characterize inlined blocks
        static int bvtn = 0;
        if (bvtn < 8000) {
            bvtn++;
            auto* mem2 = reinterpret_cast<pharo::ObjectMemory*>(s->memory);
            std::string rcls = mem2 ? mem2->classNameOf(s->receiver) : std::string("?");
            char capbuf[96] = "";
            if (numCopied > 0) {
                pharo::Oop cap0 = closureObj->slotAt(4);
                uint64_t cb = cap0.rawBits();
                if ((cb & 7) == 0 && cb >= 0x10000) {
                    auto* capObj = reinterpret_cast<pharo::ObjectHeader*>(cb);
                    if (capObj->slotCount() >= 1)
                        snprintf(capbuf, sizeof capbuf, " cap0@%llx[0]=%llx",
                                 (unsigned long long)cb,
                                 (unsigned long long)capObj->slotAt(0).rawBits());
                }
            }
            fprintf(stderr, "[BVHIT %d] rcvCls=%s nArgs=%d temps=%d cap=%d numIC=%d j2jd=%d clodep=%d%s\n",
                    bvtn, rcls.c_str(), nArgs, (int)totalTemps, numCopied,
                    (int)blockJM->numICEntries, (int)s->j2jDepth,
                    (int)s->interp->bvClosureSaveDepth_, capbuf);
        }
    }

    // Return the JIT entry address.  asmjit emit issues `br x0` to it.
    return reinterpret_cast<uint8_t*>(blockJM) + sizeof(JITMethod);
}

// Sista runtime helper for kBlockCreate.
//
// Called from Sista-compiled code via asmjit cc.invoke.  Mirrors the
// PushFullBlock interpreter handler — JIT'd code has pushed the
// block's copied values (and possibly an extra receiver) onto
// state->sp, then calls this helper.  We trampoline through
// Interpreter::jitSistaCreateFullBlock which syncs stackPointer_,
// invokes createFullBlockWithLiteral (allocates, may GC, pops the
// consumed operands, pushes the new block), then pops the block back
// off so subsequent compiled IR sees a clean stack.  The block oop is
// returned to the JIT'd caller via x0/r0.
//
// GC safety: the helper synchronizes interp state before the
// allocation, so the GC walker can find oops on the interp stack.
// JIT-side register-resident oops aren't walkable — callers of this
// helper must spill any live oops to interp stack before invoke.
//
// Today's use: kBlockCreate's lowering replaces the bail-only path
// with a real call here, so compiled execution can continue past
// PushFullBlock instead of exiting to the interpreter.
// Sista runtime helpers for Array operations — used by B2 splice.
extern "C" uint64_t jit_rt_sista_basic_size(JITState* state,
                                              uint64_t rcvBits) {
    if (!state || !state->interp) return 0;
    return state->interp->jitSistaBasicSize(state, rcvBits);
}

extern "C" uint64_t jit_rt_sista_basic_at(JITState* state,
                                            uint64_t rcvBits,
                                            uint64_t idxBits) {
    if (!state || !state->interp) return 0;
    return state->interp->jitSistaBasicAt(state, rcvBits, idxBits);
}

extern "C" uint64_t jit_rt_sista_basic_at_put(JITState* state,
                                                uint64_t rcvBits,
                                                uint64_t idxBits,
                                                uint64_t valBits) {
    if (!state || !state->interp) return 0;
    return state->interp->jitSistaBasicAtPut(state, rcvBits, idxBits,
                                              valBits);
}

// B-1 helper: synchronously invoke a send and return its result.
// Replaces the old kSendUnspeculated bail-and-exit path so compiled
// code can continue after sends.  See jitSistaCallSend in
// Interpreter.cpp for caveats around NLR / process switches / GC.
// jit-may23d W7: shortcut for `Integer>>even` and `Integer>>odd` on
// SmI receivers.  Bench-suite's `select: [:e | e even]` calls `even`
// 1M+ times through this helper; the per-call activation + run +
// return chain is ~150ns.  Recognizing the selector + SmI receiver
// and computing inline saves that overhead.
extern "C" uint64_t g_sistaShortcut_evenOdd_hits = 0;

// ---- Sista accumulator verify-on-store/load (debug localizer, gated by
//      PHARO_SISTA_VERIFY_STORE / PHARO_SISTA_VERIFY_LOAD) ----
// Catches the factorial miscompile: a monotonic LargeInteger accumulator
// (acc, strictly growing via acc := acc * nex) that SHRINKS mid-loop.  The
// ring records only Large-valued (byte-object) loads/stores, so it's
// dominated by the accumulator; on a shrinking store we dump the ring so the
// LOAD byte-size right before the bad STORE distinguishes "multiply produced
// wrong" (load big, store small) from "memory corrupted between store+load"
// (load already small).
namespace {
struct SistaVerifyEvent { bool isStore; uint32_t tempIdx; uint64_t methodBits; size_t byteSize; };
static SistaVerifyEvent g_sistaVerifyRing[64] = {};
static int g_sistaVerifyRingPos = 0;
static std::unordered_map<uint64_t, size_t> g_sistaLastStore;  // key -> last STORE byte-size
static int g_sistaAnomalyLogged = 0;

static inline size_t sistaByteSizeOf(Oop val) {
    if (val.isObject() && val.rawBits() > 0x10000) {
        auto* hdr = val.asObjectPtr();
        if (hdr->isBytesObject()) return hdr->byteSize();
    }
    return 0;
}
static inline uint64_t sistaVerifyKey(JITState* s, uint64_t tempIdx) {
    return s->method.rawBits() + tempIdx * 0x9E3779B97F4A7C15ULL;
}
static void sistaVerifyPush(JITState* s, uint64_t tempIdx, size_t bs, bool isStore) {
    g_sistaVerifyRing[g_sistaVerifyRingPos] =
        { isStore, (uint32_t)tempIdx, s->method.rawBits(), bs };
    g_sistaVerifyRingPos = (g_sistaVerifyRingPos + 1) & 63;
}
static void sistaVerifyDump(JITState* s, const char* why) {
    fprintf(stderr, "[SISTA-VERIFY-DUMP] %s -- recent Large load/store events (oldest first):\n", why);
    for (int i = 0; i < 64; i++) {
        int idx = (g_sistaVerifyRingPos + i) & 63;
        auto& e = g_sistaVerifyRing[idx];
        if (e.methodBits == 0) continue;
        std::string sel = s->interp
            ? s->interp->memory().selectorOf(Oop::fromRawBits(e.methodBits)) : std::string("?");
        fprintf(stderr, "    %s #%s temp=%u bytes=%zu\n",
            e.isStore ? "STORE" : "LOAD ", sel.c_str(), e.tempIdx, e.byteSize);
    }
}
}  // namespace

static int g_sistaVerifyEventLog = 0;
extern "C" void jit_rt_sista_verify_store(JITState* state, uint64_t tempIdx) {
    if (!state || !state->tempBase) return;
    size_t bs = sistaByteSizeOf(state->tempBase[tempIdx]);
    if (bs > 0) {
        sistaVerifyPush(state, tempIdx, bs, true);
        if (g_sistaVerifyEventLog < 120) {
            g_sistaVerifyEventLog++;
            std::string sel = state->interp
                ? state->interp->memory().selectorOf(state->method) : std::string("?");
            fprintf(stderr, "[SISTA-EVT] STORE #%s temp=%llu bytes=%zu\n",
                sel.c_str(), (unsigned long long)tempIdx, bs);
        }
    }
    uint64_t key = sistaVerifyKey(state, tempIdx);
    auto it = g_sistaLastStore.find(key);
    size_t prev = (it != g_sistaLastStore.end()) ? it->second : 0;
    if (prev >= 32 && bs > 0 && bs < prev && g_sistaAnomalyLogged < 8) {
        g_sistaAnomalyLogged++;
        std::string sel = state->interp
            ? state->interp->memory().selectorOf(state->method) : std::string("?");
        fprintf(stderr,
            "[SISTA-STORE-ANOMALY] #%s temp=%llu prevStoreBytes=%zu newStoreBytes=%zu "
            "(monotonic accumulator shrank at a store)\n",
            sel.c_str(), (unsigned long long)tempIdx, prev, bs);
        sistaVerifyDump(state, "store-anomaly");
    }
    g_sistaLastStore[key] = bs;
}

extern "C" void jit_rt_sista_verify_load(JITState* state, uint64_t tempIdx) {
    if (!state || !state->tempBase) return;
    size_t bs = sistaByteSizeOf(state->tempBase[tempIdx]);
    if (bs > 0) {
        sistaVerifyPush(state, tempIdx, bs, false);
        if (g_sistaVerifyEventLog < 120) {
            g_sistaVerifyEventLog++;
            std::string sel = state->interp
                ? state->interp->memory().selectorOf(state->method) : std::string("?");
            fprintf(stderr, "[SISTA-EVT] LOAD  #%s temp=%llu bytes=%zu\n",
                sel.c_str(), (unsigned long long)tempIdx, bs);
        }
    }
}

extern "C" uint64_t jit_rt_sista_call_send(JITState* state,
                                             uint64_t selBits,
                                             uint64_t nArgs) {
    if (!state || !state->interp) return 0;
    if (GET_DEBUG_BOOL(PHARO_SISTA_HELPER_FORCE_BAIL)) return 0;
    // W7: even/odd shortcut.  Pre-check before the full send.
    if (nArgs == 0 && !GET_DEBUG_BOOL(PHARO_SISTA_NO_SHORTCUT_EVEN_ODD)) {
        // Receiver was just pushed at sp[-1] by the helper's caller.
        Oop* sp = state->sp;
        Oop rcvr = sp[-1];
        if (rcvr.isSmallInteger()) {
            // Selector must be #even or #odd interned symbol.
            // Compare against pre-fetched bytes.  Cheap path:
            // compare raw Oop bits against cached values.
            // Lookup interned symbol via memory_.
            Oop sel = Oop::fromRawBits(selBits);
            if (sel.isObject() && sel.rawBits() > 0x10000) {
                auto* hdr = sel.asObjectPtr();
                if (hdr->isBytesObject()) {
                    size_t bs = hdr->byteSize();
                    const uint8_t* bytes = hdr->bytes();
                    bool isEven = (bs == 4
                                   && bytes[0] == 'e'
                                   && bytes[1] == 'v'
                                   && bytes[2] == 'e'
                                   && bytes[3] == 'n');
                    bool isOdd  = (bs == 3
                                   && bytes[0] == 'o'
                                   && bytes[1] == 'd'
                                   && bytes[2] == 'd');
                    if (isEven || isOdd) {
                        // Compute (val & 1) and compare:
                        // bits & 9 == 1 → even (val low bit = 0).
                        // bits & 9 == 9 → odd (val low bit = 1).
                        uint64_t bits = rcvr.rawBits();
                        bool low_zero = (bits & 9) == 1;
                        bool result = isEven ? low_zero : !low_zero;
                        // Pop rcvr, push result.
                        auto* memMgr =
                            reinterpret_cast<ObjectMemory*>(state->memory);
                        Oop resultOop = result
                            ? memMgr->trueObject()
                            : memMgr->falseObject();
                        sp[-1] = resultOop;
                        // sp is already past the recv; no movement needed.
                        // Hmm actually caller pushed rcvr THEN bumped sp.
                        // We want to LEAVE result on stack at the position
                        // the standard send would put it.  The standard
                        // send pops nArgs+1 (= 1 here) and pushes result.
                        // So result should be at sp[-1] (same slot).
                        // sp doesn't move.
                        state->sp = sp;
                        g_sistaShortcut_evenOdd_hits++;
                        return resultOop.rawBits();
                    }
                }
            }
        }
    }
    return state->interp->jitSistaCallSend(state, selBits, nArgs);
}

// Diagnostic (blocker #4, PHARO_SISTA_VERIFY_INLINE): the caller pushed
// [rcvr, args...] at state->sp, exactly as for jit_rt_sista_call_send.  Do the
// REAL send, compare its result against the speculated inlined value, log any
// mismatch (this catches a wrong speculative inline VALUE that flag-bisection
// cannot localize), and return the REAL value so execution stays correct.
extern "C" uint64_t jit_rt_sista_verify_inline(JITState* state,
                                                uint64_t speculatedBits,
                                                uint64_t selBits,
                                                uint64_t nArgs) {
    if (!state || !state->interp) return speculatedBits;
    // Caller pushed [rcvr, arg0..arg_{nArgs-1}] starting at origSp.
    Oop* origSp = state->sp - (1 + (long)nArgs);
    Oop rcvr = origSp[0];
    uint64_t realBits = jit_rt_sista_call_send(state, selBits, nArgs);
    // Undo the push + the send's net stack effect — the inline is SSA, the
    // real result lives only in our return value.
    state->sp = origSp;
    uint64_t result = (realBits != 0) ? realBits : speculatedBits;
    if (realBits != 0 && realBits != speculatedBits) {
        auto* mem = reinterpret_cast<ObjectMemory*>(state->memory);
        std::string sel = "?", rcls = "?";
        Oop selOop = Oop::fromRawBits(selBits);
        if (mem) {
            sel = mem->oopToString(selOop);
            rcls = mem->classNameOf(rcvr);
        }
        fprintf(stderr,
            "[INLINE-MISMATCH] sel=#%s rcvrCls=%s speculated=0x%llx real=0x%llx\n",
            sel.c_str(), rcls.c_str(),
            (unsigned long long)speculatedBits, (unsigned long long)realBits);
    }
    return result;
}

// SpecialSend (0x70-0x7F) variant of the helper-send.  Selector lives
// in the global SpecialSelectorsArray, slot (ssIdx + 16) * 2.
// Resolves the selector once per call and routes through the same
// jitSistaCallSend path.  Lets Sista lift past SpecialSends for the
// Phase 6 body-triplet splice (which needs to reach preLoopStart even
// when the prologue has SpecialSend sends like `OC new`).
extern "C" uint64_t jit_rt_sista_special_call_send(JITState* state,
                                                    uint64_t ssIdx,
                                                    uint64_t nArgs) {
    if (!state || !state->interp || !state->memory) return 0;
    if (GET_DEBUG_BOOL(PHARO_SISTA_HELPER_FORCE_BAIL)) return 0;
    Oop ssArrayOop = state->memory->specialObject(
        SpecialObjectIndex::SpecialSelectorsArray);
    if (!ssArrayOop.isObject() || ssArrayOop.rawBits() < 0x10000) return 0;
    ObjectHeader* ssHdr = ssArrayOop.asObjectPtr();
    size_t selSlot = (size_t)(ssIdx + 16) * 2;
    if (selSlot >= ssHdr->slotCount()) return 0;
    Oop sel = ssHdr->slotAt(selSlot);
    if (sel.isNil()) return 0;
    return state->interp->jitSistaCallSend(state, sel.rawBits(), nArgs);
}

// kStoreInstVar lowering helper: write a value into a heap object's
// instance-variable slot with the safety guards setReceiverInstVar
// uses.  Returns 1 on success, 0 if the store was refused (non-object
// / immutable / bytes / OOB).  See Interpreter::jitStoreInstVar for
// the full guard set.
extern "C" uint64_t jit_rt_store_inst_var(JITState* state,
                                            uint64_t recvBits,
                                            uint64_t ivarIdx,
                                            uint64_t valBits) {
    if (!state || !state->interp) return 0;
    return state->interp->jitStoreInstVar(
        Oop::fromRawBits(recvBits), ivarIdx,
        Oop::fromRawBits(valBits));
}

// Compiled splice's per-iter SmI tag-check, on miss, invokes this helper
// instead of bailing to PushFullBlock — preserving iters 0..startIdx-1
// of correct work.  See Interpreter::jitSistaCompleteArrayDoAccum.
extern "C" uint64_t jit_rt_sista_complete_array_do_accum(
    JITState* state,
    uint64_t rcvBits,
    uint64_t vecBits,
    uint64_t slotByteOff,
    uint64_t startIdx,
    uint64_t accBits,
    uint64_t arithCode) {
    if (!state || !state->interp) return 0;
    if (GET_DEBUG_BOOL(PHARO_SISTA_DOACCUM_FORCE_BAIL)) return 0;
    return state->interp->jitSistaCompleteArrayDoAccum(
        state, rcvBits, vecBits, slotByteOff, startIdx, accBits,
        arithCode);
}

// Sista deopt-with-resume completion helper for canonical-shape
// kCountedLoopInjectInto.  Same architecture as do-accum's helper but
// for `[:acc :e | acc OP e]` blocks; returns final accumulator.
extern "C" uint64_t jit_rt_sista_complete_array_inject_into(
    JITState* state,
    uint64_t rcvBits,
    uint64_t startIdx,
    uint64_t accBits,
    uint64_t arithCode) {
    if (!state || !state->interp) return 0;
    if (GET_DEBUG_BOOL(PHARO_SISTA_INJECT_RESUME_FORCE_BAIL)) return 0;
    return state->interp->jitSistaCompleteArrayInjectInto(
        state, rcvBits, startIdx, accBits, arithCode);
}

// Sista deopt-with-resume completion helper for canonical-shape
// kCountedLoopArrayCollect.  Block matches `[:e | e OP const]`.
extern "C" uint64_t jit_rt_sista_complete_array_collect(
    JITState* state,
    uint64_t rcvBits,
    uint64_t resultBits,
    uint64_t startIdx,
    uint64_t constBits,
    uint64_t arithCode) {
    if (!state || !state->interp) return 0;
    if (GET_DEBUG_BOOL(PHARO_SISTA_COLLECT_RESUME_FORCE_BAIL)) return 0;
    return state->interp->jitSistaCompleteArrayCollect(
        state, rcvBits, resultBits, startIdx, constBits, arithCode);
}

extern "C" uint64_t jit_rt_sista_alloc_array(JITState* state,
                                               uint64_t size) {
    if (!state || !state->interp) return 0;
    if (GET_DEBUG_BOOL(PHARO_SISTA_ALLOC_ARRAY_TRACE)) {
        static size_t calls = 0;
        if (++calls < 8 || (calls & 0xFFFF) == 0) {
            std::fprintf(stderr,
                "[ALLOC-ARRAY] calls=%zu size=%llu\n",
                calls, (unsigned long long)size);
        }
    }
    return state->interp->jitSistaAllocArray(state, size);
}

// jit-may23d W5.4: shrink an Array's slot count in place.
// Used by the select: splice to trim the result Array down to the
// actually-selected count after the filter loop.  Updates the Spur
// header's slot-count field (or overflow word if size > 254).
// Freed tail slots become GC-reclaimable at next compaction.
// newSize must be <= current size.
extern "C" void jit_rt_sista_array_shrink(JITState* state,
                                            uint64_t arrBits,
                                            uint64_t newSize) {
    (void)state;
    if (!arrBits || (arrBits & 7) != 0) return;
    auto* hdr = reinterpret_cast<pharo::ObjectHeader*>(arrBits);
    if (!hdr) return;
    size_t curSize = hdr->slotCount();
    if (newSize > curSize) return;  // can't grow
    if (hdr->hasOverflowSlots()) {
        // Overflow word holds the actual count (low 56 bits, top byte
        // is class index per Spur).  Preserve top byte.
        uint64_t* overflow =
            reinterpret_cast<uint64_t*>(hdr) - 1;
        uint64_t cur = *overflow;
        // Standard Spur: actual count = (cur << 8) >> 8.
        uint64_t topByte = cur & (0xFFULL << 56);
        *overflow = topByte | (newSize & 0x00FFFFFFFFFFFFFFULL);
    } else if (newSize <= 254) {
        hdr->setSlotCount(static_cast<uint8_t>(newSize));
    }
    // else: newSize is between 255 and curSize, but no overflow word.
    // Can't represent without conversion.  Leave size unchanged.
    // (Caller will see extra nils at end; semantically wrong but
    // safe.  In practice arrays > 254 always have overflow.)
}

extern "C" uint64_t jit_rt_sista_block_create(JITState* state,
                                                uint64_t litIndex,
                                                uint64_t numCopied,
                                                uint64_t flags) {
    if (!state || !state->interp) return 0;
    static size_t calls = 0;
    calls++;
    if (GET_DEBUG_BOOL(PHARO_SISTA_BLOCK_HELPER_TRACE) && (calls < 8 || (calls & 0xFFF) == 0)) {
        std::fprintf(stderr,
            "[SISTA-BLOCK-HELPER] calls=%zu lit=%llu n=%llu fl=0x%llx\n",
            calls, (unsigned long long)litIndex,
            (unsigned long long)numCopied, (unsigned long long)flags);
    }
    return state->interp->jitSistaCreateFullBlock(
        state, (int)litIndex, (int)numCopied, (int)flags);
}

extern "C" void jit_rt_j2j_call(JITState* state) {
    // Merged J2J call: push frame, call callee, pop frame in one C++ call.
    //
    // On entry: cachedTarget = method Oop, sendArgCount = nArgs,
    //           returnValue = entry address bits, ip = past send bytecode.
    // On exit (success): exitReason=0, returnValue set, JITState restored.
    // On exit (bailout): exitReason!=0, JITState has callee's state.
    //
    // Performance: at 6.17M calls/run for fib(28), total overhead is ~16ms
    // (~2.6ns per call). Apple Silicon's store buffer and branch predictor
    // make Clang's 14-register prologue nearly free — tested alternatives
    // (noinline wrappers, SavedFrame-based state) are net-negative.
    // Breaking below 16ms requires lazy frame materialization.

    Interpreter* interp = state->interp;
    interp->incJ2JStencilCalls();

    // Save caller JITState to C locals
    Oop* savedSP = state->sp;
    Oop savedRecv = state->receiver;
    Oop* savedLit = state->literals;
    Oop* savedTemp = state->tempBase;
    JITMethod* savedJM = state->jitMethod;
    Oop savedMethod = state->method;
    int savedArgCount = state->argCount;
    uint8_t* savedIP = state->ip;

    uint8_t* entryAddr = reinterpret_cast<uint8_t*>(state->returnValue.rawBits());
    state->jitMethod = reinterpret_cast<JITMethod*>(entryAddr);

    interp->pushFrameForJIT(state);

    if (__builtin_expect(state->exitReason != 0, 0)) {
        state->sp = savedSP;
        state->receiver = savedRecv;
        state->literals = savedLit;
        state->tempBase = savedTemp;
        state->jitMethod = savedJM;
        state->method = savedMethod;
        state->argCount = savedArgCount;
        state->ip = savedIP;
        return;
    }

    // Fence the callee off from pending inline-J2J saves: its return
    // prelude pops while j2jDepth > j2jEntryDepth, and we need ExitReturn
    // back HERE (the C-local restore below) — without this, a callee
    // with sends pops the pending outer save, tail-resumes a different
    // method inside this JIT_CALL, and the restore clobbers that state.
    // Mirrors the chain-loop pattern at Interpreter.cpp ~22264.
    int32_t savedEntryDepth = state->j2jEntryDepth;
    uint8_t* savedEntryDepth_cur = state->j2jEntryCursor;  // FSR M3
    state->j2jEntryDepth = state->j2jDepth;
    state->j2jEntryCursor = state->j2jSaveCursor;  // FSR M3: pin baseline

    JIT_CALL(entryAddr, state);
    fsrLazyRefresh(*state);  // FSR M4

    state->j2jEntryDepth = savedEntryDepth;

    state->j2jEntryCursor = savedEntryDepth_cur;  // FSR M3

    if (__builtin_expect(state->exitReason == ExitReturn, 1)) {
        interp->incJ2JStencilReturns();

        interp->j2jPopFrame(savedMethod, savedRecv);

        state->sp = savedSP;
        state->receiver = savedRecv;
        state->literals = savedLit;
        state->tempBase = savedTemp;
        state->jitMethod = savedJM;
        state->method = savedMethod;
        state->argCount = savedArgCount;
        state->ip = savedIP;
        state->exitReason = ExitNone;

        // Bump callee's executionCount and trigger recompile if
        // threshold crossed.  Catches J2J-only callees (Array>>do:,
        // etc.) that never reach tryExecute and thus stay tier=1
        // forever.  Past attempt (2026-04-30) bumped CALLER without
        // splice gate — broke splice race.  This variant uses
        // callee's cached isSpliceTarget flag for race-free gating.
        // Default-on (commit 2026-05-02) after 10/10 bench-suite
        // validation showed neutral-to-positive impact (fib -1ms,
        // sum -3ms, blocks -2ms; no regressions).  Opt out via
        // PHARO_NO_J2J_CALLEE_BUMP=1.
        if (!GET_DEBUG_BOOL(PHARO_NO_J2J_CALLEE_BUMP)) {
            // Note: this code path is rarely reached.  stencil_sendJ2J's
            // INLINE j2j_direct_call (stencils.cpp line 1569+) is the hot
            // path and does save/BLR/restore directly.  jit_rt_j2j_call
            // (this function) is a fallback for the few callers that need
            // it — ~0.0006% of J2J calls in bench-suite runs (84/15M).
            // So the bump here only catches a tiny minority of J2J calls.
            // To recompile hot J2J-only callees (benchFib, Array>>do:),
            // would need to bump from inside the inline path — but past
            // attempts hit the splice race (see comment at line 1600 in
            // stencils.cpp) and project_j2j_callee_bump_2026_05_02.md.
            JITMethod* callee = reinterpret_cast<JITMethod*>(
                entryAddr - sizeof(JITMethod));
            if (callee->stats && !callee->isSpliceTarget
                && callee->tier == 1 && callee->numICEntries > 0) {
                uint32_t newCount = ++(callee->stats->executionCount);
                // Use >= to handle the race where noteMethodEntry +
                // this bump both increment (skipping the threshold).
                // tier==1 guarantees recompile fires at most once
                // (recompile sets tier=2).
                if (newCount >= (uint32_t)g_debug.recompileAt) {
                    Oop calleeMethod =
                        Oop::fromRawBits(callee->compiledMethodOop);
                    interp->jitRuntime().maybeRecompileForOSR(calleeMethod);
                }
            }
        }
    }
    // Non-ExitReturn: leave callee's state for interpreter bailout.
}

// ===== JITRuntime =====

// Global accessor for jit_rt_inline_block_value_prep — set in the
// JITRuntime ctor.  Singleton model: only one JITRuntime per process.
JITRuntime* g_jitRuntimeForBlockValue = nullptr;

JITRuntime::JITRuntime()
    : nilOopBits(0), trueOopBits(0), falseOopBits(0)
{
    std::memset(countMap_, 0, sizeof(countMap_));
    g_jitRuntimeForBlockValue = this;
}

JITRuntime::~JITRuntime() {
    delete tier2Compiler_;
    delete compiler_;
}

// Sista orphan escape (2026-06-11): a hasSplice()-owned method that
// keeps re-entering via the interpreter is de-facto ORPHANED — its
// splice fn never engages (observed: HashedCollection>>scanFor:,
// 18.4M interp sends/dict-bench while owned).  After 256 skipped
// hotness notes, release it to T1.  Methods whose splice works don't
// re-enter the interp hot path, so they never reach the bar.  Map
// keys are method oop bits; a moving GC only resets counts (benign).
static std::unordered_map<uint64_t, uint32_t> g_spliceSkipCounts;
static bool sistaOrphanEscape(uint64_t methBits) {
    return ++g_spliceSkipCounts[methBits] > 256;
}

bool JITRuntime::initialize(ObjectMemory& memory, Interpreter& interp) {
    if (initialized_) return true;

#if defined(__aarch64__)
    // PMS patch encoders: cross-validate against asmjit once at
    // startup (aborts on mismatch — a wrong patch encoder is silent
    // code corruption).  docs/patched-ic-design.md §4.
    sendSitePatcherSelfCheck();
#endif

    // Bug 11b layer 5 sentinel: hand-coded JM_SIZE in TrampolineAsm.S
    // (an `.S` file — can't use `sizeof`) MUST equal the real
    // sizeof(JITMethod).  If layout drifts, every asm trampoline
    // computes `add Xn, methodHdr, #JM_SIZE` to the wrong address.
    // Fail loudly at startup instead of crashing later.  On non-arm64
    // architectures the platform sentinel returns sizeof itself, so
    // the check is a tautology — but keeping the call site uniform
    // means there's no arch divergence in VM core.
    {
        uint64_t sentinel = pharo::platform::jitTrampolineJMSize();
        if (sentinel != sizeof(JITMethod)) {
            fprintf(stderr, "[JIT] FATAL: TrampolineAsm.S JM_SIZE=%llu != sizeof(JITMethod)=%zu — "
                    "stencil math will land outside method code.  Update JM_SIZE in TrampolineAsm.S.\n",
                    (unsigned long long)sentinel, sizeof(JITMethod));
            return false;
        }
    }

    // Initialize code zone.  PHARO_CODE_ZONE_MB overrides the 64MB
    // default — SUnit-suite workloads fill 64MB at ~14.6K methods
    // (~6KB/method T1 emit, lever (d)); once full, late-hot methods run
    // interpreted (e.g. the SHA256Test TIMEOUT).
    {
        size_t zoneSize = DefaultCodeZoneSize;
        int mb = GET_DEBUG_INT(PHARO_CODE_ZONE_MB);
        if (mb > 0) zoneSize = (size_t)mb * 1024 * 1024;
        if (!codeZone_.initialize(zoneSize)) {
            fprintf(stderr, "[JIT] Failed to initialize code zone\n");
            return false;
        }
    }

    // Initialize method map
    if (!methodMap_.initialize()) {
        fprintf(stderr, "[JIT] Failed to initialize method map\n");
        return false;
    }

    // Set up special Oop values
    updateSpecialOops(memory);

    // Store interpreter reference for stats access
    interp_ = &interp;

    // Native JIT back edges poll the heartbeat's forceYield flag; bake
    // its (session-stable) address for the emitter.
    g_t1ForceYieldAddr =
        reinterpret_cast<uint8_t*>(interp.forceYieldAddr());

    // Create the compiler
    compiler_ = new JITCompiler(codeZone_, methodMap_, memory, interp);

    // Register runtime helpers
    JITCompiler::RuntimeHelpers helpers;
    helpers.sendSlow = reinterpret_cast<void*>(&jit_rt_send);
    helpers.returnToInterp = reinterpret_cast<void*>(&jit_rt_return);
    helpers.arithOverflow = reinterpret_cast<void*>(&jit_rt_arith_overflow);
    helpers.nilOopAddr = &nilOopBits;
    helpers.trueOopAddr = &trueOopBits;
    helpers.falseOopAddr = &falseOopBits;
    helpers.megaCacheAddr = megaCache_;
    helpers.pushFrame = reinterpret_cast<void*>(&jit_rt_push_frame);
    helpers.popFrame = reinterpret_cast<void*>(&jit_rt_pop_frame);
    helpers.j2jCall = reinterpret_cast<void*>(&jit_rt_j2j_call);
    helpers.arrayPrim = reinterpret_cast<void*>(&jit_rt_array_prim);
    helpers.newPrim = reinterpret_cast<void*>(&jit_rt_new_prim);
    helpers.icMiss = reinterpret_cast<void*>(&jit_rt_ic_miss);
    // Use the no-op trace when no diagnostic flag is active — the real
    // function checks `if (event == 99 || event == 100)` then `if (!trace)
    // return`, which is ~5-10 cycles per send.  At 1M sends/bench that's
    // ~10ms on the hot path.  PHARO_B5_TRACE / PHARO_PRIMAT_OOB flip to
    // the real impl.
    bool needTrace = GET_DEBUG_BOOL(PHARO_B5_TRACE)
                   || GET_DEBUG_BOOL(PHARO_PRIMAT_OOB)
                   || GET_DEBUG_BOOL(PHARO_PRIMSIZE_STENCIL_DBG);
    helpers.j2jTrace = reinterpret_cast<void*>(needTrace
        ? &jit_rt_j2j_trace
        : &jit_rt_j2j_trace_noop);
    helpers.primAtPtr = reinterpret_cast<void*>(&jit_rt_primat_ptr);
    helpers.primAtPutPtr = reinterpret_cast<void*>(&jit_rt_primatput_ptr);
    helpers.primSizePtr = reinterpret_cast<void*>(&jit_rt_primsize_ptr);
    helpers.recompileQueue = reinterpret_cast<void*>(&jit_rt_recompile_queue);
    helpers.fillIC = reinterpret_cast<void*>(&jit_rt_fill_ic);
    helpers.writeBarrier = reinterpret_cast<void*>(&jit_rt_setter_write_barrier);
    compiler_->setHelpers(helpers);

    // Create Tier 2 compiler (asmjit-based)
    tier2Compiler_ = new Tier2Compiler(codeZone_, methodMap_, memory, interp);
    if (!tier2Compiler_->initialize()) {
        fprintf(stderr, "[JIT] Warning: Tier 2 compiler failed to initialize\n");
        delete tier2Compiler_;
        tier2Compiler_ = nullptr;
    } else {
        // §1.3a: let Tier2 query T1's send-site map for shared IC.
        tier2Compiler_->setT1Compiler(compiler_);
    }

    // After MAP_JIT mmap with PROT_EXEC, the initial W^X state might be
    // "executable" rather than "writable". Ensure we start in writable mode
    // so allocate() can zero the memory.
    makeWritable(codeZone_.rawStart(), codeZone_.totalBytes());

    // FullBlockClosure classIndex is resolved lazily — see
    // resolveFullBlockClosureClassIndex() (some images don't have the
    // class table fully populated until startup completes).
    fullBlockClosureClassIndex_ = 0;

    initialized_ = true;
    if (g_debug.traceVM) {
        fprintf(stderr, "[JIT] Initialized: %zu MB code zone at %p\n",
                codeZone_.totalBytes() / (1024 * 1024),
                (void*)codeZone_.rawStart());
    }

    return true;
}

uint32_t JITRuntime::resolveFullBlockClosureClassIndex() {
    if (fullBlockClosureClassIndex_ != 0) return fullBlockClosureClassIndex_;
    if (!interp_) return 0;
    // Reuse Interpreter's cached value (resolved via name-based class
    // table lookup at startup).  Avoids reimplementing the same scan
    // and matches the value used by the closure-creation path.
    fullBlockClosureClassIndex_ = interp_->fullBlockClosureClassIndex();
    return fullBlockClosureClassIndex_;
}

void JITRuntime::updateSpecialOops(ObjectMemory& memory) {
    nilOopBits = Oop::nil().rawBits();
    trueOopBits = memory.trueObject().rawBits();
    falseOopBits = memory.falseObject().rawBits();
    // SmallInteger classIndex for T2 IC (identityHash of SmallInteger class)
    Oop siClass = memory.specialObject(SpecialObjectIndex::ClassSmallInteger);
    if (siClass.isObject()) {
        smallIntClassIdx = siClass.asObjectPtr()->identityHash();
    }
}

size_t JITRuntime::drainRecompileQueue() {
    size_t head = g_recompileQueueHead;
    if (head == 0) return 0;
    size_t processed = 0;
    for (size_t i = 0; i < head; i++) {
        uint64_t methBits = g_recompileQueue[i];
        if (methBits == 0) continue;
        Oop method = Oop::fromRawBits(methBits);
        if (maybeRecompileForOSR(method)) processed++;
        g_recompileQueueDrained++;
    }
    // Reset queue.
    g_recompileQueueHead = 0;
    return processed;
}

// Initial-compile queue.  Methods that crossed the JIT threshold during
// interp dispatch are pushed here (instead of being compiled inline in
// noteMethodEntry).  Drained at the safe point alongside
// drainRecompileQueue, so compile happens between bytecodes — never
// mid-bytecode while interp local state is in flux.
//
// The 256-slot ring is bigger than g_recompileQueue (32) because initial
// compile is the common case: every method that crosses threshold during
// startup or eval-body execution lands here.  Overflow drops silently
// (the method's next call will re-cross the count == threshold check
// and re-queue if there's room).
constexpr size_t kInitialCompileQueueSize = 256;
static uint64_t g_initialCompileQueue[kInitialCompileQueueSize] = {0};
static size_t g_initialCompileQueueHead = 0;
static size_t g_initialCompileQueueDrained = 0;
static size_t g_initialCompileQueueDropped = 0;
// In-flight copy taken by drainInitialCompileQueue.  Static, and a GC root
// for the duration of the drain -- see the comment at the copy site.
static uint64_t g_initialCompileDraining[kInitialCompileQueueSize] = {0};
static size_t g_initialCompileDrainingCount = 0;

// GC-root access to both pending-compile queues.  Defined here rather
// than inline in the header because both backing arrays are file-static
// in this translation unit.  See the comment on the declarations in
// JITRuntime.hpp for why they have to be roots at all.
size_t JITRuntime::initialCompileQueueCount() const {
    return g_initialCompileQueueHead;
}
uint64_t& JITRuntime::initialCompileQueueSlot(size_t i) {
    return g_initialCompileQueue[i];
}
size_t JITRuntime::initialCompileDrainingCount() const {
    return g_initialCompileDrainingCount;
}
uint64_t& JITRuntime::initialCompileDrainingSlot(size_t i) {
    return g_initialCompileDraining[i];
}
size_t JITRuntime::recompileQueueCount() const {
    return g_recompileQueueHead;
}
uint64_t& JITRuntime::recompileQueueSlot(size_t i) {
    return g_recompileQueue[i];
}

bool JITRuntime::queueInitialCompile(Oop compiledMethod) {
    uint64_t methBits = compiledMethod.rawBits();
    if (methBits == 0) return true;
    if (__builtin_expect(GET_DEBUG_BOOL(PHARO_JIT_FAIL_REASONS), 0) && interp_) {
        static int qn = 0;
        if (qn < 8 && interp_->memory().selectorOf(compiledMethod) == "scanFor:") {
            qn++;
            fprintf(stderr, "[SF-QUEUE] oop=0x%llx head=%zu\n",
                (unsigned long long)methBits, g_initialCompileQueueHead);
        }
    }
    // Negative cache: a prior drain already tried to compile this method/block
    // and compiler_->compile() bailed.  Don't re-queue — re-running the asmjit
    // T1 pipeline every drain on an un-compilable hot block is the dominant
    // block-path codegen thrash (the op_value fast path re-queues on every
    // value since a failed block is never inserted into methodMap_).  Keys
    // are GC-visited + rehashed (see JITRuntime.hpp), so entries survive GC.
    if (initialCompileFailedContains(methBits)) return true;
    size_t head = g_initialCompileQueueHead;
    if (head < kInitialCompileQueueSize) {
        for (size_t i = 0; i < head; i++) {
            if (g_initialCompileQueue[i] == methBits) return true;  // dedup
        }
        g_initialCompileQueue[head] = methBits;
        noteJitOop(methBits);
        g_initialCompileQueueHead = head + 1;
        return true;
    }
    // Queue full: the caller must RE-ARM its one-shot threshold —
    // a silent drop here left the method interp-resident FOREVER
    // (noteMethodEntry's count==threshold exact-match fires once;
    // Dictionary>>scanFor: starved at 13M interp sends/run on the
    // 2026-06-12 image until this).
    g_initialCompileQueueDropped++;
    return false;
}

size_t JITRuntime::drainInitialCompileQueue() {
    size_t head = g_initialCompileQueueHead;
    if (head == 0) return 0;
    size_t processed = 0;
    // Reset head BEFORE compiling.  compile() can call back into
    // noteMethodEntry (e.g., via scavenging GC during compile), and
    // we want re-entrant queue pushes to land in fresh slots, not
    // overwrite ones we're about to drain.
    g_initialCompileQueueHead = 0;
    // The snapshot is a FILE-STATIC, not a stack array, because it is a GC
    // root for as long as this loop runs.  compile() allocates -- it can
    // scavenge, and on a full zone it can trigger a whole eviction round --
    // so by the time entry i+1 is read, entry i's GC may already have moved
    // every method still sitting in here.  A stack copy cannot be visited
    // by forEachRoot; this one is (see initialCompileDrainingSlot).
    // Re-entrancy: drainInitialCompileQueue is only ever called from the
    // safe point, never from inside compile(), so a single buffer is enough.
    for (size_t i = 0; i < head; i++) {
        g_initialCompileDraining[i] = g_initialCompileQueue[i];
        g_initialCompileQueue[i] = 0;
    }
    g_initialCompileDrainingCount = head;
    struct ClearDraining {
        ~ClearDraining() { g_initialCompileDrainingCount = 0; }
    } clearDraining;
    Oop nilOop = interp_ ? interp_->memory().nil() : Oop::nil();
    Oop trueOop = interp_ ? interp_->memory().trueObject() : Oop::nil();
    Oop falseOop = interp_ ? interp_->memory().falseObject() : Oop::nil();
    for (size_t i = 0; i < head; i++) {
        // Re-read through the static every iteration: a GC inside a
        // previous compile() rewrites these slots in place.
        uint64_t methBits = g_initialCompileDraining[i];
        if (methBits == 0) continue;
        Oop method = Oop::fromRawBits(methBits);
        if (!method.isObject() || method.rawBits() < 0x10000) continue;
        // Skip nil/true/false (deferred.md A1 P0): startup-window
        // queueing can race with GC and end up with a stale oop that
        // happens to land on a special object (nil = heap base).
        // Calling compile() with nil crashes deep in IC setup
        // (lldb-confirmed at JITCompiler.cpp:2402, fault addr 0x90).
        if (method.rawBits() == nilOop.rawBits()
            || method.rawBits() == trueOop.rawBits()
            || method.rawBits() == falseOop.rawBits()) {
            g_initialCompileQueueDrained++;
            continue;
        }
        // Validate it's actually a CompiledMethod by checking the
        // header is a SmallInteger (CompiledMethod's slot 0 is the
        // method header, always a SmallInt).
        if (interp_ && interp_->memory().isValidPointer(method)) {
            ObjectHeader* h = method.asObjectPtr();
            if (h->slotCount() < 1) {
                g_initialCompileQueueDrained++;
                continue;
            }
            Oop hdr = h->slotAt(0);
            if (!hdr.isSmallInteger()) {
                g_initialCompileQueueDrained++;
                continue;
            }
        } else {
            g_initialCompileQueueDrained++;
            continue;
        }
        // Skip if already compiled (race against another path).
        if (methodMap_.lookup(method.rawBits())) {
            g_initialCompileQueueDrained++;
            continue;
        }
        // Skip Sista-spliced methods (race-avoidance — same gate as in
        // noteMethodEntry's direct path), unless de-facto orphaned.
        if (sistaRuntimeForGCHook_
            && sistaRuntimeForGCHook_->hasSplice(method)
            && !sistaOrphanEscape(method.rawBits())) {
            g_initialCompileQueueDrained++;
            continue;
        }
        if (__builtin_expect(GET_DEBUG_BOOL(PHARO_JIT_FAIL_REASONS), 0) && interp_) {
            static int dn = 0;
            if (dn < 8 && interp_->memory().selectorOf(method) == "scanFor:") {
                dn++;
                fprintf(stderr, "[SF-DRAIN] oop=0x%llx compiling\n",
                    (unsigned long long)method.rawBits());
            }
        }
        if (__builtin_expect(GET_DEBUG_BOOL(PHARO_COMPILE_LOG), 0) && interp_) {
            fprintf(stderr, "[COMPILE] %s\n",
                    interp_->memory().selectorOf(method).c_str());
        }
        if (!compiler_->compile(method)) {
            // Compile bailed (unsupported bytecode/prim, etc.) — record so
            // queueInitialCompile won't re-submit it every drain.  See the
            // initialCompileFailed comment in JITRuntime.hpp.
            initialCompileFailedInsert(methBits);
        }
        processed++;
        g_initialCompileQueueDrained++;

        // Tier-2 (asmjit) hook on the queue-compile drain path.  The
        // legacy non-queue compile path (line 2607+) invokes T2 right
        // after T1 finishes; without this hook, T2 only fires under
        // PHARO_NO_QUEUE_COMPILE=1 (which has its own flakiness — see
        // memory/early_defer_lift_flaky.md).  Same gate set as legacy:
        //   - PHARO_T2=1                 strict opt-in
        //   - !tier2Lookup               not already T2-compiled
        //   - methodsCompiled < t2Limit  PHARO_T2_LIMIT cap
        //   - !skipCoexist               PHARO_T2_REPLACE=1 needed when
        //                                 the just-compiled T1 method is
        //                                 executable (which it usually is
        //                                 here — drain just compiled it)
        //   - warmup gate                PHARO_T2_WARMUP=0 to bypass; at
        //                                 drain time stats->executionCount
        //                                 is 0 so warmup blocks otherwise
        if (tier2Compiler_) {
            const bool noT2 = !g_debug.t2Strict;
            static int t2Limit  = g_debug.t2Limit;
            static int t2Warmup = g_debug.t2Warmup;
            static bool t2ReplaceNote = GET_DEBUG_BOOL(PHARO_T2_REPLACE);
            uint64_t key = method.rawBits();
            if (!noT2 && !tier2Lookup(key)
                && (int)tier2Compiler_->methodsCompiled() < t2Limit) {
                JITMethod* jm = methodMap_.lookup(key);
                bool skipCoexist = !t2ReplaceNote && jm && jm->isExecutable();
                bool warmupBlocks = (t2Warmup > 0 && jm && jm->stats
                    && (int)jm->stats->executionCount < t2Warmup);
                if (!skipCoexist && !warmupBlocks) {
                    void* t2code = tier2Compiler_->compile(method, jm);
                    tier2Insert(key, t2code ? t2code : (void*)1);
                    if (t2code && interp_) {
                        std::string sel = interp_->memory().selectorOf(method);
                        fprintf(stderr,
                            "[JIT] Tier 2 compiled method %p '%s' (%zu total) [drain]\n",
                            (void*)key, sel.c_str(),
                            tier2Compiler_->methodsCompiled());
                    }
                }
            }
        }
    }
    return processed;
}

bool JITRuntime::maybeRecompileForOSR(Oop compiledMethod) {
    if (!initialized_ || !compiler_) return false;
    if (!compiledMethod.isObject() || compiledMethod.rawBits() < 0x10000)
        return false;
    JITMethod* jm = methodMap_.lookup(compiledMethod.rawBits());
    if (!jm || !jm->isExecutable()) return false;
    if (jm->numICEntries == 0) return false;
    // Negative cache: a prior profile-guided recompile of this JITMethod
    // already bailed (compile() early-exit on the IC-specialized path).
    // Without this the tier-1 branch below re-attempts the FULL asmjit
    // recompile pipeline on every OSR check — bail → restore old →
    // re-enter — running compileViaAsmjit forever (the dominant codegen
    // thrash on reflective/Fuel workloads: ~asmjit-saturated profiles,
    // 40 failed-compiles/1000-sends).  Flag lives in the heap-side stats
    // table (no W^X flip).  Reset naturally if the method is evicted and
    // freshly tier-1 compiled (new stats).
    if (jm->stats && (jm->stats->flags & kRecompileFailed)) return false;
    // Tier gate.  T1 → unconditional recompile (the original OSR-recompile
    // path).  T2 → only allowed for the late-spec one-shot path: caller
    // must have crossed kLateSpecRecompileThreshold and not yet been
    // re-recompiled.  See JITRuntime::noteLateSpecBit.
    bool lateSpec = false;
    if (jm->tier == 1) {
        // first-recompile path
    } else if (jm->tier == 2 && jm->stats
               && !(jm->stats->flags & kLateSpecRecompiledOnce)
               && jm->stats->lateSpecCount >= kLateSpecRecompileThreshold) {
        lateSpec = true;
    } else {
        return false;
    }

    // Sista already owns this method via a counted-loop splice — don't
    // race with it.  applyICSpecialization (run during recompile) emits
    // stencil_sendInlineMonoJ2J for monomorphic sites; entering that T1
    // code via OSR forces a slower per-iter dispatch than Sista's splice.
    // A/B (2026-04-30, bench panel best-of-5):
    //   default                          5/7/7/7/7/5
    //   PHARO_OSR_RECOMPILE=1            6/11/11/11/11/7  (regression)
    //   PHARO_OSR_RECOMPILE=1 + this gate 6/9/9/9/9/6     (partial fix)
    //   PHARO_OSR_RECOMPILE=1 +
    //     PHARO_NO_MONOJ2J_SPEC=1        5/7/7/7/7/5      (parity)
    // The same hasSplice gate is already in noteMethodEntry to fix the
    // T1-vs-Sista race; mirror it here for consistency.  Residual ~2 ms
    // regression comes from `do:` (no splice) being recompiled and its
    // MonoJ2J-specialized callees becoming a slower hot path; not yet
    // resolved.  See memory/project_t1_vs_sista_race.md and
    // memory/project_osr_recompile_regression.md.
    if (sistaRuntimeForGCHook_
        && sistaRuntimeForGCHook_->hasSplice(compiledMethod)
        && !sistaOrphanEscape(compiledMethod.rawBits())) {
        return false;
    }

    // Check that at least one IC entry has data — otherwise there's no
    // specialization opportunity and recompile would just produce the
    // same code (waste of code-zone memory).  A "high water mark"
    // version requiring N% IC fill was tried 2026-04-30 but regressed
    // bench panel by ~14% — the extra wait pushed methods further into
    // interp mode and the larger fill threshold didn't unlock enough
    // additional specializations to compensate.  See deferred B10.
    uint8_t* icStart = jm->icZoneStart();
    bool anyData = false;
    for (uint32_t i = 0; i < jm->numICEntries; i++) {
        uint64_t* slots = reinterpret_cast<uint64_t*>(
            icStart + i * IC_BYTES_PER_SITE);
        if (slots[0] != 0) { anyData = true; break; }
    }
    if (!anyData) return false;

    const bool traceRecompile = GET_DEBUG_BOOL(PHARO_JIT_TRACE_RECOMPILE);
    const char* dumpICSel = g_debug.dumpRecompileIC;
    std::string sel;
    if (traceRecompile || dumpICSel) {
        sel = interp_->memory().selectorOf(compiledMethod);
    }
    if (traceRecompile) {
        fprintf(stderr,
                "[RECOMPILE-OSR] %s (icEntries=%u execCount=%u%s)\n",
                sel.c_str(), jm->numICEntries,
                jm->stats ? jm->stats->executionCount : 0,
                lateSpec ? " late-spec" : "");
    }
    if (dumpICSel && sel.find(dumpICSel) != std::string::npos
            && jm->selBitsArray()) {
        uint64_t* sba = jm->selBitsArray();
        for (uint32_t i = 0; i < jm->numICEntries; i++) {
            uint64_t* slots = reinterpret_cast<uint64_t*>(
                icStart + i * IC_BYTES_PER_SITE);
            std::string siteSel = sba[i] != 0
                ? interp_->memory().oopToString(Oop::fromRawBits(sba[i]))
                : std::string("(null)");
            if (siteSel.empty()) siteSel = "?";
            fprintf(stderr,
                    "[IC-DUMP] %s site=%u sel=%s key0=0x%llx extra0=0x%llx key1=0x%llx\n",
                    sel.c_str(), i, siteSel.c_str(),
                    (unsigned long long)slots[0],
                    (unsigned long long)slots[2],
                    (unsigned long long)slots[3]);
        }
    }
    JITMethod* newJM = compiler_->recompile(compiledMethod);
    if (newJM) {
        rewriteIcEntriesAfterRecompile(
            compiledMethod.rawBits(),
            reinterpret_cast<uint64_t>(newJM->codeStart()));
        // PMS §7 event 3, eager warm-IC link pass: recompile copies the
        // old icBuffer, so warm bit-60 slot-0 entries never miss again
        // and the §6 hooks never fire — without this pass, recompiled
        // (= the hottest) methods would NEVER link.
        if (newJM->patchMap()) {
            for (uint32_t i = 0; i < newJM->numICEntries; i++)
                linkSendSite(newJM, i);
        }
        if (lateSpec && newJM->stats) {
            // Cap to one re-recompile per method, ever.  Reset count
            // so any further spec-bit additions don't keep re-flagging
            // a method that's already been given its second chance.
            newJM->stats->flags |= kLateSpecRecompiledOnce;
            newJM->stats->lateSpecCount = 0;
        }
    } else if (jm->stats) {
        // Recompile bailed and recompile() restored the old method
        // (tier/IC unchanged) — mark it so we never re-run the asmjit
        // pipeline for this method again.  See the negative-cache guard
        // above.
        jm->stats->flags |= kRecompileFailed;
    }
    return newJM != nullptr;
}

// ===== PMS — patched monomorphic send sites (docs/patched-ic-design.md) =====
// linkSendSite: idempotent — derive the site's link state from heap IC
// slot 0 (the single source of truth) and patch the site accordingly.
// Every writer/zeroer of slot 0 must end by calling this (design §6).
bool JITRuntime::linkSendSite(JITMethod* jm, uint32_t siteIdx) {
    if (!jm || siteIdx >= jm->numICEntries) return false;
    SendSitePatch* map = jm->patchMap();
    if (!map) { patchStats_.refusedNoMap++; return false; }
    SendSitePatch& rec = map[siteIdx];
    if (rec.flags & 2) return linkSendSiteMcf(jm, siteIdx, rec);
    if (rec.keyMovzOffset == 0 || rec.tailOffset == 0) {
        patchStats_.refusedNoMap++;
        return false;
    }
    if (GET_DEBUG_BOOL(PHARO_T1_PATCHED_SENDS_NOLINK)) return false;
    // The debug probe knobs change Lprobe's semantics; never link while
    // they're active so they keep meaning what they mean (design §2.3).
    if (GET_DEBUG_BOOL(PHARO_T1_PROBE_ALWAYS_MISS)
        || GET_DEBUG_BOOL(PHARO_T1_HIT_FORCE_DISPATCH)) return false;

    // ===== Link predicate (design §5) =====
    uint64_t* slots = reinterpret_cast<uint64_t*>(jm->icSiteAt(siteIdx));
    uint64_t key        = slots[0];
    uint64_t methodBits = slots[1];
    uint64_t extras     = slots[2];
    if (key == 0 || methodBits == 0) {
        // Empty slot 0: derive-to-unlinked.
        unlinkSendSite(jm, siteIdx);
        return false;
    }
    // Monomorphic evidence: slots 1-5 empty.  (Later poly fill does NOT
    // unlink — slot-0's class keeps the fast path; others take Lprobe.)
    for (int e = 1; e < 6; e++) {
        if (slots[e * 3] != 0) {
            // Poly evidence appearing later does NOT unlink (slot-0's
            // class keeps the fast path) — but a not-yet-linked site
            // with poly evidence never links.
            patchStats_.refusedGate++;
            return (map[siteIdx].flags & 1) != 0;
        }
    }
    constexpr uint64_t kJ2JBit   = 1ULL << 60;
    constexpr uint64_t kBVBit    = 1ULL << 59;
    constexpr uint64_t kRetLit   = 1ULL << 58;
    constexpr uint64_t kSistaBit = 1ULL << 55;
    if (!(extras & kJ2JBit) || (extras & (kBVBit | kRetLit | kSistaBit))) {
        unlinkSendSite(jm, siteIdx);   // derive: slot 0 no longer linkable
        patchStats_.refusedGate++;
        return false;
    }
    // The key must fit the head's 32-bit compare and must not collide
    // with the unlinked sentinel.
    if ((key >> 32) != 0
        || (uint16_t)(key >> 16) == kImpossibleKeyHi16) {
        unlinkSendSite(jm, siteIdx);
        patchStats_.refusedGate++;
        return false;
    }
    // Callee gates — the per-send gate loads, evaluated ONCE here.
    JITMethod* callee = methodMap_.lookup(methodBits);
    // §13 Q3: the link gate may use a wider IC cap than the per-call
    // xmethod gate — link-time gating made the cap nearly free.
    int maxIC = GET_DEBUG_INT(PHARO_T1_PATCH_MAX_IC);
    if (maxIC < 0) maxIC = GET_DEBUG_INT(PHARO_T1_XMETHOD_MAX_IC);
    if (!callee
        || callee->state != MethodState::Compiled
        || callee->tier != 1                       // NEVER relink across tiers
        || callee->isSpliceTarget                  // §7 event 8
        || callee->isStubOnEntry
        || callee->canBailMidMethod
        || ((callee->methodHeader >> 16) & 1)      // has-primitive bit
        || (maxIC >= 0 && callee->numICEntries > (uint32_t)maxIC)) {
        unlinkSendSite(jm, siteIdx);   // derive: callee gate fails (incl.
        patchStats_.refusedGate++;     // tier change at recompile, event 3)
        return false;
    }
    // Selector cross-check (Cog's sanity check): caller's per-site
    // selector vs the callee's.  Both raw Symbol bits; skip if either
    // is unset (post-GC zeroed sba is recovered lazily).
    if (const uint64_t* sba = jm->selBitsArray()) {
        if (sba[siteIdx] != 0 && callee->selectorOop != 0
            && sba[siteIdx] != callee->selectorOop) {
            unlinkSendSite(jm, siteIdx);
            patchStats_.refusedGate++;
            return false;
        }
    }

    uint8_t* code = jm->codeStart();
    uint32_t w0 = 0, w1 = 0, w2 = 0, w3 = 0, w4 = 0, w5 = 0, w6 = 0, wPack = 0;
    std::memcpy(&w0, code + rec.keyMovzOffset, 4);
    std::memcpy(&w1, code + rec.keyMovzOffset + 4, 4);
    std::memcpy(&w2, code + rec.keyMovzOffset + 16, 4);
    std::memcpy(&w3, code + rec.tailOffset, 4);
    std::memcpy(&w4, code + rec.tailOffset + 4, 4);
    std::memcpy(&w5, code + rec.tailOffset + 8, 4);
    std::memcpy(&w6, code + rec.tailBranchOffset, 4);
    // The pack movk sits 28 bytes past the tail in the classic emit;
    // the FSR M2 cursor shape (mov+ldr replacing the cursor/limit ldp)
    // adds one instruction before it.  The mode is process-static, so
    // the same knob the emit read decides the distance.
    const int wPackOff = (fsrCursorMode()
                          || GET_DEBUG_BOOL(PHARO_T1_FSR_CURSOR)) ? 32 : 28;
    std::memcpy(&wPack, code + rec.tailOffset + wPackOff, 4);
    // Pre-patch opcode asserts (design §4 step 3): every word we are
    // about to overwrite must be the opcode class the emit put there.
    // Hard-fail on mismatch — patch-map drift is silent code corruption
    // if allowed to proceed.
    if (!isMovzW6(w0) || !isMovkW6Hi(w1) || !isB(w2)
        || !isMovzX10(w3) || !isMovkX10Mid(w4) || !isMovkX10Hi(w5)
        || !isB(w6) || !isMovkX14Pack(wPack)) {
        fprintf(stderr, "[PMS] FATAL: patch-word opcode mismatch jm=%p "
                "site=%u w0=%08X w1=%08X w2=%08X w3=%08X w4=%08X w5=%08X "
                "w6=%08X pack=%08X\n",
                (void*)jm, siteIdx, w0, w1, w2, w3, w4, w5, w6, wPack);
        std::abort();
    }
    // Arity gate: the site's nArgs is baked into the packed V2 resume
    // word (movk x14 at T+28, nArgs in imm16 bits 12-15).
    uint8_t siteNArgs = (uint8_t)(decodeMovImm16(wPack) >> 12);
    if (callee->argCount != siteNArgs) {
        unlinkSendSite(jm, siteIdx);
        patchStats_.refusedGate++;
        return false;
    }
    // Reach: |calleeEntry - W6 pc| must fit imm26.  Refuse-to-link on
    // failure, NEVER assert-and-continue (design §5).
    uint64_t entry = entryAddrFor(callee);
    int64_t tailDelta = (int64_t)entry
                      - (int64_t)(code + rec.tailBranchOffset);
    if (!branchInRange(tailDelta)) {
        unlinkSendSite(jm, siteIdx);
        patchStats_.refusedReach++;
        return false;
    }
    int64_t w2Delta = (int64_t)rec.tailOffset
                    - (int64_t)(rec.keyMovzOffset + 16);

    // Idempotency early-out: already linked to this key + target.
    bool wasLinked = (rec.flags & 1) != 0;
    if (wasLinked
        && decodeMovImm16(w0) == (uint16_t)(key & 0xFFFF)
        && decodeMovImm16(w1) == (uint16_t)(key >> 16)
        && decodeBDelta(w6) == tailDelta) {
        return true;
    }

    // ===== Patch (design §4 step 4) =====
    // Order contract: the key-hi word (W1) is ALWAYS the last word that
    // can make the fast path reachable.  If currently linked to a
    // different target, kill the key FIRST so no fetch can see a stale
    // tail mid-update.
    {
        ScopedPatchWriteAccess w(code + rec.keyMovzOffset, 0);
        auto put = [&](uint32_t off, uint32_t insn) {
            std::memcpy(code + off, &insn, 4);
        };
        if (wasLinked) {
            put(rec.keyMovzOffset + 4, encodeMovkW6Hi(kImpossibleKeyHi16));
        }
        uint64_t jmBits = reinterpret_cast<uint64_t>(callee);
        put(rec.tailOffset,      encodeMovzX10((uint16_t)(jmBits & 0xFFFF)));
        put(rec.tailOffset + 4,  encodeMovkX10Mid((uint16_t)((jmBits >> 16) & 0xFFFF)));
        put(rec.tailOffset + 8,  encodeMovkX10Hi((uint16_t)((jmBits >> 32) & 0xFFFF)));
        put(rec.tailBranchOffset, encodeB(tailDelta));
        put(rec.keyMovzOffset,    encodeMovzW6((uint16_t)(key & 0xFFFF)));
        put(rec.keyMovzOffset + 16, encodeB(w2Delta));
        put(rec.keyMovzOffset + 4,  encodeMovkW6Hi((uint16_t)(key >> 16)));   // COMMIT
        // Ranged flushes only — never whole-zone (design §4).
        flushICache(code + rec.keyMovzOffset, 20);
        flushICache(code + rec.tailOffset,
                    rec.tailBranchOffset + 4 - rec.tailOffset);
        // rec lives in the patch map, IN MAP_JIT — its flags write must
        // stay inside this write window (crashed as a W^X write fault
        // when placed after the scope, 2026-06-10).
        if (!wasLinked) rec.flags |= 1u;
    }
    if (!wasLinked) {
        numPatchedSites_++;
        patchStats_.links++;
    } else {
        patchStats_.relinks++;
    }
    return true;
}

// Machine-code frames: link a monomorphic site straight to its callee's own
// call entry (docs/linked-mcf-sends-plan.md, step 6).  The callee must be
// one the site's generic path calls natively right now: its call-cache
// entry is a plain compiled call (prim 0, this JM), so the entry runs
// exactly what the generic path would.  Everything else stays unlinked
// and takes the generic path.  Unlinking is the shared W1 store.
bool JITRuntime::linkSendSiteMcf(JITMethod* jm, uint32_t siteIdx, SendSitePatch& rec) {
    if (GET_DEBUG_BOOL(PHARO_MCF_NO_LINK) || GET_DEBUG_BOOL(PHARO_T1_PATCHED_SENDS_NOLINK))
        return false;
    if (rec.keyMovzOffset == 0 || rec.tailBranchOffset == 0) {
        patchStats_.refusedNoMap++;
        return false;
    }
    uint64_t* slots = reinterpret_cast<uint64_t*>(jm->icSiteAt(siteIdx));
    const uint64_t key = slots[0], methodBits = slots[1], extras = slots[2];
    const bool wasLinked = (rec.flags & 1) != 0;
    auto refuse = [&]() { unlinkSendSite(jm, siteIdx); patchStats_.refusedGate++; return false; };
    if (key == 0 || methodBits == 0) return refuse();
    // First link only at a monomorphic site; later polymorphism keeps slot
    // 0's link (the other classes miss the key and take the generic path).
    if (!wasLinked)
        for (int e = 1; e < 6; e++)
            if (slots[e * 3] != 0) { patchStats_.refusedGate++; return false; }
    // Slot 0 must be a plain send: no inline specialization in its extras
    // (0, or the J2J bit with bit 56 and the entry address).
    constexpr uint64_t kJ2J = 1ULL << 60, kB56 = 1ULL << 56, kAddr = (1ULL << 48) - 1;
    if ((extras & ~(kJ2J | kB56 | kAddr)) != 0) return refuse();
    if ((key >> 32) != 0 || (uint16_t)(key >> 16) == kImpossibleKeyHi16) return refuse();
    JITMethod* callee = methodMap_.lookup(methodBits);
    if (!callee || callee->state != MethodState::Compiled || callee->mcfEntryOffset == 0
            || callee->isSpliceTarget || callee->isStubOnEntry)
        return refuse();
    if (callee->argCount != ((rec.flags >> 8) & 0xF)) return refuse();
    if (const uint64_t* sba = jm->selBitsArray())
        if (sba[siteIdx] != 0 && callee->selectorOop != 0 && sba[siteIdx] != callee->selectorOop)
            return refuse();
    const McfCallEntry* e = mcfCallFind(methodBits);
    if (!e || e->jm != callee || e->prim != 0) return refuse();
    // An immediate receiver never reaches a method that reads fields.
    if ((key & 0x80000000u) && callee->hasRecvFieldAccess) return refuse();
    uint8_t* code = jm->codeStart();
    uint8_t* target = reinterpret_cast<uint8_t*>(callee) + callee->mcfEntryOffset;
    const int64_t w2Delta = (int64_t)(target - (code + rec.tailBranchOffset));
    if (!branchInRange(w2Delta)) {
        unlinkSendSite(jm, siteIdx);
        patchStats_.refusedReach++;
        return false;
    }
    uint32_t w0 = 0, w1 = 0, w2 = 0, wbne = 0;
    std::memcpy(&w0, code + rec.keyMovzOffset, 4);
    std::memcpy(&w1, code + rec.keyMovzOffset + 4, 4);
    std::memcpy(&wbne, code + rec.keyMovzOffset + 12, 4);
    std::memcpy(&w2, code + rec.tailBranchOffset, 4);
    // W0 is `b Lprobe` while unlinked (or the older movz form).
    const bool w0Branch = isB(w0);
    if (!(isMovzW6(w0) || w0Branch) || !isMovkW6Hi(w1) || !isB(w2) || !isBCond(wbne)) {
        fprintf(stderr, "[PMS] FATAL: MCF patch-site opcode mismatch jm=%p site=%u "
                "w0=%08X w1=%08X w2=%08X\n", (void*)jm, siteIdx, w0, w1, w2);
        std::abort();
    }
    if (wasLinked && !w0Branch && decodeMovImm16(w0) == (uint16_t)(key & 0xFFFF)
            && decodeMovImm16(w1) == (uint16_t)(key >> 16) && decodeBDelta(w2) == w2Delta)
        return true;
    {
        // Order contract: W0 (the key-lo word) is written last and makes the
        // link reachable; while it is `b Lprobe`, or W1 holds the impossible
        // key, nothing after it runs.  A relink kills both first.
        ScopedPatchWriteAccess w(code + rec.keyMovzOffset, 0);
        auto put = [&](uint32_t off, uint32_t insn) { std::memcpy(code + off, &insn, 4); };
        const int64_t probeDelta = 12 + decodeBCondDelta(wbne);   // W0 -> Lprobe
        if (wasLinked) {
            if (w0Branch || !GET_DEBUG_BOOL(PHARO_MCF_NO_W0_BRANCH))
                put(rec.keyMovzOffset, encodeB(probeDelta));
            put(rec.keyMovzOffset + 4, encodeMovkW6Hi(kImpossibleKeyHi16));
            flushICache(code + rec.keyMovzOffset, 8);
        }
        put(rec.tailBranchOffset, encodeB(w2Delta));
        put(rec.keyMovzOffset + 4, encodeMovkW6Hi((uint16_t)(key >> 16)));
        flushICache(code + rec.tailBranchOffset, 4);
        flushICache(code + rec.keyMovzOffset + 4, 4);
        put(rec.keyMovzOffset, encodeMovzW6((uint16_t)(key & 0xFFFF)));      // COMMIT
        flushICache(code + rec.keyMovzOffset, 4);
        if (!wasLinked) rec.flags |= 1u;   // the map is in MAP_JIT: in-window
    }
    if (!wasLinked) {
        numPatchedSites_++;
        patchStats_.links++;
    } else {
        patchStats_.relinks++;
    }
    return true;
}

void JITRuntime::rederiveSiteForICData(uint64_t callerMethodBits,
                                       uint64_t* icData) {
    if (!icData || callerMethodBits <= 0x10000) return;
    JITMethod* jm = methodMap_.lookup(callerMethodBits);
    if (!jm || !jm->icBuffer || jm->numICEntries == 0 || !jm->patchMap())
        return;
    ptrdiff_t off = reinterpret_cast<uint8_t*>(icData) - jm->icZoneStart();
    if (off < 0) return;
    size_t siteOff = (size_t)off - ((size_t)off % IC_BYTES_PER_SITE);
    uint32_t siteIdx = (uint32_t)(siteOff / IC_BYTES_PER_SITE);
    if (siteIdx >= jm->numICEntries) return;
    linkSendSite(jm, siteIdx);
}

size_t JITRuntime::verifyAllPatchedSites(bool failHard) {
    size_t bad = 0;
    JITMethod* m = codeZone_.firstMethod();
    while (m) {
        if (SendSitePatch* map = m->patchMap()) {
            for (uint32_t i = 0; i < m->numICEntries; i++) {
                SendSitePatch& rec = map[i];
                if (!(rec.flags & 1)) continue;
                uint8_t* code = m->codeStart();
                if (rec.flags & 2) {
                    // MCF shape: W2 must branch to slot 0's callee's entry.
                    uint32_t w0 = 0, w1 = 0, w2 = 0;
                    std::memcpy(&w0, code + rec.keyMovzOffset, 4);
                    std::memcpy(&w1, code + rec.keyMovzOffset + 4, 4);
                    std::memcpy(&w2, code + rec.tailBranchOffset, 4);
                    uint64_t pk = (uint64_t)decodeMovImm16(w0) | ((uint64_t)decodeMovImm16(w1) << 16);
                    uint64_t* sl = reinterpret_cast<uint64_t*>(m->icSiteAt(i));
                    JITMethod* ce = sl[1] ? methodMap_.lookup(sl[1]) : nullptr;
                    uint8_t* t = code + rec.tailBranchOffset + decodeBDelta(w2);
                    if (!(pk == sl[0] && ce && ce->mcfEntryOffset
                          && t == reinterpret_cast<uint8_t*>(ce) + ce->mcfEntryOffset)) {
                        bad++;
                        fprintf(stderr, "[PMS-VERIFY] MCF MIRROR DRIFT jm=%p site=%u key=0x%llx "
                                "slotKey=0x%llx method=0x%llx callee=%p target=%p\n", (void*)m, i,
                                (unsigned long long)pk, (unsigned long long)sl[0],
                                (unsigned long long)sl[1], (void*)ce, (void*)t);
                        if (failHard) std::abort();
                    }
                    continue;
                }
                uint32_t w0 = 0, w1 = 0, w6 = 0;
                std::memcpy(&w0, code + rec.keyMovzOffset, 4);
                std::memcpy(&w1, code + rec.keyMovzOffset + 4, 4);
                std::memcpy(&w6, code + rec.tailBranchOffset, 4);
                uint64_t patchedKey = (uint64_t)decodeMovImm16(w0)
                                    | ((uint64_t)decodeMovImm16(w1) << 16);
                uint64_t* slots = reinterpret_cast<uint64_t*>(m->icSiteAt(i));
                uint64_t key = slots[0], methodBits = slots[1], extras = slots[2];
                constexpr uint64_t kBad = (1ULL<<59)|(1ULL<<58)|(1ULL<<55);
                JITMethod* callee = methodBits ? methodMap_.lookup(methodBits)
                                               : nullptr;
                uint8_t* w6Target = code + rec.tailBranchOffset
                                  + decodeBDelta(w6);
                bool ok = patchedKey == key            // linked-over-zeroed
                       && methodBits != 0              //   slot = FAILURE
                       && (extras & (1ULL << 60))
                       && !(extras & kBad)
                       && callee
                       && reinterpret_cast<uint64_t>(w6Target)
                              == entryAddrFor(callee);
                if (!ok) {
                    bad++;
                    fprintf(stderr, "[PMS-VERIFY] MIRROR DRIFT jm=%p site=%u "
                            "patchedKey=0x%llx slotKey=0x%llx method=0x%llx "
                            "extras=0x%llx callee=%p w6Target=%p\n",
                            (void*)m, i,
                            (unsigned long long)patchedKey,
                            (unsigned long long)key,
                            (unsigned long long)methodBits,
                            (unsigned long long)extras,
                            (void*)callee, (void*)w6Target);
                    if (failHard) std::abort();
                }
            }
        }
        m = m->nextInZone;
    }
    return bad;
}

void JITRuntime::unlinkEverything() {
    if (numPatchedSites_ == 0) return;
    // One outer write window for the whole walk — the per-site scopes
    // inside unlinkSendSite see shadow==W and skip their flips.
    ScopedPatchWriteAccess w(codeZone_.zoneStart(), 0);
    JITMethod* m = codeZone_.firstMethod();
    while (m) {
        if (m->patchMap()) {
            for (uint32_t i = 0; i < m->numICEntries; i++)
                unlinkSendSite(m, i);
        }
        m = m->nextInZone;
    }
}

void JITRuntime::unlinkSitesTargeting(JITMethod* callee) {
    if (numPatchedSites_ == 0 || !callee) return;
    uint8_t* lo = callee->codeStart();
    uint8_t* hi = lo + callee->codeSize;
    ScopedPatchWriteAccess w(codeZone_.zoneStart(), 0);
    JITMethod* m = codeZone_.firstMethod();
    while (m) {
        if (SendSitePatch* map = m->patchMap()) {
            for (uint32_t i = 0; i < m->numICEntries; i++) {
                SendSitePatch& rec = map[i];
                if (!(rec.flags & 1) || rec.tailBranchOffset == 0) continue;
                uint32_t w6 = 0;
                std::memcpy(&w6, m->codeStart() + rec.tailBranchOffset, 4);
                uint8_t* target = m->codeStart() + rec.tailBranchOffset
                                + decodeBDelta(w6);
                if (target >= lo && target < hi) unlinkSendSite(m, i);
            }
        }
        m = m->nextInZone;
    }
}

// One W1 store + ranged icache flush; always safe (the impossible key
// makes W2/the tail unreachable regardless of their contents).
void JITRuntime::unlinkSendSite(JITMethod* jm, uint32_t siteIdx) {
    if (!jm || siteIdx >= jm->numICEntries) return;
    SendSitePatch* map = jm->patchMap();
    if (!map) return;
    SendSitePatch& rec = map[siteIdx];
    if (!(rec.flags & 1)) return;   // not linked
    uint8_t* code = jm->codeStart();
    {
        ScopedPatchWriteAccess w(code + rec.keyMovzOffset, 8);
        if ((rec.flags & 2) && !GET_DEBUG_BOOL(PHARO_MCF_NO_W0_BRANCH)) {
            // MCF shape: W0 back to `b Lprobe` (the b.ne at W0 + 12 names it).
            uint32_t wbne = 0;
            std::memcpy(&wbne, code + rec.keyMovzOffset + 12, 4);
            if (isBCond(wbne)) {
                uint32_t b0 = encodeB(12 + decodeBCondDelta(wbne));
                std::memcpy(code + rec.keyMovzOffset, &b0, 4);
                flushICache(code + rec.keyMovzOffset, 4);
            }
        }
        uint32_t insn = encodeMovkW6Hi(kImpossibleKeyHi16);
        std::memcpy(code + rec.keyMovzOffset + 4, &insn, 4);
        flushICache(code + rec.keyMovzOffset + 4, 4);
        rec.flags &= ~1u;   // patch map is in MAP_JIT — write in-window
    }
    if (numPatchedSites_ > 0) numPatchedSites_--;
    patchStats_.unlinks++;
}

// Rewrite J2J entry-addr bits in every IC site whose methodBits matches the
// recompiled method.  See header comment for rationale.
void JITRuntime::rewriteIcEntriesAfterRecompile(uint64_t methodBits,
                                                uint64_t newEntryAddr) {
    if (!initialized_) return;
    JITMethod* m = codeZone_.firstMethod();
    if (!m) return;

    constexpr uint64_t kJ2JEntryBit  = 1ULL << 60;
    constexpr uint64_t kJ2JAddrMask  = 0x0000FFFFFFFFFFFFULL;

    const bool trace = GET_DEBUG_BOOL(PHARO_TRACE_REWRITE_IC);
    size_t methodsWalked = 0, slotsRewritten = 0, slotsWithJ2J = 0;

    // FSR M4: a method recompiled to tier-2 must be UNLINKED from J2J
    // sites under LAZY, not re-pointed — tier-2 bodies read the state
    // mirrors at entry (see fsrLazyActive()).  Without this, bit-60
    // entries created while the callee was tier-1 survive the recompile
    // pointing into the Sista body.
    JITMethod* newJM = methodMap_.lookup(methodBits);
    bool unlinkTier2 = fsrLazyActive() && newJM && newJM->tier == 2;
    // XGATE fold: gate facts can change across recompile — recompute.
    const bool newGateOk = newJM && newJM->tier != 2 && xmethodGateOk(newJM);

    // 2026-05-03: IC zone moved to heap; no W^X flip required.  Single
    // pass over methods, write directly to heap-side icBuffer.
    while (m) {
        if (m->numICEntries > 0 && m->icBuffer) {
            uint8_t* icStart = m->icZoneStart();
            for (uint32_t i = 0; i < m->numICEntries; i++) {
                uint64_t* slots = reinterpret_cast<uint64_t*>(
                    icStart + i * IC_BYTES_PER_SITE);
                bool slot0Rewritten = false;
                for (int e = 0; e < 6; e++) {
                    if (slots[e * 3 + 1] == methodBits) {
                        uint64_t extra = slots[e * 3 + 2];
                        if (extra & kJ2JEntryBit) {
                            if (unlinkTier2)
                                extra &= ~(kJ2JEntryBit | kJ2JAddrMask);
                            else
                                extra = (extra & ~(kJ2JAddrMask | kXGateOkBit))
                                      | (newEntryAddr & kJ2JAddrMask)
                                      | (newGateOk && !::pharo::mcfMode() ? kXGateOkBit : 0);
                            slots[e * 3 + 2] = extra;
                            slotsRewritten++;
                            if (e == 0) slot0Rewritten = true;
                        } else {
                            slotsWithJ2J++;
                        }
                    }
                }
                // PMS §7 event 3: slot-0's callee was recompiled —
                // re-derive (re-patches W3-W6 to the new entry, or
                // unlinks on tier change / gate fail).
                if (slot0Rewritten) {
                    rederiveSiteForICData(m->compiledMethodOop, slots);
                }
            }
        }
        methodsWalked++;
        m = m->nextInZone;
    }

    size_t megaRewrites = 0;
    for (size_t k = 0; k < MegaCacheSize; k++) {
        if (megaCache_[k].methodBits == methodBits
            && megaCache_[k].jitEntry != 0) {
            megaCache_[k].jitEntry = unlinkTier2 ? 0 : newEntryAddr;
            megaRewrites++;
            ++g_jitStateEpoch;
        }
    }

    if (trace) {
        fprintf(stderr,
                "[REWRITE-IC] methodBits=0x%llx newEntry=0x%llx "
                "methodsWalked=%zu slotsRewritten=%zu slotsNoJ2J=%zu "
                "megaRewrites=%zu\n",
                (unsigned long long)methodBits,
                (unsigned long long)newEntryAddr,
                methodsWalked, slotsRewritten, slotsWithJ2J, megaRewrites);
    }
}

// True when the CompiledMethod / CompiledBlock contains a loop: an ExtJump
// whose signed offset (Extend B * 256 + byte) is negative.  Decodes
// instruction boundaries, so literal and argument bytes are never mistaken
// for opcodes (the byte scan this replaces read ExtJump's operand and the
// NEXT opcode as one 16-bit offset, missing jumps back more than 128 bytes
// and taking forward jumps of 128-255 bytes for loops).
static bool compiledCodeHasLoop(Oop code) {
    if (!code.isObject() || code.rawBits() <= 0x10000) return false;
    ObjectHeader* mh = code.asObjectPtr();
    Oop hdrOop = mh->slotAt(0);
    if (!hdrOop.isSmallInteger()) return false;
    size_t numLits = static_cast<size_t>(hdrOop.asSmallInteger() & 0x7FFF);
    size_t bcStart = (1 + numLits) * 8;
    size_t total = mh->byteSize();
    if (total <= bcStart) return false;
    const uint8_t* bc = mh->bytes() + bcStart;
    size_t len = total - bcStart;
    int64_t extB = 0;
    bool haveExtB = false;
    for (size_t i = 0; i < len; ) {
        uint8_t op = bc[i];
        size_t n = static_cast<size_t>(SistaV1::bytecodeLength(op));
        if (i + n > len) break;
        if (op == SistaV1::ExtendB) {
            uint8_t b = bc[i + 1];
            // VMMaker: the first Extend B byte is signed, later ones shift in.
            extB = haveExtB ? extB * 256 + b : (b > 127 ? b - 256 : b);
            haveExtB = true;
        } else if (op == SistaV1::ExtendA) {
            // Extend A does not reset Extend B.
        } else {
            if (op == SistaV1::ExtJump && extB * 256 + bc[i + 1] < 0) return true;
            extB = 0;
            haveExtB = false;
        }
        i += n;
    }
    return false;
}

bool JITRuntime::entryCountMatters(Oop compiledMethod) {
    return GET_DEBUG_BOOL(PHARO_T1_COMPILE_ALL) || g_debug.sistaDispatch
        || ::pharo::mcfMode() || compiledCodeHasLoop(compiledMethod);
}

void JITRuntime::noteMethodEntrySlow(Oop compiledMethod) {
    if (!initialized_ || !compiler_) return;

    // No deferral: JIT compiles methods as soon as they're hot.  Older
    // versions of this function gated noteMethodEntry on a startup-window
    // floor (default 4s headless) plus a Resolver-class-var-set signal.
    // Removed 2026-05-10: user wants JIT always on.  Bugs that surface
    // during the 0..120M-step window (image init in flight, Morphic
    // setup races, etc.) need to be fixed in the JIT, not papered over
    // by a startup gate.

    // Sista already owns this method via a counted-loop splice — don't
    // race with it.  Without this check, ~50% of bench-panel runs T1
    // compiles sumArr, intercepts the activation in tryJITActivation,
    // and falls back to per-iter IC speed (~150× slowdown).  See
    // memory/project_t1_vs_sista_race.md.
    // scanFor: orphan diagnosis (PHARO_JIT_FAIL_REASONS): trace this
    // method's path through the gates.
    bool sfTrace = false;
    if (__builtin_expect(GET_DEBUG_BOOL(PHARO_JIT_FAIL_REASONS), 0) && interp_) {
        static uint64_t sfSeen = 0;
        std::string sel = interp_->memory().selectorOf(compiledMethod);
        if (sel == "scanFor:") {
            sfSeen++;
            if ((sfSeen & 0xFFFFF) == 1) sfTrace = true;
        }
    }
    if (sistaRuntimeForGCHook_) {
        Oop m = compiledMethod;
        bool spliced = sistaRuntimeForGCHook_->hasSplice(m);
        if (sfTrace) {
            JITMethod* sfJm = methodMap_.lookup(m.rawBits());
            fprintf(stderr, "[SF-NOTE] oop=0x%llx hasSplice=%d jm=%p "
                "exec=%d nBC=%u negCache=%d execCount=%u stub=%d "
                "bailMid=%d\n",
                (unsigned long long)m.rawBits(), (int)spliced,
                (void*)sfJm, sfJm ? (int)sfJm->isExecutable() : -1,
                sfJm ? sfJm->numBytecodes : 0,
                (int)initialCompileFailedContains(m.rawBits()),
                (sfJm && sfJm->stats) ? sfJm->stats->executionCount : 0,
                sfJm ? (int)sfJm->isStubOnEntry : -1,
                sfJm ? (int)sfJm->canBailMidMethod : -1);
        }
        if (spliced
                && !sistaOrphanEscape(m.rawBits())) {
            // Cache the splice flag on the JITMethod so stencils can
            // skip per-call counter bumps (avoiding the T1-vs-Sista
            // race) without an unordered_set probe per send.
            JITMethod* jm = methodMap_.lookup(m.rawBits());
            if (jm) {
                // Same MAP_JIT write-window requirement as the identical
                // store in tryExecute — see the long comment there for
                // why the header is read-only at this point.  Which of
                // the two sites a given method reaches first is a race,
                // so both need the scope.  noteMethodEntry is called from
                // the interpreter's activation path and makes no promise
                // about the current W^X mode; ScopedPatchWriteAccess
                // handles both by restoring the mode it entered with.
                // Idempotent: skip the flip when the flag already reads
                // true.  Measured 254 of 255 stores redundant on the
                // reproducer and scaling 1:1 with activations, and each
                // flip makes the WHOLE 64 MB MAP_JIT zone writable for
                // this thread on the JIT entry path.  No measurable
                // wall-clock difference either way -- this is about not
                // widening the writable window ~120k times for nothing.
                if (!jm->isSpliceTarget) {
                    ScopedPatchWriteAccess w(jm, sizeof(JITMethod));
                    jm->isSpliceTarget = true;
                }
                // PMS §7 event 8: callers may have linked to this
                // callee BEFORE it became a splice target.
                unlinkSitesTargeting(jm);
            }
            return;
        }
    }

    // Bisection support: JIT_MAX_COMPILE=N stops after N compilations
    static const int maxCompile = g_debug.jitMaxCompile;

    // Counted by the inline noteMethodEntry, which hands over at each 64K
    // boundary, so the periodic work below still runs every 64K entries.
    const size_t totalEntries = totalEntries_;

    // (Removed 2026-05-09: per-entry [NOTE] log for #benchFib that was
    // an A4 investigation aid.  A4 is resolved at root cause; the
    // selectorOf() call per method entry was needless overhead.)

    // Advance the code zone's LRU epoch (every ~64K method entries).
    //
    // Nothing called advanceEpoch() before 2026-08-22, so epoch_ sat at 0
    // for the life of the process.  codeZone_.touch() was being called on
    // every entry, but it stamps lastUsedEpoch = epoch_ = 0 on everything,
    // and evictLRU's first pass keeps only methods with
    // `lastUsedEpoch < threshold` where threshold is also 0 — a condition
    // no unsigned value satisfies.  So pass 1 evicted NOTHING and eviction
    // always fell through to pass 2, which walks firstMethod_ and takes
    // whatever is unpinned: address order, not recency.  The lowest
    // addresses hold the earliest-compiled methods, i.e. the kernel ones
    // that stay hot, so every round evicted hot code that was immediately
    // recompiled.  Invisible until eviction was reachable at all.
    //
    // At 64K entries per epoch and evictLRU's `epoch_ - 10` threshold, a
    // method must go ~650K method entries untouched to be pass-1 eligible.
    if ((totalEntries & 0xFFFF) == 0) codeZone_.advanceEpoch();

    // Periodic stats line, every 16M entries.  It was every 64K -- several
    // lines per millisecond of send-heavy code, 1.9 MB of stderr in a 30 s
    // run and ~2% of its time in write(2).  The exit summary prints the
    // same counters.
    if ((totalEntries & 0xFFFFFF) == 0) {
        size_t icHits = interp_ ? interp_->jitICHits() : 0;
        size_t icMisses = interp_ ? interp_->jitICMisses() : 0;
        size_t icPatches = interp_ ? interp_->jitICPatches() : 0;
        size_t icStale = interp_ ? interp_->jitICStale() : 0;
        size_t icTotal = icHits + icMisses;
        int hitPct = icTotal > 0 ? static_cast<int>(icHits * 100 / icTotal) : 0;
        size_t j2jChains = interp_ ? interp_->jitJ2JChains() : 0;
        size_t j2jFallbacks = interp_ ? interp_->jitJ2JFallbacks() : 0;
        size_t j2jActChains = interp_ ? interp_->jitJ2JActChains() : 0;
        size_t j2jActFalls = interp_ ? interp_->jitJ2JActFalls() : 0;
        size_t j2jDirect = interp_ ? interp_->jitJ2JDirectPatches() : 0;
        size_t j2jSCalls = interp_ ? interp_->jitJ2JStencilCalls() : 0;
        size_t j2jSReturns = interp_ ? interp_->jitJ2JStencilReturns() : 0;

        // Count map diagnostics
        size_t tracked = 0, hot = 0;
        for (size_t ci = 0; ci < CountMapSize; ci++) {
            if (countMap_[ci].key != 0) {
                tracked++;
                if (countMap_[ci].count >= CompileThreshold) hot++;
            }
        }
        fprintf(stderr, "[JIT] Stats: %zu sends, %zu compiled, %zu failed, "
                "%zu/%zu KB code | IC: %zu/%zu (%d%% hit, %zu patched, %zu stale) "
                "| J2J-r: %zu/%zu J2J-a: %zu/%zu J2J-d: %zu J2J-s: %zu/%zu"
                " | map: %zu tracked, %zu hot\n",
                totalEntries, compiler_->methodsCompiled(),
                compiler_->compilationsFailed(),
                codeZone_.usedBytes() / 1024, codeZone_.totalBytes() / 1024,
                icHits, icTotal, hitPct, icPatches, icStale,
                j2jChains, j2jChains + j2jFallbacks,
                j2jActChains, j2jActChains + j2jActFalls,
                j2jDirect,
                j2jSReturns, j2jSCalls,
                tracked, hot);

        // jit-may23 T6: dump per-reason compile failure counts.
        // Opt-in via PHARO_JIT_FAIL_REASONS=1.
        if (GET_DEBUG_BOOL(PHARO_JIT_FAIL_REASONS)) {
            extern size_t g_failedBadHeader, g_failedUnsuppPrim,
                          g_failedSkipSel, g_failedBlock, g_failedBcOther;
            fprintf(stderr,
                "  fail-reasons: badHeader=%zu unsuppPrim=%zu skipSel=%zu "
                "block=%zu bcOther=%zu\n",
                g_failedBadHeader, g_failedUnsuppPrim, g_failedSkipSel,
                g_failedBlock, g_failedBcOther);
        }

        // Dump top methods by executionCount (opt-in: PHARO_JIT_TOP=1)
        static int dumpTop = g_debug.jitTop ? atoi(g_debug.jitTop) : 0;
        if (dumpTop > 0 && interp_) {
            struct TopEntry { uint32_t count; JITMethod* m; };
            const size_t K = 10;
            TopEntry top[K] = {};
            size_t filled = 0;
            JITMethod* m = codeZone_.firstMethod();
            while (m) {
                if (m->state == MethodState::Compiled) {
                    uint32_t c = m->stats ? m->stats->executionCount : 0;
                    if (filled < K) {
                        top[filled++] = {c, m};
                    } else {
                        size_t minIdx = 0;
                        for (size_t k = 1; k < K; k++) {
                            if (top[k].count < top[minIdx].count) minIdx = k;
                        }
                        if (c > top[minIdx].count) top[minIdx] = {c, m};
                    }
                }
                m = m->nextInZone;
            }
            std::sort(top, top + filled, [](const TopEntry& a, const TopEntry& b) {
                return a.count > b.count;
            });
            fprintf(stderr, "[JIT] Top-%zu by executionCount:\n", filled);
            for (size_t k = 0; k < filled; k++) {
                std::string sel = interp_->memory().selectorOf(
                    Oop::fromRawBits(top[k].m->compiledMethodOop));
                fprintf(stderr, "[JIT]   %8u #%s (oop=0x%llx %ub tier=%u)\n",
                        top[k].count, sel.c_str(),
                        (unsigned long long)top[k].m->compiledMethodOop,
                        top[k].m->codeSize, top[k].m->tier);
            }
        }
    }

    uint64_t key = compiledMethod.rawBits();
    size_t idx = countMapIndex(key);

    // Runtime-configurable threshold: PHARO_JIT_THRESHOLD=N (default: CompileThreshold=2)
    static uint32_t threshold = 0;
    if (threshold == 0) {
        threshold = (g_debug.jitThreshold > 0)
            ? static_cast<uint32_t>(g_debug.jitThreshold) : CompileThreshold;
        if (threshold < 1) threshold = 1;
    }
    countThresholdCache_ = threshold;

    // jit-may22b Step 13: lower threshold to 1 for methods with
    // backward jumps (bytecode-level loops).  Scan only on the path
    // that creates a new countMap entry (count==0) so the per-method
    // bytecode walk costs amortise to O(1) per method, not per call.
    auto methodHasBackwardJump = [&]() -> bool {
        if (GET_DEBUG_BOOL(PHARO_NO_HOT_LOOP_THRESHOLD)) return false;
        return compiledCodeHasLoop(compiledMethod);
    };

    // Simple linear probe (the inline noteMethodEntry gate probes the same
    // kCountProbes slots).
    bool evicted = false;
probe_again:
    for (size_t probe = 0; probe < (size_t)kCountProbes; probe++) {
        size_t i = (idx + probe) % CountMapSize;
        if (countMap_[i].key == key) {
            countMap_[i].count++;
            if (countMap_[i].count == threshold) {
            compile_check:
                // Policy (2026-10-13): T1 compiles only code with a loop.
                // Entering emitted code from the interpreter costs more than
                // it saves for straight-line code: send-bearing methods are
                // already refused (emitClosurePush), so the rest are small
                // leaves.  Measured, billions of instructions, compile-all
                // vs loops-only: 3M printString 142.4 vs 128.0 (the
                // interpreter alone: 130.1), 30 benchFib 3.55 vs 3.37,
                // inject:into: 5.03 vs 4.68, a counted loop 3.82 vs 3.51.
                // Methods called FROM emitted code still compile through the
                // eager-compile and block-value paths.
                // PHARO_T1_COMPILE_ALL restores compiling every hot method.
                if (!GET_DEBUG_BOOL(PHARO_T1_COMPILE_ALL) && !::pharo::mcfMode()
                        && !compiledCodeHasLoop(compiledMethod)) {
                    return;
                }
                // Bisection: stop after N compilations
                if (maxCompile >= 0 && (int)compiler_->methodsCompiled() >= maxCompile) {
                    return;
                }
                // Selector exclusion: JIT_EXCLUDE=sel1,sel2,...
                {
                    static const char* excludeEnv = g_debug.jitExclude;
                    if (excludeEnv && interp_) {
                        std::string sel = interp_->memory().selectorOf(compiledMethod);
                        std::string excl(excludeEnv);
                        // Simple comma-separated check
                        size_t pos = 0;
                        while (pos < excl.size()) {
                            size_t comma = excl.find(',', pos);
                            if (comma == std::string::npos) comma = excl.size();
                            std::string token = excl.substr(pos, comma - pos);
                            if (sel == token) {
                                fprintf(stderr, "[JIT] EXCLUDED #%s\n", sel.c_str());
                                return;
                            }
                            pos = comma + 1;
                        }
                    }
                }
                // Oop exclusion: JIT_EXCLUDE_OOP=0xhex1,0xhex2,...
                {
                    static const char* excludeOopEnv = g_debug.jitExcludeOop;
                    if (excludeOopEnv) {
                        uint64_t mOop = compiledMethod.rawBits();
                        std::string excl(excludeOopEnv);
                        size_t pos = 0;
                        while (pos < excl.size()) {
                            size_t comma = excl.find(',', pos);
                            if (comma == std::string::npos) comma = excl.size();
                            std::string tok = excl.substr(pos, comma - pos);
                            uint64_t v = strtoull(tok.c_str(), nullptr, 0);
                            if (v == mOop) {
                                fprintf(stderr, "[JIT] EXCLUDED oop=0x%llx\n",
                                        (unsigned long long)mOop);
                                return;
                            }
                            pos = comma + 1;
                        }
                    }
                }
                // Historical exclusion: exception infrastructure selectors.
                //
                // 2026-04-16 (9974c323) this was unconditional: JIT-compiling
                // #signal / #signalerContext / #handleSignal: / ... grew the
                // NATIVE stack recursively through the signal → receiver →
                // signalerContext → signal cycle and overflowed at ~400
                // compiled methods.  That cause is gone — J2J native nesting
                // is depth-capped with save-cursor materialization
                // (JITCompiler.cpp, kMaxJ2JDepth) and T2 sends run through the
                // chain loop instead of C-stack recursion.  Measured
                // 2026-08-13 with the list off: Exception>>signal (14252 B),
                // #signalerContext, Context>>handleSignal: and
                // #aboutToReturn:through: all compile; 200 000 signal/handle
                // cycles complete, exit 0, no overflow; 7 exception/context
                // classes 152 P/0 F/0 E and a 30-class batch 3306 P/0 F/0 E,
                // both identical to baseline.  Keeping it cost ~20-25% of
                // exception throughput and was exactly the "hardcoded
                // class/selector checks to skip methods that cause problems"
                // pattern CLAUDE.md bans.
                //
                // PHARO_JIT_EXCLUDE_EXC_INFRA=1 restores it for bisecting.
                //
                // chainOnlyExcluded is NOT part of that: it is gated on the
                // non-default PHARO_RESUME_J2J mode, where the underlying
                // codegen bugs are still live.
                {
                    // Chain-loop-only exclusions: only excluded when
                    // PHARO_RESUME_J2J=1 (chain on).  These methods JIT
                    // fine in chain-off mode (default) and should be
                    // compiled for perf — chain-loop exposes pre-existing
                    // codegen bugs (state corruption, stack overflow) that
                    // need a real fix, not workaround exclusion.
                    static const char* chainOnlyExcluded[] = {
                        // Context-walk for exception handler search
                        "nextHandlerContext",
                        "findNextHandlerContext",
                        // Context-NLR-walk methods
                        "resume:through:",
                        "return:through:",
                        "terminateTo:",
                        // Delay scheduler internals
                        "scheduleAtTimingPriority",
                        "timingPriorityScheduleTicker:",
                        "timingPrioritySignalExpired",
                        "waitForUserSignalled:orExpired:",
                        "tickAfterMilliseconds:",
                        "millisecondsUntilTick:",
                        "nowTick",
                        "primSignal:atUTCMicroseconds:",
                        // SmallInteger>>benchmark + benchFib — sieve and
                        // benchFib hot paths (CRITICAL for bench scores).
                        "benchmark",
                        "benchFib",
                        // SubscriptOutOfBounds signal-family
                        "signalFor:lowerBound:upperBound:",
                        "signalFor:lowerBound:upperBound:in:",
                        "errorSubscriptBounds:",
                        // FFI call
                        "ffiCall:",
                        nullptr
                    };
                    if (interp_ && GET_DEBUG_BOOL(PHARO_RESUME_J2J)) {
                        std::string sel = interp_->memory().selectorOf(compiledMethod);
                        for (const char** p = chainOnlyExcluded; *p; p++) {
                            if (sel == *p) {
                                fprintf(stderr, "[JIT] AUTO-EXCLUDED chain-only #%s\n",
                                        sel.c_str());
                                return;
                            }
                        }
                    }
                }
                if (interp_ && GET_DEBUG_BOOL(PHARO_JIT_EXCLUDE_EXC_INFRA)) {
                    static const char* alwaysExcluded[] = {
                        "signalerContext",
                        "signalForException:",
                        "raiseUnhandledError",
                        "handleSignal:",
                        "findContextSuchThat:",
                        "cannotReturn:",
                        "aboutToReturn:through:",
                        "noHandler:",
                        nullptr
                    };
                    static const char* ambiguousSelectors[] = {
                        "signal",
                        "signal:",
                        "doesNotUnderstand:",
                        "receiver",
                        "defaultAction",
                        "pass",
                        "outer",
                        "resume:",
                        "retry",
                        "return:",
                        nullptr
                    };
                    {
                        std::string sel = interp_->memory().selectorOf(compiledMethod);
                        for (const char** p = alwaysExcluded; *p; p++) {
                            if (sel == *p) {
                                fprintf(stderr, "[JIT] AUTO-EXCLUDED exception infra #%s\n",
                                        sel.c_str());
                                return;
                            }
                        }
                        for (const char** p = ambiguousSelectors; *p; p++) {
                            if (sel == *p) {
                                // Check if method belongs to an Exception-related class
                                Oop methodClass = interp_->methodClassOf(compiledMethod);
                                std::string cls = interp_->memory().classNameOf(methodClass);
                                // Exclude if class name contains "Exception", "Error",
                                // "Notification", or is "Object" (for doesNotUnderstand:)
                                if (cls.find("Exception") != std::string::npos ||
                                    cls.find("Error") != std::string::npos ||
                                    cls.find("Notification") != std::string::npos ||
                                    cls.find("Warning") != std::string::npos ||
                                    (sel == "doesNotUnderstand:" && cls == "Object") ||
                                    (sel == "doesNotUnderstand:" && cls == "ProtoObject")) {
                                    fprintf(stderr, "[JIT] AUTO-EXCLUDED exception infra #%s (class %s)\n",
                                            sel.c_str(), cls.c_str());
                                    return;
                                }
                            }
                        }
                    }
                }
                // Hit threshold — compile!
                //
                // Defer the actual compile to the safe-point drain
                // (Interpreter calls drainInitialCompileQueue at
                // preemption checks, every 64K interp steps, between
                // bytecodes).  Avoids the "compile mid-bytecode while
                // interp local state is in flux" hazard documented in
                // deferred.md E.0 / project_eval_doit_attempt_2026_05_05.md
                // (sender-chain corruption when JIT compile interleaves
                // with eval body dispatch).  The method's NEXT activation
                // sees the JIT entry; this call falls through to interp.
                //
                // Default-on after wider validation 2026-05-05:
                //   - bench-suite 10/10 each mode: queue 3 done vs baseline
                //     2 done (within noise).  Performance identical when
                //     both complete (line-for-line same timings on all 14
                //     benches).  Both fail at floatSum due to pre-existing
                //     image issue, not introduced.
                //   - SUnit 5-class: 640/640 identical (4 skipped).
                //   - SUnit 20-class: 682/682 identical (6 classes complete
                //     in 43s vs 42s — within timing noise).
                // PHARO_NO_QUEUE_COMPILE=1 to opt out (falls back to direct
                // inline compile, the legacy mid-bytecode behavior).
                if (!GET_DEBUG_BOOL(PHARO_NO_QUEUE_COMPILE)) {
                    if (!queueInitialCompile(compiledMethod)) {
                        // Queue full -> dropped.  Re-arm the one-shot
                        // ==threshold trigger so the next activation
                        // retries (the silent drop permanently starved
                        // hot methods — Dictionary>>scanFor:, 13M
                        // interp sends/dict-run, 2026-06-12).
                        countMap_[i].count--;
                    }
                    return;
                }
                size_t gcBefore = interp_ ? interp_->memory().statistics().gcCount : 0;
                JITMethod* jm = compiler_->compile(compiledMethod);
                if (interp_) {
                    size_t gcAfter = interp_->memory().statistics().gcCount;
                    if (gcAfter > gcBefore) {
                        fprintf(stderr, "[JIT] GC during compile #%zu! "
                                "(%zu GCs: %zu→%zu)\n",
                                compiler_->methodsCompiled(),
                                gcAfter - gcBefore, gcBefore, gcAfter);
                    }
                }
                if (jm) {
                    std::string t1sel = interp_ ? interp_->memory().selectorOf(compiledMethod) : "?";
                    std::string t1cls = interp_ ? interp_->classNameOfMethod(compiledMethod) : "?";
                    fprintf(stderr, "[JIT] Compiled method #%zu %p %s>>%s (entry %u, %u bytes%s)\n",
                            compiler_->methodsCompiled(),
                            (void*)compiledMethod.rawBits(),
                            t1cls.c_str(), t1sel.c_str(),
                            countMap_[i].count, jm->codeSize,
                            jm->hasPrimPrologue ? ", prim" : "");
                    // Diagnostic: if selector unresolved, dump last-literal class
                    // (usually class binding Association or outer CompiledMethod)
                    if (t1sel == "?" && interp_) {
                        auto& mem = interp_->memory();
                        size_t nLits = mem.numLiteralsOf(compiledMethod);
                        std::string lastCls = "?";
                        std::string penCls = "?";
                        if (nLits >= 1) {
                            Oop last = mem.fetchPointer(nLits, compiledMethod);
                            lastCls = mem.classNameOf(last);
                        }
                        if (nLits >= 2) {
                            Oop pen = mem.fetchPointer(nLits - 1, compiledMethod);
                            penCls = mem.classNameOf(pen);
                        }
                        fprintf(stderr, "[JIT]   nLits=%zu pen.cls=%s last.cls=%s\n",
                                nLits, penCls.c_str(), lastCls.c_str());
                    }

                    // Tier 2 (MIR) compilation is now opt-in.  Enabling it
                    // made arith loops 5-12× slower than T1 alone (measured
                    // sum 3M: T1 237ms, T2 1123ms, interp 96ms).  Stability
                    // fixes from 2b1629f/a311688/fd03572/9ffa5f7/b9ab22e still
                    // apply — T2 runs correctly when enabled — but the
                    // MIR-generated code pays a big per-send overhead that
                    // more than eats the register-allocation win on hot
                    // loops.  Keep PHARO_T2=1 as the opt-in for when that
                    // overhead gets fixed (inline hot sends, cut MIR
                    // preamble/postamble, skip unnecessary state flushes).
                    // PHARO_T2 is strict "=1" here (compile gate — don't
                    // enable accidentally).  Presence elsewhere is fine.
                    const bool noT2 = !g_debug.t2Strict;
                    static int t2Limit = g_debug.t2Limit;
                    // Warmup delay (todo.md §1.2f real fix option b):
                    // defer T2 compilation until T1 has run this method
                    // PHARO_T2_WARMUP times before T2 intercepts.  This
                    // lets T1's inline IC populate before T2 replaces
                    // the method — without warmup, T2=1 drops IC hit
                    // rate from ~89% to ~82% on array-fill bench.
                    //
                    // Default changed from 0 to 3 (2026-04-18) after
                    // measurement: T2=1 WARMUP=3 preserves the 89.3%
                    // IC hit rate (vs 78-86% with WARMUP=0).  T2 still
                    // compiles 27 methods on array-fill (vs 100 with
                    // WARMUP=0), but those 73 extra weren't providing
                    // a win anyway.  Users who want the old behavior
                    // set PHARO_T2_WARMUP=0 explicitly.
                    static int t2Warmup = g_debug.t2Warmup;
                    // §1.3c: under coexist mode (default), T2 code
                    // never replaces T1 on activation.  Skip the
                    // T2 compile entirely for methods T1 already
                    // handles — saves asmjit memory + compile time.
                    // Set PHARO_T2_REPLACE=1 to reactivate T2
                    // compilation for these methods (and let T2
                    // actually run).
                    static bool t2ReplaceNote = GET_DEBUG_BOOL(PHARO_T2_REPLACE);
                    bool skipCoexist = !t2ReplaceNote && jm &&
                                       jm->isExecutable();
                    if (!noT2 && tier2Compiler_ && !tier2Lookup(key) &&
                        !skipCoexist &&
                        (int)tier2Compiler_->methodsCompiled() < t2Limit) {
                        if (t2Warmup > 0 && jm && jm->stats &&
                            (int)jm->stats->executionCount < t2Warmup) {
                            // Not warm yet — do NOT insert sentinel;
                            // we'll retry on the next activation.
                        } else {
                            void* t2code = tier2Compiler_->compile(compiledMethod, jm);
                            tier2Insert(key, t2code ? t2code : (void*)1);
                            if (t2code) {
                                std::string t2sel = interp_->memory().selectorOf(compiledMethod);
                                fprintf(stderr, "[JIT] Tier 2 compiled method %p '%s' (%zu total)\n",
                                        (void*)compiledMethod.rawBits(),
                                        t2sel.c_str(),
                                        tier2Compiler_->methodsCompiled());
                            }
                        }
                    }
                }
            }
            return;
        }
        if (countMap_[i].key == 0) {
            countMap_[i].key = key;
            noteJitOop(key);
            countMap_[i].count = 1;
            // jit-may22b Step 13: hot-loop methods compile immediately.
            if (threshold <= 1 || methodHasBackwardJump()) {
                goto compile_check;
            }
            return;
        }
    }
    // Count map full for this bucket.  Entries leave the map only at a full
    // GC, and only for compiled methods, so every method a long run ever
    // activates holds a slot, and a method whose 8 probe slots were taken was
    // never counted and never compiled (rare: ~40 times in polymath's whole
    // test suite, as full GCs empty the map).  Take the slot of the coldest entry:
    // a method seen once, or one already decided (the compile queue skips
    // methods that are already compiled or failed).
    if (evicted || GET_DEBUG_BOOL(PHARO_NO_COUNT_EVICT)) return;
    {
        size_t victim = idx % CountMapSize;
        for (size_t probe = 1; probe < (size_t)kCountProbes; probe++) {
            size_t i = (idx + probe) % CountMapSize;
            if (countMap_[i].count < countMap_[victim].count) victim = i;
        }
        countMap_[victim].key = 0;
        countMap_[victim].count = 0;
        evicted = true;
        goto probe_again;     // takes the freed slot like a new method
    }
}

bool JITRuntime::tryExecute(Oop compiledMethod, JITState& state) {
    if (!initialized_) return false;

    JITMethod* jm = methodMap_.lookup(compiledMethod.rawBits());
    if (!jm || !jm->isExecutable()) return false;

    return tryExecute(compiledMethod, state, jm);
}

bool JITRuntime::tryExecute(Oop compiledMethod, JITState& state, JITMethod* jm) {
    // No blanket makeWritable here — the JITMethod-field writes that
    // used to need a W window for the whole function were moved to the
    // heap-side JITMethodStats struct (W^X audit 2026-04-26).  Reads of
    // JITMethod fields are safe in either W or X mode.  The audit's
    // claim that ZERO header writes remain has since drifted: the
    // isSpliceTarget refresh below is one, and it opens its own narrow
    // write scope.  Anything added here that stores into *jm must do
    // the same — this function is entered in EXECUTABLE mode.

    // Verify method map integrity (cheap, catches GC/rehash bugs)
    if (jm->compiledMethodOop != compiledMethod.rawBits()) {
        fprintf(stderr, "[JIT] BUG: methodMap returned wrong JITMethod! "
                "requested=0x%llx got=0x%llx\n",
                (unsigned long long)compiledMethod.rawBits(),
                (unsigned long long)jm->compiledMethodOop);
        return false;
    }

    // Touch for LRU tracking + bump executionCount.  Both writes go to
    // the heap-allocated JITMethodStats side-table (W^X audit
    // 2026-04-26), NOT to MAP_JIT — no flips needed.
    if (jm->stats) {
        codeZone_.touch(jm);
        jm->stats->executionCount++;
    }
    // PHARO_TRACE_EXEC_SELS: CSV of selectors to trace on tryExecute.
    // Logs receiver class + slot count + IC info per entry, gated by
    // selector match.  Helped identify pushLiteral: as the #138 cond-
    // jump bug trigger by showing two distinct pushLiteral: methods
    // (OCIRBuilder + OCIRBytecodeGenerator) and counting per-oop entries.
    if (g_debug.traceExecSels) {
        std::string s;
        if (compiledMethod.isObject() && compiledMethod.rawBits() > 0x10000) {
            ObjectMemory& mem = state.interp->memory();
            s = mem.selectorOf(compiledMethod);
        }
        size_t selLen = s.size();
        bool match = false;
        for (const char* p = g_debug.traceExecSels; *p && !match; ) {
            const char* end = std::strchr(p, ',');
            size_t len = end ? (size_t)(end - p) : std::strlen(p);
            if (len == selLen && std::memcmp(p, s.c_str(), len) == 0)
                match = true;
            p = end ? end + 1 : p + len;
        }
        if (match) {
            static size_t cnt = 0;
            cnt++;
            if (cnt <= 50 || (cnt & 0xFF) == 0) {
                int recvSlots = -1;
                std::string rcls = "?";
                if (state.receiver.isObject() && state.receiver.rawBits() > 0x10000) {
                    ObjectMemory& mem2 = state.interp->memory();
                    ObjectHeader* h = state.receiver.asObjectPtr();
                    recvSlots = (int)h->slotCount();
                    rcls = mem2.classNameOf(state.receiver);
                }
                fprintf(stderr,
                        "[EXEC #%zu] %s argCount=%d oop=0x%llx rcvr=%s slots=%d "
                        "canBail=%d nIC=%u\n",
                        cnt, s.c_str(),
                        state.argCount,
                        (unsigned long long)compiledMethod.rawBits(),
                        rcls.c_str(), recvSlots,
                        (int)jm->canBailMidMethod,
                        (unsigned)jm->numICEntries);
            }
        }
    }

    // Promote hot methods: recompile Tier 1 with IC profiling data.
    // Threshold: 500 executions, tier 1 only, must have send sites.
    // (Tier 2 is now leaf-only, so skip it for methods with sends.)
    //
    // Skip Sista-spliced methods — same race noteMethodEntry +
    // maybeRecompileForOSR already gate against.  Without this, a
    // splice method that gets activated 500 times via interp (e.g.
    // post-deopt) would recompile; entering the recompiled T1 code
    // via OSR forces a slower per-iter dispatch than Sista's splice.
    // See memory/project_t1_vs_sista_race.md.
    bool isSplice = sistaRuntimeForGCHook_
                 && sistaRuntimeForGCHook_->hasSplice(compiledMethod);
    // Cache splice flag on JITMethod for stencil-side bump skip.
    //
    // This store needs an explicit write window.  The JITMethod header
    // is bump-allocated INSIDE the MAP_JIT code zone (CodeZone::allocate
    // -> platform::allocCodeMemory), and tryExecute sits on the JIT
    // ENTRY path — activateMethod -> tryJITActivation -> here — which
    // runs with the thread in EXECUTABLE mode.  On Apple Silicon MAP_JIT
    // pages are read-only in that mode, so an unguarded one-byte store
    // raises SIGBUS/KERN_PROTECTION_FAILURE (the crash handler prints
    // "[SIGSEGV]" for every fatal memory signal, and the fault address
    // is jm+45, which looks deceptively like a tagged immediate).  It is
    // arm64-only: makeWritable/makeExecutable are no-ops on x86_64,
    // where the zone stays plain RWX.
    //
    // The refresh itself is real work and cannot just be dropped:
    // JITCompiler.cpp:2572 seeds the flag at compile time, but Sista may
    // register the splice long AFTER that, and the stencils read the
    // cached flag rather than probing SistaRuntime's set per send.
    //
    // ScopedPatchWriteAccess, not a bare makeWritable/makeExecutable
    // pair: it restores the mode it ENTERED with.  A forced flip to X on
    // exit would be correct only while tryExecute is unreachable from
    // inside an outer W window, and would SIGBUS that window's next emit
    // store the day it becomes reachable.  The scope closes before
    // unlinkSitesTargeting, which opens its own (nesting-safe) window.
    if (isSplice) {
        // Idempotent — see the matching note in noteMethodEntry.
        if (!jm->isSpliceTarget) {
            ScopedPatchWriteAccess w(jm, sizeof(JITMethod));
            jm->isSpliceTarget = true;
        }
        unlinkSitesTargeting(jm);   // PMS §7 event 8
    }
    // Use >= rather than == so methods whose executionCount jumps past
    // the threshold in one go still trigger recompile.  The `tier == 1`
    // check ensures recompile only fires once per method (recompile
    // sets tier=2).  Future PR may bump executionCount from J2J paths;
    // == would miss those.
    if (jm->stats && jm->stats->executionCount >= (uint32_t)g_debug.recompileAt &&
        jm->tier == 1 && jm->numICEntries > 0 && !isSplice &&
        !(jm->stats->flags & kRecompileFailed)) {
        if (compiler_) {
            if (GET_DEBUG_BOOL(PHARO_JIT_TRACE_RECOMPILE)) {
                std::string sel = interp_->memory().selectorOf(compiledMethod);
                fprintf(stderr,
                        "[RECOMPILE] %s (icEntries=%u execCount=%u)\n",
                        sel.c_str(), jm->numICEntries,
                        jm->stats->executionCount);
            }
            JITMethod* newJM = compiler_->recompile(compiledMethod);
            if (newJM) {
                // Patch every IC J2J entry-addr pointing at the OLD code
                // to the new (specialized) code.  Without this, callers'
                // stencil_sendJ2J / sendInlineMonoJ2J / sendBlockValue*
                // tail-calls keep entering OLD entry — wasted recompile.
                rewriteIcEntriesAfterRecompile(
                    compiledMethod.rawBits(),
                    reinterpret_cast<uint64_t>(newJM->codeStart()));
                jm = newJM;
            } else {
                // Profile-guided recompile bailed (compile() early-exit on
                // the IC-specialized path) and recompile() restored the old
                // T1 method (still tier==1, numICEntries>0).  Without this
                // flag the trigger above re-fires on EVERY subsequent
                // activation, re-running the full asmjit pipeline → bail →
                // restore, forever (~5000 failed compiles/sec, asmjit
                // codegen dominating reflective/Fuel workloads).  The flag
                // lives in the heap-side stats table (no W^X flip needed).
                jm->stats->flags |= kRecompileFailed;
            }
        }
    }

    // Set up JIT state
    state.jitMethod = jm;
    state.exitReason = ExitNone;
    // j2jDepth is zeroed here; j2jSaveCursor/j2jSaveLimit are set by
    // tryJITActivation before calling tryExecute.
    state.j2jDepth = 0;

    // Validate JITState fields
    if (reinterpret_cast<uint64_t>(state.sp) < 0x10000 ||
        reinterpret_cast<uint64_t>(state.ip) < 0x10000 ||
        reinterpret_cast<uint64_t>(state.tempBase) < 0x10000 ||
        reinterpret_cast<uint64_t>(state.literals) < 0x10000) {
        fprintf(stderr, "[JIT] BUG: invalid JITState in tryExecute: sp=%p ip=%p tempBase=%p literals=%p\n",
                (void*)state.sp, (void*)state.ip,
                (void*)state.tempBase, (void*)state.literals);
        return false;
    }

    // Guard: immediate receivers can't have instance variables.
    if ((state.receiver.isSmallInteger() || state.receiver.isCharacter()) && jm->hasRecvFieldAccess) {
        return false;
    }

    // Bounds-check: receiver must have enough slots for the max field index
    if (jm->hasRecvFieldAccess && state.receiver.isObject()) {
        ObjectHeader* recvObj = reinterpret_cast<ObjectHeader*>(state.receiver.rawBits());
        if (jm->maxRecvFieldIndex >= recvObj->slotCount()) {
            return false;
        }
    }

    // Check for Tier 2 compiled code (asmjit-based).  T2 execution
    // opt-in via PHARO_T2=1.  Default off because T2 is currently
    // equal-or-slower than T1 (multi-bc inline IC doesn't beat T1's
    // 2092-byte stencil_sendJ2J on the hot path).
    //
    // §1.3c: COEXIST MODE (default when T2 enabled).  Even with
    // PHARO_T2=1, let T1 stay in charge for methods both tiers
    // compiled.  T2 only wins when T1 isn't available — which in
    // practice means T1 failed to compile (excluded class,
    // primitive-only, etc.) and someone still wants JIT for those
    // methods.  Opt out via PHARO_T2_REPLACE=1 to restore the old
    // "T2 replaces T1" behavior for bisection.
    // PHARO_T2 is strict "=1" (execute gate).
    const bool noT2Exec = !g_debug.t2Strict;
    static bool t2Replace = GET_DEBUG_BOOL(PHARO_T2_REPLACE);
    void* t2code = noT2Exec ? nullptr : tier2Lookup(compiledMethod.rawBits());
    bool t1Executable = jm && jm->isExecutable();
    bool useT2 = (t2code && t2code != (void*)1) &&
                 (!t1Executable || t2Replace);
    if (useT2) {
        // Tier 2 code has resume support: on initial entry, state.ip == bcStart
        // (offset 0 → start from beginning). On resume after send, state.ip
        // == bcStart + N → dispatch to post-send label.
        // Set jitMethod so chargeJITBytecodes works for T2 entries.
        state.jitMethod = jm ? jm : methodMap_.lookup(compiledMethod.rawBits());
        // No flips — codebase invariant (W^X audit 2026-04-26): thread
        // is in EXECUTABLE mode by default.
        ((void(*)(JITState*))t2code)(&state);
        return true;
    }

    // No flips — codebase invariant: thread is in X mode.  W^X audit
    // 2026-04-26.  Stats writes above went to the heap side-table.
    JIT_CALL(jm->codeStart(), &state);
    fsrLazyRefresh(state);  // FSR M4

    return true;
}

bool JITRuntime::tryResume(Oop compiledMethod, uint32_t bcOffset, JITState& state) {
    if (!initialized_) return false;
    if (__builtin_expect(GET_DEBUG_STR(PHARO_TRACE_JIT_BC) != nullptr, 0) && interp_)
        interp_->traceJitBc("tryResume", compiledMethod, (long)bcOffset);
    static bool noResume = GET_DEBUG_BOOL(PHARO_NO_RESUME);
    if (noResume) return false;

    // T2 resume DISABLED: MIR's register allocator spills values to the C
    // stack during normal execution. When resume dispatch jumps to a label
    // inside the function, those spill slots contain stale data from previous
    // calls (e.g., megaCache pointers from jit_t2_send), causing stack
    // corruption (session 20: &megaCache_[65535] at FP+6).
    // T2 code still runs via tryExecute (entry at offset 0) where the
    // function prologue properly initializes all spill slots.
    // Fall through to T1 stencil resume below.

    // Resume-refusal telemetry (PHARO_JIT_FAIL_REASONS=1): dict-bench
    // J2J-r success is only ~22%; classify the 78%.
    static uint64_t rrNoJM = 0, rrEntryState = 0, rrCodeOff = 0, rrOk = 0;
    const bool rrLog = GET_DEBUG_BOOL(PHARO_JIT_FAIL_REASONS);
    auto rrDump = [&]() {
        if (rrLog && (((rrNoJM + rrEntryState + rrCodeOff + rrOk) & 0xFFF) == 0))
            fprintf(stderr, "[RESUME-REFUSE] ok=%llu noJM=%llu entryState=%llu codeOff=%llu\n",
                (unsigned long long)rrOk, (unsigned long long)rrNoJM,
                (unsigned long long)rrEntryState, (unsigned long long)rrCodeOff);
    };
    JITMethod* jm = methodMap_.lookup(compiledMethod.rawBits());
    if (!jm || !jm->isExecutable()) { rrNoJM++; rrDump(); return false; }

    // Safety: refuse to resume at a bytecode offset whose stencil reads
    // operands from registers (x19-x22, "_N" variants). The stencil chain
    // before this offset would have populated those registers, but we're
    // entering cold — registers contain whatever the C caller left there.
    // Non-boolean spill-and-deopt paths in the _1 jump stencils would
    // push garbage and EXIT_SEND without updating s->ip, creating a stack
    // leak. Deferred-issues.md #4 (Session 15).
    if (getBcEntryState(jm, bcOffset) != 0) { rrEntryState++; rrDump(); return false; }

    // No makeWritable — touch's lastUsedEpoch write is now to the heap
    // side-table (W^X audit 2026-04-26).  No JITMethod field writes
    // happen below.

    // Look up the code offset for this bytecode offset
    uint32_t codeOffset = jm->codeOffsetForBC(bcOffset);
    if (codeOffset == 0 || codeOffset >= jm->codeSize) {
        rrCodeOff++; rrDump();
        if (rrLog && rrCodeOff >= 2000000 && rrCodeOff <= 2000030 && jm->bcStartCache) {
            const uint8_t* bs = reinterpret_cast<const uint8_t*>(jm->bcStartCache);
            std::string rrSel = interp_ ? interp_->memory().selectorOf(compiledMethod) : std::string("?");
            fprintf(stderr, "[RR-CODEOFF] sel=#%s tier=%d real0 bcOff=%u nBC=%u codeOff=%u op-1=0x%02x op-2=0x%02x\n",
                rrSel.c_str(), (int)jm->tier, bcOffset, jm->numBytecodes, codeOffset,
                bcOffset >= 1 ? bs[bcOffset-1] : 0xFF,
                bcOffset >= 2 ? bs[bcOffset-2] : 0xFF);
        }
        return false;
    }

    // Validate that codeOffset is within the machine code region, not the
    // literal pool / bcToCode table / IC data appended after it.
    // bcToCodeTable[numBytecodes] is the sentinel = end of machine code.
    uint32_t machineCodeEnd = jm->bcToCodeTable()[jm->numBytecodes];
    if (codeOffset >= machineCodeEnd) {
        fprintf(stderr, "[JIT] BUG: resume codeOffset %u >= machineCodeEnd %u (bc %u)\n",
                codeOffset, machineCodeEnd, bcOffset);
        return false;
    }

    // Validate state.sp is a reasonable pointer (not a SmallInteger or low address)
    if (reinterpret_cast<uint64_t>(state.sp) < 0x10000) {
        fprintf(stderr, "[JIT] BUG: resume sp=%p looks invalid\n", (void*)state.sp);
        return false;
    }

    // Touch for LRU tracking
    rrOk++; rrDump();
    codeZone_.touch(jm);

    // Set up JIT state
    state.jitMethod = jm;
    state.exitReason = ExitNone;
    // Reset per-entry J2J counters. Cursor/limit are NOT cleared here —
    // the caller controls whether J2J is enabled by setting them to a valid
    // pool slice (enable) or nullptr (disable, safe default since
    // nullptr >= nullptr → true → stencils bail to EXIT_SEND_CACHED).
    state.j2jDepth = 0;
    state.j2jTotalCalls = 0;
    // Note: yieldCountdown is NOT reset here — it must persist across chain
    // loop iterations so backward jumps eventually reach 0 and yield.
    // It's initialized by tryJITActivation and reset by ExitYield handlers.

    // Validate IC buffer is allocated when expected (heap-side, not in
    // code zone — see JITMethod::icBuffer 2026-05-03 comment).
    if (jm->numICEntries > 0 && !jm->icBuffer) {
        fprintf(stderr,
                "[JIT] BUG: numICEntries=%u but icBuffer is null\n",
                jm->numICEntries);
        return false;
    }

    // Guard: immediate receivers can't have instance variables.
    if ((state.receiver.isSmallInteger() || state.receiver.isCharacter()) && jm->hasRecvFieldAccess) {
        return false;  // Let interpreter handle it
    }

    // Bounds-check: receiver must have enough slots for the max field index
    if (jm->hasRecvFieldAccess && state.receiver.isObject()) {
        ObjectHeader* recvObj = reinterpret_cast<ObjectHeader*>(state.receiver.rawBits());
        size_t slotCount = recvObj->slotCount();
        if (jm->maxRecvFieldIndex >= slotCount) {
            return false;  // Let interpreter handle
        }
    }

    // No flips — codebase invariant (W^X audit 2026-04-26): thread is
    // in EXECUTABLE mode by default.

    // Enter at the specified code offset
    StencilFunc entry = reinterpret_cast<StencilFunc>(jm->codeStart() + codeOffset);

    // Final sp validation just before entry
    if (reinterpret_cast<uint64_t>(state.sp) < 0x10000) {
        fprintf(stderr, "[JIT] BUG: sp=%p just before stencil entry (bc=%u code=%u)\n",
                (void*)state.sp, bcOffset, codeOffset);
        return false;
    }

    // Final entry-address sanity: must be within OUR code zone, not in
    // an evicted/freed area or asmjit's allocator zone.  Bug 11b layer 4:
    // a stale `jm` from a previous activation slipped through methodMap
    // checks and `entry` lands at a JITMethod-shaped slot whose code
    // body was never properly populated (zero bytes → ARM64 UDF).
    uint8_t* entryByte = reinterpret_cast<uint8_t*>(entry);
    if (!codeZone_.contains(entryByte)) {
        fprintf(stderr, "[JIT] BUG: tryResume entry %p outside code zone (bc=%u code=%u jm=%p)\n",
                (void*)entry, bcOffset, codeOffset, (void*)jm);
        return false;
    }
    // Defensive findMethodByPC scan was 93% of tryResume CPU on Linux ARM
    // (Pi 5 perf profile, bench3 block(500K)).  The check is redundant:
    // - methodMap.lookup(compiledMethodOop) above already dereferenced jm
    //   and verified jm->compiledMethodOop matches the lookup key.
    // - entry = jm->codeStart() + codeOffset is mathematically inside jm
    //   by construction.
    // The scan is paranoia from "Bug 11b layer 4" — keep it available
    // under PHARO_JIT_VALIDATE_ENTRY=1 for diagnosis when that bug
    // shape recurs, but skip on the hot path.  Removing it took
    // block(500K) on Pi 5 from 1980ms → expected 100-200ms.
    if (GET_DEBUG_BOOL(PHARO_JIT_VALIDATE_ENTRY)) {
        JITMethod* entryMethod = codeZone_.findMethodByPC(reinterpret_cast<uint64_t>(entry));
        if (entryMethod != jm) {
            fprintf(stderr, "[JIT] BUG: tryResume entry %p in wrong method (expected jm=%p, got %p) bc=%u code=%u\n",
                    (void*)entry, (void*)jm, (void*)entryMethod, bcOffset, codeOffset);
            return false;
        }
    }

    // PHARO_BC5_DUMP=1: dump tryResume state at every resume site of
    // a *>>scanFor:.  Used to find which resume corrupts state.
    {
        static int bc5count = 0;
        if (GET_DEBUG_BOOL(PHARO_BC5_DUMP) && interp_ && bc5count < 80) {
            std::string sel = interp_->memory().selectorOf(compiledMethod);
            if (sel == "scanFor:") {
                bc5count++;
                Oop methodClass = interp_->methodClassOf(compiledMethod);
                std::string cls = interp_->memory().classNameOf(methodClass);
                Oop tos = state.sp > state.tempBase
                    ? state.sp[-1] : Oop::fromRawBits(0);
                Oop t3 = state.tempBase[3];
                Oop t5 = state.tempBase[5];
                auto desc = [&](Oop o) -> std::string {
                    if (o.isSmallInteger()) {
                        char buf[64];
                        snprintf(buf, sizeof(buf), "SmI(%lld)",
                            (long long)o.asSmallInteger());
                        return buf;
                    }
                    if (o.isNil()) return "nil";
                    if (o.isObject() && o.rawBits() > 0x10000) {
                        return interp_->memory().classNameOf(
                            interp_->memory().classOf(o));
                    }
                    char buf[32];
                    snprintf(buf, sizeof(buf), "raw=0x%llx",
                        (unsigned long long)o.rawBits());
                    return buf;
                };
                Oop t2 = state.tempBase[2];
                Oop t4 = state.tempBase[4];
                fprintf(stderr,
                    "[BC5-DUMP #%d] %s>>scanFor: bc=%u sp=%p tempBase=%p\n"
                    "  TOS = 0x%llx %s\n"
                    "  temp2 (=start) = 0x%llx %s\n"
                    "  temp3 (=finish) = 0x%llx %s\n"
                    "  temp4 (=loop limit) = 0x%llx %s\n"
                    "  temp5 (=loop index) = 0x%llx %s\n",
                    bc5count, cls.c_str(), bcOffset,
                    (void*)state.sp, (void*)state.tempBase,
                    (unsigned long long)tos.rawBits(), desc(tos).c_str(),
                    (unsigned long long)t2.rawBits(), desc(t2).c_str(),
                    (unsigned long long)t3.rawBits(), desc(t3).c_str(),
                    (unsigned long long)t4.rawBits(), desc(t4).c_str(),
                    (unsigned long long)t5.rawBits(), desc(t5).c_str());
                // Dump receiver's instVar 1 (= array for HashedCollection)
                // and its actual slot count vs what temp3 thinks.
                if (state.receiver.isObject() && state.receiver.rawBits() > 0x10000) {
                    ObjectHeader* rh = state.receiver.asObjectPtr();
                    if (rh->slotCount() >= 2) {
                        Oop arr = rh->slots()[1];
                        fprintf(stderr,
                            "  receiver.iv[1] (= array) = 0x%llx %s\n",
                            (unsigned long long)arr.rawBits(), desc(arr).c_str());
                        if (arr.isObject() && arr.rawBits() > 0x10000) {
                            ObjectHeader* ah = arr.asObjectPtr();
                            fprintf(stderr,
                                "  array.slotCount = %zu (vs temp3=%s)\n",
                                ah->slotCount(), desc(t3).c_str());
                        }
                    }
                }
                // sp-relative dump (a few stack slots below TOS)
                for (int k = 0; k < 5 && state.sp - k - 1 >= state.tempBase; k++) {
                    Oop v = state.sp[-(k + 1)];
                    fprintf(stderr,
                        "  sp[-%d] = 0x%llx %s\n", k + 1,
                        (unsigned long long)v.rawBits(), desc(v).c_str());
                }
            }
        }
    }

    // 2026-05-07 A1: optional sp-delta trace across each tryResume.
    // PHARO_TRACE_RESUME_SP=1 enables; gated to keep zero overhead off.
    Oop* spBefore = state.sp;

#if PHARO_JIT_ENABLED && defined(PHARO_ASM_TRAMPOLINE) && defined(__aarch64__)
    // 2026-05-24: hoist x19=state.jitMethod, x20=state.j2jDepthInc
    // before entering JIT code so asmjit-T1 emits see consistent
    // register state (trampoline + JIT_CALL guarantee this; bare
    // entry() call from C did not).  See pharo_jit_osr_resume.
    pharo_jit_osr_resume(&state, reinterpret_cast<void*>(entry));
    fsrLazyRefresh(state);  // FSR M4
#else
    // x86 sp-residency: route the mid-method resume through JIT_CALL so it
    // loads rbx=state.sp live-in (PHARO_T1_X86_SP_IN_REG).  At flag=0 / non-
    // residency builds JIT_CALL is the plain `entry(state)` call — byte-
    // identical.  Without this, tryResume/tryResumeFast entered resumed JIT
    // code with a garbage sp register (the arm64 #if branch uses
    // pharo_jit_osr_resume for the analogous x25 hoist).
    JIT_CALL(reinterpret_cast<void*>(entry), &state);
#endif

    if (__builtin_expect(GET_DEBUG_BOOL(PHARO_TRACE_RESUME_SP), 0)) {
        ptrdiff_t delta = state.sp - spBefore;
        std::string sel = interp_ ? interp_->memory().selectorOf(compiledMethod) : "?";
        static size_t cnt = 0;
        cnt++;
        if (cnt <= 30 || (delta != 0 && cnt < 200)) {
            fprintf(stderr,
                "[RESUME-SP] #%zu method=#%s bcOff=%u "
                "delta=%+lld exit=%u\n",
                cnt, sel.c_str(), bcOffset,
                (long long)delta, (unsigned)state.exitReason);
        }
    }
    // Stay in X — codebase invariant.  W^X audit 2026-04-26.
    return true;
}

bool JITRuntime::tryResumeFast(JITMethod* jm, uint32_t bcOffset, JITState& state) {
    // Fast resume: caller guarantees jm is the same JITMethod we just exited
    // from, so we skip method map lookup, IC validation, receiver bounds
    // check, and LRU touch.  No JITMethod-field writes happen here, and
    // the codebase invariant (W^X audit 2026-04-26) is that the thread
    // is in EXECUTABLE mode by default — no flips needed.
    if (!jm->isExecutable()) return false;

    uint32_t codeOffset = jm->codeOffsetForBC(bcOffset);
    if (codeOffset == 0 || codeOffset >= jm->codeSize) return false;

    // Set up JIT state
    // Safety: refuse register-reading (_N) entry offsets — see tryResume.
    if (getBcEntryState(jm, bcOffset) != 0) return false;

    state.jitMethod = jm;
    state.exitReason = ExitNone;

    StencilFunc entry = reinterpret_cast<StencilFunc>(jm->codeStart() + codeOffset);
#if PHARO_JIT_ENABLED && defined(PHARO_ASM_TRAMPOLINE) && defined(__aarch64__)
    pharo_jit_osr_resume(&state, reinterpret_cast<void*>(entry));
    fsrLazyRefresh(state);  // FSR M4
#else
    // x86 sp-residency: route the mid-method resume through JIT_CALL so it
    // loads rbx=state.sp live-in (PHARO_T1_X86_SP_IN_REG).  At flag=0 / non-
    // residency builds JIT_CALL is the plain `entry(state)` call — byte-
    // identical.  Without this, tryResume/tryResumeFast entered resumed JIT
    // code with a garbage sp register (the arm64 #if branch uses
    // pharo_jit_osr_resume for the analogous x25 hoist).
    JIT_CALL(reinterpret_cast<void*>(entry), &state);
#endif
    return true;
}

// Walk every compiled method's IC sites, classify each by polymorphism,
// and print a histogram.  Uses the same IC layout constants as the
// stencil (IC_ENTRIES_PER_SITE, IC_BYTES_PER_ENTRY).
//
// Sista inlining Phase 1 diagnostic: if the bulk of sites are
// monomorphic or 2-way, speculative inlining is worth implementing.
// If most hot sites are megamorphic, inlining won't help and the
// whole project premise is wrong.
void JITRuntime::dumpICHistogram() const {
    if (!initialized_) {
        fprintf(stderr, "[IC-HIST] runtime not initialized\n");
        return;
    }

    size_t totalSites   = 0;
    size_t emptySites   = 0;
    size_t monoSites    = 0;
    size_t poly2Sites   = 0;
    size_t poly3Sites   = 0;
    size_t poly4plus    = 0;
    size_t compiledMethods = 0;

    JITMethod* m = codeZone_.firstMethod();
    while (m) {
        if (m->state == MethodState::Compiled && m->numICEntries > 0
                && m->icBuffer) {
            compiledMethods++;
            uint8_t* icStart = m->icZoneStart();
            for (uint32_t s = 0; s < m->numICEntries; s++) {
                totalSites++;
                uint64_t* slots = reinterpret_cast<uint64_t*>(
                    icStart + s * IC_BYTES_PER_SITE);
                // Count non-empty entries.  Entry layout:
                //   slots[3*i + 0] = classKey
                //   slots[3*i + 1] = method
                //   slots[3*i + 2] = extra
                // Key == 0 → empty entry.
                uint32_t populated = 0;
                for (uint32_t i = 0; i < IC_ENTRIES_PER_SITE; i++) {
                    if (slots[i * 3] != 0) populated++;
                }
                switch (populated) {
                    case 0: emptySites++; break;
                    case 1: monoSites++;  break;
                    case 2: poly2Sites++; break;
                    case 3: poly3Sites++; break;
                    default: poly4plus++; break;
                }
            }
        }
        m = m->nextInZone;
    }

    fprintf(stderr, "[IC-HIST] compiledMethods=%zu totalSites=%zu\n",
            compiledMethods, totalSites);
    if (totalSites == 0) {
        fprintf(stderr, "[IC-HIST]   (no sites)\n");
        return;
    }
    auto pct = [&](size_t n) { return 100.0 * n / (double)totalSites; };
    fprintf(stderr, "[IC-HIST]   empty:        %zu (%.1f%%)\n", emptySites, pct(emptySites));
    fprintf(stderr, "[IC-HIST]   monomorphic:  %zu (%.1f%%)\n", monoSites,  pct(monoSites));
    fprintf(stderr, "[IC-HIST]   2-way poly:   %zu (%.1f%%)\n", poly2Sites, pct(poly2Sites));
    fprintf(stderr, "[IC-HIST]   3-way poly:   %zu (%.1f%%)\n", poly3Sites, pct(poly3Sites));
    fprintf(stderr, "[IC-HIST]   4+-way poly:  %zu (%.1f%%)\n", poly4plus,  pct(poly4plus));
    // Key ratio for Sista: sites with exactly 1 or 2 observed classes
    // are candidates for speculative inlining.
    size_t inlinable = monoSites + poly2Sites;
    fprintf(stderr, "[IC-HIST] inlinable (mono or 2-way) / non-empty: %.1f%%\n",
            100.0 * inlinable / (double)(totalSites - emptySites));
}

// Drop every cached raw code address that points into a just-evicted span.
//
// Incremental eviction frees methods into the free list without touching the
// caches that hold their entry addresses.  The FULL-flush path has always
// called flushCaches() for exactly this reason -- its comment spells it out:
// "the megaCache's jitEntry fields still point into the freed zone space ...
// with linked sites they would be live wrong-execution."  The incremental
// path scrubbed only bit-60 J2J IC extras and left the rest, so the first
// arm64 sweep with eviction reachable died in batch 501-550 with
//
//     [SIGSEGV] Signal 11  Fault addr=0x0
//     PC not in any active JIT method and not in a named C symbol
//     PC not in any method's allocation footprint either
//
// i.e. a dispatch jumped straight into freed zone space.
//
// This is deliberately narrower than flushCaches(): it keeps warm IC data for
// the methods that SURVIVED, and only drops what actually aims at freed
// memory.  Eviction now runs a few hundred times per long run rather than
// 76,000, but a full IC flush per round would still throw away most of the
// warmth the JIT just paid to build.
void JITRuntime::scrubEvictedCodeRanges(const EvictedCodeRange* ranges,
                                        size_t n) {
    if (!initialized_ || !ranges || n == 0) return;

    // `ranges` arrives sorted and coalesced (allocateWithEviction does it
    // once per round) so this is a binary search, not a scan per probe.
    auto inEvicted = [&](uint64_t addr) {
        return addr != 0 && evictedRangesContain(ranges, n, addr);
    };

    // 1. PMS-linked send sites branch DIRECTLY to callee code, with no cache
    //    read in between, so a link into an evicted method is an immediate
    //    jump into the free list.  There is no per-site index from address
    //    back to site, so unlink globally; links re-establish on the next
    //    send through each site.  Early-outs when nothing is linked.
    unlinkEverything();

    // 2. megaCache holds jitEntry code addresses for megamorphic sends.
    for (size_t k = 0; k < MegaCacheSize; k++) {
        if (inEvicted(megaCache_[k].jitEntry)) {
            // Zero the whole entry, not just jitEntry: methodBits names a
            // CompiledMethod whose JITMethod is gone, and leaving the pair
            // half-valid invites a probe hit that resolves to nothing.
            megaCache_[k] = MegaCacheEntry{};
            ++g_jitStateEpoch;
        }
    }
}

void JITRuntime::flushCaches() {
    if (!initialized_) return;

    // PMS §7 event 5: every linked site mirrors an IC slot 0 that this
    // function is about to zero — unlink first (early-out when no
    // links keeps this path flip-free, as before PMS).
    unlinkEverything();

    // Clear mega cache
    std::memset(megaCache_, 0, sizeof(megaCache_));
    ++g_jitStateEpoch;
    mcfCodeChanged();

    // Clear IC entries but preserve selectorBits (slot 18 of each 19-slot IC).
    // selectorBits is written once at compile time and never re-patched,
    // so zeroing it would permanently disable megamorphic cache probes.
    // Layout per IC site defined by IC_* constants in JITMethod.hpp.
    //
    // 2026-05-03: IC zone moved to heap; no W^X flip required.
    JITMethod* m = codeZone_.firstMethod();
    while (m) {
        if (m->numICEntries > 0 && m->icBuffer) {
            uint8_t* icStart = m->icZoneStart();
            for (uint32_t i = 0; i < m->numICEntries; i++) {
                uint64_t* slots = reinterpret_cast<uint64_t*>(
                    icStart + i * IC_BYTES_PER_SITE);
                // Zero the entries but keep selectorBits at IC_SELBITS_SLOT
                std::memset(slots, 0, IC_SELBITS_SLOT * sizeof(uint64_t));
            }
        }
        m = m->nextInZone;
    }
}

JITRuntime::T2ICSlot* JITRuntime::allocT2ICSlots(int count) {
    if (t2ICNextSlot_ + count > MaxT2ICSlots) return nullptr;
    T2ICSlot* result = &t2ICPool_[t2ICNextSlot_];
    t2ICNextSlot_ += count;
    std::memset(result, 0, count * sizeof(T2ICSlot));
    return result;
}

void JITRuntime::flushT2ICs() {
    // Zero all allocated IC slots (classIndex=0 forces miss on next access)
    if (t2ICNextSlot_ > 0) {
        std::memset(t2ICPool_, 0, t2ICNextSlot_ * sizeof(T2ICSlot));
    }
}

// Rebuild the MethodMap from each JITMethod's (GC-updated)
// compiledMethodOop.  Needed after ANY object motion: full GC calls it
// from recoverAfterGC; the per-SCAVENGE caller is Interpreter::afterGC
// (false) — without it, a scavenge that moves a young CompiledMethod
// leaves the map keyed by the OLD oop bits, so lookups with the new
// oop MISS.  That miss broke the 2026-04-28 patchJITICAfterSend
// foreign-site guard (selBitsArray recovery path), letting a stale
// pendingICPatch_ poison a different send site's IC with a wrong-slot
// inline-getter classification — the MAX_IC=1 wrong-object residual
// (controlled bisect: NO_INLINE_GETTER cures, dummy var doesn't).
void JITRuntime::rebuildMethodMap(bool clearCallCache) {
    if (!initialized_) return;
    methodMap_.clear();
    // The MCF call cache is keyed by method oops and holds only old-space
    // methods.  A full GC can move or free those; a scavenge cannot, so the
    // scavenge caller keeps the cache (clearing it at every scavenge sent
    // every callee back through an exit to refill it).
    if (clearCallCache) mcfClearCallCache();
    JITMethod* m = codeZone_.firstMethod();
    size_t skippedSuperseded = 0;
    // The raw caches derived from compiledMethodOop follow the method when
    // a GC moved it (machine code reads both through x19).  The headers are
    // in the MAP_JIT zone: one write window for the walk, and only for
    // headers that actually changed.
    {
        bool any = false;
        for (JITMethod* c = m; c && !any; c = c->nextInZone)
            any = c->compiledMethodOop
                && c->bcStartCache != c->compiledMethodOop + (2 + (c->methodHeader & 0x7FFF)) * 8;
        if (any) {
            ScopedPatchWriteAccess w(codeZone_.zoneStart(), codeZone_.totalBytes());
            for (JITMethod* c = m; c; c = c->nextInZone) {
                if (!c->compiledMethodOop) continue;
                const uint64_t bs = c->compiledMethodOop + (2 + (c->methodHeader & 0x7FFF)) * 8;
                if (c->bcStartCache == bs) continue;
                c->refreshLiteralsCache();
                c->bcStartCache = bs;
            }
        }
    }
    while (m) {
        // Skip versions that recompile() has replaced.  They stay mapped and
        // executable (live stack frames / IC J2J entries still reach them),
        // but the map entry for their oop belongs to the replacement.  The
        // list is ordered by ADDRESS and insert() updates in place, so
        // without this a superseded tier-1 method allocated ABOVE its
        // tier-2 replacement -- which free-list reuse makes routine once
        // eviction runs -- reclaims the entry on every GC.
        if (m->state == MethodState::Compiled) {
            if (m->stats && (m->stats->flags & kSuperseded)) {
                skippedSuperseded++;
            } else {
                methodMap_.insert(m->compiledMethodOop, m);
            }
        }
        m = m->nextInZone;
    }
    if (skippedSuperseded && GET_DEBUG_BOOL(PHARO_TRACE_RECOMPILE_FLOW)) {
        // How many of those are actively DANGEROUS -- i.e. sit higher in the
        // address-ordered zone list than their own replacement, and so would
        // win the last-writer-wins insert if they were not skipped?  Nonzero
        // only once eviction starts recycling the free list.
        size_t wouldHaveStolen = 0;
        for (JITMethod* q = codeZone_.firstMethod(); q; q = q->nextInZone) {
            if (q->state != MethodState::Compiled) continue;
            if (!q->stats || !(q->stats->flags & kSuperseded)) continue;
            JITMethod* live = methodMap_.lookup(q->compiledMethodOop);
            if (live && (uintptr_t)q > (uintptr_t)live) wouldHaveStolen++;
        }
        fprintf(stderr, "[RECOMP-MAP] rebuildMethodMap skipped %zu superseded"
                " (%zu outrank their replacement)\n",
                skippedSuperseded, wouldHaveStolen);
    }
}

void JITRuntime::recoverAfterGC(ObjectMemory& memory) {
    if (!initialized_) return;
    mcfClearCallCache();

    // PMS §7 event 1: full GC flushes every IC below — unlink all
    // patched sites first (KEEP PERMANENTLY for v1: re-linking is
    // driven by the §6 hooks as ICs re-fill; the "keys are GC-stable
    // so keep links" optimization rests on classIndex stability, an
    // accident of the monotonic class table — see design §13 Q4).
    unlinkEverything();
    if (GET_DEBUG_BOOL(PHARO_T1_PATCH_VERIFY)) {
        // Post-event-1 invariant: nothing may remain linked.
        if (numPatchedSites_ != 0) {
            fprintf(stderr, "[PMS-VERIFY] %zu sites still linked after "
                    "unlinkEverything\n", numPatchedSites_);
            std::abort();
        }
        verifyAllPatchedSites(true);
    }

    // Flush all IC entries: GC compaction moves method and selector oops.
    // forEachRoot visits IC slots, but there are edge cases (recompiled
    // methods, timing between patch and GC) where oops go stale.
    // Flushing is cheap — ICs re-fill on the next few misses.
    // 2026-05-03: IC zone moved to heap; no W^X flip required.
    {
        JITMethod* m = codeZone_.firstMethod();
        // Diagnostic: PHARO_JIT_STALE_LOG=1 logs each stale slot-18 oop
        // at GC-recovery time.  Helps identify which IC writes aren't
        // visited by forEachRoot (Task #41 staleness-source hunt).
        const bool staleLog = g_debug.jitStaleLog;
        size_t totalSites = 0, staleSlot18 = 0, staleEntries = 0;
        while (m) {
            if (m->numICEntries > 0 && m->icBuffer) {
                uint8_t* icStart = m->icZoneStart();
                if (staleLog && interp_) {
                    for (uint32_t i = 0; i < m->numICEntries; i++) {
                        uint64_t* slots = reinterpret_cast<uint64_t*>(
                            icStart + i * IC_BYTES_PER_SITE);
                        totalSites++;
                        uint64_t selBits = slots[IC_SELBITS_SLOT];
                        if (selBits != 0) {
                            Oop sel = Oop::fromRawBits(selBits);
                            if (!interp_->memory().isValidPointer(sel)) {
                                staleSlot18++;
                                fprintf(stderr,
                                    "[STALE-SELBITS] m=%p oop=0x%llx state=%d "
                                    "site=%u/%u selBits=0x%llx (not-in-heap)\n",
                                    (void*)m,
                                    (unsigned long long)m->compiledMethodOop,
                                    (int)m->state, i, m->numICEntries,
                                    (unsigned long long)selBits);
                            } else {
                                // In-heap check: is it still a Symbol?
                                uint32_t ci = sel.asObjectPtr()->classIndex();
                                // Symbol classIndex varies but should be stable
                                // across runs; we just check for wildly
                                // different (0 or huge) as a sanity.
                                if (ci == 0 || ci > 100000) {
                                    staleSlot18++;
                                    fprintf(stderr,
                                        "[STALE-SELBITS-CI] m=%p oop=0x%llx "
                                        "state=%d site=%u/%u selBits=0x%llx "
                                        "classIndex=%u\n",
                                        (void*)m,
                                        (unsigned long long)m->compiledMethodOop,
                                        (int)m->state, i, m->numICEntries,
                                        (unsigned long long)selBits, ci);
                                }
                            }
                        }
                        uint64_t methBits0 = slots[1];
                        if (methBits0 != 0) {
                            Oop meth = Oop::fromRawBits(methBits0);
                            if (!interp_->memory().isValidPointer(meth)) {
                                staleEntries++;
                            }
                        }
                    }
                }
                // DIAGNOSTIC MODE PHARO_JIT_KEEP_ICS=1: preserve slot 18
                // (selectorBits) to study the flaky crash symptom.
                // Don't merge this in; it causes 1/3 crashes.
                if (g_debug.jitKeepICs) {
                    constexpr size_t entriesBytes = IC_SELBITS_SLOT * sizeof(uint64_t);
                    for (uint32_t i = 0; i < m->numICEntries; i++) {
                        std::memset(icStart + i * IC_BYTES_PER_SITE, 0, entriesBytes);
                    }
                } else {
                    // Selective per-entry clear: zero key/method (stale Oops
                    // and stale call addresses), but preserve the upper-16
                    // flag bits in `extras`.  Bits 48-63 are static markers
                    // (J2J_ENTRY_BIT at 60, BLOCK_VALUE_BIT at 59,
                    // RETURNS_LITERAL at 58, MULTI_SLOT at 57, SELF_REC_BIT
                    // at 56, primKind at 48-52) that the pure-J2J gate in
                    // AsmjitT1.cpp reads to decide whether to inline.  The
                    // old full memset cleared bit 60 every GC, so the gate
                    // bailed for the rest of any hot loop touched by GC —
                    // making the inline-J2J fast path a no-op on fib.
                    // selectorBits (slot 18) and hitCount (slot 19) are
                    // cleared too, matching the previous semantics:
                    //   - selectorBits is an Oop; jit_rt_ic_miss recovers
                    //     it from selBitsArray on demand.
                    //   - hitCount is a recompile counter, fine to reset.
                    // Lower 47 bits of `extras` (J2J_ADDR_MASK) hold a
                    // JIT code-zone address that may have changed across
                    // recompile — clear them so the IC re-fill writes a
                    // fresh address.  See docs/jit-may20.md Step 1.
                    static_assert((1ULL << 60) & 0xFFFF000000000000ULL,
                                  "bit 60 must lie within FLAGS_MASK");
                    constexpr uint64_t FLAGS_MASK = 0xFFFF000000000000ULL;
                    // selectorBits comes back from selBitsArray (a GC root,
                    // updated by this GC).  Leaving it 0 disarmed the MCF
                    // megacache probe, which needs the site's selector, at
                    // every megamorphic site for the rest of the run after
                    // the first full GC (lexicon: 7.5M exits, 2026-10-14).
                    const uint64_t* sba = m->selBitsArray();
                    for (uint32_t i = 0; i < m->numICEntries; i++) {
                        uint64_t* slots = reinterpret_cast<uint64_t*>(
                            icStart + i * IC_BYTES_PER_SITE);
                        for (uint32_t e = 0; e < IC_ENTRIES_PER_SITE; e++) {
                            slots[e * 3]     = 0;                 // key
                            slots[e * 3 + 1] = 0;                 // method
                            slots[e * 3 + 2] &= FLAGS_MASK;       // extras: flags only
                        }
                        slots[IC_SELBITS_SLOT]  = sba ? sba[i] : 0;   // selectorBits
                        slots[IC_HITCOUNT_SLOT] = 0;              // hitCount
                    }
                }
            }
            m = m->nextInZone;
        }
        if (staleLog && totalSites > 0) {
            fprintf(stderr,
                "[STALE-SUMMARY] sites=%zu staleSlot18=%zu staleEntries=%zu\n",
                totalSites, staleSlot18, staleEntries);
        }
    }
    // Clear mega cache: keyed by selectorBits which changed.
    std::memset(megaCache_, 0, sizeof(megaCache_));
    ++g_jitStateEpoch;

    // Flush T2 monomorphic IC slots (resolvedBits are stale after compaction)
    flushT2ICs();

    // Flush asmjit-T2 IC buffers too — each T2-compiled send has its own
    // 152-byte IC storing methodBits Oops that can become stale post-GC.
    if (tier2Compiler_) tier2Compiler_->flushAllICs();

    // Update nil/true/false bits (GC may have moved them)
    updateSpecialOops(memory);

    // Rebuild MethodMap — keys are compiledMethodOop bits which were updated
    // in-place by forEachRoot during updatePointersAfterCompact, but the
    // MethodMap hash table still has the old key values.
    rebuildMethodMap();

    // Initial-compile-failed negative cache: keys were GC-updated in place
    // by forEachRoot (visited next to countMap_), but their hash positions
    // are stale after a move — rehash, same as countMap_ below.  (Was a
    // clear() before 2026-06-10, which re-ran the asmjit pipeline on every
    // failing method once per GC: 1.4M+ failed compile attempts per
    // 60-class SUnit batch, ~700/sec of pure codegen churn.)
    rehashInitialCompileFailed();

    // Count map: keys were updated in-place by forEachRoot during compaction,
    // but hash positions are stale (same issue as methodMap and megaCache).
    // Rehash to fix positions. Methods that are already compiled (in methodMap)
    // don't need counting anymore — drop them to reduce future probe overhead.
    {
        // Heap-allocate temp because CountMapSize*sizeof(CountEntry) = 196KB
        auto* temp = new CountEntry[CountMapSize];
        std::memcpy(temp, countMap_, sizeof(countMap_));
        std::memset(countMap_, 0, sizeof(countMap_));
        for (size_t i = 0; i < CountMapSize; i++) {
            if (temp[i].key == 0) continue;
            // Skip entries for methods already compiled — no need to count them
            if (methodMap_.lookup(temp[i].key)) continue;
            size_t idx = countMapIndex(temp[i].key);
            for (size_t probe = 0; probe < 8; probe++) {
                size_t slot = (idx + probe) % CountMapSize;
                if (countMap_[slot].key == 0) {
                    countMap_[slot] = temp[i];
                    break;
                }
            }
        }
        delete[] temp;
    }

    // Tier 2 map: keys were updated in-place by forEachRoot, but hash positions
    // are stale. Rehash to fix.
    {
        Tier2Entry temp[Tier2MapSize];
        std::memcpy(temp, tier2Map_, sizeof(tier2Map_));
        std::memset(tier2Map_, 0, sizeof(tier2Map_));
        for (size_t i = 0; i < Tier2MapSize; i++) {
            if (temp[i].key == 0) continue;
            tier2Insert(temp[i].key, temp[i].func);
        }
    }
    // 2026-05-03: previous flushCaches/recoverAfterGC IC clear paths
    // both needed code-zone makeWritable/makeExecutable; with IC moved
    // to heap that round-trip is gone.
}

} // namespace jit
} // namespace pharo

#endif // PHARO_JIT_ENABLED
