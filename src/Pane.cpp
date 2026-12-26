#include "Pane.h"
#include "Appearance.h"
#include "PanelSelection.h"
#include "Places.h"

#include <commctrl.h>
#include <ocidl.h>
#include <shldisp.h>
#include <shdispid.h>
#include <shlwapi.h>

#include <algorithm>
#include <atomic>
#include <memory>
#include <new>
#include <utility>

namespace {
constexpr UINT_PTR paneSurfaceSubclass = 291;
constexpr wchar_t windowsCompactValue[] = L"UseCompactMode";

bool UsesDarkSurface() {
    const auto& theme = CurrentTheme();
    return theme.dark && !theme.highContrast;
}

void PaintPaneSurface(HWND window, HDC dc) {
    RECT bounds{};
    GetClientRect(window, &bounds);
    const auto previous = SetDCBrushColor(dc, CurrentTheme().surface);
    FillRect(dc, &bounds, static_cast<HBRUSH>(GetStockObject(DC_BRUSH)));
    if (previous != CLR_INVALID) SetDCBrushColor(dc, previous);
}

LRESULT CALLBACK PaneSurface(HWND window, UINT message, WPARAM w, LPARAM l, UINT_PTR id, DWORD_PTR cover) {
    if (message == WM_NCHITTEST && cover) return HTTRANSPARENT;
    if (message == WM_NCDESTROY) RemoveWindowSubclass(window, PaneSurface, id);
    if (cover || UsesDarkSurface()) {
        if (message == WM_ERASEBKGND || message == WM_PRINTCLIENT) {
            if (w) PaintPaneSurface(window, reinterpret_cast<HDC>(w));
            return TRUE;
        }
        if (message == WM_PAINT) {
            PAINTSTRUCT paint{};
            if (const auto dc = BeginPaint(window, &paint)) PaintPaneSurface(window, dc);
            EndPaint(window, &paint);
            return 0;
        }
    }
    return DefSubclassProc(window, message, w, l);
}

struct FreePidl {
    void operator()(ITEMIDLIST* list) const { CoTaskMemFree(list); }
};

struct FolderFilters {
    std::shared_ptr<ITEMIDLIST> folder;
    std::shared_ptr<const std::vector<std::wstring>> comparisonNames;
    std::wstring name;
    bool wildcard = false;
};

HRESULT CopyFilters(PCWSTR location, const std::shared_ptr<const FolderFilters>& previous,
                    std::shared_ptr<FolderFilters>& next) {
    if (previous) {
        next = std::make_shared<FolderFilters>(*previous);
        return S_OK;
    }
    PIDLIST_ABSOLUTE folder = nullptr;
    const HRESULT parsed = SHParseDisplayName(location, nullptr, &folder, 0, nullptr);
    std::unique_ptr<ITEMIDLIST, FreePidl> scope(folder);
    if (FAILED(parsed) || !scope) return FAILED(parsed) ? parsed : E_FAIL;
    next = std::make_shared<FolderFilters>();
    next->folder = std::move(scope);
    return S_OK;
}

HRESULT ApplyNativeLayout(IExplorerBrowser* browser, bool legacy) {
    IFolderViewOptions* options = nullptr;
    HRESULT result = browser->QueryInterface(IID_PPV_ARGS(&options));
    if (SUCCEEDED(result)) {
        result = options->SetFolderViewOptions(FVO_VISTALAYOUT, legacy ? FVO_VISTALAYOUT : FVO_DEFAULT);
        options->Release();
    }
    return result;
}

bool ContainsDirectUi(HWND root) {
    bool found = false;
    EnumChildWindows(root, [](HWND window, LPARAM parameter) -> BOOL {
        wchar_t name[32]{};
        if (GetClassNameW(window, name, ARRAYSIZE(name)) && !_wcsicmp(name, L"DirectUIHWND")) {
            *reinterpret_cast<bool*>(parameter) = true;
            return FALSE;
        }
        return TRUE;
    }, reinterpret_cast<LPARAM>(&found));
    return found;
}

void RestoreSelection(IExplorerBrowser* browser, IShellItemArray* items) {
    DWORD count = 0;
    IShellView* view = nullptr;
    if (!items || FAILED(items->GetCount(&count)) || !count ||
        FAILED(browser->GetCurrentView(IID_PPV_ARGS(&view)))) return;
    for (DWORD i = 0; i < count; ++i) {
        IShellItem* item = nullptr;
        if (FAILED(items->GetItemAt(i, &item))) continue;
        PIDLIST_ABSOLUTE id = nullptr;
        if (SUCCEEDED(SHGetIDListFromObject(item, &id))) {
            view->SelectItem(ILFindLastID(id), i == 0 ? SVSI_SELECT | SVSI_FOCUSED : SVSI_SELECT);
            CoTaskMemFree(id);
        }
        item->Release();
    }
    view->Release();
}
}

class Pane::Events final : public IExplorerBrowserEvents, public IServiceProvider,
                           public ICommDlgBrowser2, public IFolderFilter, public IDispatch {
public:
    Events(Pane* owner, bool showHidden) : owner_(owner), showHidden_(showHidden) {
        SHELLSTATE shell{};
        SHGetSetSettings(&shell, SSF_SHOWSUPERHIDDEN, FALSE);
        showProtected_ = shell.fShowSuperHidden;
    }

    void Detach() {
        owner_ = nullptr;
        StopComparisonSelection();
    }

    void SetShowHidden(bool show) { showHidden_.store(show); }

    bool ShowsHidden(bool hidden, bool system) const {
        return !hidden || (showHidden_.load() && (showProtected_ || !system));
    }

    std::shared_ptr<const FolderFilters> Filter() const { return std::atomic_load(&filters_); }

    void SetFilter(std::shared_ptr<const FolderFilters> filter) {
        std::atomic_store(&filters_, std::move(filter));
    }

    HRESULT SelectAfterRefresh(std::vector<std::wstring> names) {
        StopComparisonSelection();
        IShellView* view = nullptr;
        HRESULT result = owner_->browser_->GetCurrentView(IID_PPV_ARGS(&view));
        if (FAILED(result)) return result;
        IDispatch* automation = nullptr;
        result = view->GetItemObject(SVGIO_BACKGROUND, IID_PPV_ARGS(&automation));
        view->Release();
        if (FAILED(result)) return result;
        IConnectionPointContainer* container = nullptr;
        result = automation->QueryInterface(IID_PPV_ARGS(&container));
        automation->Release();
        if (FAILED(result)) return result;
        result = container->FindConnectionPoint(DIID_DShellFolderViewEvents, &comparisonPoint_);
        container->Release();
        if (FAILED(result)) return result;
        result = comparisonPoint_->Advise(static_cast<IDispatch*>(this), &comparisonCookie_);
        if (FAILED(result)) {
            StopComparisonSelection();
            return result;
        }
        selectedAfterRefresh_ = std::move(names);
        return S_OK;
    }

    void StopComparisonSelection() {
        auto* point = std::exchange(comparisonPoint_, nullptr);
        if (!point) return;
        const auto cookie = std::exchange(comparisonCookie_, 0);
        if (cookie) point->Unadvise(cookie);
        point->Release();
        selectedAfterRefresh_.clear();
    }

    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID iid, void** object) override {
        if (!object) return E_POINTER;
        *object = nullptr;
        if (IsEqualIID(iid, IID_IUnknown) || IsEqualIID(iid, IID_IExplorerBrowserEvents))
            *object = static_cast<IExplorerBrowserEvents*>(this);
        else if (IsEqualIID(iid, IID_IServiceProvider))
            *object = static_cast<IServiceProvider*>(this);
        else if (IsEqualIID(iid, IID_ICommDlgBrowser))
            *object = static_cast<ICommDlgBrowser*>(this);
        else if (IsEqualIID(iid, IID_ICommDlgBrowser2))
            *object = static_cast<ICommDlgBrowser2*>(this);
        else if (IsEqualIID(iid, IID_IFolderFilter))
            *object = static_cast<IFolderFilter*>(this);
        else if (IsEqualIID(iid, IID_IDispatch) || IsEqualIID(iid, DIID_DShellFolderViewEvents))
            *object = static_cast<IDispatch*>(this);
        else return E_NOINTERFACE;
        AddRef();
        return S_OK;
    }

    ULONG STDMETHODCALLTYPE AddRef() override { return InterlockedIncrement(&references_); }
    ULONG STDMETHODCALLTYPE Release() override {
        const ULONG remaining = InterlockedDecrement(&references_);
        if (!remaining) delete this;
        return remaining;
    }

    HRESULT STDMETHODCALLTYPE OnNavigationPending(PCIDLIST_ABSOLUTE) override {
        StopComparisonSelection();
        if (owner_) {
            owner_->navigating_ = true;
            owner_->CoverNavigation(true);
        }
        return S_OK;
    }

    HRESULT STDMETHODCALLTYPE OnViewCreated(IShellView* view) override {
        if (owner_) {
            const bool windowReady = owner_->CacheViewWindow(view);
            if (UsesDarkSurface()) {
                owner_->CoverNavigation(true);
                if (windowReady) owner_->ApplyAppearance();
            }
        }
        return S_OK;
    }

    HRESULT STDMETHODCALLTYPE OnNavigationComplete(PCIDLIST_ABSOLUTE folder) override {
        if (!owner_) return S_OK;
        if (!owner_->ChangingLayout()) owner_->RememberNavigation(folder);
        const auto filter = Filter();
        if (filter && !owner_->ChangingLayout() && !ILIsEqual(filter->folder.get(), folder))
            SetFilter(nullptr);
        PWSTR name = nullptr;
        owner_->fileSystemFolder_ = SUCCEEDED(SHGetNameFromIDList(folder, SIGDN_FILESYSPATH, &name)) &&
                                    name && *name;
        if (!owner_->fileSystemFolder_) {
            CoTaskMemFree(name);
            name = nullptr;
            SHGetNameFromIDList(folder, SIGDN_DESKTOPABSOLUTEPARSING, &name);
        }
        CoTaskMemFree(owner_->location_);
        owner_->location_ = name;
        owner_->navigating_ = false;

        // Some views only finish parenting their windows after OnViewCreated.
        IShellView* view = nullptr;
        if (SUCCEEDED(owner_->browser_->GetCurrentView(IID_PPV_ARGS(&view)))) {
            owner_->CacheViewWindow(view);
            view->Release();
        }
        owner_->ApplyAppearance();
        if (!owner_->changingAppearance_) owner_->CoverNavigation(false);
        owner_->Notify(S_OK);
        return S_OK;
    }

    HRESULT STDMETHODCALLTYPE OnNavigationFailed(PCIDLIST_ABSOLUTE) override {
        if (owner_) {
            owner_->navigating_ = false;
            owner_->historyTarget_.reset();
            if (!owner_->changingAppearance_) owner_->CoverNavigation(false);
            // This callback supplies the attempted folder but no error code.
            owner_->Notify(E_FAIL);
        }
        return S_OK;
    }

    HRESULT STDMETHODCALLTYPE QueryService(REFGUID service, REFIID iid, void** object) override {
        if (!object) return E_POINTER;
        if (IsEqualGUID(service, SID_SExplorerBrowserFrame)) return QueryInterface(iid, object);
        *object = nullptr;
        return E_NOINTERFACE;
    }

    HRESULT STDMETHODCALLTYPE OnDefaultCommand(IShellView*) override { return S_FALSE; }
    HRESULT STDMETHODCALLTYPE OnStateChange(IShellView*, ULONG) override { return S_OK; }
    HRESULT STDMETHODCALLTYPE Notify(IShellView*, DWORD) override { return S_OK; }
    HRESULT STDMETHODCALLTYPE GetDefaultMenuText(IShellView*, LPWSTR, int) override { return E_NOTIMPL; }

    HRESULT STDMETHODCALLTYPE GetViewFlags(DWORD* flags) override {
        if (!flags) return E_POINTER;
        *flags = showHidden_.load() ? CDB2GVF_SHOWALLFILES : 0;
        return S_OK;
    }

    HRESULT STDMETHODCALLTYPE IncludeObject(IShellView*, PCUITEMID_CHILD) override { return S_OK; }

    HRESULT STDMETHODCALLTYPE GetTypeInfoCount(UINT* count) override {
        if (!count) return E_POINTER;
        *count = 0;
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE GetTypeInfo(UINT, LCID, ITypeInfo**) override { return E_NOTIMPL; }
    HRESULT STDMETHODCALLTYPE GetIDsOfNames(REFIID, LPOLESTR*, UINT, LCID, DISPID*) override {
        return DISP_E_UNKNOWNNAME;
    }
    HRESULT STDMETHODCALLTYPE Invoke(DISPID id, REFIID, LCID, WORD, DISPPARAMS*, VARIANT*,
                                     EXCEPINFO*, UINT*) override {
        if (id == DISPID_FILELISTENUMDONE && owner_ && comparisonPoint_) {
            auto selected = std::move(selectedAfterRefresh_);
            StopComparisonSelection();
            const auto result = RestorePanelSelection(owner_->Browser(), selected);
            if (FAILED(result)) return result;
        }
        return S_OK;
    }

    HRESULT STDMETHODCALLTYPE GetEnumFlags(IShellFolder*, PCIDLIST_ABSOLUTE, HWND*, DWORD* flags) override {
        if (!flags) return E_POINTER;
        if (showHidden_.load()) *flags |= SHCONTF_INCLUDEHIDDEN;
        else *flags &= ~(SHCONTF_INCLUDEHIDDEN | SHCONTF_INCLUDESUPERHIDDEN);
        return S_OK;
    }

    HRESULT STDMETHODCALLTYPE ShouldShow(IShellFolder* folder, PCIDLIST_ABSOLUTE folderId,
                                        PCUITEMID_CHILD item) override {
        // GetEnumFlags excludes hidden items when the option is off. When it is on,
        // SHOWALLFILES can also include protected system items, which need a separate check.
        if (showHidden_.load() && !showProtected_) {
            SFGAOF flags = SFGAO_HIDDEN | SFGAO_SYSTEM;
            const HRESULT attributes = folder->GetAttributesOf(1, &item, &flags);
            if (SUCCEEDED(attributes) && (flags & SFGAO_HIDDEN) && (flags & SFGAO_SYSTEM))
                return S_FALSE;
        }
        const auto filter = Filter();
        if (!filter || !folderId || !ILIsEqual(filter->folder.get(), folderId)) return S_OK;
        STRRET name{};
        wchar_t relative[MAX_PATH]{};
        if (FAILED(folder->GetDisplayNameOf(item, SHGDN_FORPARSING | SHGDN_INFOLDER, &name)) ||
            FAILED(StrRetToBufW(&name, item, relative, ARRAYSIZE(relative))))
            return S_OK;
        if (filter->comparisonNames && std::binary_search(filter->comparisonNames->begin(),
                                                          filter->comparisonNames->end(), relative))
            return S_FALSE;
        if (!filter->name.empty()) {
            const auto* query = filter->name.c_str();
            const bool matches = filter->wildcard ? PathMatchSpecW(relative, query) != FALSE :
                FindStringOrdinal(FIND_FROMSTART, relative, -1, query, -1, TRUE) >= 0;
            if (!matches) return S_FALSE;
        }
        return S_OK;
    }

private:
    Pane* owner_;
    std::atomic<bool> showHidden_;
    std::shared_ptr<const FolderFilters> filters_;
    IConnectionPoint* comparisonPoint_ = nullptr;
    DWORD comparisonCookie_ = 0;
    std::vector<std::wstring> selectedAfterRefresh_;
    bool showProtected_ = false;
    LONG references_ = 1;
};

Pane::~Pane() { Close(); }

bool Pane::HasWindowsCompactView() {
    static const bool supported = [] {
        OSVERSIONINFOEXW version{};
        version.dwOSVersionInfoSize = sizeof(version);
        version.dwBuildNumber = 22000;
        const auto condition = VerSetConditionMask(0, VER_BUILDNUMBER, VER_GREATER_EQUAL);
        return VerifyVersionInfoW(&version, VER_BUILDNUMBER, condition) != FALSE;
    }();
    return supported;
}

bool Pane::UsesWindowsCompactView() {
    constexpr PCWSTR key = L"Software\\Microsoft\\Windows\\CurrentVersion\\Explorer\\Advanced";
    DWORD compact = 0;
    DWORD size = sizeof(compact);
    return HasWindowsCompactView() &&
        RegGetValueW(HKEY_CURRENT_USER, key, windowsCompactValue, RRF_RT_REG_DWORD,
                     nullptr, &compact, &size) == ERROR_SUCCESS && compact == 1;
}

HRESULT Pane::ToggleWindowsCompactView() {
    constexpr PCWSTR key = L"SOFTWARE\\Microsoft\\Windows\\CurrentVersion\\Explorer\\CommandStore\\shell\\Windows.CompactMode";
    wchar_t handler[39]{};
    DWORD size = sizeof(handler);
    const auto status = RegGetValueW(HKEY_LOCAL_MACHINE, key, L"ExplorerCommandHandler", RRF_RT_REG_SZ,
                                    nullptr, handler, &size);
    if (status != ERROR_SUCCESS) return HRESULT_FROM_WIN32(status);

    CLSID clsid{};
    HRESULT result = CLSIDFromString(handler, &clsid);
    if (FAILED(result)) return result;
    IExplorerCommand* command = nullptr;
    result = CoCreateInstance(clsid, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&command));
    if (SUCCEEDED(result)) {
        result = command->Invoke(nullptr, nullptr);
        command->Release();
    }
    return result;
}

void Pane::RefreshWindowsCompactView() {
    IShellView* view = nullptr;
    if (!browser_ || FAILED(browser_->GetCurrentView(IID_PPV_ARGS(&view)))) return;
    HWND window = nullptr;
    const HRESULT result = view->GetWindow(&window);
    view->Release();
    if (SUCCEEDED(result) && IsChild(parent_, window))
        SendMessageW(window, WM_SETTINGCHANGE, 0, reinterpret_cast<LPARAM>(windowsCompactValue));
}

HRESULT Pane::Create(HWND parent, HWND notifyWindow, UINT changedMessage, UINT_PTR tabId,
                     bool showHidden, bool compactView) {
    if (browser_) return HRESULT_FROM_WIN32(ERROR_ALREADY_INITIALIZED);
    if (!IsWindow(parent) || !changedMessage) return E_INVALIDARG;
    parent_ = parent;
    notifyWindow_ = notifyWindow;
    changedMessage_ = changedMessage;
    tabId_ = tabId;
    showHidden_ = showHidden;
    SetWindowSubclass(parent_, PaneSurface, paneSurfaceSubclass, 0);
    if (UsesDarkSurface()) InvalidateRect(parent_, nullptr, TRUE);

    const HRESULT result = InitializeBrowser(showHidden, compactView);
    if (FAILED(result)) Close();
    return result;
}

HRESULT Pane::InitializeBrowser(bool showHidden, bool compact) {
    RECT bounds{};
    GetClientRect(parent_, &bounds);

    HRESULT hr = CoCreateInstance(CLSID_ExplorerBrowser, nullptr, CLSCTX_INPROC_SERVER,
                                  IID_PPV_ARGS(&browser_));
    if (SUCCEEDED(hr)) {
        FOLDERSETTINGS settings{FVM_DETAILS, FWF_AUTOARRANGE | FWF_SHOWSELALWAYS | FWF_FULLROWSELECT};
        hr = browser_->Initialize(parent_, &bounds, &settings);
        initialized_ = SUCCEEDED(hr);
    }
    if (SUCCEEDED(hr)) {
        browser_->SetPropertyBag(L"DvouPanel");
        browser_->QueryInterface(IID_PPV_ARGS(&input_));
        events_ = new (std::nothrow) Events(this, showHidden);
        hr = events_ ? browser_->Advise(events_, &cookie_) : E_OUTOFMEMORY;
        advised_ = SUCCEEDED(hr);
    }
    if (SUCCEEDED(hr)) {
        IObjectWithSite* site = nullptr;
        hr = browser_->QueryInterface(IID_PPV_ARGS(&site));
        if (SUCCEEDED(hr)) {
            hr = site->SetSite(static_cast<IServiceProvider*>(events_));
            site->Release();
        }
    }
    if (SUCCEEDED(hr)) {
        IFolderFilterSite* filterSite = nullptr;
        hr = browser_->QueryInterface(IID_PPV_ARGS(&filterSite));
        if (SUCCEEDED(hr)) {
            hr = filterSite->SetFilter(static_cast<IFolderFilter*>(events_));
            filterSite->Release();
        }
    }
    if (SUCCEEDED(hr)) {
        // The tab owns its navigation history so it can recreate the Shell browser.
        EXPLORER_BROWSER_OPTIONS options = EBO_NONE;
        browser_->GetOptions(&options);
        hr = browser_->SetOptions(static_cast<EXPLORER_BROWSER_OPTIONS>(options | EBO_NOTRAVELLOG));
    }
    if (SUCCEEDED(hr) && !HasWindowsCompactView() && compact)
        legacyLayout_ = SUCCEEDED(ApplyNativeLayout(browser_, true));
    return hr;
}

void Pane::ReleaseBrowser() {
    if (events_) events_->Detach();
    if (advised_) browser_->Unadvise(cookie_);
    if (initialized_) browser_->Destroy();
    if (input_) input_->Release();
    if (browser_) browser_->Release();
    if (events_) events_->Release();
    browser_ = nullptr;
    input_ = nullptr;
    events_ = nullptr;
    viewRoot_ = nullptr;
    advised_ = initialized_ = navigating_ = false;
}

void Pane::Close() {
    ReleaseBrowser();
    if (appearanceEvents_) appearanceEvents_->Release();
    appearanceEvents_ = nullptr;
    if (navigationCover_) DestroyWindow(navigationCover_);
    if (parent_) RemoveWindowSubclass(parent_, PaneSurface, paneSurfaceSubclass);
    if (selectionBeforeLayout_) selectionBeforeLayout_->Release();
    CoTaskMemFree(location_);

    parent_ = nullptr;
    notifyWindow_ = nullptr;
    viewRoot_ = nullptr;
    navigationCover_ = nullptr;
    location_ = nullptr;
    selectionBeforeLayout_ = nullptr;
    layoutLocation_.clear();
    returningToFolder_ = legacyLayout_ = false;
    changingAppearance_ = false;
    fileSystemFolder_ = false;
    navigating_ = false;
    history_.clear();
    historyIndex_ = 0;
    historyTarget_.reset();
}

void Pane::Resize(RECT bounds) {
    if (initialized_) browser_->SetRect(nullptr, bounds);
    if (navigationCover_ && IsWindowVisible(navigationCover_)) CoverNavigation(true);
}

HRESULT Pane::Navigate(PCWSTR path) {
    if (!path || !*path) return E_INVALIDARG;
    if (!browser_) {
        if (!IsWindow(parent_)) return E_UNEXPECTED;
        const HRESULT created = InitializeBrowser(showHidden_, legacyLayout_);
        if (FAILED(created)) {
            ReleaseBrowser();
            return created;
        }
    }

    IShellItem* item = nullptr;
    HRESULT hr = SHCreateItemFromParsingName(path, nullptr, IID_PPV_ARGS(&item));
    if (FAILED(hr)) return hr;
    SFGAOF attributes = 0;
    hr = item->GetAttributes(SFGAO_FOLDER, &attributes);
    if (SUCCEEDED(hr) && !(attributes & SFGAO_FOLDER))
        hr = HRESULT_FROM_WIN32(ERROR_DIRECTORY);
    if (SUCCEEDED(hr)) hr = browser_->BrowseToObject(item, SBSP_ABSOLUTE);
    item->Release();
    return hr;
}

HRESULT Pane::Back() {
    return historyIndex_ == 0 ? S_FALSE : NavigateHistory(historyIndex_ - 1);
}

HRESULT Pane::Forward() {
    return historyIndex_ + 1 >= history_.size() ? S_FALSE : NavigateHistory(historyIndex_ + 1);
}

HRESULT Pane::NavigateHistory(size_t index) {
    if (!browser_ || Busy()) return S_FALSE;
    historyTarget_ = index;
    const HRESULT result = browser_->BrowseToIDList(history_[index].get(), SBSP_ABSOLUTE);
    if (result != S_OK) historyTarget_.reset();
    return result;
}

void Pane::RememberNavigation(PCIDLIST_ABSOLUTE folder) {
    if (historyTarget_) {
        historyIndex_ = *historyTarget_;
        historyTarget_.reset();
        return;
    }
    if (!history_.empty() && ILIsEqual(history_[historyIndex_].get(), folder)) return;
    std::unique_ptr<ITEMIDLIST, FreePidl> copy(ILCloneFull(folder));
    if (!copy) return;
    try {
        if (historyIndex_ + 1 < history_.size()) {
            history_.resize(historyIndex_ + 2);
            history_.back() = std::move(copy);
        } else history_.push_back(std::move(copy));
        historyIndex_ = history_.size() - 1;
    } catch (const std::bad_alloc&) {}
}

HRESULT Pane::Up() {
    return browser_ ? browser_->BrowseToIDList(nullptr, SBSP_PARENT) : E_UNEXPECTED;
}

HRESULT Pane::Refresh() {
    if (!browser_) return E_UNEXPECTED;
    IShellView* view = nullptr;
    HRESULT result = browser_->GetCurrentView(IID_PPV_ARGS(&view));
    if (SUCCEEDED(result)) {
        result = view->Refresh();
        view->Release();
    }
    return result;
}

HRESULT Pane::SetShowHidden(bool show) {
    showHidden_ = show;
    if (!events_) return E_UNEXPECTED;
    events_->SetShowHidden(show);
    return Busy() ? S_OK : Refresh();
}

bool Pane::HasComparisonFilter() const {
    const auto filter = events_ ? events_->Filter() : nullptr;
    return filter && filter->comparisonNames;
}

std::wstring Pane::NameFilter() const {
    const auto filter = events_ ? events_->Filter() : nullptr;
    return filter ? filter->name : std::wstring{};
}

HRESULT Pane::SetNameFilter(const std::wstring& text) {
    if (!events_) return E_UNEXPECTED;
    if (Busy()) return HRESULT_FROM_WIN32(ERROR_BUSY);
    if (!text.empty() && !fileSystemFolder_) return HRESULT_FROM_WIN32(ERROR_DIRECTORY);
    const auto previous = events_->Filter();
    if (previous ? previous->name == text : text.empty()) return S_OK;

    std::shared_ptr<FolderFilters> next;
    if (!text.empty() || (previous && previous->comparisonNames)) {
        const HRESULT copied = CopyFilters(location_, previous, next);
        if (FAILED(copied)) return copied;
        next->name = text;
        next->wildcard = text.find_first_of(L"*?") != text.npos;
    }
    events_->SetFilter(std::move(next));
    const HRESULT refreshed = Refresh();
    if (FAILED(refreshed)) events_->SetFilter(previous);
    return refreshed;
}

bool Pane::ShowsFileAttributes(DWORD attributes) const {
    return events_ && events_->ShowsHidden(attributes & FILE_ATTRIBUTE_HIDDEN,
                                           attributes & FILE_ATTRIBUTE_SYSTEM);
}

HRESULT Pane::SetComparisonResult(std::vector<std::wstring> hiddenNames,
                                  std::vector<std::wstring> selectedNames) {
    if (!events_ || Busy()) return E_UNEXPECTED;
    const auto previous = events_->Filter();
    if (hiddenNames.empty() && (!previous || !previous->comparisonNames)) {
        events_->StopComparisonSelection();
        return RestorePanelSelection(browser_, selectedNames);
    }

    std::shared_ptr<FolderFilters> next;
    if (!hiddenNames.empty() || (previous && !previous->name.empty())) {
        const HRESULT copied = CopyFilters(location_, previous, next);
        if (FAILED(copied)) return copied;
        if (hiddenNames.empty()) next->comparisonNames.reset();
        else {
            std::sort(hiddenNames.begin(), hiddenNames.end());
            next->comparisonNames = std::make_shared<std::vector<std::wstring>>(std::move(hiddenNames));
        }
    }
    // Refresh enumerates a replacement item list asynchronously, then resets its selection.
    const HRESULT watched = events_->SelectAfterRefresh(std::move(selectedNames));
    if (FAILED(watched)) return watched;
    events_->SetFilter(std::move(next));
    const HRESULT refreshed = Refresh();
    if (FAILED(refreshed)) {
        events_->StopComparisonSelection();
        events_->SetFilter(previous);
    }
    return refreshed;
}

HRESULT Pane::SetCompactView(bool compact) {
    if (!browser_) return E_UNEXPECTED;
    const bool legacy = compact && !HasWindowsCompactView();
    if (legacyLayout_ == legacy) return S_OK;
    HRESULT result = ApplyNativeLayout(browser_, legacy);
    if (FAILED(result)) return result;
    legacyLayout_ = legacy;
    if (Busy()) return S_OK;
    result = browser_->GetOptions(&optionsBeforeLayout_);
    if (FAILED(result)) return result;
    const auto flags = static_cast<EXPLORER_BROWSER_OPTIONS>(optionsBeforeLayout_ | EBO_NOTRAVELLOG);
    result = browser_->SetOptions(flags);
    if (FAILED(result)) return result;

    layoutLocation_ = location_;
    CaptureView();
    result = Navigate(!_wcsicmp(layoutLocation_.c_str(), ComputerFolder) ? RecycleBinFolder : ComputerFolder);
    if (FAILED(result)) {
        browser_->SetOptions(optionsBeforeLayout_);
        layoutLocation_.clear();
        if (selectionBeforeLayout_) selectionBeforeLayout_->Release();
        selectionBeforeLayout_ = nullptr;
    }
    return result;
}

void Pane::CaptureView() {
    IFolderView2* view = nullptr;
    modeBeforeLayout_ = FVM_AUTO;
    iconBeforeLayout_ = -1;
    if (SUCCEEDED(browser_->GetCurrentView(IID_PPV_ARGS(&view)))) {
        view->GetViewModeAndIconSize(&modeBeforeLayout_, &iconBeforeLayout_);
        view->GetSelection(FALSE, &selectionBeforeLayout_);
        view->Release();
    }
}

bool Pane::ContinueLayoutChange(HRESULT& result) {
    if (layoutLocation_.empty()) return false;
    if (!changingAppearance_ && !returningToFolder_ && SUCCEEDED(result)) {
        returningToFolder_ = true;
        result = Navigate(layoutLocation_.c_str());
        if (SUCCEEDED(result)) return true;
    }
    browser_->SetOptions(optionsBeforeLayout_);
    changingAppearance_ = false;
    layoutLocation_.clear();
    returningToFolder_ = false;

    if (SUCCEEDED(result) && modeBeforeLayout_ != FVM_AUTO) {
        IFolderView2* view = nullptr;
        if (SUCCEEDED(browser_->GetCurrentView(IID_PPV_ARGS(&view)))) {
            view->SetViewModeAndIconSize(modeBeforeLayout_, iconBeforeLayout_);
            view->Release();
        }
    }
    if (SUCCEEDED(result)) RestoreSelection(browser_, selectionBeforeLayout_);
    if (selectionBeforeLayout_) selectionBeforeLayout_->Release();
    selectionBeforeLayout_ = nullptr;
    CoverNavigation(false);
    return false;
}

bool Pane::CacheViewWindow(IShellView* view) {
    HWND window = nullptr;
    if (FAILED(view->GetWindow(&window)) || !IsChild(parent_, window)) return false;
    while (GetParent(window) != parent_)
        window = GetParent(window);
    viewRoot_ = window;
    return true;
}

void Pane::ApplyAppearance() {
    if (viewRoot_) ThemeControls(parent_);
}

bool Pane::HasDirectView() const {
    return viewRoot_ && ContainsDirectUi(viewRoot_);
}

void Pane::PrepareAppearance() {
    if (!browser_ || !CanReplaceBrowser()) return;
    if (!location_) {
        ReleaseBrowser();
        return;
    }
    optionsBeforeLayout_ = EBO_NOTRAVELLOG;
    browser_->GetOptions(&optionsBeforeLayout_);

    // ExplorerBrowser caches the palette for DirectUI. Release it before creating
    // the replacement, with the cover blocking the old and unfinished surfaces.
    layoutLocation_ = location_;
    changingAppearance_ = true;
    CaptureView();
    CoverNavigation(true);
    appearanceEvents_ = events_;
    appearanceEvents_->AddRef();
    ReleaseBrowser();
}

bool Pane::ResumeAppearance() {
    if (!appearanceEvents_) return false;
    const auto filter = appearanceEvents_->Filter();
    appearanceEvents_->Release();
    appearanceEvents_ = nullptr;
    HRESULT result = InitializeBrowser(showHidden_, legacyLayout_);
    if (SUCCEEDED(result)) {
        events_->SetFilter(filter);
        result = Navigate(layoutLocation_.c_str());
    } else ReleaseBrowser();
    if (result == S_OK) return true;

    changingAppearance_ = false;
    layoutLocation_.clear();
    if (selectionBeforeLayout_) selectionBeforeLayout_->Release();
    selectionBeforeLayout_ = nullptr;
    CoverNavigation(false);
    return false;
}

void Pane::CoverNavigation(bool show) {
    if (!show || (!changingAppearance_ && !UsesDarkSurface())) {
        if (navigationCover_) ShowWindow(navigationCover_, SW_HIDE);
        return;
    }
    if (!navigationCover_) {
        // ExplorerBrowser can paint a new light list before its window is ready for theming.
        HWND cover = CreateWindowExW(WS_EX_NOPARENTNOTIFY, WC_STATICW, L"",
            WS_CHILD | WS_CLIPSIBLINGS, 0, 0, 0, 0, parent_, nullptr, GetModuleHandleW(nullptr), nullptr);
        if (!cover) return;
        if (!SetWindowSubclass(cover, PaneSurface, paneSurfaceSubclass, 1)) {
            DestroyWindow(cover);
            return;
        }
        navigationCover_ = cover;
    }
    RECT bounds{};
    GetClientRect(parent_, &bounds);
    const bool becomingVisible = !IsWindowVisible(navigationCover_);
    SetWindowPos(navigationCover_, HWND_TOP, 0, 0, bounds.right, bounds.bottom,
                 SWP_NOACTIVATE | SWP_SHOWWINDOW);
    if (becomingVisible && IsWindowVisible(navigationCover_))
        RedrawWindow(navigationCover_, nullptr, nullptr, RDW_INVALIDATE | RDW_UPDATENOW);
}

bool Pane::Owns(HWND window) const {
    return window && (window == parent_ ||
        (viewRoot_ && (window == viewRoot_ || IsChild(viewRoot_, window))));
}

HRESULT Pane::Translate(MSG* message) {
    if (!message || !Owns(message->hwnd)) return S_FALSE;
    if (input_) {
        const HRESULT hr = input_->TranslateAcceleratorIO(message);
        if (hr != E_NOTIMPL) return hr == S_OK ? S_OK : S_FALSE;
    }
    IShellView* view = nullptr;
    if (!browser_ || FAILED(browser_->GetCurrentView(IID_PPV_ARGS(&view)))) return S_FALSE;
    const HRESULT hr = view->TranslateAccelerator(message);
    view->Release();
    return hr == S_OK ? S_OK : S_FALSE;
}

HRESULT Pane::Focus() {
    if (!browser_) return E_UNEXPECTED;
    IShellView* view = nullptr;
    HRESULT hr = browser_->GetCurrentView(IID_PPV_ARGS(&view));
    if (SUCCEEDED(hr)) {
        hr = view->UIActivate(SVUIA_ACTIVATE_FOCUS);
        if (!Owns(GetFocus())) {
            HWND window = nullptr;
            if (SUCCEEDED(view->GetWindow(&window)) && window) SetFocus(window);
        }
        view->Release();
    }
    return hr;
}

void Pane::Notify(HRESULT result) const {
    PostMessageW(notifyWindow_, changedMessage_, tabId_, static_cast<LPARAM>(result));
}
