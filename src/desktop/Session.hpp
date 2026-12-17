#pragma once
#include <filesystem>
#include <string>
#include <vector>

namespace pharo {
class DisplaySurface;
namespace desktop {
namespace fs = std::filesystem;
using Args = std::vector<std::string>;

// One image per process. The surface outlives run(), including worker shutdown.
int run(const fs::path& image, const Args& arguments, DisplaySurface* surface);
Args arguments(int argc, char** argv);
fs::path executable();
void requestClose();
} // namespace desktop
} // namespace pharo
