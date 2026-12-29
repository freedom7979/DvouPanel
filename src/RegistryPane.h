#pragma once

#include "Registry.h"

#include <windows.h>

#include <string>
#include <vector>

class RegistryPane final {
public:
    RegistryPane() = default;
    ~RegistryPane();
    RegistryPane(const RegistryPane&) = delete;
    RegistryPane& operator=(const RegistryPane&) = delete;

    HRESULT Create(HWND parent);
    void Close();
    HWND Window() const { return window_; }
    void SetDpi(UINT dpi);
    HRESULT Refresh(const std::wstring& path, const std::wstring& filter = {});
    HRESULT SetFilter(const std::wstring& filter);

    std::wstring SelectedKey() const;
    bool Select(const std::wstring& name, bool key);
    bool HasSelection() const;
    bool CanCreate() const;
    bool CanRename() const;
    bool CanDelete() const;
    bool CanEdit() const;
    bool CanExport() const;

    bool NewKey(HWND owner);
    bool RenameKey(HWND owner);
    bool DeleteItem(HWND owner);
    bool NewValue(HWND owner);
    bool EditValue(HWND owner);
    HRESULT ExportSelection(HWND owner) const;

private:
    const Registry::Entry* Selected() const;
    HRESULT Render();
    void Reload(HWND owner, const std::wstring* name, bool key);

    HWND window_ = nullptr;
    std::wstring path_;
    std::wstring filter_;
    std::vector<Registry::Entry> entries_;
    std::vector<std::size_t> visible_;
};
