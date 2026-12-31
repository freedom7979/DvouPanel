#include "LocationInput.h"

#include <commctrl.h>

namespace {
constexpr UINT_PTR subclassId = 1;
constexpr ULONGLONG searchPause = 1800;
}

bool LocationInput::Attach(HWND combo, const std::vector<Place>& places) {
    COMBOBOXINFO info{};
    info.cbSize = sizeof(info);
    if (!GetComboBoxInfo(combo, &info) || !info.hwndList) return false;
    const auto context = reinterpret_cast<DWORD_PTR>(this);
    if (!SetWindowSubclass(combo, Procedure, subclassId, context)) return false;
    if (!SetWindowSubclass(info.hwndList, Procedure, subclassId, context)) {
        RemoveWindowSubclass(combo, Procedure, subclassId);
        return false;
    }
    combo_ = combo;
    places_ = &places;
    return true;
}

void LocationInput::Reset() {
    query_.clear();
    lastInput_ = 0;
}

int LocationInput::FindMatch() const {
    if (query_.empty()) return CB_ERR;
    const auto count = SendMessageW(combo_, CB_GETCOUNT, 0, 0);
    int contains = CB_ERR;
    for (int item = 0; item < count; ++item) {
        const auto index = static_cast<size_t>(SendMessageW(combo_, CB_GETITEMDATA, item, 0));
        if (index >= places_->size()) continue;
        const auto& name = (*places_)[index].name;
        const auto matches = [&](DWORD direction) {
            // The invariant locale treats Czech letters with accents as search equivalents.
            return FindNLSStringEx(LOCALE_NAME_INVARIANT, direction | NORM_IGNORECASE | NORM_IGNORENONSPACE,
                                   name.c_str(), static_cast<int>(name.size()), query_.c_str(),
                                   static_cast<int>(query_.size()), nullptr, nullptr, nullptr, 0) >= 0;
        };
        if (matches(FIND_STARTSWITH)) return item;
        if (contains == CB_ERR && matches(FIND_FROMSTART)) contains = item;
    }
    return contains;
}

bool LocationInput::OnCharacter(wchar_t character) {
    if (character != L'\b' && (character < L' ' || character == 0x7f)) return false;
    if (!SendMessageW(combo_, CB_GETDROPPEDSTATE, 0, 0)) return false;
    const auto now = GetTickCount64();
    if (character == L'\b') {
        if (query_.empty()) return true;
        if (query_.size() >= 2 && IS_SURROGATE_PAIR(query_[query_.size() - 2], query_.back())) query_.pop_back();
        query_.pop_back();
    } else {
        if (now - lastInput_ > searchPause) query_.clear();
        query_ += character;
    }
    lastInput_ = now;
    SendMessageW(combo_, CB_SETCURSEL, FindMatch(), 0);
    return true;
}

LRESULT CALLBACK LocationInput::Procedure(HWND window, UINT message, WPARAM w, LPARAM l,
                                          UINT_PTR, DWORD_PTR context) {
    auto& input = *reinterpret_cast<LocationInput*>(context);
    if (message == WM_CHAR && input.OnCharacter(static_cast<wchar_t>(w))) return 0;
    return DefSubclassProc(window, message, w, l);
}
