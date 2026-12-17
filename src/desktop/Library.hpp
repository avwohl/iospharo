#pragma once
#include "Session.hpp"

namespace pharo::desktop {
fs::path library();
fs::path recent();
void remember(const fs::path& image);
fs::path importZip(const fs::path& archive);
fs::path download(int version);
} // namespace pharo::desktop
