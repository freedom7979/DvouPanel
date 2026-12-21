#include "ViewEditor.h"
#include "DialogAppearance.h"
#include "Localize.h"
#include "resource.h"

#include <algorithm>
#include <utility>

namespace {
struct Editor {
    std::vector<FolderViewRule> draft;
    const std::wstring& currentFolder;
    FolderViewStyle currentStyle;
    bool fillingFields = false;
    bool changedFields = false;
};

int FindRuleIndex(const Editor& editor, const std::wstring& folder) {
    const auto& rules = editor.draft;
    const auto match = std::find_if(rules.begin(), rules.end(), [&](const FolderViewRule& rule) {
        return SameFolderViewPath(rule.folder, folder);
    });
    return match == rules.end() ? -1 : static_cast<int>(match - rules.begin());
}

int SelectedRule(HWND dialog) {
    HWND list = GetDlgItem(dialog, IDC_VIEW_LIST);
    int item = static_cast<int>(SendMessageW(list, LB_GETCURSEL, 0, 0));
    if (item == LB_ERR) return -1;
    return static_cast<int>(SendMessageW(list, LB_GETITEMDATA, item, 0));
}

void SetFields(HWND dialog, Editor& editor, const std::wstring& folder, FolderViewStyle style) {
    editor.fillingFields = true;
    SetDlgItemTextW(dialog, IDC_VIEW_PATH, folder.c_str());
    SendDlgItemMessageW(dialog, IDC_VIEW_STYLE, CB_SETCURSEL, static_cast<int>(style), 0);
    editor.fillingFields = false;
    editor.changedFields = false;
    EnableWindow(GetDlgItem(dialog, IDC_VIEW_SAVE), !folder.empty());
}

void SelectRule(HWND dialog, Editor& editor, int selected,
                const std::wstring& otherFolder, FolderViewStyle otherStyle) {
    HWND list = GetDlgItem(dialog, IDC_VIEW_LIST);
    int listRow = -1;
    auto count = SendMessageW(list, LB_GETCOUNT, 0, 0);
    for (int i = 0; selected >= 0 && i < count; ++i) {
        if (SendMessageW(list, LB_GETITEMDATA, i, 0) == selected) {
            listRow = i;
            break;
        }
    }
    SendMessageW(list, LB_SETCURSEL, listRow, 0);
    EnableWindow(GetDlgItem(dialog, IDC_VIEW_REMOVE), listRow >= 0);
    if (listRow < 0) {
        SetFields(dialog, editor, otherFolder, otherStyle);
    } else {
        const auto& rule = editor.draft[selected];
        SetFields(dialog, editor, rule.folder, rule.style);
    }
}

void RenderRules(HWND dialog, Editor& editor, int selected) {
    HWND list = GetDlgItem(dialog, IDC_VIEW_LIST);
    SendMessageW(list, WM_SETREDRAW, FALSE, 0);
    SendMessageW(list, LB_RESETCONTENT, 0, 0);
    HDC dc = GetDC(list);
    auto font = reinterpret_cast<HFONT>(SendMessageW(list, WM_GETFONT, 0, 0));
    HGDIOBJ oldFont = dc && font ? SelectObject(dc, font) : nullptr;
    LONG maxWidth = 0;
    for (size_t i = 0; i < editor.draft.size(); ++i) {
        const auto& rule = editor.draft[i];
        auto display = std::wstring(FolderViewLabel(rule.style)) + L"    " + rule.folder;
        const LRESULT item = SendMessageW(list, LB_ADDSTRING, 0, reinterpret_cast<LPARAM>(display.c_str()));
        if (item >= 0) SendMessageW(list, LB_SETITEMDATA, item, i);
        SIZE width{};
        if (dc && GetTextExtentPoint32W(dc, display.c_str(), static_cast<int>(display.size()), &width))
            maxWidth = std::max(maxWidth, width.cx);
    }
    if (oldFont) SelectObject(dc, oldFont);
    if (dc) ReleaseDC(list, dc);
    SendMessageW(list, LB_SETHORIZONTALEXTENT, maxWidth + 12L, 0);
    SelectRule(dialog, editor, selected, L"", FolderViewStyle::Details);
    SendMessageW(list, WM_SETREDRAW, TRUE, 0);
    InvalidateRect(list, nullptr, TRUE);
}

std::wstring ReadFolder(HWND dialog) {
    HWND field = GetDlgItem(dialog, IDC_VIEW_PATH);
    std::wstring text(GetWindowTextLengthW(field) + 1, L'\0');
    const int used = GetWindowTextW(field, text.data(), static_cast<int>(text.size()));
    text.resize(used);
    const auto first = text.find_first_not_of(L" \t\r\n");
    if (first == text.npos) return {};
    text = text.substr(first, text.find_last_not_of(L" \t\r\n") - first + 1);
    if (text.size() >= 2 && text.front() == L'"' && text.back() == L'"')
        text = text.substr(1, text.size() - 2);
    return text;
}

bool IsFolderPath(const std::wstring& folder, const std::wstring& currentFolder) {
    if (folder.empty() || folder.find_first_of(L"\"\r\n") != folder.npos) return false;
    if (!currentFolder.empty() && SameFolderViewPath(folder, currentFolder)) return true;
    const bool drive = folder.size() >= 3 &&
        ((folder[0] >= L'A' && folder[0] <= L'Z') || (folder[0] >= L'a' && folder[0] <= L'z')) &&
        folder[1] == L':' && (folder[2] == L'\\' || folder[2] == L'/');
    return drive || folder.rfind(L"\\\\", 0) == 0 || folder.rfind(L"::{", 0) == 0 ||
        folder.rfind(L"shell:", 0) == 0;
}

bool SaveRule(HWND dialog, Editor& editor) {
    const auto folder = ReadFolder(dialog);
    auto value = SendDlgItemMessageW(dialog, IDC_VIEW_STYLE, CB_GETCURSEL, 0, 0);
    if (!IsFolderPath(folder, editor.currentFolder) || value == CB_ERR) {
        MessageBoxW(dialog, L10n(L"Enter a full folder path and select a view."),
                    L10n(L"Folder views"), MB_OK | MB_ICONWARNING);
        SetFocus(GetDlgItem(dialog, IDC_VIEW_PATH));
        return false;
    }
    const int existing = FindRuleIndex(editor, folder);
    if (existing < 0 && editor.draft.size() >= MaximumFolderViews) {
        MessageBoxW(dialog, L10n(L"The list is full. Remove one of the saved folders first."),
                    L10n(L"Folder views"), MB_OK | MB_ICONWARNING);
        return false;
    }
    RememberFolderView(editor.draft, folder, static_cast<FolderViewStyle>(value));
    RenderRules(dialog, editor, FindRuleIndex(editor, folder));
    return true;
}

void SelectCurrentFolder(HWND dialog, Editor& editor) {
    SelectRule(dialog, editor, FindRuleIndex(editor, editor.currentFolder),
               editor.currentFolder, editor.currentStyle);
}

INT_PTR CALLBACK Dialog(HWND dialog, UINT msg, WPARAM w, LPARAM l) {
    if (msg == WM_INITDIALOG) {
        LocalizeDialog(dialog);
        auto& editor = *reinterpret_cast<Editor*>(l);
        SetWindowLongPtrW(dialog, DWLP_USER, reinterpret_cast<LONG_PTR>(&editor));
        SendDlgItemMessageW(dialog, IDC_VIEW_PATH, EM_SETLIMITTEXT, 32767, 0);
        for (int i = static_cast<int>(FolderViewStyle::ExtraLarge);
             i <= static_cast<int>(FolderViewStyle::Content); ++i) {
            const auto label = FolderViewLabel(static_cast<FolderViewStyle>(i));
            SendDlgItemMessageW(dialog, IDC_VIEW_STYLE, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(label));
        }
        RenderRules(dialog, editor, -1);
        SelectCurrentFolder(dialog, editor);
        EnableWindow(GetDlgItem(dialog, IDC_VIEW_CURRENT), !editor.currentFolder.empty());
        DialogAppearance::Apply(dialog);
        return TRUE;
    }
    if (DialogAppearance::IsColorMessage(msg)) return DialogAppearance::Colors(msg, w, l);
    if (msg == AppearanceChanged) {
        DialogAppearance::Apply(dialog);
        return TRUE;
    }
    if (msg != WM_COMMAND) return FALSE;
    auto* context = reinterpret_cast<Editor*>(GetWindowLongPtrW(dialog, DWLP_USER));
    if (!context) return FALSE;
    auto& editor = *context;
    switch (LOWORD(w)) {
    case IDC_VIEW_LIST:
        if (HIWORD(w) == LBN_SELCHANGE)
            SelectRule(dialog, editor, SelectedRule(dialog), L"", FolderViewStyle::Details);
        return TRUE;
    case IDC_VIEW_PATH:
        if (HIWORD(w) == EN_CHANGE && !editor.fillingFields) {
            editor.changedFields = true;
            EnableWindow(GetDlgItem(dialog, IDC_VIEW_SAVE), GetWindowTextLengthW(
                             GetDlgItem(dialog, IDC_VIEW_PATH)) > 0);
        }
        return TRUE;
    case IDC_VIEW_STYLE:
        if (HIWORD(w) == CBN_SELCHANGE && !editor.fillingFields) editor.changedFields = true;
        return TRUE;
    case IDC_VIEW_CURRENT:
        SelectCurrentFolder(dialog, editor);
        return TRUE;
    case IDC_VIEW_SAVE:
        SaveRule(dialog, editor);
        return TRUE;
    case IDC_VIEW_REMOVE: {
        const int selected = SelectedRule(dialog);
        if (selected < 0) return TRUE;
        editor.draft.erase(editor.draft.begin() + selected);
        const int last = static_cast<int>(editor.draft.size()) - 1;
        RenderRules(dialog, editor, std::min(selected, last));
        return TRUE;
    }
    case IDOK:
        if (!editor.changedFields || SaveRule(dialog, editor)) EndDialog(dialog, IDOK);
        return TRUE;
    case IDCANCEL:
        EndDialog(dialog, IDCANCEL);
        return TRUE;
    default:
        return FALSE;
    }
}
}

bool EditFolderViews(HWND owner, std::vector<FolderViewRule>& rules,
                     const std::wstring& currentFolder, FolderViewStyle currentStyle) {
    Editor editor{rules, currentFolder, currentStyle};
    if (DialogBoxParamW(GetModuleHandleW(nullptr), MAKEINTRESOURCEW(IDD_VIEW_EDITOR), owner,
                        Dialog, reinterpret_cast<LPARAM>(&editor)) != IDOK) return false;
    rules = std::move(editor.draft);
    return true;
}
