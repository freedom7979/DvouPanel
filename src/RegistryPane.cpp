#include "RegistryPane.h"
#include "RegistryIcons.h"

#include "DialogAppearance.h"
#include "Localize.h"

#include <commctrl.h>
#include <commdlg.h>
#include <shlwapi.h>

#include <algorithm>
#include <cwchar>
#include <iterator>
#include <string_view>
#include <utility>

namespace {

HRESULT PickExportFile(HWND owner, std::wstring name, std::wstring& path) {
    constexpr std::wstring_view invalid = L"<>:\"/\\|?*";
    for (auto& character : name) {
        if (character < L' ' || invalid.find(character) != invalid.npos) character = L'_';
    }
    if (name.size() > 200) name.resize(200);
    while (!name.empty() && (name.back() == L' ' || name.back() == L'.')) name.pop_back();
    if (name.empty()) name = L10n(L"Registry export");
    if (name.size() < 4 || _wcsicmp(name.c_str() + name.size() - 4, L".reg") != 0) name += L".reg";

    wchar_t file[32768]{};
    std::copy(name.begin(), name.end(), file);
    std::wstring filter;
    for (const auto* part : {L10n(L"Registry files (*.reg)"), L"*.reg", L10n(L"All files (*.*)"), L"*.*"}) {
        filter += part;
        filter.push_back(L'\0');
    }
    OPENFILENAMEW picker{};
    picker.lStructSize = sizeof(picker);
    picker.hwndOwner = owner;
    picker.lpstrFilter = filter.c_str();
    picker.lpstrFile = file;
    picker.nMaxFile = ARRAYSIZE(file);
    picker.lpstrDefExt = L"reg";
    picker.lpstrTitle = L10n(L"Export registry selection");
    picker.Flags = OFN_EXPLORER | OFN_NOCHANGEDIR | OFN_PATHMUSTEXIST | OFN_HIDEREADONLY | OFN_OVERWRITEPROMPT;
    if (!GetSaveFileNameW(&picker))
        return CommDlgExtendedError() ? HRESULT_FROM_WIN32(ERROR_OPEN_FAILED) : S_FALSE;
    path = file;
    return S_OK;
}

constexpr int keyNameField = 101;
constexpr int valueTypeField = 102;
constexpr int dataField = 103;
constexpr DWORD valueTypes[]{REG_SZ, REG_EXPAND_SZ, REG_MULTI_SZ, REG_DWORD, REG_QWORD, REG_BINARY};

enum class EditAction { CreateKey, RenameKey, CreateValue, EditValue };

struct EditPrompt {
    EditAction action;
    PCWSTR title;
    std::wstring path;
    std::wstring name;
    DWORD type = REG_SZ;
    std::wstring data;

    bool IsValue() const {
        return action == EditAction::CreateValue || action == EditAction::EditValue;
    }
};

bool SameText(PCWSTR left, PCWSTR right) {
    return CompareStringOrdinal(left, -1, right, -1, TRUE) == CSTR_EQUAL;
}

PCWSTR EntryName(const Registry::Entry& entry) {
    return entry.name.empty() ? L10n(L"(Default)") : entry.name.c_str();
}

void ShowError(HWND owner, PCWSTR summary, HRESULT result) {
    std::wstring message(summary);
    wchar_t* buffer = nullptr;
    const DWORD code = HRESULT_FACILITY(result) == FACILITY_WIN32 ? HRESULT_CODE(result) : result;
    if (FormatMessageW(FORMAT_MESSAGE_ALLOCATE_BUFFER | FORMAT_MESSAGE_FROM_SYSTEM |
                       FORMAT_MESSAGE_IGNORE_INSERTS, nullptr, code, LocalizedSystemMessageLanguage(),
                       reinterpret_cast<PWSTR>(&buffer), 0, nullptr)) {
        message += L"\n\n";
        message += buffer;
    } else {
        wchar_t number[24]{};
        swprintf_s(number, L"\n\n0x%08lX", static_cast<unsigned long>(result));
        message += number;
    }
    if (buffer) LocalFree(buffer);
    MessageBoxW(owner, message.c_str(), L10n(L"Windows Registry"), MB_OK | MB_ICONWARNING);
}

std::wstring ControlText(HWND dialog, int id) {
    const HWND control = GetDlgItem(dialog, id);
    std::wstring text(GetWindowTextLengthW(control) + 1, L'\0');
    text.resize(GetWindowTextW(control, text.data(), static_cast<int>(text.size())));
    return text;
}

HRESULT CommitEdit(HWND dialog, EditPrompt& prompt) {
    prompt.name = ControlText(dialog, keyNameField);
    switch (prompt.action) {
    case EditAction::CreateKey: return Registry::CreateKey(prompt.path, prompt.name);
    case EditAction::RenameKey: return Registry::RenameKey(prompt.path, prompt.name);
    case EditAction::CreateValue: {
        const auto index = SendDlgItemMessageW(dialog, valueTypeField, CB_GETCURSEL, 0, 0);
        if (index < 0 || static_cast<size_t>(index) >= std::size(valueTypes)) return E_INVALIDARG;
        prompt.type = valueTypes[index];
        break;
    }
    case EditAction::EditValue:
        if (!SendDlgItemMessageW(dialog, dataField, EM_GETMODIFY, 0, 0)) return S_OK;
        break;
    }
    prompt.data = ControlText(dialog, dataField);
    return Registry::WriteValue(prompt.path, prompt.name, prompt.type, prompt.data,
                                prompt.action == EditAction::CreateValue);
}

INT_PTR CALLBACK EditDialog(HWND dialog, UINT message, WPARAM w, LPARAM l) {
    if (DialogAppearance::IsColorMessage(message)) return DialogAppearance::Colors(message, w, l);
    if (message == WM_INITDIALOG) {
        auto& prompt = *reinterpret_cast<EditPrompt*>(l);
        SetWindowLongPtrW(dialog, DWLP_USER, reinterpret_cast<LONG_PTR>(&prompt));
        SetDlgItemTextW(dialog, keyNameField, prompt.name.c_str());
        SendDlgItemMessageW(dialog, keyNameField, EM_SETLIMITTEXT, prompt.IsValue() ? 16383 : 255, 0);
        if (prompt.IsValue()) {
            for (const DWORD type : valueTypes) {
                SendDlgItemMessageW(dialog, valueTypeField, CB_ADDSTRING, 0,
                                    reinterpret_cast<LPARAM>(Registry::TypeLabel(type)));
            }
            const auto selected = std::find(std::begin(valueTypes), std::end(valueTypes), prompt.type);
            SendDlgItemMessageW(dialog, valueTypeField, CB_SETCURSEL, selected - std::begin(valueTypes), 0);
            SendDlgItemMessageW(dialog, dataField, EM_SETLIMITTEXT, 0, 0);
            SetDlgItemTextW(dialog, dataField, prompt.data.c_str());
        }
        const bool editValue = prompt.action == EditAction::EditValue;
        if (editValue) {
            SendDlgItemMessageW(dialog, keyNameField, EM_SETREADONLY, TRUE, 0);
            EnableWindow(GetDlgItem(dialog, valueTypeField), FALSE);
        }
        DialogAppearance::Apply(dialog);
        const int initial = editValue ? dataField : keyNameField;
        SetFocus(GetDlgItem(dialog, initial));
        SendDlgItemMessageW(dialog, initial, EM_SETSEL, 0, -1);
        return FALSE;
    }
    if (message == AppearanceChanged) {
        DialogAppearance::Apply(dialog);
        return TRUE;
    }
    if (message != WM_COMMAND) return FALSE;
    if (LOWORD(w) == IDCANCEL) {
        EndDialog(dialog, IDCANCEL);
        return TRUE;
    }
    if (LOWORD(w) != IDOK) return FALSE;
    auto& prompt = *reinterpret_cast<EditPrompt*>(GetWindowLongPtrW(dialog, DWLP_USER));
    const HRESULT result = CommitEdit(dialog, prompt);
    if (SUCCEEDED(result)) EndDialog(dialog, IDOK);
    else ShowError(dialog, L10n(L"Could not change the registry."), result);
    return TRUE;
}

// The standard Win32 dialog template encodes fields as words and requires each control on a DWORD boundary.
void AppendText(std::vector<WORD>& buffer, PCWSTR text) {
    buffer.insert(buffer.end(), text, text + std::wcslen(text) + 1);
}

void AppendDword(std::vector<WORD>& buffer, DWORD value) {
    buffer.push_back(LOWORD(value));
    buffer.push_back(HIWORD(value));
}

void AppendControl(std::vector<WORD>& buffer, DWORD style, WORD x, WORD y, WORD width, WORD height,
                   WORD id, WORD controlClass, PCWSTR text) {
    if (buffer.size() % 2) buffer.push_back(0);
    AppendDword(buffer, style | WS_VISIBLE | WS_CHILD);
    AppendDword(buffer, 0);
    buffer.insert(buffer.end(), {x, y, width, height, id, 0xffff, controlClass});
    AppendText(buffer, text);
    buffer.push_back(0);
}

bool ShowEdit(HWND owner, EditPrompt& prompt) {
    const bool value = prompt.IsValue();
    const WORD buttonY = value ? 142 : 51;
    std::vector<WORD> layout;
    AppendDword(layout, DS_SETFONT | DS_MODALFRAME | DS_CENTER | WS_POPUP | WS_CAPTION | WS_SYSMENU);
    AppendDword(layout, 0);
    layout.insert(layout.end(), {static_cast<WORD>(value ? 8 : 4), 0, 0, 310,
                                 static_cast<WORD>(buttonY + 25), 0, 0});
    AppendText(layout, prompt.title);
    layout.push_back(9);
    AppendText(layout, L"Segoe UI");
    constexpr WORD Static = 0x0082, Edit = 0x0081, Combo = 0x0085, Button = 0x0080;
    AppendControl(layout, SS_LEFT, 12, 10, 286, 12, 0xffff, Static,
                  value ? L10n(L"Value name (empty for the default value)") : L10n(L"Registry key name"));
    AppendControl(layout, WS_TABSTOP | WS_BORDER | ES_AUTOHSCROLL, 12, 24, 286, 15, keyNameField, Edit, L"");
    if (value) {
        AppendControl(layout, SS_LEFT, 12, 47, 42, 11, 0xffff, Static, L10n(L"Type"));
        AppendControl(layout, WS_TABSTOP | WS_VSCROLL | CBS_DROPDOWNLIST, 58, 44, 240, 90,
                      valueTypeField, Combo, L"");
        AppendControl(layout, SS_LEFT, 12, 64, 286, 11, 0xffff, Static, L10n(L"Data"));
        AppendControl(layout, WS_TABSTOP | WS_BORDER | WS_VSCROLL | ES_MULTILINE | ES_AUTOVSCROLL | ES_WANTRETURN,
                      12, 77, 286, 57, dataField, Edit, L"");
    }
    AppendControl(layout, WS_TABSTOP | BS_DEFPUSHBUTTON, 183, buttonY, 55, 16, IDOK, Button, L10n(L"OK"));
    AppendControl(layout, WS_TABSTOP | BS_PUSHBUTTON, 243, buttonY, 55, 16, IDCANCEL, Button, L10n(L"Cancel"));
    return DialogBoxIndirectParamW(GetModuleHandleW(nullptr), reinterpret_cast<DLGTEMPLATE*>(layout.data()),
                                   owner, EditDialog, reinterpret_cast<LPARAM>(&prompt)) == IDOK;
}

}

RegistryPane::~RegistryPane() { Close(); }

HRESULT RegistryPane::Create(HWND parent) {
    if (window_) return S_OK;
    window_ = CreateWindowExW(0, WC_LISTVIEWW, L"", WS_CHILD | WS_TABSTOP | WS_CLIPSIBLINGS |
                             LVS_REPORT | LVS_SINGLESEL | LVS_SHOWSELALWAYS | LVS_NOSORTHEADER,
                             0, 0, 0, 0, parent, nullptr, GetModuleHandleW(nullptr), nullptr);
    if (!window_) return HRESULT_FROM_WIN32(GetLastError());
    ListView_SetExtendedListViewStyle(window_, LVS_EX_FULLROWSELECT | LVS_EX_DOUBLEBUFFER | LVS_EX_LABELTIP);
    const PCWSTR labels[]{L10n(L"Name"), L10n(L"Type"), L10n(L"Data")};
    constexpr int widths[]{220, 112, 320};
    const UINT dpi = GetDpiForWindow(window_);
    SetDpi(dpi);
    for (int i = 0; i < static_cast<int>(std::size(labels)); ++i) {
        LVCOLUMNW column{};
        column.mask = LVCF_TEXT | LVCF_WIDTH;
        column.pszText = const_cast<PWSTR>(labels[i]);
        column.cx = MulDiv(widths[i], dpi ? dpi : 96, 96);
        ListView_InsertColumn(window_, i, &column);
    }
    ThemeControls(parent);
    return S_OK;
}

void RegistryPane::SetDpi(UINT dpi) {
    if (window_) RegistryIcons::Apply(window_, dpi);
}

void RegistryPane::Close() {
    if (IsWindow(window_)) DestroyWindow(window_);
    window_ = nullptr;
    entries_.clear();
    visible_.clear();
    path_.clear();
    filter_.clear();
}

HRESULT RegistryPane::Refresh(const std::wstring& path, const std::wstring& filter) {
    if (!window_ || !Registry::IsPath(path)) return E_INVALIDARG;
    const auto normal = Registry::Normalize(path);
    std::vector<Registry::Entry> entries;
    const HRESULT result = Registry::Enumerate(normal, entries);
    if (FAILED(result)) return result;

    std::wstring selected;
    bool selectedKey = false;
    const auto* previous = SameText(path_.c_str(), normal.c_str()) ? Selected() : nullptr;
    const bool preserveSelection = previous != nullptr;
    if (previous) {
        selected = previous->name;
        selectedKey = previous->key;
    }
    std::stable_sort(entries.begin(), entries.end(), [](const auto& left, const auto& right) {
        if (left.key != right.key) return left.key;
        return CompareStringOrdinal(left.name.c_str(), -1, right.name.c_str(), -1, TRUE) == CSTR_LESS_THAN;
    });
    path_ = normal;
    filter_ = filter;
    entries_ = std::move(entries);
    const auto rendered = Render();
    if (preserveSelection && SUCCEEDED(rendered)) Select(selected, selectedKey);
    return rendered;
}

HRESULT RegistryPane::SetFilter(const std::wstring& filter) {
    if (!window_ || path_.empty()) return E_UNEXPECTED;
    if (filter_ == filter) return S_OK;
    const auto* entry = Selected();
    const std::wstring name = entry ? entry->name : std::wstring{};
    const bool key = entry && entry->key;
    filter_ = filter;
    const auto result = Render();
    if (entry && SUCCEEDED(result)) Select(name, key);
    return result;
}

HRESULT RegistryPane::Render() {
    visible_.clear();
    const bool redraw = (GetWindowLongPtrW(window_, GWL_STYLE) & WS_VISIBLE) != 0;
    if (redraw) SendMessageW(window_, WM_SETREDRAW, FALSE, 0);
    ListView_DeleteAllItems(window_);
    const bool wildcard = filter_.find_first_of(L"*?") != std::wstring::npos;
    HRESULT result = S_OK;
    for (size_t i = 0; i < entries_.size(); ++i) {
        const auto& entry = entries_[i];
        const auto name = EntryName(entry);
        if (!filter_.empty()) {
            const bool match = wildcard ? PathMatchSpecW(name, filter_.c_str()) != FALSE :
                FindStringOrdinal(FIND_FROMSTART, name, -1, filter_.c_str(), -1, TRUE) >= 0;
            if (!match) continue;
        }
        LVITEMW item{};
        item.mask = LVIF_TEXT | LVIF_IMAGE;
        item.iItem = static_cast<int>(visible_.size());
        item.pszText = const_cast<PWSTR>(name);
        item.iImage = RegistryIcons::Index(entry.key, entry.type);
        const int row = ListView_InsertItem(window_, &item);
        if (row < 0) {
            result = E_OUTOFMEMORY;
            break;
        }
        visible_.push_back(i);
        auto type = const_cast<PWSTR>(entry.key ? L10n(L"Registry key") : Registry::TypeLabel(entry.type));
        ListView_SetItemText(window_, row, 1, type);
        if (!entry.key) {
            std::wstring data = entry.data.substr(0, 512);
            for (auto& ch : data) if (ch == L'\r' || ch == L'\n' || ch == L'\t') ch = L' ';
            if (data.size() < entry.data.size()) data += L"…";
            ListView_SetItemText(window_, row, 2, data.data());
        }
    }
    if (redraw) {
        SendMessageW(window_, WM_SETREDRAW, TRUE, 0);
        InvalidateRect(window_, nullptr, TRUE);
    }
    return result;
}

const Registry::Entry* RegistryPane::Selected() const {
    if (!window_) return nullptr;
    const int row = ListView_GetNextItem(window_, -1, LVNI_SELECTED);
    return row >= 0 && static_cast<size_t>(row) < visible_.size() ? &entries_[visible_[row]] : nullptr;
}

std::wstring RegistryPane::SelectedKey() const {
    const auto* entry = Selected();
    return entry && entry->key ? Registry::Child(path_, entry->name) : std::wstring{};
}

bool RegistryPane::Select(const std::wstring& name, bool key) {
    if (!window_) return false;
    for (int row = 0; row < static_cast<int>(visible_.size()); ++row) {
        const auto& entry = entries_[visible_[row]];
        if (entry.key != key || !SameText(entry.name.c_str(), name.c_str())) continue;
        ListView_SetItemState(window_, row, LVIS_SELECTED | LVIS_FOCUSED, LVIS_SELECTED | LVIS_FOCUSED);
        ListView_SetSelectionMark(window_, row);
        ListView_EnsureVisible(window_, row, FALSE);
        return true;
    }
    return false;
}

bool RegistryPane::HasSelection() const { return Selected() != nullptr; }
bool RegistryPane::CanExport() const { return HasSelection(); }

HRESULT RegistryPane::ExportSelection(HWND owner) const {
    const auto* entry = Selected();
    if (!entry) return S_FALSE;
    const auto source = entry->key ? Registry::Child(path_, entry->name) : path_;
    const std::wstring name = entry->name;
    const std::optional<std::wstring_view> value = entry->key ? std::nullopt :
        std::optional<std::wstring_view>(name);
    if (source.empty()) return HRESULT_FROM_WIN32(ERROR_INVALID_NAME);

    std::wstring destination;
    const HRESULT selected = PickExportFile(owner, name.empty() ? Registry::Label(source) : name, destination);
    return selected == S_OK ? Registry::Export(source, value, destination) : selected;
}
bool RegistryPane::CanCreate() const { return !path_.empty() && path_ != Registry::Root; }

bool RegistryPane::CanRename() const {
    const auto* entry = Selected();
    return CanCreate() && entry && entry->key;
}

bool RegistryPane::CanDelete() const { return CanCreate() && HasSelection(); }

bool RegistryPane::CanEdit() const {
    const auto* entry = Selected();
    return CanCreate() && entry && !entry->key && Registry::EditableType(entry->type);
}

void RegistryPane::Reload(HWND owner, const std::wstring* name, bool key) {
    const HRESULT result = Refresh(path_, filter_);
    if (FAILED(result)) ShowError(owner, L10n(L"Could not refresh the registry view."), result);
    else if (name) Select(*name, key);
}

bool RegistryPane::NewKey(HWND owner) {
    if (!CanCreate()) return false;
    EditPrompt prompt{EditAction::CreateKey, L10n(L"New registry key"), path_, {}, REG_SZ, {}};
    if (!ShowEdit(owner, prompt)) return false;
    Reload(owner, &prompt.name, true);
    return true;
}

bool RegistryPane::RenameKey(HWND owner) {
    if (!CanRename()) return false;
    EditPrompt prompt{EditAction::RenameKey, L10n(L"Rename registry key"), SelectedKey(),
                      Selected()->name, REG_SZ, {}};
    if (!ShowEdit(owner, prompt)) return false;
    Reload(owner, &prompt.name, true);
    return true;
}

bool RegistryPane::DeleteItem(HWND owner) {
    const auto* entry = Selected();
    if (!CanCreate() || !entry) return false;
    const bool key = entry->key;
    const auto name = entry->name;
    const auto path = key ? SelectedKey() : path_;
    std::wstring question = key ? L10n(L"Permanently delete this registry key and all of its contents?") :
                                  L10n(L"Permanently delete this registry value?");
    question += L"\n\n";
    question += path;
    if (!key) {
        question += L"\n";
        question += EntryName(*entry);
    }
    if (MessageBoxW(owner, question.c_str(), L10n(L"Windows Registry"),
                    MB_YESNO | MB_ICONWARNING | MB_DEFBUTTON2) != IDYES) return false;
    const HRESULT result = key ? Registry::DeleteKey(path) : Registry::DeleteValue(path, name);
    if (FAILED(result)) {
        ShowError(owner, L10n(L"Could not delete the registry item."), result);
        return false;
    }
    Reload(owner, nullptr, key);
    return true;
}

bool RegistryPane::NewValue(HWND owner) {
    if (!CanCreate()) return false;
    EditPrompt prompt{EditAction::CreateValue, L10n(L"New registry value"), path_, {}, REG_SZ, {}};
    if (!ShowEdit(owner, prompt)) return false;
    Reload(owner, &prompt.name, false);
    return true;
}

bool RegistryPane::EditValue(HWND owner) {
    if (!CanEdit()) return false;
    EditPrompt prompt{EditAction::EditValue, L10n(L"Edit registry value"), path_, Selected()->name, REG_SZ, {}};
    const HRESULT result = Registry::ReadValue(prompt.path, prompt.name, prompt.type, prompt.data);
    if (FAILED(result) || !Registry::EditableType(prompt.type)) {
        ShowError(owner, L10n(L"Could not read the registry value."), FAILED(result) ? result : E_NOTIMPL);
        return false;
    }
    if (!ShowEdit(owner, prompt)) return false;
    Reload(owner, &prompt.name, false);
    return true;
}
