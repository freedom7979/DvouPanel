#include "PanelClipboard.h"

#include <propkey.h>
#include <propvarutil.h>
#include <propsys.h>

#include <algorithm>
#include <cstring>
#include <memory>
#include <string>
#include <vector>

namespace {
struct Release {
    void operator()(IUnknown* object) const { object->Release(); }
};

struct FreeShellString {
    void operator()(wchar_t* value) const { CoTaskMemFree(value); }
};

struct FreeClipboardMemory {
    void operator()(HGLOBAL memory) const { GlobalFree(memory); }
};

template<class T> using ShellPtr = std::unique_ptr<T, Release>;
using ShellString = std::unique_ptr<wchar_t, FreeShellString>;

std::wstring DisplayName(IShellItem* item, SIGDN form) {
    PWSTR raw = nullptr;
    const HRESULT result = item->GetDisplayName(form, &raw);
    const ShellString text(raw);
    return SUCCEEDED(result) && text ? text.get() : L"";
}

std::wstring ItemText(IShellItem* item, bool withPath) {
    auto path = DisplayName(item, SIGDN_FILESYSPATH);
    if (!path.empty()) {
        if (withPath) return path;
        const auto end = path.find_last_not_of(L"\\/");
        if (end != path.npos) {
            const auto slash = path.find_last_of(L"\\/", end);
            const auto start = slash == path.npos ? 0 : slash + 1;
            return path.substr(start, end - start + 1);
        }
    }
    if (withPath) {
        path = DisplayName(item, SIGDN_DESKTOPABSOLUTEPARSING);
        if (!path.empty()) return path;
    }
    return DisplayName(item, SIGDN_NORMALDISPLAY);
}

std::vector<PROPERTYKEY> DetailColumns(IFolderView2* view) {
    IColumnManager* rawColumns = nullptr;
    const HRESULT result = view->QueryInterface(IID_PPV_ARGS(&rawColumns));
    const ShellPtr<IColumnManager> columns(rawColumns);
    UINT count = 0;
    if (SUCCEEDED(result) && SUCCEEDED(columns->GetColumnCount(CM_ENUM_VISIBLE, &count)) && count) {
        std::vector<PROPERTYKEY> keys(count);
        if (SUCCEEDED(columns->GetColumns(CM_ENUM_VISIBLE, keys.data(), count))) {
            keys.erase(std::remove_if(keys.begin(), keys.end(), [](const PROPERTYKEY& key) {
                return PKEY_ItemNameDisplay == key;
            }), keys.end());
            if (!keys.empty()) return keys;
        }
    }
    return {PKEY_Size, PKEY_ItemTypeText, PKEY_DateModified, PKEY_FileAttributes};
}

std::wstring FormatProperty(IShellItem2* item, const PROPERTYKEY& key) {
    PROPVARIANT value{};
    PWSTR raw = nullptr;
    if (SUCCEEDED(item->GetProperty(key, &value)) && value.vt != VT_EMPTY && value.vt != VT_NULL &&
        FAILED(PSFormatForDisplayAlloc(key, value, PDFF_DEFAULT, &raw))) {
        CoTaskMemFree(raw);
        raw = nullptr;
        PropVariantToStringAlloc(value, &raw);
    }
    const ShellString formatted(raw);
    PropVariantClear(&value);
    std::wstring result = formatted ? formatted.get() : L"";
    // Keep metadata containing tabs or line breaks in a single cell.
    std::replace_if(result.begin(), result.end(), [](wchar_t ch) {
        return ch == L'\t' || ch == L'\r' || ch == L'\n';
    }, L' ');
    return result;
}

void AppendDetails(std::wstring& row, IShellItem* item, const std::vector<PROPERTYKEY>& keys) {
    IShellItem2* rawItem = nullptr;
    const HRESULT result = item->QueryInterface(IID_PPV_ARGS(&rawItem));
    const ShellPtr<IShellItem2> details(rawItem);
    for (const auto& key : keys) {
        row += L'\t';
        if (SUCCEEDED(result)) row += FormatProperty(details.get(), key);
    }
}

HRESULT GetSelection(IFolderView2* view, IShellItemArray** items) {
    int count = 0;
    if (SUCCEEDED(view->ItemCount(SVGIO_SELECTION, &count)) && !count) return S_FALSE;
    const HRESULT inOrder = view->Items(SVGIO_SELECTION | SVGIO_FLAG_VIEWORDER, IID_PPV_ARGS(items));
    if (SUCCEEDED(inOrder) && *items) return S_OK;
    const HRESULT result = view->GetSelection(FALSE, items);
    return result == HRESULT_FROM_WIN32(ERROR_NOT_FOUND) ? S_FALSE : result;
}

HRESULT BuildSelectionText(IExplorerBrowser* browser, PanelClipboardFormat format, std::wstring& text) {
    if (!browser) return E_POINTER;
    IFolderView2* rawView = nullptr;
    HRESULT result = browser->GetCurrentView(IID_PPV_ARGS(&rawView));
    if (FAILED(result)) return result;
    const ShellPtr<IFolderView2> view(rawView);
    IShellItemArray* rawItems = nullptr;
    result = GetSelection(view.get(), &rawItems);
    const ShellPtr<IShellItemArray> items(rawItems);
    if (result != S_OK) return result;
    if (!items) return S_FALSE;
    DWORD count = 0;
    result = items->GetCount(&count);
    if (FAILED(result)) return result;
    if (!count) return S_FALSE;

    const bool paths = format == PanelClipboardFormat::Paths ||
                       format == PanelClipboardFormat::PathsAndDetails;
    const bool details = format == PanelClipboardFormat::Details ||
                         format == PanelClipboardFormat::PathsAndDetails;
    const auto columns = details ? DetailColumns(view.get()) : std::vector<PROPERTYKEY>{};
    for (DWORD i = 0; i < count; ++i) {
        IShellItem* rawItem = nullptr;
        result = items->GetItemAt(i, &rawItem);
        if (FAILED(result)) return result;
        const ShellPtr<IShellItem> item(rawItem);
        const auto name = ItemText(item.get(), paths);
        if (name.empty()) return HRESULT_FROM_WIN32(ERROR_NOT_FOUND);
        if (i) text += L"\r\n";
        text += name;
        if (details) AppendDetails(text, item.get(), columns);
    }
    return S_OK;
}

HRESULT ClipboardError() {
    const DWORD error = GetLastError();
    return error ? HRESULT_FROM_WIN32(error) : E_FAIL;
}

HRESULT WriteClipboardText(HWND owner, const std::wstring& text) {
    if (!owner) return E_INVALIDARG;
    const size_t bytes = (text.size() + 1) * sizeof(wchar_t);
    std::unique_ptr<void, FreeClipboardMemory> memory(GlobalAlloc(GMEM_MOVEABLE, bytes));
    if (!memory) return E_OUTOFMEMORY;
    void* buffer = GlobalLock(memory.get());
    if (!buffer) return ClipboardError();
    std::memcpy(buffer, text.c_str(), bytes);
    GlobalUnlock(memory.get());

    if (!OpenClipboard(owner)) return ClipboardError();
    HRESULT result = S_OK;
    if (!EmptyClipboard() || !SetClipboardData(CF_UNICODETEXT, memory.get())) {
        result = ClipboardError();
    } else {
        memory.release(); // Windows owns the memory after SetClipboardData succeeds.
    }
    CloseClipboard();
    return result;
}
}

HRESULT CopyPanelSelection(HWND owner, IExplorerBrowser* browser, PanelClipboardFormat format) {
    std::wstring text;
    const HRESULT result = BuildSelectionText(browser, format, text);
    return result == S_OK ? WriteClipboardText(owner, text) : result;
}
