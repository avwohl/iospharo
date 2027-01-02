# PharoVM - Clean C++ VM for macOS, iOS, and Linux
cmake_minimum_required(VERSION 3.20)

# OBJC language is Apple-only.  On Linux we drop it from the LANGUAGES
# list since there's no Objective-C compiler on a typical Linux host.
if(APPLE OR CMAKE_HOST_SYSTEM_NAME STREQUAL "Darwin")
    project(PharoVM LANGUAGES C CXX OBJC ASM)
else()
    project(PharoVM LANGUAGES C CXX ASM)
endif()

# Default build type.  Without this, a configure that omits -DCMAKE_BUILD_TYPE
# leaves CMAKE_BUILD_TYPE empty, and since PharoVMCore's target_compile_options
# add no -O flag, the VM compiles at -O0.  That made the dev build (and every
# `build/test_load_image` SUnit run / AWS-box sweep) ~9x slower on reflective /
# interpreter-heavy code than the -O2 shipping xcframework — turning CPU-bound
# tests into spurious watchdog TIMEOUTs and skewing the SUnit-vs-Cog comparison.
# RelWithDebInfo (-O2 -g) keeps symbols for the lldb JIT-debugging workflow.
# For clean single-stepping, configure with -DCMAKE_BUILD_TYPE=Debug explicitly.
if(NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
    set(CMAKE_BUILD_TYPE RelWithDebInfo CACHE STRING
        "Build type (default RelWithDebInfo = -O2 -g)" FORCE)
    message(STATUS "CMAKE_BUILD_TYPE not set — defaulting to RelWithDebInfo (-O2 -g)")
endif()

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

# Windows is a clang-only target.  Interpreter.cpp uses computed gotos
# (goto *table[bc]) and GNU inline asm, neither of which MSVC cl.exe /
# clang-cl-in-MSVC-mode accept.  Fail early with a clear message instead
# of a wall of syntax errors.  Build with LLVM-MinGW / MSYS2 CLANG64
# (-DCMAKE_C_COMPILER=clang -DCMAKE_CXX_COMPILER=clang++).
# See docs/windows-port-plan.md.
if(WIN32 AND MSVC)
    message(FATAL_ERROR
        "MSVC/clang-cl is unsupported on Windows: the VM uses computed gotos "
        "and GNU inline asm.  Configure with clang (LLVM-MinGW or MSYS2 "
        "CLANG64), e.g. -DCMAKE_C_COMPILER=clang -DCMAKE_CXX_COMPILER=clang++.")
endif()

# Crypto build option — controls DSAPrims, SqueakSSL, and bundled OpenSSL
option(PHARO_WITH_CRYPTO "Include cryptographic libraries (DSAPrims, SqueakSSL, OpenSSL)" ON)

# Detect platform for xcframework slice selection (Apple builds only)
# FORCE_XCFRAMEWORK_PLATFORM can be set externally (e.g., for Mac Catalyst builds
# where cmake configures for iOS but xcodebuild targets macabi)
if(APPLE)
    if(FORCE_XCFRAMEWORK_PLATFORM)
        set(XCFRAMEWORK_PLATFORM "${FORCE_XCFRAMEWORK_PLATFORM}")
    elseif(CMAKE_C_FLAGS MATCHES "macabi" OR CMAKE_CXX_FLAGS MATCHES "macabi")
        set(XCFRAMEWORK_PLATFORM "ios-arm64_x86_64-maccatalyst")
    elseif(CMAKE_SYSTEM_NAME STREQUAL "iOS")
        if(CMAKE_OSX_SYSROOT MATCHES "Simulator")
            set(XCFRAMEWORK_PLATFORM "ios-arm64_x86_64-simulator")
        else()
            set(XCFRAMEWORK_PLATFORM "ios-arm64")
        endif()
    else()
        set(XCFRAMEWORK_PLATFORM "macos-arm64_x86_64")
    endif()
endif()

message(STATUS "Building for platform: ${CMAKE_SYSTEM_NAME}")
message(STATUS "XCFramework slice: ${XCFRAMEWORK_PLATFORM}")
message(STATUS "Crypto support: ${PHARO_WITH_CRYPTO}")

# build/Frameworks/ is gitignored and holds the third-party xcframeworks. Without it
# the build gets all the way to compiling Primitives.cpp before dying on a
# missing <ffi.h>, which says nothing about the actual cause -- it looks like a
# source problem rather than a missing prerequisite. Check the two xcframeworks
# whose headers are on the include path and say what to run. Note these two come
# from their own scripts, not from build-third-party.sh.
# APPLE ONLY. An xcframework is an Apple packaging format and
# XCFRAMEWORK_PLATFORM is only set inside the if(APPLE) block above, so on Linux
# this checked for "build/Frameworks/SDL2.xcframework/" with an empty slice and failed
# every build -- including CI, which is Linux. Linux gets libffi and SDL2 from
# the system.
if(APPLE)
    foreach(REQUIRED_XCF SDL2:build-sdl2.sh libffi:build-libffi.sh)
        string(REPLACE ":" ";" XCF_PARTS ${REQUIRED_XCF})
        list(GET XCF_PARTS 0 XCF_NAME)
        list(GET XCF_PARTS 1 XCF_SCRIPT)
        if(NOT EXISTS ${CMAKE_SOURCE_DIR}/build/Frameworks/${XCF_NAME}.xcframework/${XCFRAMEWORK_PLATFORM})
            message(FATAL_ERROR
                "Missing build/Frameworks/${XCF_NAME}.xcframework/${XCFRAMEWORK_PLATFORM}.\n"
                "The third-party xcframeworks are not checked in. Build them once with:\n"
                "    ./scripts/build-libffi.sh\n"
                "    ./scripts/build-sdl2.sh\n"
                "    ./scripts/build-third-party.sh   # add --no-crypto to skip OpenSSL/libssh2/libgit2\n"
                "This one comes from scripts/${XCF_SCRIPT}.")
        endif()
    endforeach()
endif()

# VM Core Library
set(VM_SOURCES
    src/vm/DebugSettings.cpp
    src/vm/DebugVars.cpp
    src/vm/ShadowSlots.cpp
    src/vm/Profiler.cpp
    src/vm/ObjectMemory.cpp
    src/vm/ImageLoader.cpp
    src/vm/ImageWriter.cpp
    src/vm/Interpreter.cpp
    src/vm/Primitives.cpp
    src/vm/FFI.cpp
    src/vm/InterpreterProxy.cpp
    src/vm/plugins/SocketPlugin.cpp
    src/vm/plugins/NewFilePlugin.cpp
    src/platform/EventQueue.cpp
    src/platform/MotionData.cpp
    src/vm/jit/BcDepthMap.cpp
    src/vm/jit/CodeZone.cpp
    src/vm/jit/JITCompiler.cpp
    src/vm/jit/JITRuntime.cpp
    src/vm/jit/MachineCodeFrames.cpp
    src/vm/jit/SendSitePatcher.cpp
    src/vm/jit/TrampolineAsm.S
    src/vm/jit/asmjit/AsmjitT1.cpp
    src/vm/jit/sista/SistaIR.cpp
    src/vm/jit/sista/SistaBuilder.cpp
    src/vm/jit/sista/SistaRuntime.cpp
)

# Resolve the TARGET arch for per-arch source selection.  CMAKE_OSX_ARCHITECTURES
# is authoritative when set (it drives clang's -arch), so a single-arch macOS
# cross-build (e.g. an x86_64-under-Rosetta build on an arm64 host) selects the
# matching siblings.  Falls back to the host CMAKE_SYSTEM_PROCESSOR when unset
# (normal native builds, including the Linux x86_64 box).  A universal
# "arm64;x86_64" Catalyst build still resolves arm64 here (matches old behavior;
# the per-file compiler #if guards handle the x86 slice of that fat binary).
if(CMAKE_OSX_ARCHITECTURES MATCHES "arm64")
    set(PHARO_TARGET_ARM64 TRUE)
elseif(CMAKE_OSX_ARCHITECTURES)
    set(PHARO_TARGET_ARM64 FALSE)
elseif(CMAKE_SYSTEM_PROCESSOR MATCHES "^(arm64|aarch64|ARM64|AARCH64)$")
    set(PHARO_TARGET_ARM64 TRUE)
else()
    set(PHARO_TARGET_ARM64 FALSE)
endif()

# Sista IR lowering (asmjit-emitted machine code) is per-arch.  The arm64
# implementation is the original full lowerer; the x86_64 implementation
# is being filled in op by op (start with stub that defers everything to
# tier-1).
if(PHARO_TARGET_ARM64)
    list(APPEND VM_SOURCES src/vm/jit/sista/SistaLowering_arm64.cpp)
else()
    list(APPEND VM_SOURCES src/vm/jit/sista/SistaLowering_x86_64.cpp)
endif()

# Tier-2 asmjit-emitted machine code, same arch-split pattern as
# SistaLowering above.  The arm64 path is the original Tier2Compiler.cpp;
# the x86_64 sibling starts as a stub that bails every method to tier-1
# and gets filled in op by op.
if(PHARO_TARGET_ARM64)
    list(APPEND VM_SOURCES src/vm/jit/Tier2Compiler_arm64.cpp)
else()
    list(APPEND VM_SOURCES src/vm/jit/Tier2Compiler_x86_64.cpp)
endif()

# Ensure the .S file is treated as a C-preprocessed assembly source so the
# #define constants inside resolve at build time.
set_source_files_properties(src/vm/jit/TrampolineAsm.S PROPERTIES
    LANGUAGE ASM
)

# Mark Objective-C sources explicitly
set_source_files_properties(src/vm/ObjCExceptionGuard.m PROPERTIES LANGUAGE OBJC)

# VMMaker-generated C plugins (compiled as C, not C++)
set(PLUGIN_C_SOURCES
    src/vm/plugins/B2DPlugin.c
    src/vm/plugins/JPEGReaderPlugin.c
)

# JPEGReadWriter2Plugin with bundled libjpeg 6b
file(GLOB JPEG_SOURCES src/vm/plugins/jpeg/*.c)
list(APPEND PLUGIN_C_SOURCES ${JPEG_SOURCES})

# FFI Test Library (force-loaded symbols available via dlsym)
file(GLOB TESTLIB_SOURCES src/vm/plugins/testlib/*.c)
list(APPEND PLUGIN_C_SOURCES ${TESTLIB_SOURCES})

# Crypto plugins (conditional)
if(PHARO_WITH_CRYPTO)
    list(APPEND PLUGIN_C_SOURCES
        src/vm/plugins/DSAPrims.c
        src/vm/plugins/SqueakSSL.c
    )
    # SSL platform backend: sqMacSSL (Darwin, Security.framework) on Apple;
    # sqGenericSSL.c — a real OpenSSL backend — on Linux (linked against system
    # libssl/libcrypto in the Linux section below; needs libssl-dev).  Enabling
    # crypto also brings in the DSAPlugin's native SHA1/MD5/DSA primitives.
    # (sqGenericSSL.c was a no-op stub until 2026-06-26; HTTPS now works for
    # TLS 1.2 — see docs/sunit-3way-comparison.md and the SqueakSSL notes.)
    if(APPLE)
        list(APPEND PLUGIN_C_SOURCES src/vm/plugins/sqMacSSL.c)
        # Only use the public declaration. Some older SDKs export the symbol
        # without declaring it in Security.framework.
        include(CheckSymbolExists)
        include(CMakePushCheckState)
        cmake_push_check_state(RESET)
        set(CMAKE_REQUIRED_LIBRARIES "-framework Security")
        check_symbol_exists(SecIdentityCreate "Security/Security.h" HAVE_SEC_IDENTITY_CREATE)
        cmake_pop_check_state()
        if(HAVE_SEC_IDENTITY_CREATE)
            list(APPEND PLUGIN_C_SOURCES src/vm/plugins/sqMacSSLIdentity.c)
            set_property(SOURCE src/vm/plugins/sqMacSSL.c APPEND PROPERTY
                COMPILE_DEFINITIONS HAVE_SEC_IDENTITY_CREATE=1)
        endif()
    else()
        list(APPEND PLUGIN_C_SOURCES src/vm/plugins/sqGenericSSL.c)
    endif()
endif()

# Mark all plugin sources as C language and set include paths
set_source_files_properties(${PLUGIN_C_SOURCES} PROPERTIES LANGUAGE C)
list(APPEND VM_SOURCES ${PLUGIN_C_SOURCES})

# Tier 2 JIT backend: asmjit (replaced MIR 2026-04-17).
# See docs/jit-toolkit-evaluation.md for rationale.
# Configure asmjit as a static library, embedded from the submodule.

# A plain `git clone` (without --recurse-submodules) leaves third_party/asmjit
# empty.  Without this guard the failure surfaces as CMake's generic
# "does not contain a CMakeLists.txt file" from the add_subdirectory() below,
# which does not tell a newcomer what to do.  Say it plainly instead.
if(NOT EXISTS "${CMAKE_SOURCE_DIR}/third_party/asmjit/CMakeLists.txt")
    message(FATAL_ERROR
        "third_party/asmjit is empty — the git submodule is not initialised.\n"
        "Run:\n"
        "    git submodule update --init --recursive\n"
        "(or clone with --recurse-submodules next time).\n"
        "asmjit is the Tier 2 JIT backend and is required to build the VM.")
endif()

set(ASMJIT_STATIC ON CACHE BOOL "Build asmjit as static library")
set(ASMJIT_TEST OFF CACHE BOOL "Skip asmjit's own test suite")

# Apply local patches to asmjit submodule (idempotent).
# See third_party/patches/ for the patch set + rationale.
#
# Apple-only: every patch here is an Apple/Catalyst fix (the lone one adds
# <libkern/OSCacheControl.h>, inside asmjit's #if defined(__APPLE__) block).
# The patched code is inert on Linux/Windows, and `git apply` can spuriously
# fail on a freshly cloned (CRLF) Windows working tree — so skip on non-Apple.
file(GLOB _asmjit_patches "${CMAKE_SOURCE_DIR}/third_party/patches/asmjit-*.patch")
list(SORT _asmjit_patches)
if(APPLE)
foreach(_patch IN LISTS _asmjit_patches)
    # Already-applied? `git apply --reverse --check` exits 0 if so.
    execute_process(
        COMMAND git apply --reverse --check "${_patch}"
        WORKING_DIRECTORY "${CMAKE_SOURCE_DIR}/third_party/asmjit"
        RESULT_VARIABLE _already_applied
        OUTPUT_QUIET ERROR_QUIET
    )
    if(NOT _already_applied EQUAL 0)
        execute_process(
            COMMAND git apply "${_patch}"
            WORKING_DIRECTORY "${CMAKE_SOURCE_DIR}/third_party/asmjit"
            RESULT_VARIABLE _apply_result
        )
        if(NOT _apply_result EQUAL 0)
            message(FATAL_ERROR "Failed to apply ${_patch}")
        endif()
        get_filename_component(_patch_name "${_patch}" NAME)
        message(STATUS "Applied asmjit patch: ${_patch_name}")
    endif()
endforeach()
endif()  # APPLE: asmjit patches are Apple-only

add_subdirectory(third_party/asmjit EXCLUDE_FROM_ALL)

# Per-platform implementation files.  Each function declared in
# src/platform/Platform.hpp has exactly ONE definition per target;
# CMake selects the right .cpp here.  See docs/platform-port-design.md.
if(APPLE)
    list(APPEND VM_SOURCES
        src/platform/apple_shared.cpp
        src/platform/PlatformBridge.cpp
        src/platform/iOSBridge.cpp
        src/vm/ObjCExceptionGuard.m
        # Apple-specific framework callers — depend on CoreText,
        # CoreGraphics, CoreAudio, CoreMIDI.  No Linux equivalents
        # yet (will need ALSA / freetype / cairo direct bindings).
        src/vm/WorldRenderer.cpp
        src/vm/plugins/SoundPlugin.cpp
        src/vm/plugins/MIDIPlugin.cpp
    )
    if(CMAKE_SYSTEM_NAME STREQUAL "iOS")
        list(APPEND VM_SOURCES src/platform/ios.cpp)
    else()
        list(APPEND VM_SOURCES src/platform/mac.cpp)
    endif()
elseif(CMAKE_SYSTEM_NAME STREQUAL "Linux")
    list(APPEND VM_SOURCES
        src/platform/linux.cpp
        # WorldRenderer needs CoreText/CoreGraphics for glyph rasterization;
        # the Linux stub satisfies the linker (Interpreter.cpp constructs a
        # WorldRenderer member) without pulling in Apple frameworks.  When
        # a real Linux renderer is added, replace this with a freetype/cairo
        # impl that lives next to the Apple impl (one TU per platform per
        # design doc).
        src/vm/WorldRenderer_linux_stub.cpp
        # SoundPlugin.cpp / MIDIPlugin.cpp already have non-Apple stubs
        # (`#else` branch returning failure).  Compiling them here keeps
        # Primitives.cpp linkable; future Linux audio/MIDI will replace
        # the stubs with ALSA/JACK + ALSA-MIDI.
        src/vm/plugins/SoundPlugin.cpp
        src/vm/plugins/MIDIPlugin.cpp
    )
elseif(WIN32)
    # Windows is closely analogous to Linux: headless, RWX JIT pages.
    list(APPEND VM_SOURCES
        src/platform/windows.cpp
        # Reuses the platform-neutral Linux headless stub (no Apple frameworks);
        # Interpreter.cpp constructs a WorldRenderer member unconditionally.
        src/vm/WorldRenderer_linux_stub.cpp
        # SoundPlugin/MIDIPlugin compile their non-Apple #else stubs; needed or
        # Primitives.cpp won't link.
        src/vm/plugins/SoundPlugin.cpp
        src/vm/plugins/MIDIPlugin.cpp
    )
    # SocketPlugin is the real BSD-sockets plugin ported to winsock2 via
    # src/vm/plugins/winsock_compat.h (milestone 3).  It stays in VM_SOURCES;
    # ws2_32 is linked below.  (The old SocketPlugin_win_stub.cpp remains in the
    # tree as a fallback but is no longer compiled.)
    # LLVM-MinGW assembles the ARM64 source as COFF. The ARM64 machine
    # code frame implementation also needs its OSR resume entry point.
    if(NOT PHARO_TARGET_ARM64)
        list(REMOVE_ITEM VM_SOURCES src/vm/jit/TrampolineAsm.S)
    endif()
endif()

# Per-arch helper for the JIT trampoline JM_SIZE sentinel.  Only one of
# these is linked per build, selected by CMAKE_SYSTEM_PROCESSOR — keeps
# arch divergence out of the OS-specific platform .cpp files.
#
# Only relevant when JIT is enabled (the helpers reference JITMethod).
# Single source-of-truth for "is the JIT on for this build" (_PHARO_JIT_ON),
# used both here (trampoline source selection) and for the compile define below:
#   - command-line -DPHARO_JIT_ENABLED=... wins;
#   - Mac Catalyst (macabi) runs on macOS arm64 where the JIT works (W^X via
#     MAP_JIT + the app's JIT entitlement) -> ON (gives the GUI app the JIT);
#   - real iOS devices (ios-arm64 slice) -> OFF (no MAP_JIT / JIT entitlement);
#   - native macOS / Linux -> ON.
if(DEFINED PHARO_JIT_ENABLED)
    if(PHARO_JIT_ENABLED)
        set(_PHARO_JIT_ON 1)
    else()
        set(_PHARO_JIT_ON 0)
    endif()
elseif(WIN32 AND PHARO_TARGET_ARM64)
    # Native ARM64 Windows defaults to the interpreter until JIT parity is verified.
    set(_PHARO_JIT_ON 0)
elseif(CMAKE_SYSTEM_NAME STREQUAL "iOS")
    if(XCFRAMEWORK_PLATFORM STREQUAL "ios-arm64_x86_64-maccatalyst")
        set(_PHARO_JIT_ON 1)
    else()
        set(_PHARO_JIT_ON 0)
    endif()
else()
    # Windows included: the x86-64 Tier-1 JIT now emits Win64-correct helper
    # calls (AsmjitT1.cpp arg-register aliases + shadow space), so the JIT is
    # on by default for parity with Linux/macOS.  Override with
    # -DPHARO_JIT_ENABLED=0 for an interpreter-only build.
    set(_PHARO_JIT_ON 1)
endif()
if(_PHARO_JIT_ON)
    if(PHARO_TARGET_ARM64)
        list(APPEND VM_SOURCES src/platform/jit_jmsize_arm64.cpp)
    else()
        list(APPEND VM_SOURCES src/platform/jit_jmsize_other.cpp)
    endif()
endif()

# JIT stencil regeneration as a REAL build dependency (2026-07-05).
# extract_stencils.py had been failing SILENTLY since 2026-06-02 (an
# fprintf in a stencil body doesn't compile in the extraction TU), so
# the checked-in generated_stencils_*.hpp were a month stale while
# stencils.cpp kept gaining fixes that never deployed.  This custom
# command makes any stencils.cpp edit re-run the extraction and makes
# an extraction failure FAIL THE BUILD loudly.  Only wired on macOS
# hosts (the extractor compiles Mach-O and needs the Apple toolchain);
# other hosts build from the checked-in headers.
if(APPLE)
    add_custom_command(
        OUTPUT
            ${CMAKE_CURRENT_SOURCE_DIR}/src/vm/jit/generated_stencils_arm64.hpp
            ${CMAKE_CURRENT_SOURCE_DIR}/src/vm/jit/generated_stencils_x86_64.hpp
            ${CMAKE_CURRENT_SOURCE_DIR}/src/vm/jit/generated_stencils.hpp
        COMMAND python3 ${CMAKE_CURRENT_SOURCE_DIR}/scripts/extract_stencils.py
        DEPENDS
            ${CMAKE_CURRENT_SOURCE_DIR}/src/vm/jit/stencils/stencils.cpp
            ${CMAKE_CURRENT_SOURCE_DIR}/scripts/extract_stencils.py
        WORKING_DIRECTORY ${CMAKE_CURRENT_SOURCE_DIR}
        COMMENT "Regenerating JIT stencils from stencils.cpp"
        VERBATIM)
    add_custom_target(gen_stencils DEPENDS
        ${CMAKE_CURRENT_SOURCE_DIR}/src/vm/jit/generated_stencils_arm64.hpp
        ${CMAKE_CURRENT_SOURCE_DIR}/src/vm/jit/generated_stencils_x86_64.hpp
        ${CMAKE_CURRENT_SOURCE_DIR}/src/vm/jit/generated_stencils.hpp)
endif()

add_library(PharoVMCore STATIC ${VM_SOURCES})
target_link_libraries(PharoVMCore asmjit::asmjit)
if(APPLE)
    add_dependencies(PharoVMCore gen_stencils)
endif()

# JIT: use the unified _PHARO_JIT_ON decision computed above (command-line
# override, ON for native + Mac Catalyst, OFF for real iOS devices).
target_compile_definitions(PharoVMCore PUBLIC PHARO_JIT_ENABLED=${_PHARO_JIT_ON})
message(STATUS "JIT: ${_PHARO_JIT_ON} (native/Catalyst=on, iOS-device=off; -DPHARO_JIT_ENABLED overrides)")

# Diagnostic knobs (src/vm/debug_vars.h).  OFF compiles every plain
# DEBUG_BOOL knob to constant false -- its default behaviour -- and deletes
# the trace/check code behind it; DEBUG_BOOL_RT knobs stay runtime switches.
# Same idea as Cog's assert VM vs production VM.  Measured 2026-10-13: 12-22%
# faster on send-heavy code.  Default ON only for Debug builds; configure a
# bug-hunting tree with -DPHARO_DIAG_KNOBS=ON to use the other knobs.
if(CMAKE_BUILD_TYPE STREQUAL "Debug")
    set(_PHARO_DIAG_KNOBS_DEFAULT ON)
else()
    set(_PHARO_DIAG_KNOBS_DEFAULT OFF)
endif()
option(PHARO_DIAG_KNOBS "Keep diagnostic DEBUG_BOOL knobs as runtime switches" ${_PHARO_DIAG_KNOBS_DEFAULT})
if(NOT PHARO_DIAG_KNOBS)
    target_compile_definitions(PharoVMCore PUBLIC PHARO_FAST_KNOBS=1)
endif()
message(STATUS "Diagnostic knobs: ${PHARO_DIAG_KNOBS} (OFF = compiled out; -DPHARO_DIAG_KNOBS=ON keeps them)")

# PHARO_ASM_TRAMPOLINE: use the hand-written ARM64 J2J trampoline instead of
# the C++ while-loop inside Interpreter::tryJITActivation. Default OFF so
# baseline behavior is preserved; flip ON for benchmarking and correctness
# tests (`-DPHARO_ASM_TRAMPOLINE=ON`).
option(PHARO_ASM_TRAMPOLINE "Use hand-written ARM64 J2J trampoline" ON)
if(PHARO_ASM_TRAMPOLINE AND PHARO_TARGET_ARM64 AND _PHARO_JIT_ON)
    target_compile_definitions(PharoVMCore PUBLIC PHARO_ASM_TRAMPOLINE=1)
    message(STATUS "J2J trampoline: ARM64 hand-written")
else()
    message(STATUS "J2J trampoline: C++ fallback")
endif()

# Pass PHARO_WITH_CRYPTO as a compile definition
if(PHARO_WITH_CRYPTO)
    target_compile_definitions(PharoVMCore PUBLIC PHARO_WITH_CRYPTO=1)
else()
    target_compile_definitions(PharoVMCore PUBLIC PHARO_WITH_CRYPTO=0)
endif()

# Include directories
target_include_directories(PharoVMCore PUBLIC
    ${CMAKE_SOURCE_DIR}/src/vm
    ${CMAKE_SOURCE_DIR}/src/vm/jit
    ${CMAKE_SOURCE_DIR}/src/vm/plugins
    ${CMAKE_SOURCE_DIR}/src/vm/plugins/jpeg
    ${CMAKE_SOURCE_DIR}/src/vm/plugins/testlib
    ${CMAKE_SOURCE_DIR}/src/platform
)
# Apple builds: SDL2 + libffi headers from prebuilt xcframeworks.
# Linux: use system pkg-config (added later in this file).
if(APPLE)
    target_include_directories(PharoVMCore PUBLIC
        ${CMAKE_SOURCE_DIR}/build/Frameworks/SDL2.xcframework/${XCFRAMEWORK_PLATFORM}/Headers
        ${CMAKE_SOURCE_DIR}/build/Frameworks/libffi.xcframework/${XCFRAMEWORK_PLATFORM}/Headers
    )
    # libffi's x86 ffitarget.h picks its ABI enum with
    #   #elif defined(X86_64) || (defined (__x86_64__) && defined (X86_DARWIN))
    # and libffi's own configure defines these when it builds the library. We
    # include the header without them, so an x86_64 build fell through to the
    # 32-bit branch and compiled FFI_DEFAULT_ABI = FFI_SYSV = 1, while the
    # linked libffi expects FFI_UNIX64 = 2. Every ffi_prep_cif then answered
    # FFI_BAD_ABI. Measured 2026-08-18: 77 of the x86_64 SUnit sweep's errors,
    # the entire TFCallback/FFICallback family, from
    # `[TFCB-FAIL] ffi_prep_cif status=2`; arm64 was never affected.
    # The aarch64 header does not reference X86_DARWIN, so defining it for all
    # Apple builds is correct for arm64, x86_64 and universal alike.
    target_compile_definitions(PharoVMCore PUBLIC X86_DARWIN)
endif()

target_compile_options(PharoVMCore PRIVATE
    -Wall -Wextra -Wno-unused-parameter
)

# Poison bare std::getenv() in VM code.  Force-include no_getenv.hpp into
# every VM .cpp except DebugSettings.cpp (which legitimately reads env
# vars at startup, once each).  See no_getenv.hpp for the rationale —
# bare getenv() in hot paths cost 20-30% of bench-suite in May 2026.
#
# Restricted to .cpp files only — third-party C plugins (libjpeg) are
# read-once at init and don't go through DebugSettings.  Restricting to
# .cpp also keeps the macro from interfering with C-language sources.
set(_NO_GETENV_HEADER "${CMAKE_CURRENT_SOURCE_DIR}/src/vm/no_getenv.hpp")
foreach(_src ${VM_SOURCES})
    if(NOT _src MATCHES "DebugSettings.cpp$" AND NOT _src MATCHES "DebugVars.cpp$" AND _src MATCHES "\\.cpp$")
        set_source_files_properties("${_src}" PROPERTIES
            COMPILE_OPTIONS "-include${_NO_GETENV_HEADER}")
    endif()
endforeach()

# envPresent RATCHET (2026-06-10).  DebugSettings.cpp is exempt from the
# getenv poison above, and `envPresent(...)` lines there became the slow
# workaround for the ban — sessions kept adding knobs to DebugSettings
# instead of debug_vars.h (the actual mechanism: X-macro list, parsed
# once, read via GET_DEBUG_BOOL/INT/STR).  The legacy call sites are
# FROZEN at the count below; the configure step FAILS if the count
# grows.  New knobs — including default-ON opt-outs like
# PHARO_T1_NO_INLINE_J2J — go in src/vm/debug_vars.h, ALWAYS.
# (Converting legacy lines to debug_vars.h and LOWERING this number is
# encouraged.)
set(_ENVPRESENT_FROZEN_COUNT 31)
file(READ "${CMAKE_CURRENT_SOURCE_DIR}/src/vm/DebugSettings.cpp" _dbgsettings_content)
string(REGEX MATCHALL "envPresent\\(\"" _envpresent_hits "${_dbgsettings_content}")
list(LENGTH _envpresent_hits _envpresent_count)
if(_envpresent_count GREATER ${_ENVPRESENT_FROZEN_COUNT})
    message(FATAL_ERROR
        "DebugSettings.cpp has ${_envpresent_count} envPresent() call sites; "
        "the frozen baseline is ${_ENVPRESENT_FROZEN_COUNT}.  Do NOT add "
        "knobs to DebugSettings.cpp — add a DEBUG_BOOL/DEBUG_INT/DEBUG_STR "
        "entry to src/vm/debug_vars.h and read it with GET_DEBUG_*() at the "
        "use site instead (see CLAUDE.md and the debug_vars.h header).")
elseif(_envpresent_count LESS ${_ENVPRESENT_FROZEN_COUNT})
    message(STATUS "envPresent count ${_envpresent_count} < frozen ${_ENVPRESENT_FROZEN_COUNT} — "
        "nice, lower _ENVPRESENT_FROZEN_COUNT in CMakeLists.txt to lock it in")
endif()

# LTO for JIT performance — enables cross-TU inlining of pushFrameForJIT
# into j2j_call (2ms improvement on fib(28): 19ms → 17ms).
# Disabled for xcframework builds: xcodebuild -create-xcframework rejects
# archives containing LLVM bitcode objects from -flto=thin.
#
# CMP0069 NEW is required for check_ipo_supported() to actually run on
# CMake 3.9+; without it the check errors out and IPO is silently
# skipped.  On Linux this caused tryResume() to NOT inline into
# tryJITResumeInCaller, making block(500K) 45x slower than it should
# be (1000ms vs 22ms on Mac).  See docs/linux-port-status.md.
cmake_policy(SET CMP0069 NEW)
if(NOT DEFINED PHARO_DISABLE_LTO OR NOT PHARO_DISABLE_LTO)
    include(CheckIPOSupported)
    check_ipo_supported(RESULT ipo_supported OUTPUT ipo_error)
    if(ipo_supported)
        set_target_properties(PharoVMCore PROPERTIES INTERPROCEDURAL_OPTIMIZATION TRUE)
        message(STATUS "LTO/IPO: enabled")
    else()
        message(STATUS "LTO/IPO: NOT supported (${ipo_error})")
    endif()
endif()

# Suppress warnings in third-party libjpeg code
file(GLOB JPEG_ONLY_SOURCES src/vm/plugins/jpeg/j*.c src/vm/plugins/jpeg/Error.c)
if(JPEG_ONLY_SOURCES)
    set_source_files_properties(${JPEG_ONLY_SOURCES} PROPERTIES
        COMPILE_FLAGS "-w"
    )
endif()

# Suppress warnings in testlib code
if(TESTLIB_SOURCES)
    set_source_files_properties(${TESTLIB_SOURCES} PROPERTIES
        COMPILE_FLAGS "-w"
    )
endif()

# Suppress deprecation warnings in SqueakSSL (Apple SecureTransport deprecated but still works)
if(PHARO_WITH_CRYPTO)
    set_source_files_properties(src/vm/plugins/sqMacSSL.c PROPERTIES
        COMPILE_FLAGS "-w"
    )
endif()

if(APPLE)
    # Effective single target arch for the prebuilt-slice check below.  Only
    # meaningful for a single-arch build (e.g. the x86_64-under-Rosetta dev
    # cross-build); universal builds set _PHARO_ONE_ARCH empty and keep the
    # original static-lib path.
    set(_PHARO_ONE_ARCH "")
    list(LENGTH CMAKE_OSX_ARCHITECTURES _PHARO_NARCH)
    if(_PHARO_NARCH EQUAL 1)
        set(_PHARO_ONE_ARCH ${CMAKE_OSX_ARCHITECTURES})
    endif()

    # Helper: does a prebuilt static .a contain _PHARO_ONE_ARCH?  Empty arch
    # (universal/native build) => treat as present (original behavior).
    function(_pharo_lib_has_arch _lib _out)
        if(NOT _PHARO_ONE_ARCH)
            set(${_out} TRUE PARENT_SCOPE)
            return()
        endif()
        execute_process(COMMAND lipo -archs ${_lib}
            OUTPUT_VARIABLE _archs OUTPUT_STRIP_TRAILING_WHITESPACE ERROR_QUIET)
        if(_archs MATCHES "(^| )${_PHARO_ONE_ARCH}( |$)")
            set(${_out} TRUE PARENT_SCOPE)
        else()
            set(${_out} FALSE PARENT_SCOPE)
        endif()
    endfunction()

    # Link SDL2 static library with force_load to ensure all symbols are available for dlsym
    set(SDL2_LIBRARY ${CMAKE_SOURCE_DIR}/build/Frameworks/SDL2.xcframework/${XCFRAMEWORK_PLATFORM}/libSDL2.a)
    _pharo_lib_has_arch(${SDL2_LIBRARY} _SDL2_OK)
    if(EXISTS ${SDL2_LIBRARY} AND _SDL2_OK)
        # Force load all symbols from SDL2 so they're available via dlsym at runtime
        target_link_libraries(PharoVMCore "-Wl,-force_load,${SDL2_LIBRARY}")
        message(STATUS "Using SDL2 (force_load): ${SDL2_LIBRARY}")
    else()
        # No SDL2 slice for the target arch (x86_64 cross-build): headless only.
        # SDL2 entry points are reached via dlsym, so a missing archive just
        # disables GUI; headless eval/SUnit are unaffected.
        message(STATUS "SDL2 slice for '${_PHARO_ONE_ARCH}' not in prebuilt .a — building headless (no GUI)")
    endif()

    # Link libffi static library
    set(LIBFFI_LIBRARY ${CMAKE_SOURCE_DIR}/build/Frameworks/libffi.xcframework/${XCFRAMEWORK_PLATFORM}/libffi.a)
    _pharo_lib_has_arch(${LIBFFI_LIBRARY} _LIBFFI_OK)
    if(EXISTS ${LIBFFI_LIBRARY} AND _LIBFFI_OK)
        target_link_libraries(PharoVMCore ${LIBFFI_LIBRARY})
        message(STATUS "Using libffi: ${LIBFFI_LIBRARY}")
    else()
        # Fall back to the universal system libffi (SDK .tbd → dyld shared cache;
        # works under Rosetta / Mac Catalyst).  The COMPILE-time ffi headers are
        # chosen per platform:
        target_link_libraries(PharoVMCore ffi)
        if(XCFRAMEWORK_PLATFORM STREQUAL "macos-arm64_x86_64")
            # NATIVE dev build (e.g. x86_64 under Rosetta): compile against the
            # SDK's ARCH-AWARE ffi headers (its ffitarget.h dispatches arm64/x86)
            # so FFI_DEFAULT_ABI matches the target arch.  Otherwise an x86 build
            # would compile FFI_DEFAULT_ABI as arm64's FFI_SYSV (=1) while the x86
            # system libffi runtime expects FFI_UNIX64 (=2) — ffi_prep_cif returns
            # FFI_BAD_ABI and every FFI call fails (the f317dd0b ABI fix).  BEFORE
            # => this dir wins over the xcframework Headers above.
            set(_PHARO_SDK "${CMAKE_OSX_SYSROOT}")
            if(NOT _PHARO_SDK OR NOT EXISTS "${_PHARO_SDK}/usr/include/ffi/ffi.h")
                execute_process(COMMAND xcrun --show-sdk-path
                    OUTPUT_VARIABLE _PHARO_SDK OUTPUT_STRIP_TRAILING_WHITESPACE ERROR_QUIET)
            endif()
            if(EXISTS "${_PHARO_SDK}/usr/include/ffi/ffi.h")
                target_include_directories(PharoVMCore BEFORE PUBLIC
                    "${_PHARO_SDK}/usr/include/ffi")
                message(STATUS "libffi slice for '${_PHARO_ONE_ARCH}' not in prebuilt .a — using system -lffi + SDK arch-aware ffi headers (${_PHARO_SDK})")
            else()
                message(WARNING "libffi: no SDK ffi headers found; x86 FFI ABI may be wrong (using arm64 xcframework headers)")
            endif()
        else()
            # Mac Catalyst (macabi) / iOS: the bundled libffi.xcframework has no
            # matching slice, and the SDK's <ffi.h> marks ffi_type_sint16/sshort/
            # ... API_UNAVAILABLE(ios) — under macabi (iOS availability semantics)
            # those are HARD compile errors.  Use the bundled MACOS slice's
            # UNRESTRICTED header (no Apple availability annotations; arm64
            # FFI_SYSV is correct for arm64 Catalyst, and macabi is ABI-compatible
            # with macos for the libffi calling convention).  The runtime symbols
            # come from the system -lffi (macabi shared cache).  Without this the
            # whole Catalyst app fails to build (regression after an SDK update
            # added the iOS availability attributes).
            target_include_directories(PharoVMCore BEFORE PUBLIC
                "${CMAKE_SOURCE_DIR}/build/Frameworks/libffi.xcframework/macos-arm64_x86_64/Headers")
            message(STATUS "libffi: Catalyst/iOS ('${XCFRAMEWORK_PLATFORM}') using system -lffi + bundled macos (unrestricted) ffi headers")
        endif()
    endif()
elseif(CMAKE_SYSTEM_NAME STREQUAL "Linux")
    # Linux: SDL2 + libffi via pkg-config (system packages).
    # Headless builds don't actually need SDL2 — leave it optional.
    find_package(PkgConfig REQUIRED)
    pkg_check_modules(LIBFFI REQUIRED libffi)
    target_include_directories(PharoVMCore PUBLIC ${LIBFFI_INCLUDE_DIRS})
    target_link_libraries(PharoVMCore ${LIBFFI_LIBRARIES})
    message(STATUS "Using libffi from pkg-config: ${LIBFFI_LIBRARIES}")
    pkg_check_modules(SDL2 sdl2)
    if(SDL2_FOUND)
        target_include_directories(PharoVMCore PUBLIC ${SDL2_INCLUDE_DIRS})
        target_link_libraries(PharoVMCore ${SDL2_LIBRARIES})
        message(STATUS "Using SDL2 from pkg-config: ${SDL2_LIBRARIES}")
    else()
        message(STATUS "SDL2 not found; building without GUI support")
    endif()
    # Linux requires explicit pthread + dl for dlopen / mutex / etc.
    target_link_libraries(PharoVMCore pthread dl m)
    # Linux SSL/TLS backend: real OpenSSL (sqGenericSSL.c). Needs libssl-dev.
    if(PHARO_WITH_CRYPTO)
        pkg_check_modules(OPENSSL REQUIRED openssl)
        target_include_directories(PharoVMCore PUBLIC ${OPENSSL_INCLUDE_DIRS})
        target_link_libraries(PharoVMCore ${OPENSSL_LIBRARIES})
        set_source_files_properties(src/vm/plugins/sqGenericSSL.c PROPERTIES COMPILE_FLAGS "-w")
        message(STATUS "Using OpenSSL from pkg-config: ${OPENSSL_LIBRARIES}")
    endif()
elseif(WIN32)
    # Set the API level before the forced no_getenv.hpp include pulls in
    # MinGW headers. GetCurrentThreadStackLimits requires Windows 8.
    set_property(SOURCE src/platform/windows.cpp APPEND PROPERTY
                 COMPILE_DEFINITIONS _WIN32_WINNT=0x0602)
    # Windows (LLVM-MinGW / MSYS2 CLANG64): libffi via pkg-config.  The pacman
    # package mingw-w64-clang-x86_64-libffi provides ffi.h with FFI_WIN64 as
    # FFI_DEFAULT_ABI — the correct ABI for x86-64 Windows.  No SDL2 or OpenSSL
    # for milestone 1 (headless; configure with -DPHARO_WITH_CRYPTO=OFF).
    find_package(PkgConfig REQUIRED)
    pkg_check_modules(LIBFFI REQUIRED libffi)
    target_include_directories(PharoVMCore PUBLIC ${LIBFFI_INCLUDE_DIRS})
    target_link_libraries(PharoVMCore ${LIBFFI_LIBRARIES})
    message(STATUS "Using libffi from pkg-config: ${LIBFFI_LIBRARIES}")
    # Winsock for the core getaddrinfo/DNS path in Primitives.cpp (reached even
    # with SocketPlugin excluded); WSAStartup is called in platformInit().
    # dl: dlopen/dlsym/dladdr via the MSYS2 dlfcn-win32 package (FFI + plugin
    # symbol lookup); used by FFI.cpp/Interpreter.cpp/ObjectMemory.cpp.
    # winmm: waveOut audio backend (SoundPlugin.cpp).
    # dbghelp: backtrace_symbols via SymFromAddr (windows.cpp).
    # bcrypt: BCryptGenRandom CSPRNG for arc4random_buf (win_posix_compat.h).
    # SDL's thread and synchronization functions use MinGW winpthreads.
    target_link_libraries(PharoVMCore ws2_32 dl winmm dbghelp bcrypt winpthread)
    # SSL/TLS backend: real OpenSSL (sqGenericSSL.c) — now usable since the
    # winsock2 SocketPlugin works (TLS runs over our TCP sockets).  MSYS2
    # CLANG64 provides openssl via pkg-config (3.x).
    if(PHARO_WITH_CRYPTO)
        pkg_check_modules(OPENSSL REQUIRED openssl)
        target_include_directories(PharoVMCore PUBLIC ${OPENSSL_INCLUDE_DIRS})
        target_link_libraries(PharoVMCore ${OPENSSL_LIBRARIES})
        set_source_files_properties(src/vm/plugins/sqGenericSSL.c PROPERTIES COMPILE_FLAGS "-w")
        message(STATUS "Using OpenSSL from pkg-config: ${OPENSSL_LIBRARIES}")
    endif()
endif()

# Platform-specific frameworks
if(APPLE)
    if(CMAKE_SYSTEM_NAME STREQUAL "iOS")
        # iOS frameworks for SDL2 and text rendering
        target_link_libraries(PharoVMCore
            "-framework UIKit"
            "-framework Foundation"
            "-framework CoreGraphics"
            "-framework CoreText"
            "-framework QuartzCore"
            "-framework Metal"
            "-framework CoreAudio"
            "-framework AudioToolbox"
            "-framework AVFoundation"
            "-framework GameController"
            "-framework CoreHaptics"
            "-framework CoreMotion"
            "-framework CoreMIDI"
        )
        # SqueakSSL uses Apple Security.framework
        if(PHARO_WITH_CRYPTO)
            target_link_libraries(PharoVMCore "-framework Security")
        endif()
    else()
        # macOS frameworks for SDL2 and text rendering
        target_link_libraries(PharoVMCore
            "-framework Cocoa"
            "-framework IOKit"
            "-framework CoreGraphics"
            "-framework CoreText"
            "-framework CoreAudio"
            "-framework AudioToolbox"
            "-framework CoreVideo"
            "-framework Metal"
            "-framework QuartzCore"
            "-framework GameController"
            "-framework CoreHaptics"
            "-framework ForceFeedback"
            "-framework Carbon"
            "-framework CoreMotion"
            "-framework CoreMIDI"
            "-liconv"
        )
        # SqueakSSL uses Apple Security.framework
        if(PHARO_WITH_CRYPTO)
            target_link_libraries(PharoVMCore "-framework Security")
        endif()
    endif()
endif()

# Third-party xcframeworks (Apple builds only — Linux uses system pkgs)
if(APPLE)
    foreach(LIB_ENTRY cairo:libcairo.a freetype:libfreetype.a pixman:libpixman-1.a harfbuzz:libharfbuzz.a libpng16:libpng16.a)
        string(REPLACE ":" ";" LIB_PARTS ${LIB_ENTRY})
        list(GET LIB_PARTS 0 XCF_NAME)
        list(GET LIB_PARTS 1 LIB_FILE)
        set(LIB_XCF ${CMAKE_SOURCE_DIR}/build/Frameworks/${XCF_NAME}.xcframework/${XCFRAMEWORK_PLATFORM}/${LIB_FILE})
        if(EXISTS ${LIB_XCF})
            target_link_libraries(PharoVMCore ${LIB_XCF})
            message(STATUS "Using ${XCF_NAME}: ${LIB_XCF}")
        endif()
    endforeach()

    # Crypto xcframeworks (conditional, Apple-only for now)
    if(PHARO_WITH_CRYPTO)
        foreach(LIB_NAME ssl crypto ssh2 git2)
            set(LIB_XCF ${CMAKE_SOURCE_DIR}/build/Frameworks/lib${LIB_NAME}.xcframework/${XCFRAMEWORK_PLATFORM}/lib${LIB_NAME}.a)
            if(EXISTS ${LIB_XCF})
                target_link_libraries(PharoVMCore ${LIB_XCF})
                message(STATUS "Using lib${LIB_NAME}: ${LIB_XCF}")
            endif()
        endforeach()
    endif()
endif()

# Test executables (macOS only)
if(NOT CMAKE_SYSTEM_NAME STREQUAL "iOS")
    add_executable(test_load_image src/vm/test_load_image.cpp)
    target_link_libraries(test_load_image PharoVMCore)
    if(PHARO_WITH_CRYPTO AND (NOT APPLE OR HAVE_SEC_IDENTITY_CREATE))
        add_executable(test_ssl_pem src/vm/test_ssl_pem.c)
        target_link_libraries(test_ssl_pem PharoVMCore)
    endif()

    # Windows: copy the LLVM-MinGW runtime DLLs next to the exe so it runs
    # self-contained from any NATIVE Windows shell (cmd/PowerShell/Git Bash) —
    # without needing C:\msys64\clang64\bin on PATH.  IMPORTANT: run the exe
    # from a native shell, NOT the MSYS2 *login* shell (`bash -lc`), which
    # strips USERPROFILE/APPDATA and sets TEMP=/tmp, breaking Pharo's
    # WindowsResolver home/preferences resolution.
    if(WIN32)
        get_filename_component(_CLANG_BIN "${CMAKE_CXX_COMPILER}" DIRECTORY)
        foreach(_dll libc++ libdl libffi-8 libunwind libwinpthread-1)
            if(EXISTS "${_CLANG_BIN}/${_dll}.dll")
                add_custom_command(TARGET test_load_image POST_BUILD
                    COMMAND ${CMAKE_COMMAND} -E copy_if_different
                        "${_CLANG_BIN}/${_dll}.dll" "$<TARGET_FILE_DIR:test_load_image>"
                    VERBATIM)
            endif()
        endforeach()

        # SDL2 marker: the VM implements SDL2 as built-in FFI stubs (FFI.cpp
        # intercepts any module name containing "SDL2"), but the image's
        # FFIWindowsLibraryFinder must first FIND a file named SDL2.dll — it
        # probes the image dir, `Smalltalk vm directory`, and PATH.  Staging a
        # marker file next to the exe makes the GUI work with a pristine image
        # dir (no manually-copied dummy DLL, which also poisoned the stock
        # reference VM when placed in a shared image dir — docs/image_issues.md).
        file(WRITE "${CMAKE_CURRENT_BINARY_DIR}/sdl2-marker.txt"
            "iospharo SDL2 marker - NOT a real DLL. The VM provides SDL2 via "
            "built-in stubs (src/vm/FFI.cpp registerSDL2Stubs); this file only "
            "satisfies Pharo's FFIWindowsLibraryFinder existence probe of "
            "'Smalltalk vm directory'. Nothing may actually LoadLibrary it.\n")
        add_custom_command(TARGET test_load_image POST_BUILD
            COMMAND ${CMAKE_COMMAND} -E copy_if_different
                "${CMAKE_CURRENT_BINARY_DIR}/sdl2-marker.txt"
                "$<TARGET_FILE_DIR:test_load_image>/SDL2.dll"
            VERBATIM)

        # FreeType runtime for the image's font machinery (FT2 FFI): without
        # libfreetype-6.dll next to the exe, FreeTypeFontProvider
        # updateFromSystem drops to 0 families and every LogicalFont falls
        # back to the 14px bitmap StrikeFont (testHugeFontIsHuge, run-#6
        # triage 2026-07-03).  DLL set vendored from the official Pharo VM
        # distribution (see third_party/windows-runtime-dlls/README.md).
        if(NOT PHARO_TARGET_ARM64)
            foreach(_ftdll libfreetype-6.dll libpng16.dll zlib1.dll
                    libbz2-1.dll libharfbuzz-0.dll
                    libcairo-2.dll libpixman-1-0.dll libfontconfig-1.dll
                    libexpat-1.dll)
                add_custom_command(TARGET test_load_image POST_BUILD
                    COMMAND ${CMAKE_COMMAND} -E copy_if_different
                        "${CMAKE_CURRENT_SOURCE_DIR}/third_party/windows-runtime-dlls/${_ftdll}"
                        "$<TARGET_FILE_DIR:test_load_image>/${_ftdll}"
                    VERBATIM)
            endforeach()
        endif()
    endif()

    # TFFI unit-test fixture library: the image's TFUFFI*/TF* suites call out
    # into a `TestLibrary` shared library (src/vm/plugins/TestLibrary.c, the
    # canonical fixture — same semantics the image expects, e.g.
    # singleCallToCallback = cb(value+1) pass-through). Keep the library
    # beside the executable for bare names. The in-binary testlib/ copies
    # only cover the callback subset (see the -Wl,-u list below); callout /
    # struct / registerCallback fixtures exist ONLY via this library.
    add_library(TestLibrary SHARED src/vm/plugins/TestLibrary.c)
    set_target_properties(TestLibrary PROPERTIES
        RUNTIME_OUTPUT_DIRECTORY $<TARGET_FILE_DIR:test_load_image>
        LIBRARY_OUTPUT_DIRECTORY $<TARGET_FILE_DIR:test_load_image>)
    if(WIN32)
        set_target_properties(TestLibrary PROPERTIES PREFIX "")
    endif()

    # libtty: pty-spawn helper the image's LibTTY package FFI-loads (stock
    # Pharo ships it in Plugins/).  One function, POSIX-only — the image
    # skips LibTTYTest on Windows (LibTTY>>win32LibraryName is
    # shouldNotImplement).  Staged next to the exe like TestLibrary so the
    # FFI bare-name search finds libtty.dylib / libtty.so.
    if(NOT WIN32)
        add_library(tty SHARED src/vm/plugins/libtty.c)
        set_target_properties(tty PROPERTIES
            RUNTIME_OUTPUT_DIRECTORY $<TARGET_FILE_DIR:test_load_image>
            LIBRARY_OUTPUT_DIRECTORY $<TARGET_FILE_DIR:test_load_image>)
    endif()

    # Pharo 15 also looks up both libraries with FFIMacLibraryFinder.
    # It checks Plugins, so link the same files there for each Mac build.
    if(APPLE AND NOT IOS)
        foreach(fixture IN ITEMS TestLibrary tty)
            add_custom_command(TARGET test_load_image POST_BUILD
                COMMAND ${CMAKE_COMMAND} -E make_directory
                    "$<TARGET_FILE_DIR:test_load_image>/Plugins"
                COMMAND ${CMAKE_COMMAND} -E create_symlink "../$<TARGET_FILE_NAME:${fixture}>"
                    "$<TARGET_FILE_DIR:test_load_image>/Plugins/$<TARGET_FILE_NAME:${fixture}>"
                VERBATIM)
        endforeach()
    endif()

    # SDL3 shared library for the image package pharo-graphics-pharosdl3.
    # The image's FFIMacLibraryFinder probes <vm directory>/Plugins (the stock
    # Cog layout) for libSDL3.dylib; this VM shipped none, so every test of the
    # package ended with "Cannot locate any of #('libSDL3.dylib' ...)".
    # scripts/build-sdl3.sh builds a version-pinned library per arch into
    # build/third-party/sdl3-install/.  Real SDL3 only: the SDL2 static slice
    # linked into the VM is a different library.  macOS only; iOS has no
    # dlopen of loose libraries and renders through Metal (docs/sdl3.md).
    if(APPLE AND NOT IOS)
        if(CMAKE_OSX_ARCHITECTURES)
            list(GET CMAKE_OSX_ARCHITECTURES 0 _sdl3_arch)
        else()
            set(_sdl3_arch ${CMAKE_HOST_SYSTEM_PROCESSOR})
        endif()
        set(_sdl3_lib "${CMAKE_SOURCE_DIR}/build/third-party/sdl3-install/macos-${_sdl3_arch}/lib/libSDL3.0.dylib")
        if(EXISTS "${_sdl3_lib}")
            add_custom_command(TARGET test_load_image POST_BUILD
                COMMAND ${CMAKE_COMMAND} -E make_directory
                    "$<TARGET_FILE_DIR:test_load_image>/Plugins"
                COMMAND ${CMAKE_COMMAND} -E copy_if_different "${_sdl3_lib}"
                    "$<TARGET_FILE_DIR:test_load_image>/Plugins/libSDL3.0.dylib"
                COMMAND ${CMAKE_COMMAND} -E create_symlink libSDL3.0.dylib
                    "$<TARGET_FILE_DIR:test_load_image>/Plugins/libSDL3.dylib"
                VERBATIM)
        else()
            message(STATUS "SDL3 library for ${_sdl3_arch} not built; run scripts/build-sdl3.sh to stage Plugins/libSDL3.dylib (pharosdl3 package tests need it)")
        endif()
    endif()

    # Building just `--target test_load_image` must also stage the fixture
    # libraries the suites FFI-load (the x86 box builds exactly that target;
    # without these deps libtty.so was never produced there and LibTTYTest +
    # the TF*/TFUFFI* families all errored with SymbolNotFoundError).
    add_dependencies(test_load_image TestLibrary)
    if(NOT WIN32)
        add_dependencies(test_load_image tty)
    endif()

    # Force export testlib symbols so they're available via dlsym.
    # The `-Wl,-u,SYM` syntax is Mach-O (Apple ld); Linux ld uses
    # `--undefined=SYM` (also accepts -u SYM).  Apple-only for now —
    # Linux test runs that don't exercise FFI callbacks won't notice.
    if(APPLE)
    target_link_options(test_load_image PRIVATE
        -Wl,-u,_singleCallToCallback
        -Wl,-u,_callbackInALoop
        -Wl,-u,_reentringCallback
        -Wl,-u,_callbackFromAnotherThread
        -Wl,-u,_getValue
        -Wl,-u,_simple_callback_f_int
        -Wl,-u,_simple_callback_f_float
        -Wl,-u,_simple_callback_f_double
        -Wl,-u,_simple_callback_f_char
        -Wl,-u,_simple_callback_f_short
        -Wl,-u,_simple_callback_f_long
        -Wl,-u,_simple_callback_f_int8_t
        -Wl,-u,_simple_callback_f_int16_t
        -Wl,-u,_simple_callback_f_int32_t
        -Wl,-u,_simple_callback_f_int64_t
        -Wl,-u,_simple_callback_f_uint
        -Wl,-u,_simple_callback_f_uint8_t
        -Wl,-u,_simple_callback_f_uint16_t
        -Wl,-u,_simple_callback_f_uint32_t
        -Wl,-u,_simple_callback_f_uint64_t
        -Wl,-u,_simple_callback_f_ushort
        -Wl,-u,_simple_callback_f_ulong
        -Wl,-u,_simple_callback_f_longlong
        -Wl,-u,_simple_callback_f_ulonglong
        -Wl,-u,_simple_callback_f_pointer
        -Wl,-u,_simple_callback_f_size_t
    )
    endif()  # APPLE for test_load_image link options

    if(APPLE)
        # Re-sign the test_load_image binary with debug + JIT
        # entitlements after link.  Without get-task-allow, lldb
        # cannot attach (deferred.md A1 P0 investigation needed
        # this).  Re-signing also preserves the JIT entitlements
        # the binary needs at runtime.
        add_custom_command(TARGET test_load_image POST_BUILD
            COMMAND codesign --force --sign - --entitlements
                ${CMAKE_SOURCE_DIR}/scripts/test_load_image-entitlements.plist
                $<TARGET_FILE:test_load_image>
            VERBATIM
            COMMENT "Re-signing test_load_image with debug + JIT entitlements"
        )
    endif()

    add_executable(test_class_table src/vm/test_class_table.cpp)
    target_link_libraries(test_class_table PharoVMCore)

    if(APPLE)
        add_executable(test_platform src/platform/test_platform.cpp)
        target_link_libraries(test_platform PharoVMCore)

        add_executable(test_ios_bridge src/platform/test_ios_bridge.cpp)
        target_link_libraries(test_ios_bridge PharoVMCore)

        # Headless relaunch regression test: launch/quit/relaunch in one
        # process.  Apple-only because it drives vm_run/vm_stop/vm_destroy
        # from src/platform/PlatformBridge.cpp, which only enters VM_SOURCES
        # in the APPLE branch above.
        add_executable(test_relaunch src/platform/test_relaunch.cpp)
        target_link_libraries(test_relaunch PharoVMCore)
    endif()

    # Sista IR self-test (Phase 2 of docs/sista-inlining-plan.md).
    # Keeps the IR compile-able while the rest of the optimizer is
    # under construction.  Linked against PharoVMCore so Oop.hpp and
    # friends resolve, but doesn't use the runtime.
    add_executable(test_sista_ir src/vm/jit/sista/test_sista_ir.cpp)
    target_link_libraries(test_sista_ir PharoVMCore asmjit::asmjit)

    # Sista coverage survey — loads an image and runs the lifter against
    # every CompiledMethod, reporting success rate + top blocking ops.
    add_executable(test_sista_survey src/vm/jit/sista/test_sista_survey.cpp)
    target_link_libraries(test_sista_survey PharoVMCore asmjit::asmjit)

    # asmjit-T1 Phase 0 stub: standalone proof that asmjit can emit a
    # void(JITState*) function whose write of state.exitReason is
    # observable.  Foundation for replacing the stencil JIT per
    # scripts/jit-diff/plan_asmjit_replacement.md.  No PharoVMCore
    # link — runs hermetic with a mock state struct.
    add_executable(test_asmjit_t1_stub src/vm/jit/asmjit/test_asmjit_t1_stub.cpp)
    target_link_libraries(test_asmjit_t1_stub asmjit::asmjit)
endif()

message(STATUS "PharoVM Clean C++ configured")
message(STATUS "  Build tests with: cmake --build \"${CMAKE_BINARY_DIR}\" --target test_load_image test_platform")
message(STATUS "  For Swift apps, use Xcode with the bridging header")

# The desktop host is independent of the Apple application and optional for
# servers. Enable explicitly on Linux to add GTK and the image library.
option(PHARO_DESKTOP "Build the interactive desktop client and console" ${WIN32})
if(PHARO_DESKTOP AND (WIN32 OR CMAKE_SYSTEM_NAME STREQUAL "Linux"))
    add_subdirectory(src/desktop)
endif()
