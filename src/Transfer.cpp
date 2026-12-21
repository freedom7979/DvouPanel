#include "Transfer.h"
#include "Localize.h"

#include <commctrl.h>
#include <shellapi.h>
#include <sherrors.h>
#include <string>

namespace {
template<class T>
class ComPtr {
public:
    ComPtr() = default;
    ComPtr(const ComPtr&) = delete;
    ComPtr& operator=(const ComPtr&) = delete;
    ~ComPtr() { if (pointer_) pointer_->Release(); }

    T* operator->() const { return pointer_; }
    T* Get() const { return pointer_; }
    T** GetAddressOf() { return &pointer_; }

private:
    T* pointer_ = nullptr;
};

HRESULT GetViewFolder(IFolderView* view, IShellItem** folder)
{
    ComPtr<IShellItemArray> currentFolder;
    HRESULT hr = view->GetFolder(IID_PPV_ARGS(currentFolder.GetAddressOf()));
    if (FAILED(hr))
        return hr;
    return currentFolder->GetItemAt(0, folder);
}

std::wstring LocationName(IShellItem* item) {
    PWSTR name = nullptr;
    if (FAILED(item->GetDisplayName(SIGDN_FILESYSPATH, &name)))
        item->GetDisplayName(SIGDN_DESKTOPABSOLUTEPARSING, &name);
    std::wstring display = name ? name : L10n(L"Windows folder");
    CoTaskMemFree(name);
    return display;
}

HRESULT ConfirmTransfer(HWND owner, IShellItem* source, IShellItem* destination,
                        IShellItemArray* items, bool move) {
    DWORD count = 0;
    const HRESULT result = items->GetCount(&count);
    if (FAILED(result)) return result;
    if (!count) return S_FALSE;
    const auto detail = L10n(L"From\n") + LocationName(source) + L10n(L"\n\nTo\n") +
                        LocationName(destination) + L10n(L"\n\nItems: ") + std::to_wstring(count);
    const TASKDIALOG_BUTTON buttons[]{{IDOK, L10n(L"OK")}, {IDCANCEL, L10n(L"Cancel")}};
    TASKDIALOGCONFIG dialog{};
    dialog.cbSize = sizeof(dialog);
    dialog.hwndParent = owner;
    dialog.dwFlags = TDF_ALLOW_DIALOG_CANCELLATION | TDF_POSITION_RELATIVE_TO_WINDOW;
    dialog.pszWindowTitle = move ? L10n(L"Move") : L10n(L"Copy");
    dialog.pszMainInstruction = move ? L10n(L"Move the selected items?") : L10n(L"Copy the selected items?");
    dialog.pszContent = detail.c_str();
    dialog.cButtons = ARRAYSIZE(buttons);
    dialog.pButtons = buttons;
    dialog.nDefaultButton = IDOK;
    int button = IDCANCEL;
    const HRESULT opened = TaskDialogIndirect(&dialog, &button, nullptr, nullptr);
    if (FAILED(opened)) return opened;
    return button == IDOK ? S_OK : HRESULT_FROM_WIN32(ERROR_CANCELLED);
}
}

HRESULT TransferSelection(HWND owner, IExplorerBrowser* source,
                          IExplorerBrowser* destination, bool move)
{
    if (!source || !destination)
        return E_POINTER;

    ComPtr<IFolderView2> sourceView;
    HRESULT hr = source->GetCurrentView(IID_PPV_ARGS(sourceView.GetAddressOf()));
    if (FAILED(hr))
        return hr;

    ComPtr<IShellItemArray> selected;
    hr = sourceView->GetSelection(FALSE, selected.GetAddressOf());
    if (hr == HRESULT_FROM_WIN32(ERROR_NOT_FOUND))
        return S_FALSE;
    if (hr != S_OK)
        return hr;

    ComPtr<IFolderView> destinationView;
    hr = destination->GetCurrentView(IID_PPV_ARGS(destinationView.GetAddressOf()));
    if (FAILED(hr))
        return hr;

    ComPtr<IShellItem> target;
    hr = GetViewFolder(destinationView.Get(), target.GetAddressOf());
    if (FAILED(hr))
        return hr;

    constexpr SFGAOF required = SFGAO_FILESYSTEM | SFGAO_FOLDER;
    SFGAOF attributes = 0;
    hr = target->GetAttributes(required, &attributes);
    if (FAILED(hr))
        return hr;
    if ((attributes & required) != required)
        return HRESULT_FROM_WIN32(ERROR_DIRECTORY);

    ComPtr<IShellItem> sourceFolder;
    hr = GetViewFolder(sourceView.Get(), sourceFolder.GetAddressOf());
    if (FAILED(hr))
        return hr;
    int order = 0;
    if (SUCCEEDED(sourceFolder->Compare(target.Get(), SICHINT_CANONICAL, &order)) && order == 0)
        return COPYENGINE_E_SAME_FILE;

    hr = ConfirmTransfer(owner, sourceFolder.Get(), target.Get(), selected.Get(), move);
    if (hr != S_OK) return hr;

    ComPtr<IFileOperation> operation;
    hr = CoCreateInstance(CLSID_FileOperation, nullptr, CLSCTX_ALL,
                          IID_PPV_ARGS(operation.GetAddressOf()));
    if (FAILED(hr))
        return hr;

    hr = operation->SetOwnerWindow(owner);
    if (FAILED(hr))
        return hr;

    hr = operation->SetOperationFlags(FOFX_ADDUNDORECORD | FOF_NOCONFIRMMKDIR);
    if (FAILED(hr))
        return hr;

    hr = move ? operation->MoveItems(selected.Get(), target.Get())
              : operation->CopyItems(selected.Get(), target.Get());
    if (FAILED(hr))
        return hr;

    const HRESULT performed = operation->PerformOperations();
    BOOL aborted = FALSE;
    hr = operation->GetAnyOperationsAborted(&aborted);
    if (performed == E_ABORT || performed == COPYENGINE_E_USER_CANCELLED ||
        performed == COPYENGINE_E_CANCELLED)
        return HRESULT_FROM_WIN32(ERROR_CANCELLED);
    if (FAILED(performed))
        return performed;
    if (FAILED(hr))
        return hr;
    return aborted ? HRESULT_FROM_WIN32(ERROR_CANCELLED) : S_OK;
}
