#include "PanelSelection.h"
#include "Appearance.h"
#include "Localize.h"
#include "resource.h"

#include <commdlg.h>
#include <shlwapi.h>

#include <algorithm>
#include <memory>
#include <unordered_set>

namespace {
constexpr DWORD maxSelectionBytes = 32 * 1024 * 1024;
constexpr int maxMaskLength = 4096;
constexpr std::string_view utf8Bom("\xEF\xBB\xBF");

struct Release {
    void operator()(IUnknown* object) const { object->Release(); }
};

struct ShellFree {
    void operator()(void* value) const { CoTaskMemFree(value); }
};

struct CloseFile {
    void operator()(void* file) const { CloseHandle(file); }
};

template<typename T> using ShellPtr = std::unique_ptr<T, Release>;
using ChildPidl = std::unique_ptr<ITEMID_CHILD, ShellFree>;
using FileHandle = std::unique_ptr<void, CloseFile>;

HRESULT LastErrorResult() {
    const DWORD error = GetLastError();
    return error ? HRESULT_FROM_WIN32(error) : E_FAIL;
}

HRESULT GetView(IExplorerBrowser* browser, ShellPtr<IFolderView2>& view) {
    if (!browser) return E_POINTER;
    IFolderView2* raw = nullptr;
    const HRESULT result = browser->GetCurrentView(IID_PPV_ARGS(&raw));
    view.reset(raw);
    return result;
}

std::wstring ItemName(IShellItem* item) {
    for (const SIGDN format : {SIGDN_FILESYSPATH, SIGDN_PARENTRELATIVEPARSING, SIGDN_NORMALDISPLAY}) {
        PWSTR raw = nullptr;
        const HRESULT result = item->GetDisplayName(format, &raw);
        const std::unique_ptr<wchar_t, ShellFree> value(raw);
        if (FAILED(result) || !value || !*value) continue;
        if (format != SIGDN_FILESYSPATH) return value.get();
        const std::wstring_view path(value.get());
        const auto end = path.find_last_not_of(L"\\/");
        if (end != path.npos) {
            const auto leaf = path.substr(0, end + 1);
            return std::wstring(leaf.substr(leaf.find_last_of(L"\\/") + 1));
        }
    }
    return {};
}

ShellPtr<IShellItem> ShellItemAt(IFolderView2* view, int index) {
    IShellItem* item = nullptr;
    view->GetItem(index, IID_PPV_ARGS(&item));
    return ShellPtr<IShellItem>(item);
}

std::wstring_view Extension(std::wstring_view name) {
    const auto dot = name.find_last_of(L'.');
    return dot == name.npos ? std::wstring_view{} : name.substr(dot);
}

bool IsFile(IShellItem* item) {
    SFGAOF flags{};
    return SUCCEEDED(item->GetAttributes(SFGAO_FOLDER, &flags)) && !(flags & SFGAO_FOLDER);
}

bool SameText(std::wstring_view first, std::wstring_view second) {
    if (first.empty() || second.empty()) return first.empty() && second.empty();
    return CompareStringOrdinal(first.data(), static_cast<int>(first.size()), second.data(),
                                static_cast<int>(second.size()), TRUE) == CSTR_EQUAL;
}

std::vector<std::wstring> SplitMasks(std::wstring_view text) {
    std::vector<std::wstring> masks;
    while (!text.empty()) {
        const auto split = text.find(L';');
        const auto part = text.substr(0, split);
        const auto first = part.find_first_not_of(L" \t");
        if (first != part.npos)
            masks.emplace_back(part.substr(first, part.find_last_not_of(L" \t") - first + 1));
        if (split == text.npos) break;
        text.remove_prefix(split + 1);
    }
    return masks;
}

struct SelectionUpdates {
    std::vector<ChildPidl> ids;
    std::vector<PCUITEMID_CHILD> select;
    std::vector<PCUITEMID_CHILD> deselect;

    void Add(ChildPidl id, bool selected) {
        (selected ? select : deselect).push_back(id.get());
        ids.push_back(std::move(id));
    }

    HRESULT Apply(IFolderView2* view) {
        HRESULT result = S_OK;
        if (!deselect.empty()) result = view->SelectAndPositionItems(
            static_cast<UINT>(deselect.size()), deselect.data(), nullptr, SVSI_DESELECT);
        if (SUCCEEDED(result) && !select.empty()) result = view->SelectAndPositionItems(
            static_cast<UINT>(select.size()), select.data(), nullptr, SVSI_SELECT);
        return result;
    }
};

template<typename Decide>
HRESULT UpdateSelection(IFolderView2* view, Decide decide) {
    int count = 0;
    HRESULT result = view->ItemCount(SVGIO_ALLVIEW, &count);
    if (FAILED(result)) return result;
    SelectionUpdates updates;
    for (int i = 0; i < count; ++i) {
        PITEMID_CHILD raw = nullptr;
        const HRESULT read = view->Item(i, &raw);
        ChildPidl id(raw);
        if (FAILED(read) || !id || ILIsEmpty(id.get())) continue;
        DWORD state = 0;
        const HRESULT status = view->GetSelectionState(id.get(), &state);
        if (FAILED(status)) return status;
        const bool selected = (state & SVSI_SELECT) != 0;
        const bool wanted = decide(i, selected);
        if (wanted != selected) updates.Add(std::move(id), wanted);
    }
    return updates.Apply(view);
}

HRESULT SelectedItems(IFolderView2* view, ShellPtr<IShellItemArray>& items) {
    IShellItemArray* found = nullptr;
    const HRESULT result = view->GetSelection(FALSE, &found);
    items.reset(found);
    return result == HRESULT_FROM_WIN32(ERROR_NOT_FOUND) ? S_OK : result;
}

std::wstring MaskText(HWND dialog) {
    const auto edit = GetDlgItem(dialog, IDC_SELECTION_MASK);
    std::wstring text(static_cast<size_t>(GetWindowTextLengthW(edit)) + 1, L'\0');
    text.resize(GetWindowTextW(edit, text.data(), static_cast<int>(text.size())));
    return text;
}

struct MaskPrompt {
    bool select;
    std::wstring& mask;
};

INT_PTR CALLBACK MaskDialog(HWND dialog, UINT message, WPARAM wParam, LPARAM lParam) {
    auto* prompt = reinterpret_cast<MaskPrompt*>(GetWindowLongPtrW(dialog, DWLP_USER));
    if (message >= WM_CTLCOLORMSGBOX && message <= WM_CTLCOLORSTATIC)
        return reinterpret_cast<INT_PTR>(ThemeColorControl(reinterpret_cast<HDC>(wParam),
                                                          reinterpret_cast<HWND>(lParam), message));
    if (message == AppearanceChanged) {
        ThemeWindow(dialog);
        ThemeControls(dialog);
        return TRUE;
    }
    if (message == WM_INITDIALOG) {
        prompt = reinterpret_cast<MaskPrompt*>(lParam);
        SetWindowLongPtrW(dialog, DWLP_USER, reinterpret_cast<LONG_PTR>(prompt));
        LocalizeDialog(dialog);
        if (!prompt->select) SetWindowTextW(dialog, L10n(L"Deselect by pattern"));
        HWND edit = GetDlgItem(dialog, IDC_SELECTION_MASK);
        SendMessageW(edit, EM_SETLIMITTEXT, maxMaskLength, 0);
        SetWindowTextW(edit, prompt->mask.empty() ? L"*" : prompt->mask.c_str());
        ThemeWindow(dialog);
        ThemeControls(dialog);
        SetFocus(edit);
        SendMessageW(edit, EM_SETSEL, 0, -1);
        return FALSE;
    }
    if (message != WM_COMMAND || !prompt) return FALSE;
    if (LOWORD(wParam) == IDCANCEL) {
        EndDialog(dialog, IDCANCEL);
        return TRUE;
    }
    if (LOWORD(wParam) == IDC_SELECTION_MASK && HIWORD(wParam) == EN_CHANGE) {
        EnableWindow(GetDlgItem(dialog, IDOK), !SplitMasks(MaskText(dialog)).empty());
        return TRUE;
    }
    if (LOWORD(wParam) == IDOK) {
        auto text = MaskText(dialog);
        if (!SplitMasks(text).empty()) {
            prompt->mask = std::move(text);
            EndDialog(dialog, IDOK);
        }
        return TRUE;
    }
    return FALSE;
}

HRESULT PickSelectionFile(HWND owner, bool save, std::wstring& path) {
    wchar_t file[32768]{};
    OPENFILENAMEW picker{};
    picker.lStructSize = sizeof(picker);
    picker.hwndOwner = owner;
    std::wstring filters;
    for (const auto* part : {L10n(L"Selection lists (*.txt)"), L"*.txt", L10n(L"All files (*.*)"), L"*.*"}) {
        filters += part;
        filters.push_back(L'\0');
    }
    picker.lpstrFilter = filters.c_str();
    picker.lpstrFile = file;
    picker.nMaxFile = ARRAYSIZE(file);
    picker.lpstrDefExt = L"txt";
    picker.lpstrTitle = save ? L10n(L"Save selection") : L10n(L"Load selection");
    picker.Flags = OFN_EXPLORER | OFN_NOCHANGEDIR | OFN_PATHMUSTEXIST | OFN_HIDEREADONLY |
        (save ? OFN_OVERWRITEPROMPT : OFN_FILEMUSTEXIST);
    const BOOL chosen = save ? GetSaveFileNameW(&picker) : GetOpenFileNameW(&picker);
    if (!chosen) return CommDlgExtendedError() ? HRESULT_FROM_WIN32(ERROR_OPEN_FAILED) : S_FALSE;
    path = file;
    return S_OK;
}

std::wstring FilesystemPath(const std::wstring& path) {
    if (path.size() < MAX_PATH || path.rfind(L"\\\\?\\", 0) == 0) return path;
    if (path.rfind(L"\\\\", 0) == 0) return L"\\\\?\\UNC\\" + path.substr(2);
    return L"\\\\?\\" + path;
}

HRESULT WriteSelectionFile(const std::wstring& path, const std::vector<std::wstring>& names) {
    std::wstring text;
    for (const auto& name : names) {
        if (name.empty()) continue;
        if (name.find_first_of(L"\r\n") != name.npos || name.find(L'\0') != name.npos)
            return HRESULT_FROM_WIN32(ERROR_INVALID_NAME);
        if (text.size() + name.size() + 2 > maxSelectionBytes)
            return HRESULT_FROM_WIN32(ERROR_FILE_TOO_LARGE);
        text += name;
        text += L"\r\n";
    }
    std::string bytes(utf8Bom);
    if (!text.empty()) {
        const int length = static_cast<int>(text.size());
        const int byteCount = WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, text.data(),
                                                 length, nullptr, 0, nullptr, nullptr);
        if (!byteCount) return LastErrorResult();
        if (byteCount > static_cast<int>(maxSelectionBytes - utf8Bom.size()))
            return HRESULT_FROM_WIN32(ERROR_FILE_TOO_LARGE);
        bytes.resize(utf8Bom.size() + byteCount);
        if (!WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, text.data(), length,
                                 bytes.data() + utf8Bom.size(), byteCount, nullptr, nullptr))
            return LastErrorResult();
    }

    GUID id{};
    const HRESULT generated = CoCreateGuid(&id);
    if (FAILED(generated)) return generated;
    wchar_t suffix[40]{};
    StringFromGUID2(id, suffix, ARRAYSIZE(suffix));
    const auto temporary = FilesystemPath(path.substr(0, path.find_last_of(L"\\/") + 1) +
                                         L"~DvouPanel-" + suffix + L".tmp");
    HANDLE raw = CreateFileW(temporary.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_NEW,
                             FILE_ATTRIBUTE_NORMAL, nullptr);
    if (raw == INVALID_HANDLE_VALUE) return LastErrorResult();
    FileHandle file(raw);
    DWORD written = 0;
    const auto count = static_cast<DWORD>(bytes.size());
    HRESULT result = S_OK;
    if (!WriteFile(file.get(), bytes.data(), count, &written, nullptr)) result = LastErrorResult();
    else if (written != count) result = HRESULT_FROM_WIN32(ERROR_WRITE_FAULT);
    else if (!FlushFileBuffers(file.get())) result = LastErrorResult();
    file.reset();
    if (SUCCEEDED(result) && !MoveFileExW(temporary.c_str(), FilesystemPath(path).c_str(),
                                          MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH))
        result = LastErrorResult();
    if (FAILED(result)) DeleteFileW(temporary.c_str());
    return result;
}

HRESULT ReadSelectionFile(const std::wstring& path, std::vector<std::wstring>& names) {
    HANDLE raw = CreateFileW(FilesystemPath(path).c_str(), GENERIC_READ, FILE_SHARE_READ |
                            FILE_SHARE_DELETE, nullptr, OPEN_EXISTING, FILE_FLAG_SEQUENTIAL_SCAN, nullptr);
    if (raw == INVALID_HANDLE_VALUE) return LastErrorResult();
    FileHandle file(raw);
    LARGE_INTEGER size{};
    if (!GetFileSizeEx(file.get(), &size)) return LastErrorResult();
    if (size.QuadPart > maxSelectionBytes) return HRESULT_FROM_WIN32(ERROR_FILE_TOO_LARGE);
    std::string bytes(static_cast<size_t>(size.QuadPart), '\0');
    DWORD read = 0;
    if (!bytes.empty() && !ReadFile(file.get(), bytes.data(), static_cast<DWORD>(bytes.size()),
                                    &read, nullptr))
        return LastErrorResult();
    if (read != bytes.size()) return HRESULT_FROM_WIN32(ERROR_HANDLE_EOF);
    std::string_view encoded(bytes);
    if (encoded.substr(0, utf8Bom.size()) == utf8Bom) encoded.remove_prefix(utf8Bom.size());
    std::wstring text;
    if (!encoded.empty()) {
        const auto size = static_cast<int>(encoded.size());
        const int length = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, encoded.data(), size, nullptr, 0);
        if (!length) return LastErrorResult();
        text.resize(length);
        if (!MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, encoded.data(), size, text.data(), length))
            return LastErrorResult();
        if (text.find(L'\0') != text.npos) return HRESULT_FROM_WIN32(ERROR_INVALID_DATA);
    }
    std::vector<std::wstring> loaded;
    std::wstring_view lines(text);
    while (!lines.empty()) {
        const auto split = lines.find(L'\n');
        auto line = lines.substr(0, split);
        if (!line.empty() && line.back() == L'\r') line.remove_suffix(1);
        if (!line.empty()) loaded.emplace_back(line);
        if (split == lines.npos) break;
        lines.remove_prefix(split + 1);
    }
    names = std::move(loaded);
    return S_OK;
}
}

HRESULT ChangePanelSelection(IExplorerBrowser* browser, SelectionChange change, std::wstring_view pattern) {
    const auto masks = SplitMasks(pattern);
    if (masks.empty()) return E_INVALIDARG;
    const bool matchAll = std::find(masks.begin(), masks.end(), L"*") != masks.end();
    ShellPtr<IFolderView2> view;
    const HRESULT result = GetView(browser, view);
    if (FAILED(result)) return result;
    return UpdateSelection(view.get(), [&](int index, bool selected) {
        if (!matchAll) {
            const auto item = ShellItemAt(view.get(), index);
            if (!item) return selected;
            const auto name = ItemName(item.get());
            if (name.empty() || std::none_of(masks.begin(), masks.end(), [&](const std::wstring& mask) {
                    return PathMatchSpecW(name.c_str(), mask.c_str()) != FALSE;
                })) return selected;
        }
        return change == SelectionChange::Invert ? !selected : change == SelectionChange::Select;
    });
}

HRESULT SelectMatchingExtension(IExplorerBrowser* browser) {
    ShellPtr<IFolderView2> view;
    const HRESULT result = GetView(browser, view);
    if (FAILED(result)) return result;
    int focused = -1;
    ShellPtr<IShellItem> reference;
    if (SUCCEEDED(view->GetFocusedItem(&focused)) && focused >= 0)
        reference = ShellItemAt(view.get(), focused);
    if (!reference) {
        ShellPtr<IShellItemArray> items;
        const HRESULT selected = SelectedItems(view.get(), items);
        if (FAILED(selected)) return selected;
        IShellItem* first = nullptr;
        if (items) items->GetItemAt(0, &first);
        reference.reset(first);
    }
    if (!reference || !IsFile(reference.get())) return S_FALSE;
    const auto name = ItemName(reference.get());
    if (name.empty()) return S_FALSE;
    const auto extension = Extension(name);
    return UpdateSelection(view.get(), [&](int index, bool selected) {
        if (selected) return true;
        const auto item = ShellItemAt(view.get(), index);
        if (!item || !IsFile(item.get())) return false;
        const auto name = ItemName(item.get());
        return !name.empty() && SameText(extension, Extension(name));
    });
}

HRESULT CapturePanelSelection(IExplorerBrowser* browser, std::vector<std::wstring>& names) {
    ShellPtr<IFolderView2> view;
    HRESULT result = GetView(browser, view);
    if (FAILED(result)) return result;
    ShellPtr<IShellItemArray> items;
    result = SelectedItems(view.get(), items);
    if (FAILED(result)) return result;
    std::vector<std::wstring> captured;
    if (items) {
        DWORD count = 0;
        result = items->GetCount(&count);
        if (FAILED(result)) return result;
        captured.reserve(count);
        for (DWORD i = 0; i < count; ++i) {
            IShellItem* raw = nullptr;
            result = items->GetItemAt(i, &raw);
            if (FAILED(result)) return result;
            const ShellPtr<IShellItem> item(raw);
            auto name = ItemName(item.get());
            if (!name.empty()) captured.push_back(std::move(name));
        }
    }
    names = std::move(captured);
    return S_OK;
}

HRESULT RestorePanelSelection(IExplorerBrowser* browser, const std::vector<std::wstring>& names) {
    if (names.empty()) return ChangePanelSelection(browser, SelectionChange::Deselect);
    ShellPtr<IFolderView2> view;
    const HRESULT result = GetView(browser, view);
    if (FAILED(result)) return result;
    const std::unordered_set<std::wstring_view> wanted(names.begin(), names.end());
    return UpdateSelection(view.get(), [&](int index, bool selected) {
        const auto item = ShellItemAt(view.get(), index);
        return item ? wanted.find(ItemName(item.get())) != wanted.end() : selected;
    });
}

HRESULT PromptSelectionMask(HWND owner, bool select, std::wstring& mask) {
    MaskPrompt prompt{select, mask};
    const auto result = DialogBoxParamW(GetModuleHandleW(nullptr), MAKEINTRESOURCEW(IDD_SELECTION_MASK),
                                        owner, MaskDialog, reinterpret_cast<LPARAM>(&prompt));
    if (result == -1) return LastErrorResult();
    return result == IDOK ? S_OK : S_FALSE;
}

HRESULT SavePanelSelection(HWND owner, const std::vector<std::wstring>& names) {
    std::wstring path;
    const HRESULT result = PickSelectionFile(owner, true, path);
    return result == S_OK ? WriteSelectionFile(path, names) : result;
}

HRESULT LoadPanelSelection(HWND owner, std::vector<std::wstring>& names) {
    std::wstring path;
    const HRESULT result = PickSelectionFile(owner, false, path);
    return result == S_OK ? ReadSelectionFile(path, names) : result;
}
