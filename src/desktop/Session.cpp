#include "Session.hpp"
#include "DebugSettings.hpp"
#include "DebugVars.hpp"
#include "DisplaySurface.hpp"
#include "EventQueue.hpp"
#include "ImageLoader.hpp"
#include "Interpreter.hpp"
#include "ObjectMemory.hpp"
#include "Platform.hpp"
#include "plugins/SocketPlugin.h"
#include <chrono>
#include <memory>
#include <mutex>
#include <stdexcept>
#ifdef _WIN32
#include <windows.h>
#include <shellapi.h>
#else
#include <csignal>
#include <fcntl.h>
#include <sys/file.h>
#include <unistd.h>
#endif

extern "C" void pharo_tffiWorkerShutdownAll();
extern "C" void pharo_dnsLookupDrain(int);
extern "C" void pharo_xtcbShutdown();

namespace pharo::desktop {
namespace {
// Lock a sibling file because a snapshot replaces the image inode. Keep the
// file in place on exit so a racing opener cannot lock a different inode.
class ImageLock {
#ifdef _WIN32
    HANDLE file;
#else
    int fd;
#endif
public:
    explicit ImageLock(fs::path path) {
        path += ".lock";
#ifdef _WIN32
        file = CreateFileW(path.c_str(), GENERIC_WRITE, 0, nullptr, OPEN_ALWAYS,
                           FILE_ATTRIBUTE_NORMAL, nullptr);
        if (file != INVALID_HANDLE_VALUE) return;
#else
        fd = open(path.c_str(), O_WRONLY | O_CREAT | O_CLOEXEC | O_NOFOLLOW, 0600);
        if (fd >= 0 && flock(fd, LOCK_EX | LOCK_NB) == 0) return;
        if (fd >= 0) close(fd);
#endif
        throw std::runtime_error("Cannot lock this image. Check folder permissions and close any other session.");
    }
    ~ImageLock() {
#ifdef _WIN32
        CloseHandle(file);
#else
        close(fd);
#endif
    }
};

// A producer can have copied the callback just before shutdown.
std::mutex eventMutex;
Interpreter* active = nullptr;
void wake(void*) {
    std::lock_guard<std::mutex> guard(eventMutex);
    if (!active) return;
    const int index = gEventQueue.getInputSemaphoreIndex();
    active->signalExternalSemaphore(index > 0 ? index : 1);
}

struct Binding {
    Binding(Interpreter& vm, DisplaySurface* surface) {
        gDisplaySurface = surface;
        std::lock_guard<std::mutex> guard(eventMutex);
        active = &vm;
        if (surface) gEventQueue.setEventCallback(wake, nullptr);
    }
    ~Binding() {
        gEventQueue.setEventCallback(nullptr, nullptr);
        {
            std::lock_guard<std::mutex> guard(eventMutex);
            active = nullptr;
        }
        pharo_dnsLookupDrain(2000);
        pharo_xtcbShutdown();
        pharo_tffiWorkerShutdownAll();
        socketPluginShutdown();
        gDisplaySurface = nullptr;
    }
};
} // namespace

Args arguments(int argc, char** argv) {
    Args result;
#ifdef _WIN32
    auto args = CommandLineToArgvW(GetCommandLineW(), &argc);
    if (!args) throw std::runtime_error("Cannot read Windows arguments.");
    for (int i = 1; i < argc; ++i) result.push_back(fs::path(args[i]).u8string());
    LocalFree(args);
#else
    result.assign(argv + 1, argv + argc);
#endif
    return result;
}

fs::path executable() {
#ifdef _WIN32
    wchar_t path[32768];
    DWORD n = GetModuleFileNameW(nullptr, path, std::size(path));
    if (!n || n == std::size(path)) throw std::runtime_error("Cannot locate executable.");
    return path;
#else
    return fs::read_symlink("/proc/self/exe");
#endif
}

void requestClose() {
    Event event{};
    event.type = static_cast<int>(EventType::WindowClose);
    using namespace std::chrono;
    event.timeStamp = duration_cast<milliseconds>(steady_clock::now().time_since_epoch()).count() & 0x7fffffff;
    gEventQueue.push(event);
}

int run(const fs::path& image, const Args& args, DisplaySurface* surface) {
    const auto path = fs::canonical(image);
    ImageLock lock(path);
#ifndef _WIN32
    std::signal(SIGPIPE, SIG_IGN);
    g_debug.traceVM = GET_DEBUG_BOOL(PHARO_TRACE_VM);
#endif
    platform::platformInit();
    if (surface) fs::current_path(path.parent_path());
    ObjectMemory memory;
    MemoryConfig config;
    config.oldSpaceSize = 4ULL << 30;
    config.newSpaceSize = 64ULL << 20;
    config.permSpaceSize = 8ULL << 20;
    if (!memory.initialize(config)) throw std::runtime_error("Cannot allocate Pharo heap.");
    ImageLoader loader;
    const auto result = loader.load(path.u8string(), memory);
    if (!result.success) throw std::runtime_error(result.error);

    auto vm = std::make_unique<Interpreter>(memory);
    Binding binding(*vm, surface);
    memory.setInterpreter(vm.get());
    vm->setImageName(path.u8string());
    vm->setOriginalImageHeader(loader.header());
    vm->setVMPath(executable().u8string());
    // Same combination as Catalyst. The image uses its SDL2 driver for Morphic.
    vm->setVMParameters({"--headless"});
    vm->setImageArguments(surface ? Args{"--interactive"} : args);
    if (!vm->initialize()) throw std::runtime_error("Cannot initialize the interpreter.");
    if (surface) {
        vm->setScreenSize(surface->width(), surface->height());
        vm->setScreenDepth(surface->depth());
        vm->ensureDisplayForm(surface->width(), surface->height(), surface->depth());
    }
    vm->startHeartbeat();
    vm->interpret();
    vm->stopHeartbeat();
    return vm->quitExitStatus();
}
} // namespace pharo::desktop
