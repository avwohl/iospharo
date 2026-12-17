#pragma once

namespace pharo {
// Set for the lifetime of a graphical session. The VM core remains GTK-free.
struct LinuxServices {
    const char* (*clipboard)();
    void (*setClipboard)(const char*);
    void (*textInput)(bool);
};
inline LinuxServices linuxServices{};
}
