#pragma once

#include <windows.h>
#include <shlobj.h>

#include <memory>
#include <optional>
#include <string>
#include <vector>

class Pane final {
public:
    Pane() = default;
    ~Pane();
    Pane(const Pane&) = delete;
    Pane& operator=(const Pane&) = delete;

    // Both navigation completion and failure post to the notification window.
    // WPARAM identifies the tab, LPARAM contains the HRESULT.
    HRESULT Create(HWND parent, HWND notifyWindow, UINT changedMessage, UINT_PTR tabId,
                   bool showHidden, bool compactView = false);
    void Close();
    void Resize(RECT bounds);

    HRESULT Navigate(PCWSTR path);
    HRESULT Back();
    HRESULT Forward();
    HRESULT Up();
    HRESULT Refresh();
    HRESULT SetShowHidden(bool show);
    HRESULT SetNameFilter(const std::wstring& text);
    HRESULT SetComparisonResult(std::vector<std::wstring> hiddenNames,
                                std::vector<std::wstring> selectedNames);
    static bool HasWindowsCompactView();
    static bool UsesWindowsCompactView();
    static HRESULT ToggleWindowsCompactView();
    void RefreshWindowsCompactView();
    HRESULT SetCompactView(bool compact);
    bool ContinueLayoutChange(HRESULT& result);
    HRESULT Translate(MSG* message);
    HRESULT Focus();
    void ApplyAppearance();
    bool HasDirectView() const;
    bool CanReplaceBrowser() const { return !navigating_ && !ChangingLayout(); }
    void PrepareAppearance();
    bool ResumeAppearance();

    bool Owns(HWND window) const;
    std::wstring NameFilter() const;
    bool HasComparisonFilter() const;
    bool ShowsFileAttributes(DWORD attributes) const;
    bool ChangingLayout() const { return !layoutLocation_.empty(); }
    bool Busy() const { return navigating_ || !location_ || !layoutLocation_.empty(); }
    std::wstring Location() const {
        return layoutLocation_.empty() ? std::wstring(location_ ? location_ : L"") : layoutLocation_;
    }
    IExplorerBrowser* Browser() const { return browser_; } // Borrowed.

private:
    class Events;
    struct FreePidl { void operator()(ITEMIDLIST* value) const { CoTaskMemFree(value); } };

    void Notify(HRESULT result) const;
    bool CacheViewWindow(IShellView* view);
    void CoverNavigation(bool show);
    HRESULT InitializeBrowser(bool showHidden, bool compact);
    void ReleaseBrowser();
    void RememberNavigation(PCIDLIST_ABSOLUTE folder);
    HRESULT NavigateHistory(size_t index);
    void CaptureView();

    HWND parent_ = nullptr;
    HWND notifyWindow_ = nullptr;
    HWND viewRoot_ = nullptr;
    HWND navigationCover_ = nullptr;
    UINT changedMessage_ = 0;
    UINT_PTR tabId_ = 0;
    IExplorerBrowser* browser_ = nullptr;
    IInputObject* input_ = nullptr;
    Events* events_ = nullptr;
    Events* appearanceEvents_ = nullptr;
    PWSTR location_ = nullptr; // Shell-allocated parsing name.
    DWORD cookie_ = 0;
    bool initialized_ = false;
    bool advised_ = false;
    bool navigating_ = false;
    bool fileSystemFolder_ = false;
    bool legacyLayout_ = false;
    bool changingAppearance_ = false;
    bool showHidden_ = false;
    std::vector<std::unique_ptr<ITEMIDLIST, FreePidl>> history_;
    size_t historyIndex_ = 0;
    std::optional<size_t> historyTarget_;
    std::wstring layoutLocation_;
    EXPLORER_BROWSER_OPTIONS optionsBeforeLayout_ = EBO_NONE;
    FOLDERVIEWMODE modeBeforeLayout_ = FVM_AUTO;
    int iconBeforeLayout_ = -1;
    bool returningToFolder_ = false;
    IShellItemArray* selectionBeforeLayout_ = nullptr;
};
