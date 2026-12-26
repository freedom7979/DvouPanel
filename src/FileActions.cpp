#include "FileActions.h"
#include "Localize.h"

#include <shellapi.h>
#include <sherrors.h>

#include <memory>
#include <string_view>
#include <utility>

namespace {
struct Release {
    void operator()(IUnknown* object) const { object->Release(); }
};

struct FreeShellString {
    void operator()(wchar_t* value) const { CoTaskMemFree(value); }
};

template<class T> using ShellPtr = std::unique_ptr<T, Release>;

HRESULT GetView(IExplorerBrowser* browser, IFolderView2** view) {
    if (!browser) return E_POINTER;
    return browser->GetCurrentView(IID_PPV_ARGS(view));
}

HRESULT GetSelection(IFolderView2* view, IShellItemArray** items) {
    const HRESULT result = view->GetSelection(FALSE, items);
    return result == HRESULT_FROM_WIN32(ERROR_NOT_FOUND) ? S_FALSE : result;
}

HRESULT GetPreferredSelection(IFolderView2* view, IShellItem** item) {
    *item = nullptr;
    int focused = -1;
    PITEMID_CHILD focusedId = nullptr;
    if (SUCCEEDED(view->GetFocusedItem(&focused)) && focused >= 0 &&
        SUCCEEDED(view->Item(focused, &focusedId))) {
        DWORD state = 0;
        if (SUCCEEDED(view->GetSelectionState(focusedId, &state)) && (state & SVSI_SELECT))
            view->GetItem(focused, IID_PPV_ARGS(item));
    }
    CoTaskMemFree(focusedId);
    if (*item) return S_OK;
    IShellItemArray* rawItems = nullptr;
    const HRESULT result = GetSelection(view, &rawItems);
    ShellPtr<IShellItemArray> items(rawItems);
    if (result != S_OK) return result;
    DWORD count = 0;
    const HRESULT counted = items->GetCount(&count);
    if (FAILED(counted)) return counted;
    return count ? items->GetItemAt(0, item) : S_FALSE;
}

HRESULT GetFilesystemPath(IShellItem* item, std::wstring& path) {
    PWSTR rawPath = nullptr;
    const HRESULT result = item->GetDisplayName(SIGDN_FILESYSPATH, &rawPath);
    std::unique_ptr<wchar_t, FreeShellString> ownedPath(rawPath);
    if (SUCCEEDED(result) && ownedPath && *ownedPath.get()) {
        path = ownedPath.get();
        return S_OK;
    }
    return HRESULT_FROM_WIN32(ERROR_DIRECTORY);
}

HRESULT GetDirectory(IFolderView2* view, std::wstring& path) {
    IShellItemArray* rawFolder = nullptr;
    HRESULT result = view->GetFolder(IID_PPV_ARGS(&rawFolder));
    if (FAILED(result)) return result;
    ShellPtr<IShellItemArray> folder(rawFolder);
    IShellItem* rawItem = nullptr;
    result = folder->GetItemAt(0, &rawItem);
    if (FAILED(result)) return result;
    ShellPtr<IShellItem> item(rawItem);
    return GetFilesystemPath(item.get(), path);
}

std::wstring_view ItemName(const std::wstring& path) {
    const std::wstring_view text(path);
    const auto end = text.find_last_not_of(L"\\/");
    if (end == text.npos) return {};
    const auto name = text.substr(0, end + 1);
    const auto separator = name.find_last_of(L"\\/");
    return separator == text.npos ? name : name.substr(separator + 1);
}

constexpr bool IsSeparator(wchar_t character) {
    return character == L'\\' || character == L'/';
}

bool IsAbsolutePath(std::wstring_view path) {
    return path.size() >= 3 &&
        ((IsSeparator(path[0]) && IsSeparator(path[1])) ||
         (path[1] == L':' && IsSeparator(path[2])));
}

bool IsReservedName(std::wstring_view name) {
    auto stem = name.substr(0, name.find(L'.'));
    const auto end = stem.find_last_not_of(L' ');
    if (end == stem.npos) return false;
    stem = stem.substr(0, end + 1);
    const auto equal = [](std::wstring_view a, std::wstring_view b) {
        return CompareStringOrdinal(a.data(), static_cast<int>(a.size()),
                                    b.data(), static_cast<int>(b.size()), TRUE) == CSTR_EQUAL;
    };
    if (equal(stem, L"CON") || equal(stem, L"PRN") || equal(stem, L"AUX") || equal(stem, L"NUL") ||
        equal(stem, L"CONIN$") || equal(stem, L"CONOUT$")) return true;
    if (stem.size() != 4) return false;
    constexpr std::wstring_view digits = L"123456789¹²³";
    return digits.find(stem.back()) != digits.npos &&
        (equal(stem.substr(0, 3), L"COM") || equal(stem.substr(0, 3), L"LPT"));
}

std::wstring FilesystemApiPath(const std::wstring& path) {
    if (path.size() < MAX_PATH || path.rfind(L"\\\\?\\", 0) == 0) return path;
    if (path.rfind(L"\\\\", 0) == 0) return L"\\\\?\\UNC\\" + path.substr(2);
    return L"\\\\?\\" + path;
}

HRESULT NewItemPath(const std::wstring& directory, const std::wstring& name, std::wstring& path) {
    if (!IsAbsolutePath(directory)) return HRESULT_FROM_WIN32(ERROR_DIRECTORY);
    if (name.empty() || name.size() > 255 || name.back() == L' ' || name.back() == L'.' ||
        name.find_first_of(L"<>:\"/\\|?*") != name.npos || IsReservedName(name))
        return HRESULT_FROM_WIN32(ERROR_INVALID_NAME);
    for (wchar_t character : name)
        if (character < 32) return HRESULT_FROM_WIN32(ERROR_INVALID_NAME);
    path = directory + (IsSeparator(directory.back()) ? L"" : L"\\") + name;
    return S_OK;
}
HRESULT GetSingleFilesystemSelection(IExplorerBrowser* browser, std::wstring& path, bool folder) {
    path.clear();
    IFolderView2* rawView = nullptr;
    HRESULT result = GetView(browser, &rawView);
    if (FAILED(result)) return result;
    ShellPtr<IFolderView2> view(rawView);
    IShellItemArray* rawItems = nullptr;
    result = GetSelection(view.get(), &rawItems);
    ShellPtr<IShellItemArray> items(rawItems);
    if (result != S_OK) return result;
    DWORD count = 0;
    result = items->GetCount(&count);
    if (FAILED(result)) return result;
    if (!count) return S_FALSE;
    if (count != 1) return HRESULT_FROM_WIN32(ERROR_MORE_DATA);

    IShellItem* rawItem = nullptr;
    result = items->GetItemAt(0, &rawItem);
    if (FAILED(result)) return result;
    ShellPtr<IShellItem> item(rawItem);
    SFGAOF attributes = 0;
    result = item->GetAttributes(SFGAO_FOLDER | SFGAO_FILESYSTEM, &attributes);
    if (FAILED(result)) return result;
    // Archive files may also appear as browsable folders in the Shell namespace.
    result = GetFilesystemPath(item.get(), path);
    if (FAILED(result)) return result;
    const DWORD fileAttributes = GetFileAttributesW(FilesystemApiPath(path).c_str());
    if (fileAttributes == INVALID_FILE_ATTRIBUTES) {
        const DWORD error = GetLastError();
        path.clear();
        return HRESULT_FROM_WIN32(error);
    }
    if (!(attributes & SFGAO_FILESYSTEM) || ((fileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0) != folder) {
        path.clear();
        return HRESULT_FROM_WIN32(ERROR_DIRECTORY);
    }
    return S_OK;
}
}

HRESULT GetSelectedFilePath(IExplorerBrowser* browser, std::wstring& path) {
    return GetSingleFilesystemSelection(browser, path, false);
}

HRESULT GetSelectedFolderPath(IExplorerBrowser* browser, std::wstring& path) {
    return GetSingleFilesystemSelection(browser, path, true);
}

HRESULT EditSelectedFile(HWND owner, IExplorerBrowser* browser, const std::wstring& editor) {
    std::wstring path;
    const HRESULT result = GetSelectedFilePath(browser, path);
    return result == S_OK ? EditFilePath(owner, path, editor) : result;
}

HRESULT EditFilePath(HWND owner, const std::wstring& path, const std::wstring& editor) {
    if (!IsAbsolutePath(path)) return HRESULT_FROM_WIN32(ERROR_BAD_PATHNAME);
    const DWORD attributes = GetFileAttributesW(FilesystemApiPath(path).c_str());
    if (attributes == INVALID_FILE_ATTRIBUTES) return HRESULT_FROM_WIN32(GetLastError());
    if (attributes & FILE_ATTRIBUTE_DIRECTORY) return HRESULT_FROM_WIN32(ERROR_DIRECTORY);
    std::wstring executable = editor;
    if (editor.empty() || !_wcsicmp(editor.c_str(), L"notepad.exe")) {
        wchar_t systemDirectory[MAX_PATH];
        const UINT size = GetSystemDirectoryW(systemDirectory, ARRAYSIZE(systemDirectory));
        if (!size) return HRESULT_FROM_WIN32(GetLastError());
        if (size >= ARRAYSIZE(systemDirectory)) return HRESULT_FROM_WIN32(ERROR_BUFFER_OVERFLOW);
        executable = std::wstring(systemDirectory) + L"\\notepad.exe";
    }
    if (!IsAbsolutePath(executable)) return HRESULT_FROM_WIN32(ERROR_BAD_PATHNAME);

    const auto directory = path.substr(0, path.size() - ItemName(path).size());
    const std::wstring argument = L"\"" + path + L"\"";
    SHELLEXECUTEINFOW launch{};
    launch.cbSize = sizeof(launch);
    launch.fMask = SEE_MASK_FLAG_NO_UI | SEE_MASK_NOASYNC;
    launch.hwnd = owner;
    launch.lpFile = executable.c_str();
    launch.lpParameters = argument.c_str();
    launch.lpDirectory = directory.c_str();
    launch.nShow = SW_SHOWNORMAL;
    return ShellExecuteExW(&launch) ? S_OK : HRESULT_FROM_WIN32(GetLastError());
}

HRESULT GetCurrentDirectoryPath(IExplorerBrowser* browser, std::wstring& directory) {
    directory.clear();
    IFolderView2* rawView = nullptr;
    HRESULT result = GetView(browser, &rawView);
    if (FAILED(result)) return result;
    ShellPtr<IFolderView2> view(rawView);
    return GetDirectory(view.get(), directory);
}

HRESULT GetCommandTargetPath(IExplorerBrowser* browser, std::wstring& path) {
    path.clear();
    IFolderView2* rawView = nullptr;
    HRESULT result = GetView(browser, &rawView);
    if (FAILED(result)) return result;
    ShellPtr<IFolderView2> view(rawView);
    IShellItem* rawItem = nullptr;
    result = GetPreferredSelection(view.get(), &rawItem);
    ShellPtr<IShellItem> item(rawItem);
    if (result == S_FALSE) return GetDirectory(view.get(), path);
    return FAILED(result) ? result : GetFilesystemPath(item.get(), path);
}

HRESULT ShowSelectionProperties(IExplorerBrowser* browser) {
    IFolderView2* rawView = nullptr;
    HRESULT result = GetView(browser, &rawView);
    if (FAILED(result)) return result;
    const ShellPtr<IFolderView2> view(rawView);
    IShellItemArray* rawSelection = nullptr;
    result = GetSelection(view.get(), &rawSelection);
    const ShellPtr<IShellItemArray> selection(rawSelection);
    if (result != S_OK) return result;
    DWORD count = 0;
    result = selection->GetCount(&count);
    if (FAILED(result)) return result;
    return count ? view->InvokeVerbOnSelection("properties") : S_FALSE;
}

HRESULT GetNewItemContext(IExplorerBrowser* browser, std::wstring& directory,
                          std::wstring& suggestedName, bool createFolder) {
    directory.clear();
    suggestedName.clear();
    IFolderView2* rawView = nullptr;
    HRESULT result = GetView(browser, &rawView);
    if (FAILED(result)) return result;
    ShellPtr<IFolderView2> view(rawView);
    result = GetDirectory(view.get(), directory);
    if (FAILED(result)) return result;

    IShellItem* rawItem = nullptr;
    GetPreferredSelection(view.get(), &rawItem);
    ShellPtr<IShellItem> item(rawItem);
    if (!item) return S_OK;
    std::wstring itemPath;
    if (FAILED(GetFilesystemPath(item.get(), itemPath))) return S_OK;
    std::wstring_view name = ItemName(itemPath);
    if (createFolder) {
        const DWORD attributes = GetFileAttributesW(FilesystemApiPath(itemPath).c_str());
        if (attributes != INVALID_FILE_ATTRIBUTES && !(attributes & FILE_ATTRIBUTE_DIRECTORY)) {
            const auto dot = name.find_last_of(L'.');
            if (dot != name.npos && dot != 0) name = name.substr(0, dot);
        }
    }
    suggestedName = name;
    return S_OK;
}

HRESULT CreateNamedFolder(const std::wstring& directory, const std::wstring& name) {
    std::wstring path;
    const HRESULT result = NewItemPath(directory, name, path);
    if (FAILED(result)) return result;
    if (!CreateDirectoryW(FilesystemApiPath(path).c_str(), nullptr)) return HRESULT_FROM_WIN32(GetLastError());
    SHChangeNotify(SHCNE_MKDIR, SHCNF_PATHW, path.c_str(), nullptr);
    return S_OK;
}

HRESULT CreateNamedFile(const std::wstring& directory, const std::wstring& name, std::wstring& path) {
    path.clear();
    std::wstring candidate;
    const HRESULT result = NewItemPath(directory, name, candidate);
    if (FAILED(result)) return result;
    const HANDLE file = CreateFileW(FilesystemApiPath(candidate).c_str(), GENERIC_WRITE, FILE_SHARE_READ,
                                    nullptr, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file == INVALID_HANDLE_VALUE) return HRESULT_FROM_WIN32(GetLastError());
    CloseHandle(file);
    path = std::move(candidate);
    SHChangeNotify(SHCNE_CREATE, SHCNF_PATHW, path.c_str(), nullptr);
    return S_OK;
}

HRESULT DeleteSelection(HWND owner, IExplorerBrowser* browser, bool permanent) {
    IFolderView2* rawView = nullptr;
    HRESULT result = GetView(browser, &rawView);
    if (FAILED(result)) return result;
    ShellPtr<IFolderView2> view(rawView);
    IShellItemArray* rawItems = nullptr;
    result = GetSelection(view.get(), &rawItems);
    ShellPtr<IShellItemArray> items(rawItems);
    if (result != S_OK) return result;
    DWORD count = 0;
    result = items->GetCount(&count);
    if (FAILED(result)) return result;
    if (!count) return S_FALSE;

    std::wstring message = permanent ? L10n(L"Permanently delete the selected items?") :
                                      L10n(L"Move the selected items to the Recycle Bin?");
    if (count == 1) {
        IShellItem* rawItem = nullptr;
        if (SUCCEEDED(items->GetItemAt(0, &rawItem))) {
            ShellPtr<IShellItem> item(rawItem);
            PWSTR rawName = nullptr;
            item->GetDisplayName(SIGDN_DESKTOPABSOLUTEPARSING, &rawName);
            std::unique_ptr<wchar_t, FreeShellString> name(rawName);
            if (name) message += L"\n\n" + std::wstring(name.get());
        }
    } else {
        message += L10n(L"\n\nItems: ") + std::to_wstring(count);
    }
    PCWSTR title = permanent ? L10n(L"Permanent deletion") : L10n(L"Delete");
    const UINT confirmationFlags = permanent ? (MB_ICONWARNING | MB_DEFBUTTON1) : (MB_ICONQUESTION | MB_DEFBUTTON2);
    if (MessageBoxW(owner, message.c_str(), title, MB_OKCANCEL | confirmationFlags) != IDOK)
        return HRESULT_FROM_WIN32(ERROR_CANCELLED);

    IFileOperation* rawOperation = nullptr;
    result = CoCreateInstance(CLSID_FileOperation, nullptr, CLSCTX_ALL, IID_PPV_ARGS(&rawOperation));
    if (FAILED(result)) return result;
    ShellPtr<IFileOperation> operation(rawOperation);
    result = operation->SetOwnerWindow(owner);
    if (FAILED(result)) return result;
    // The app confirms the requested action first. The Shell still requires an additional
    // confirmation if its Recycle Bin operation would permanently destroy an item.
    DWORD flags = FOF_NOCONFIRMATION | FOF_NO_CONNECTED_ELEMENTS;
    if (!permanent) flags |= FOFX_RECYCLEONDELETE | FOFX_ADDUNDORECORD | FOF_WANTNUKEWARNING;
    result = operation->SetOperationFlags(flags);
    if (FAILED(result)) return result;
    result = operation->DeleteItems(items.get());
    if (FAILED(result)) return result;

    const HRESULT performed = operation->PerformOperations();
    if (performed == E_ABORT || performed == COPYENGINE_E_USER_CANCELLED ||
        performed == COPYENGINE_E_CANCELLED)
        return HRESULT_FROM_WIN32(ERROR_CANCELLED);
    if (FAILED(performed)) return performed;
    BOOL aborted = FALSE;
    result = operation->GetAnyOperationsAborted(&aborted);
    if (FAILED(result)) return result;
    return aborted ? HRESULT_FROM_WIN32(ERROR_CANCELLED) : S_OK;
}
