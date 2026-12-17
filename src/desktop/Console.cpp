#include "Session.hpp"
#include <iostream>

int main(int argc, char** argv) try {
    using namespace pharo::desktop;
    auto args = arguments(argc, argv);
    if (args.size() < 2) {
        std::cerr << "Usage: iospharo-cli <file.image> <command> [arguments...]\n";
        return 2;
    }
    auto image = fs::u8path(args.front());
    args.erase(args.begin());
    return run(image, args, nullptr);
} catch (const std::exception& e) {
    std::cerr << "iospharo-cli: " << e.what() << '\n';
    return 1;
}
