#pragma once

#include <windows.h>

#include <string>
#include <string_view>

namespace DiffFiles {
enum class Encoding { Utf8, Utf8Bom, Utf16LE, Utf16BE, Ansi };

struct Document {
    std::wstring path;
    std::string bytes;
    BY_HANDLE_FILE_INFORMATION info{};
    Encoding encoding = Encoding::Utf8;
    std::wstring newline = L"\r\n";
    bool editable = false;
};

HRESULT Load(const std::wstring& path, Document& document, std::wstring& text);
bool SameFile(const Document& left, const Document& right);
// Write the caller's line endings using the file's original text encoding.
HRESULT Save(Document& document, std::wstring_view text, std::wstring& recoveredFile);
}
