#include "Transfer.h"
#include "Localize.h"

#include <commctrl.h>
#include <shellapi.h>
#include <sherrors.h>
#include <shlobj.h>
#include <algorithm>
#include <list>
#include <mutex>
#include <new>
#include <string>
#include <system_error>
#include <thread>
#include <utility>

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

struct FreePidl {
    void operator()(ITEMIDLIST_ABSOLUTE* value) const { CoTaskMemFree(value); }
};
using Pidl = std::unique_ptr<ITEMIDLIST_ABSOLUTE, FreePidl>;

struct Job {
    UINT_PTR id = 0;
    HWND notify = nullptr;
    UINT notification = 0;
    bool move = false;
    bool keepNewer = false;
    HRESULT result = S_OK;
    std::wstring source, destination;
    std::vector<Pidl> items;
    Pidl target;
};

HRESULT SaveId(IShellItem* item, Pidl& id) {
    PIDLIST_ABSOLUTE raw = nullptr;
    const HRESULT result = SHGetIDListFromObject(item, &raw);
    id.reset(raw);
    return SUCCEEDED(result) && !id ? E_UNEXPECTED : result;
}

HRESULT ConfirmTransfer(HWND owner, Job& job, DWORD count) {
    const auto detail = L10n(L"From\n") + job.source + L10n(L"\n\nTo\n") +
                        job.destination + L10n(L"\n\nItems: ") + std::to_wstring(count);
    const TASKDIALOG_BUTTON buttons[]{{IDOK, L10n(L"OK")}, {IDCANCEL, L10n(L"Cancel")}};
    TASKDIALOGCONFIG dialog{};
    dialog.cbSize = sizeof(dialog);
    dialog.hwndParent = owner;
    dialog.dwFlags = TDF_ALLOW_DIALOG_CANCELLATION | TDF_POSITION_RELATIVE_TO_WINDOW;
    dialog.pszWindowTitle = job.move ? L10n(L"Move") : L10n(L"Copy");
    dialog.pszMainInstruction = job.move ? L10n(L"Move the selected items?") : L10n(L"Copy the selected items?");
    dialog.pszContent = detail.c_str();
    if (!job.move) dialog.pszVerificationText = L10n(L"Overwrite older files only");
    dialog.cButtons = ARRAYSIZE(buttons);
    dialog.pButtons = buttons;
    dialog.nDefaultButton = IDOK;
    int button = IDCANCEL;
    BOOL keepNewer = FALSE;
    const HRESULT opened = TaskDialogIndirect(&dialog, &button, nullptr, &keepNewer);
    if (FAILED(opened)) return opened;
    if (button != IDOK) return HRESULT_FROM_WIN32(ERROR_CANCELLED);
    job.keepNewer = !job.move && keepNewer;
    return S_OK;
}

HRESULT CaptureTransfer(HWND owner, IExplorerBrowser* source,
                        IExplorerBrowser* destination, Job& job)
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
    DWORD count = 0;
    hr = selected->GetCount(&count);
    if (FAILED(hr)) return hr;
    if (!count) return S_FALSE;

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

    job.source = LocationName(sourceFolder.Get());
    job.destination = LocationName(target.Get());
    hr = ConfirmTransfer(owner, job, count);
    if (hr != S_OK) return hr;

    hr = SaveId(target.Get(), job.target);
    if (FAILED(hr)) return hr;
    job.items.reserve(count);
    for (DWORD i = 0; i < count; ++i) {
        ComPtr<IShellItem> item;
        hr = selected->GetItemAt(i, item.GetAddressOf());
        if (FAILED(hr)) return hr;
        Pidl id;
        hr = SaveId(item.Get(), id);
        if (FAILED(hr)) return hr;
        job.items.push_back(std::move(id));
    }
    return S_OK;
}

HRESULT PerformTransfer(HWND workerWindow, const Job& job)
{
    // Rehydrate Shell items on the worker STA, including items in virtual folders.
    // None of the UI apartment's COM interfaces are needed once a job is queued.
    std::vector<PCIDLIST_ABSOLUTE> ids;
    ids.reserve(job.items.size());
    for (const auto& item : job.items) ids.push_back(item.get());
    ComPtr<IShellItemArray> selected;
    HRESULT hr = SHCreateShellItemArrayFromIDLists(static_cast<UINT>(ids.size()), ids.data(),
                                                    selected.GetAddressOf());
    if (FAILED(hr)) return hr;
    ComPtr<IShellItem> target;
    hr = SHCreateItemFromIDList(job.target.get(), IID_PPV_ARGS(target.GetAddressOf()));
    if (FAILED(hr)) return hr;

    ComPtr<IFileOperation> operation;
    hr = CoCreateInstance(CLSID_FileOperation, nullptr, CLSCTX_ALL,
                          IID_PPV_ARGS(operation.GetAddressOf()));
    if (FAILED(hr))
        return hr;

    if (workerWindow) {
        hr = operation->SetOwnerWindow(workerWindow);
        if (FAILED(hr)) return hr;
    }

    DWORD flags = FOFX_ADDUNDORECORD | FOF_NOCONFIRMMKDIR;
    if (job.keepNewer) flags |= FOFX_KEEPNEWERFILE;
    hr = operation->SetOperationFlags(flags);
    if (FAILED(hr))
        return hr;

    hr = job.move ? operation->MoveItems(selected.Get(), target.Get())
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

void Notify(HWND owner, UINT notification) {
    if (owner && notification) PostMessageW(owner, notification, 0, 0);
}
}

class TransferQueue::State {
public:
    ~State() {
        if (!wake_) return;
        {
            const std::lock_guard lock(mutex_);
            stopping_ = true;
            waiting_.clear();
        }
        SetEvent(wake_);
        if (worker_.joinable()) worker_.join();
        CloseHandle(wake_);
    }

    HRESULT Push(Job job, bool& queuedBehindAnother) {
        const auto owner = job.notify;
        const auto notification = job.notification;
        {
            const std::lock_guard lock(mutex_);
            if (!wake_) {
                wake_ = CreateEventW(nullptr, FALSE, FALSE, nullptr);
                if (!wake_) return HRESULT_FROM_WIN32(GetLastError());
            }
            const bool anotherTransferPending = !active_.empty() || !waiting_.empty();
            job.id = ++lastId_;
            waiting_.push_back(std::move(job));
            if (!worker_.joinable()) {
                try { worker_ = std::thread(&State::Run, this); }
                catch (const std::system_error&) {
                    waiting_.pop_back();
                    return HRESULT_FROM_WIN32(ERROR_MAX_THRDS_REACHED);
                } catch (const std::bad_alloc&) {
                    waiting_.pop_back();
                    return E_OUTOFMEMORY;
                }
            }
            queuedBehindAnother = anotherTransferPending;
        }
        SetEvent(wake_);
        Notify(owner, notification);
        return S_OK;
    }

    size_t Pending() const {
        const std::lock_guard lock(mutex_);
        return active_.size() + waiting_.size();
    }

    std::vector<TransferJobInfo> Jobs() const {
        const std::lock_guard lock(mutex_);
        std::vector<TransferJobInfo> jobs;
        jobs.reserve(active_.size() + waiting_.size());
        for (const auto& job : active_)
            jobs.push_back({job.id, job.move, true, job.source, job.destination});
        for (const auto& job : waiting_)
            jobs.push_back({job.id, job.move, false, job.source, job.destination});
        return jobs;
    }

    bool RemoveWaiting(UINT_PTR id) {
        HWND owner = nullptr;
        UINT notification = 0;
        {
            const std::lock_guard lock(mutex_);
            const auto job = std::find_if(waiting_.begin(), waiting_.end(),
                                          [id](const Job& item) { return item.id == id; });
            if (job == waiting_.end()) return false;
            owner = job->notify;
            notification = job->notification;
            waiting_.erase(job);
        }
        Notify(owner, notification);
        return true;
    }

    std::vector<TransferResult> TakeCompleted() {
        const std::lock_guard lock(mutex_);
        std::vector<TransferResult> results;
        results.reserve(completed_.size());
        for (auto& job : completed_)
            results.push_back({job.result, job.move, std::move(job.source), std::move(job.destination)});
        completed_.clear();
        return results;
    }

private:
    void Run() {
        const HRESULT initialized = OleInitialize(nullptr);
        // Shell progress and conflict dialogs must not disable the application's UI thread.
        HWND workerWindow = SUCCEEDED(initialized) ? CreateWindowExW(WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE,
            L"Static", L"DvouPanel", WS_POPUP, 0, 0, 0, 0, nullptr, nullptr, GetModuleHandleW(nullptr), nullptr) : nullptr;
        for (;;) {
            MSG message{};
            while (PeekMessageW(&message, nullptr, 0, 0, PM_REMOVE)) {
                TranslateMessage(&message);
                DispatchMessageW(&message);
            }
            Job* job = nullptr;
            {
                const std::lock_guard lock(mutex_);
                if (stopping_) break;
                if (!waiting_.empty()) {
                    active_.splice(active_.end(), waiting_, waiting_.begin());
                    job = &active_.front();
                }
            }
            if (!job) {
                MsgWaitForMultipleObjectsEx(1, &wake_, INFINITE, QS_ALLINPUT, MWMO_INPUTAVAILABLE);
                continue;
            }

            const auto owner = job->notify;
            const auto notification = job->notification;
            Notify(owner, notification);
            try {
                job->result = SUCCEEDED(initialized) ? PerformTransfer(workerWindow, *job) : initialized;
            } catch (const std::bad_alloc&) { job->result = E_OUTOFMEMORY; }
            job->items.clear();
            job->target.reset();
            {
                const std::lock_guard lock(mutex_);
                completed_.splice(completed_.end(), active_);
            }
            Notify(owner, notification);
        }
        if (workerWindow) DestroyWindow(workerWindow);
        if (SUCCEEDED(initialized)) OleUninitialize();
    }

    mutable std::mutex mutex_;
    std::list<Job> waiting_, active_, completed_;
    HANDLE wake_ = nullptr;
    std::thread worker_;
    UINT_PTR lastId_ = 0;
    bool stopping_ = false;
};

TransferQueue::TransferQueue() = default;
TransferQueue::~TransferQueue() = default;

HRESULT TransferQueue::Enqueue(HWND owner, UINT notification, IExplorerBrowser* source,
                               IExplorerBrowser* destination, bool move, bool& queuedBehindAnother) {
    try {
        Job job;
        job.notify = owner;
        job.notification = notification;
        job.move = move;
        const HRESULT result = CaptureTransfer(owner, source, destination, job);
        if (result != S_OK) return result;
        if (!state_) state_ = std::make_unique<State>();
        return state_->Push(std::move(job), queuedBehindAnother);
    } catch (const std::bad_alloc&) { return E_OUTOFMEMORY; }
}

size_t TransferQueue::Pending() const { return state_ ? state_->Pending() : 0; }

std::vector<TransferJobInfo> TransferQueue::Jobs() const {
    return state_ ? state_->Jobs() : std::vector<TransferJobInfo>{};
}

bool TransferQueue::RemoveWaiting(UINT_PTR id) { return state_ && state_->RemoveWaiting(id); }

std::vector<TransferResult> TransferQueue::TakeCompleted() {
    return state_ ? state_->TakeCompleted() : std::vector<TransferResult>{};
}
