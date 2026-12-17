#include "Library.hpp"
#include <minizip/unzip.h>
#include <fstream>
#include <memory>
#include <random>
#include <stdexcept>
#ifdef _WIN32
#include <windows.h>
#include <shlobj.h>
#include <urlmon.h>
#else
#include <curl/curl.h>
#include <glib.h>
#endif

namespace pharo::desktop {
fs::path library() {
#ifdef _WIN32
    PWSTR docs = nullptr;
    if (FAILED(SHGetKnownFolderPath(FOLDERID_Documents, 0, nullptr, &docs)))
        throw std::runtime_error("Cannot locate Documents.");
    fs::path home(docs);
    CoTaskMemFree(docs);
#else
    auto docs = g_get_user_special_dir(G_USER_DIRECTORY_DOCUMENTS);
    auto home = docs ? fs::path(docs) : fs::path(g_get_home_dir()) / "Documents";
#endif
    auto dir = home / "Pharo";
    fs::create_directories(dir);
    return dir;
}

static fs::path recentFile() {
#ifdef _WIN32
    PWSTR data = nullptr;
    if (FAILED(SHGetKnownFolderPath(FOLDERID_LocalAppData, 0, nullptr, &data)))
        throw std::runtime_error("Cannot locate local application data.");
    fs::path root(data);
    CoTaskMemFree(data);
#else
    fs::path root(g_get_user_config_dir());
#endif
    return root / "iospharo" / "recent.txt";
}

fs::path recent() try {
    std::ifstream file(recentFile());
    std::string line;
    std::getline(file, line);
    std::error_code ec;
    auto path = fs::u8path(line);
    return fs::is_regular_file(path, ec) ? path : fs::path{};
} catch (const std::exception&) { return {}; }

void remember(const fs::path& path) {
    // The recent-file entry is optional on read-only profiles.
    try {
        auto file = recentFile();
        fs::create_directories(file.parent_path());
        std::ofstream(file) << path.u8string() << '\n';
    } catch (const std::exception&) {}
}

namespace {
struct TemporaryFolder {
    fs::path path;
    TemporaryFolder() {
        const auto root = library();
        std::random_device rng;
        do {
            path = root / (".import-" + std::to_string(rng()));
        } while (!fs::create_directory(path));
    }
    ~TemporaryFolder() {
        std::error_code ec;
        if (!path.empty()) fs::remove_all(path, ec);
    }
};

void extract(unzFile zip, const fs::path& target) {
    if (unzOpenCurrentFile(zip) != UNZ_OK) throw std::runtime_error("Unreadable ZIP member.");
    std::ofstream out(target, std::ios::binary);
    char block[65536];
    int count;
    size_t total = 0;
    while ((count = unzReadCurrentFile(zip, block, sizeof(block))) > 0) {
        total += count;
        if (total > (1ULL << 30)) throw std::runtime_error("Image archive member exceeds 1 GiB.");
        out.write(block, count);
        if (!out) break;
    }
    out.close();
    if (unzCloseCurrentFile(zip) != UNZ_OK || !out || count != 0)
        throw std::runtime_error("Cannot extract this image. Check the archive and free disk space.");
}
} // namespace

fs::path importZip(const fs::path& archive) {
    auto zip = unzOpen64(archive.u8string().c_str());
    if (!zip) throw std::runtime_error("Cannot open the image archive.");
    std::unique_ptr<void, decltype(&unzClose)> cleanup(zip, unzClose);
    TemporaryFolder staging;
    fs::path image, changes, sources;
    int rc = unzGoToFirstFile(zip);
    for (; rc == UNZ_OK; rc = unzGoToNextFile(zip)) {
        unz_file_info64 info{};
        char name[1024]{};
        if (unzGetCurrentFileInfo64(zip, &info, name, sizeof(name), nullptr, 0, nullptr, 0) != UNZ_OK ||
            info.size_filename >= sizeof(name) || std::string(name).size() != info.size_filename)
            throw std::runtime_error("Invalid archive file name.");
        // Only extract regular byte streams into our new subdirectory. Never
        // follow archive paths, links, drive names or alternate data streams.
        std::string entry(name);
        auto base = entry.substr(entry.find_last_of("/\\") + 1);
        auto ext = fs::u8path(base).extension();
        fs::path* slot = ext == ".image" ? &image : ext == ".changes" ? &changes :
                         ext == ".sources" ? &sources : nullptr;
        if (!slot || base.rfind("._", 0) == 0) continue;
        if (!slot->empty() || base.front() == '.' || base.find_first_of(":<>\"|?*\r\n") != std::string::npos)
            throw std::runtime_error("Expected one Pharo image and its companion files.");
        *slot = fs::u8path(base);
#ifdef _WIN32
        // Win32 device names are reserved even with a file extension.
        auto prefix = base.substr(0, base.find_first_of(". "));
        for (auto& c : prefix) if (c >= 'a' && c <= 'z') c -= 'a' - 'A';
        const auto suffix = prefix.size() > 3 ? prefix.substr(3) : "";
        const bool serialNumber = (suffix.size() == 1 && suffix[0] >= '0' && suffix[0] <= '9')
            || suffix == "¹" || suffix == "²" || suffix == "³";
        if (prefix == "CON" || prefix == "PRN" || prefix == "AUX" || prefix == "NUL" ||
            prefix == "CONIN$" || prefix == "CONOUT$" ||
            (serialNumber && (prefix.substr(0, 3) == "COM" || prefix.substr(0, 3) == "LPT")))
            throw std::runtime_error("Reserved Windows archive file name.");
#endif
        extract(zip, staging.path / *slot);
    }
    if (rc != UNZ_END_OF_LIST_OF_FILE || image.empty() || sources.empty() ||
        (!changes.empty() && changes.stem() != image.stem()))
        throw std::runtime_error("Choose a Pharo archive with one image, matching changes and sources.");
    auto dir = staging.path.parent_path() / image.stem();
    for (unsigned n = 2; fs::exists(dir); ++n)
        dir = staging.path.parent_path() / fs::u8path(image.stem().u8string() + "-" + std::to_string(n));
    fs::rename(staging.path, dir);
    staging.path.clear();
    return dir / image;
}

fs::path download(int version) {
    TemporaryFolder temp;
    auto archive = temp.path / "download.zip";
#if defined(__aarch64__) || defined(_M_ARM64)
    const char* arch = "arm64";
#else
    const char* arch = "x86_64";
#endif
    auto url = "https://files.pharo.org/get-files/" + std::to_string(version) + "0/pharoImage-" + arch + ".zip";
#ifdef _WIN32
    if (FAILED(URLDownloadToFileW(nullptr, std::wstring(url.begin(), url.end()).c_str(), archive.c_str(), 0, nullptr)))
        throw std::runtime_error("Pharo image download failed.");
#else
    std::unique_ptr<CURL, decltype(&curl_easy_cleanup)> curl(curl_easy_init(), curl_easy_cleanup);
    std::unique_ptr<FILE, decltype(&fclose)> file(fopen(archive.c_str(), "wb"), fclose);
    if (!file || !curl) throw std::runtime_error("Cannot start the download.");
    curl_easy_setopt(curl.get(), CURLOPT_URL, url.c_str());
    curl_easy_setopt(curl.get(), CURLOPT_WRITEDATA, file.get());
    curl_easy_setopt(curl.get(), CURLOPT_FAILONERROR, 1L);
    curl_easy_setopt(curl.get(), CURLOPT_TIMEOUT, 300L);
    curl_easy_setopt(curl.get(), CURLOPT_MAXFILESIZE_LARGE, static_cast<curl_off_t>(1ULL << 30));
    auto rc = curl_easy_perform(curl.get());
    if (rc != CURLE_OK) throw std::runtime_error(curl_easy_strerror(rc));
    file.reset();
#endif
    return importZip(archive);
}
} // namespace pharo::desktop
