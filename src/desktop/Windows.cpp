#include "Library.hpp"
#include "Win32DisplaySurface.hpp"
#include <commctrl.h>
#include <commdlg.h>
#include <shlobj.h>
#include <stdexcept>

using namespace pharo::desktop;

static fs::path chooseImage() {
    auto last = recent();
    std::wstring label = L"Reopen " + last.filename().wstring();
    TASKDIALOG_BUTTON choices[] = {
        {101, L"Open an image"}, {102, L"Import an image ZIP"},
        {103, L"Download Pharo 14"}, {104, L"Download Pharo 15"}, {105, label.c_str()}};
    TASKDIALOGCONFIG dialog{};
    dialog.cbSize = sizeof(dialog);
    dialog.pszWindowTitle = L"Pharo";
    dialog.pszMainInstruction = L"Choose a Smalltalk image";
    dialog.pszContent = L"Open only images you trust. Images can run code on this PC.";
    dialog.dwFlags = TDF_USE_COMMAND_LINKS | TDF_ALLOW_DIALOG_CANCELLATION;
    dialog.dwCommonButtons = TDCBF_CANCEL_BUTTON;
    dialog.pButtons = choices;
    dialog.cButtons = last.empty() ? 4 : 5;
    int choice = 0;
    if (FAILED(TaskDialogIndirect(&dialog, &choice, nullptr, nullptr)))
        throw std::runtime_error("Cannot display the image library.");
    if (choice == 105) return last;
    if (choice == 103 || choice == 104) return download(choice == 103 ? 14 : 15);
    if (choice != 101 && choice != 102) return {};
    wchar_t path[32768]{};
    OPENFILENAMEW file{};
    file.lStructSize = sizeof(file);
    file.lpstrFilter = choice == 101 ? L"Pharo images\0*.image\0" : L"Pharo archives\0*.zip\0";
    file.lpstrFile = path;
    file.nMaxFile = std::size(path);
    file.Flags = OFN_FILEMUSTEXIST | OFN_NOCHANGEDIR;
    if (!GetOpenFileNameW(&file)) return {};
    return choice == 101 ? fs::path(path) : importZip(path);
}

int WINAPI WinMain(HINSTANCE, HINSTANCE, LPSTR, int) try {
    auto args = arguments(0, nullptr);
    if (args.size() > 1) throw std::runtime_error("Use iospharo-cli.exe for command-line arguments.");
    auto image = args.empty() ? chooseImage() : fs::u8path(args[0]);
    if (image.empty()) return 0;
    image = fs::canonical(image);
    pharo::Win32DisplaySurface display(1024, 768, requestClose);
    if (!display.hwnd()) throw std::runtime_error("Cannot create the Pharo window.");
    SetWindowTextW(display.hwnd(), (image.filename().wstring() + L" — Pharo").c_str());
    remember(image);
    return run(image, {}, &display);
} catch (const std::exception& e) {
    MessageBoxW(nullptr, fs::u8path(e.what()).c_str(), L"Cannot open Pharo", MB_ICONERROR);
    return 1;
}
