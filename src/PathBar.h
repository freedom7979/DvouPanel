#pragma once

#include <windows.h>
#include <commctrl.h>

#include <string>
#include <vector>

inline constexpr UINT PathBarNavigate = static_cast<UINT>(-900);
inline constexpr UINT PathBarRecent = static_cast<UINT>(-901);
inline constexpr UINT PathBarOpenOtherTab = static_cast<UINT>(-902);

struct PathBarNavigation {
    NMHDR hdr;
    PCWSTR path;
};

class PathBar final {
public:
    PathBar() = default;
    ~PathBar();
    PathBar(const PathBar&) = delete;
    PathBar& operator=(const PathBar&) = delete;

    bool Create(HWND parent, HINSTANCE instance, int editId, PCWSTR recentLabel = L"Recent folders");
    void SetPath(const std::wstring& parsingPath, const std::wstring& displayPath);
    void SetFont(HFONT font, UINT dpi);
    void SetActive(bool active);
    void ApplyAppearance();
    void Resize(int x, int y, int width, int height, int recentWidth = 0);
    void SetRecentAvailable(bool available);

    HWND Edit() const { return edit_; }
    HWND Window() const { return bar_; }
    HWND RecentButton() const { return recent_; }
    bool Owns(HWND window) const { return window && (window == bar_ || window == edit_ || window == recent_); }
    bool Editing() const { return editing_; }
    void BeginEdit(bool selectAll);
    void EndEdit();

private:
    struct Segment {
        std::wstring label;
        size_t endOffset;
    };
    struct Box {
        int segment;
        RECT area;
    };

    static LRESULT CALLBACK Procedure(HWND window, UINT msg, WPARAM w, LPARAM l);
    static LRESULT CALLBACK EditProcedure(HWND window, UINT msg, WPARAM w, LPARAM l,
                                          UINT_PTR subclass, DWORD_PTR data);
    static LRESULT CALLBACK RecentHostProcedure(HWND window, UINT msg, WPARAM w, LPARAM l,
                                                UINT_PTR subclass, DWORD_PTR data);
    LRESULT Handle(UINT msg, WPARAM w, LPARAM l);
    void BuildSegments();
    void Relayout();
    void Paint(HDC dc) const;
    int Px(int units) const { return MulDiv(units, dpi_, USER_DEFAULT_SCREEN_DPI); }
    int HitTest(POINT point) const;
    void CancelClick();
    void Activate(int box, UINT action = PathBarNavigate);
    void NotifyNavigation(int segment, UINT action) const;

    HWND bar_ = nullptr, edit_ = nullptr, recent_ = nullptr, recentHost_ = nullptr;
    HFONT font_ = nullptr; // Owned by the main window.
    HFONT underlineFont_ = nullptr;
    UINT dpi_ = USER_DEFAULT_SCREEN_DPI;
    int editId_ = 0;
    std::wstring parsingPath_, displayPath_;
    std::vector<Segment> segments_;
    std::vector<Box> boxes_;
    int pressed_ = -1, middlePressed_ = -1, pending_ = -1, hovered_ = -1, focused_ = -1;
    bool editing_ = false, trackingMouse_ = false, active_ = false;
};
