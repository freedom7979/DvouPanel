#include "Compare.h"
#include "ExternalTools.h"
#include "Localize.h"
#include "DiffViewer.h"
#include "FileActions.h"

#include <commctrl.h>

#include <algorithm>
#include <array>
#include <cstring>
#include <memory>

namespace {
struct ReleaseCOM {
    void operator()(IUnknown* object) const { if (object) object->Release(); }
};

struct FreeShellString {
    void operator()(wchar_t* value) const { CoTaskMemFree(value); }
};

template<class T> using ShellPtr = std::unique_ptr<T, ReleaseCOM>;

class Handle {
public:
    explicit Handle(HANDLE value) : value_(value) {}
    Handle(const Handle&) = delete;
    Handle& operator=(const Handle&) = delete;
    ~Handle() { if (value_ && value_ != INVALID_HANDLE_VALUE) CloseHandle(value_); }
    HANDLE Get() const { return value_; }
private:
    HANDLE value_;
};

std::wstring ForOpening(const std::wstring& path) {
    if (path.size() < MAX_PATH || path.rfind(L"\\\\?\\", 0) == 0) return path;
    if (path.rfind(L"\\\\", 0) == 0) return L"\\\\?\\UNC\\" + path.substr(2);
    return L"\\\\?\\" + path;
}

HRESULT OpenError(const std::wstring& path) {
    const DWORD error = GetLastError();
    const DWORD attributes = GetFileAttributesW(ForOpening(path).c_str());
    if (attributes != INVALID_FILE_ATTRIBUTES && (attributes & FILE_ATTRIBUTE_DIRECTORY))
        return HRESULT_FROM_WIN32(ERROR_DIRECTORY);
    return HRESULT_FROM_WIN32(error ? error : ERROR_OPEN_FAILED);
}

bool Cancelled(const std::atomic_bool* cancel) {
    return cancel && cancel->load(std::memory_order_relaxed);
}

HRESULT ReadExact(HANDLE file, unsigned char* buffer, DWORD bytes) {
    while (bytes) {
        DWORD read = 0;
        if (!ReadFile(file, buffer, bytes, &read, nullptr)) return HRESULT_FROM_WIN32(GetLastError());
        if (!read) return HRESULT_FROM_WIN32(ERROR_HANDLE_EOF);
        buffer += read;
        bytes -= read;
    }
    return S_OK;
}

HRESULT ReadMarked(IExplorerBrowser* browser, ShellPtr<IShellItemArray>& items, DWORD& count) {
    count = 0;
    IFolderView2* rawView = nullptr;
    HRESULT result = browser->GetCurrentView(IID_PPV_ARGS(&rawView));
    if (FAILED(result)) return result;
    ShellPtr<IFolderView2> view(rawView);
    IShellItemArray* rawItems = nullptr;
    result = view->GetSelection(FALSE, &rawItems);
    items.reset(rawItems);
    if (result == S_FALSE || result == HRESULT_FROM_WIN32(ERROR_NOT_FOUND)) return S_OK;
    if (FAILED(result)) return result;
    return items ? items->GetCount(&count) : E_UNEXPECTED;
}

HRESULT ReadMarkedFile(IShellItemArray* items, DWORD index, std::wstring& path) {
    IShellItem* rawItem = nullptr;
    HRESULT result = items->GetItemAt(index, &rawItem);
    if (FAILED(result)) return result;
    ShellPtr<IShellItem> item(rawItem);
    PWSTR rawPath = nullptr;
    result = item->GetDisplayName(SIGDN_FILESYSPATH, &rawPath);
    std::unique_ptr<wchar_t, FreeShellString> ownedPath(rawPath);
    if (FAILED(result) || !ownedPath || !*ownedPath) return HRESULT_FROM_WIN32(ERROR_DIRECTORY);
    // Archive files can have SFGAO_FOLDER. The worker checks the actual filesystem type.
    path = ownedPath.get();
    return S_OK;
}

std::wstring JoinCounterpart(const std::wstring& selected, std::wstring directory) {
    const auto separator = selected.find_last_of(L"\\/");
    if (!directory.empty() && directory.back() != L'\\' && directory.back() != L'/')
        directory += L'\\';
    directory += selected.substr(separator == selected.npos ? 0 : separator + 1);
    return directory;
}

struct Comparison {
    std::array<std::wstring, 2> paths;
    bool matchingName = false;
};

HRESULT ResolvePaths(IExplorerBrowser* left, IExplorerBrowser* right, int activePane,
                     Comparison& request) {
    const std::array<IExplorerBrowser*, 2> panes{left, right};
    std::array<ShellPtr<IShellItemArray>, 2> items;
    std::array<DWORD, 2> counts{};
    const int other = 1 - activePane;
    HRESULT result = ReadMarked(panes[activePane], items[activePane], counts[activePane]);
    if (FAILED(result)) return result;
    if (counts[activePane] == 2) {
        result = ReadMarkedFile(items[activePane].get(), 0, request.paths[0]);
        return FAILED(result) ? result : ReadMarkedFile(items[activePane].get(), 1, request.paths[1]);
    }
    if (counts[activePane] > 2) return HRESULT_FROM_WIN32(ERROR_MORE_DATA);
    result = ReadMarked(panes[other], items[other], counts[other]);
    if (FAILED(result)) return result;
    if (counts[other] > 1) return HRESULT_FROM_WIN32(ERROR_MORE_DATA);
    if (!counts[0] && !counts[1]) return S_FALSE;
    if (counts[0] && counts[1]) {
        result = ReadMarkedFile(items[0].get(), 0, request.paths[0]);
        return FAILED(result) ? result : ReadMarkedFile(items[1].get(), 0, request.paths[1]);
    }

    const int marked = counts[0] ? 0 : 1;
    const int counterpart = 1 - marked;
    result = ReadMarkedFile(items[marked].get(), 0, request.paths[marked]);
    if (FAILED(result)) return result;
    std::wstring directory;
    result = GetCurrentDirectoryPath(panes[counterpart], directory);
    if (FAILED(result)) return result;
    request.paths[counterpart] = JoinCounterpart(request.paths[marked], std::move(directory));
    request.matchingName = true;
    return S_OK;
}

std::wstring ComparePathsText(const Comparison& request) {
    return request.paths[0] + L"\n" + request.paths[1];
}

HRESULT ValidateFiles(const Comparison& request) {
    for (const auto& path : request.paths) {
        const DWORD attributes = GetFileAttributesW(ForOpening(path).c_str());
        if (attributes == INVALID_FILE_ATTRIBUTES) return HRESULT_FROM_WIN32(GetLastError());
        if (attributes & FILE_ATTRIBUTE_DIRECTORY) return HRESULT_FROM_WIN32(ERROR_DIRECTORY);
    }
    return S_OK;
}
}

HRESULT CompareFileContents(const std::wstring& leftPath, const std::wstring& rightPath,
                            bool& identical, const std::atomic_bool* cancel) {
    identical = false;
    if (Cancelled(cancel)) return HRESULT_FROM_WIN32(ERROR_CANCELLED);
    const auto open = [](const std::wstring& path) {
        return CreateFileW(ForOpening(path).c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr,
                           OPEN_EXISTING, FILE_FLAG_SEQUENTIAL_SCAN, nullptr);
    };
    const Handle left(open(leftPath));
    if (left.Get() == INVALID_HANDLE_VALUE) return OpenError(leftPath);
    if (Cancelled(cancel)) return HRESULT_FROM_WIN32(ERROR_CANCELLED);
    const Handle right(open(rightPath));
    if (right.Get() == INVALID_HANDLE_VALUE) return OpenError(rightPath);
    if (GetFileType(left.Get()) != FILE_TYPE_DISK || GetFileType(right.Get()) != FILE_TYPE_DISK)
        return HRESULT_FROM_WIN32(ERROR_DIRECTORY);

    LARGE_INTEGER leftSize{}, rightSize{};
    if (!GetFileSizeEx(left.Get(), &leftSize) || !GetFileSizeEx(right.Get(), &rightSize))
        return HRESULT_FROM_WIN32(GetLastError());
    if (leftSize.QuadPart != rightSize.QuadPart) return S_OK;

    std::array<unsigned char, 64 * 1024> leftBytes, rightBytes;
    for (LONGLONG remaining = leftSize.QuadPart; remaining > 0;) {
        if (Cancelled(cancel)) return HRESULT_FROM_WIN32(ERROR_CANCELLED);
        const auto chunk = static_cast<DWORD>(std::min(remaining, static_cast<LONGLONG>(leftBytes.size())));
        HRESULT result = ReadExact(left.Get(), leftBytes.data(), chunk);
        if (FAILED(result)) return result;
        result = ReadExact(right.Get(), rightBytes.data(), chunk);
        if (FAILED(result)) return result;
        if (std::memcmp(leftBytes.data(), rightBytes.data(), chunk)) return S_OK;
        remaining -= chunk;
    }
    identical = true;
    return S_OK;
}

HRESULT ComparePanelFiles(HWND owner, IExplorerBrowser* left, IExplorerBrowser* right, int activePane,
                          const ExternalTool* external) {
    if (!left || !right || activePane < 0 || activePane > 1) return E_INVALIDARG;
    Comparison request;
    const HRESULT selection = ResolvePaths(left, right, activePane, request);
    if (selection == S_FALSE || selection == HRESULT_FROM_WIN32(ERROR_MORE_DATA) ||
        selection == HRESULT_FROM_WIN32(ERROR_DIRECTORY)) {
        TaskDialog(owner, nullptr, L10n(L"Compare contents"), L10n(L"Select files to compare."),
            L10n(L"Select two files in the active pane or one in each pane. A single selected file can be compared with the file of the same name in the other pane."),
            TDCBF_OK_BUTTON, TD_INFORMATION_ICON, nullptr);
        return S_FALSE;
    }
    if (FAILED(selection)) return selection;

    const HRESULT result = external ? ValidateFiles(request) :
        ShowFileComparison(owner, request.paths[0], request.paths[1]);
    if (result == S_FALSE || result == HRESULT_FROM_WIN32(ERROR_CANCELLED)) return S_FALSE;
    const auto paths = ComparePathsText(request);
    if (FAILED(result)) {
        if (result == HRESULT_FROM_WIN32(ERROR_DIRECTORY)) {
            TaskDialog(owner, nullptr, L10n(L"Compare contents"), L10n(L"Select two files."),
                        paths.c_str(), TDCBF_OK_BUTTON, TD_WARNING_ICON, nullptr);
            return S_FALSE;
        }
        if (request.matchingName && (result == HRESULT_FROM_WIN32(ERROR_FILE_NOT_FOUND) ||
                                     result == HRESULT_FROM_WIN32(ERROR_PATH_NOT_FOUND))) {
            TaskDialog(owner, nullptr, L10n(L"Compare contents"), L10n(L"A file of the same name was not found."),
                        paths.c_str(), TDCBF_OK_BUTTON, TD_WARNING_ICON, nullptr);
            return S_FALSE;
        }
        return result;
    }
    return external ? LaunchExternalTool(*external, request.paths[0], request.paths[1]) : result;
}
