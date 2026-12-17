#include "core/platform/file_dialog.hpp"

#include <thread>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <shobjidl.h>
#include <objbase.h>
#include <string>

namespace cratesift::platform {

namespace {
std::string wideToUtf8(const wchar_t* w) {
    if (!w) return {};
    int len = WideCharToMultiByte(CP_UTF8, 0, w, -1, nullptr, 0, nullptr, nullptr);
    if (len <= 1) return {};
    std::string out(static_cast<size_t>(len - 1), '\0');
    WideCharToMultiByte(CP_UTF8, 0, w, -1, out.data(), len - 1, nullptr, nullptr);
    return out;
}
} // namespace

void chooseFolderAsync(std::function<void(std::string)> callback) {
    std::thread([callback = std::move(callback)]() {
        std::string result;
        HRESULT hr = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE);
        if (SUCCEEDED(hr)) {
            IFileOpenDialog* dialog = nullptr;
            hr = CoCreateInstance(CLSID_FileOpenDialog, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&dialog));
            if (SUCCEEDED(hr) && dialog) {
                DWORD options = 0;
                dialog->GetOptions(&options);
                dialog->SetOptions(options | FOS_PICKFOLDERS | FOS_FORCEFILESYSTEM | FOS_PATHMUSTEXIST);
                dialog->SetTitle(L"Add Sample Folder");
                if (SUCCEEDED(dialog->Show(nullptr))) {
                    IShellItem* item = nullptr;
                    if (SUCCEEDED(dialog->GetResult(&item)) && item) {
                        PWSTR path = nullptr;
                        if (SUCCEEDED(item->GetDisplayName(SIGDN_FILESYSPATH, &path)) && path) {
                            result = wideToUtf8(path);
                            CoTaskMemFree(path);
                        }
                        item->Release();
                    }
                }
                dialog->Release();
            }
            CoUninitialize();
        }
        if (callback) callback(result);
    }).detach();
}

} // namespace cratesift::platform

#else

#include <cstdlib>
#include <cstdio>

namespace cratesift::platform {

void chooseFolderAsync(std::function<void(std::string)> callback) {
    std::thread([callback = std::move(callback)]() {
        std::string result;
#ifdef __APPLE__
        const char* script = "osascript -e 'POSIX path of (choose folder with prompt \"Add Sample Folder\")' 2>/dev/null";
        if (FILE* pipe = popen(script, "r")) {
            char buffer[1024];
            while (fgets(buffer, sizeof(buffer), pipe)) result += buffer;
            pclose(pipe);
            while (!result.empty() && (result.back() == '\n' || result.back() == '\r')) result.pop_back();
        }
#else
        const char* zenity = "zenity --file-selection --directory --title='Add Sample Folder' 2>/dev/null";
        if (FILE* pipe = popen(zenity, "r")) {
            char buffer[1024];
            while (fgets(buffer, sizeof(buffer), pipe)) result += buffer;
            pclose(pipe);
            while (!result.empty() && (result.back() == '\n' || result.back() == '\r')) result.pop_back();
        }
#endif
        if (callback) callback(result);
    }).detach();
}

} // namespace cratesift::platform

#endif
