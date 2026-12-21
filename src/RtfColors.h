#pragma once

#include <windows.h>

#include <initializer_list>
#include <string>

namespace RtfColors {

inline std::string Table(std::initializer_list<COLORREF> colors) {
    std::string table = "{\\colortbl;";
    for (const COLORREF color : colors) {
        table += "\\red" + std::to_string(GetRValue(color)) + "\\green" +
            std::to_string(GetGValue(color)) + "\\blue" + std::to_string(GetBValue(color)) + ';';
    }
    return table + '}';
}

inline void Replace(std::string& rtf, const std::string& table) {
    const auto start = rtf.find("{\\colortbl;");
    if (start == rtf.npos) return;
    const auto end = rtf.find('}', start);
    if (end != rtf.npos) rtf.replace(start, end - start + 1, table);
}

}
