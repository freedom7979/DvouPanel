#pragma once

#include "Places.h"

#include <windows.h>

class LocationInput {
public:
    bool Attach(HWND combo, const std::vector<Place>& places);
    void Reset();

private:
    HWND combo_ = nullptr;
    const std::vector<Place>* places_ = nullptr;
    std::wstring query_;
    ULONGLONG lastInput_ = 0;

    static LRESULT CALLBACK Procedure(HWND window, UINT message, WPARAM w, LPARAM l,
                                      UINT_PTR subclass, DWORD_PTR context);
    bool OnCharacter(wchar_t character);
    int FindMatch() const;
};
