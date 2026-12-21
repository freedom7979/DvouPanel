#include "DiffFileSave.h"
#include "Viewer.h"

#include <array>
#include <string_view>
#include <utility>

namespace DiffFiles {
namespace {
constexpr DWORD maxFileBytes = 16 * 1024 * 1024;
constexpr DWORD sharing = FILE_SHARE_READ | FILE_SHARE_DELETE;

struct File {
    HANDLE handle = INVALID_HANDLE_VALUE;
    ~File() { Close(); }
    void Close() {
        if (handle != INVALID_HANDLE_VALUE) CloseHandle(handle);
        handle = INVALID_HANDLE_VALUE;
    }
};

HRESULT Error() {
    const DWORD code = GetLastError();
    return HRESULT_FROM_WIN32(code ? code : ERROR_GEN_FAILURE);
}

HRESULT ReadSnapshot(HANDLE file, BY_HANDLE_FILE_INFORMATION& info, std::string& bytes) {
    if (!GetFileInformationByHandle(file, &info)) return Error();
    if (info.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY || GetFileType(file) != FILE_TYPE_DISK)
        return HRESULT_FROM_WIN32(ERROR_DIRECTORY);
    if (info.nFileSizeHigh || info.nFileSizeLow > maxFileBytes)
        return HRESULT_FROM_WIN32(ERROR_FILE_TOO_LARGE);
    bytes.resize(info.nFileSizeLow);
    for (DWORD total = 0; total < info.nFileSizeLow;) {
        DWORD received = 0;
        if (!ReadFile(file, bytes.data() + total, info.nFileSizeLow - total, &received, nullptr))
            return Error();
        if (!received) return HRESULT_FROM_WIN32(ERROR_HANDLE_EOF);
        total += received;
    }
    return S_OK;
}

bool KnownIdentity(const BY_HANDLE_FILE_INFORMATION& info) {
    return info.nFileIndexHigh || info.nFileIndexLow;
}

bool SameIdentity(const BY_HANDLE_FILE_INFORMATION& left, const BY_HANDLE_FILE_INFORMATION& right) {
    return KnownIdentity(left) && KnownIdentity(right) &&
           left.dwVolumeSerialNumber == right.dwVolumeSerialNumber &&
           left.nFileIndexHigh == right.nFileIndexHigh && left.nFileIndexLow == right.nFileIndexLow;
}

Encoding DetectEncoding(std::string_view bytes) {
    if (bytes.substr(0, 3) == "\xEF\xBB\xBF") return Encoding::Utf8Bom;
    if (bytes.substr(0, 2) == "\xFF\xFE") return Encoding::Utf16LE;
    if (bytes.substr(0, 2) == "\xFE\xFF") return Encoding::Utf16BE;
    if (!bytes.empty() &&
        !MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, bytes.data(), static_cast<int>(bytes.size()),
                             nullptr, 0))
        return Encoding::Ansi;
    return Encoding::Utf8;
}

std::wstring DetectNewline(std::wstring_view text) {
    constexpr std::array<std::wstring_view, 3> endings{L"\r\n", L"\n", L"\r"};
    std::array<size_t, endings.size()> counts{};
    for (size_t i = 0; i < text.size(); ++i) {
        if (text[i] == L'\r') {
            if (i + 1 < text.size() && text[i + 1] == L'\n') {
                ++counts[0];
                ++i;
            } else {
                ++counts[2];
            }
        } else if (text[i] == L'\n') {
            ++counts[1];
        }
    }
    size_t winner = 0;
    for (size_t i = 1; i < counts.size(); ++i)
        if (counts[i] > counts[winner]) winner = i;
    return std::wstring(endings[winner]);
}

HRESULT Encode(Encoding encoding, std::wstring_view text, std::string& bytes) {
    if (encoding == Encoding::Utf16LE || encoding == Encoding::Utf16BE) {
        const bool little = encoding == Encoding::Utf16LE;
        bytes = little ? "\xFF\xFE" : "\xFE\xFF";
        for (const wchar_t value : text) {
            const auto low = static_cast<char>(value & 0xFF);
            const auto high = static_cast<char>(value >> 8);
            bytes.push_back(little ? low : high);
            bytes.push_back(little ? high : low);
        }
        return S_OK;
    }
    bytes = encoding == Encoding::Utf8Bom ? "\xEF\xBB\xBF" : "";
    if (text.empty()) return S_OK;
    const auto prefix = bytes.size();
    // Some Windows installations use UTF-8 as their active code page.
    const bool ansi = encoding == Encoding::Ansi && GetACP() != CP_UTF8;
    const UINT page = ansi ? CP_ACP : CP_UTF8;
    const DWORD flags = ansi ? WC_NO_BEST_FIT_CHARS : WC_ERR_INVALID_CHARS;
    BOOL substituted = FALSE;
    const int length = WideCharToMultiByte(page, flags, text.data(), static_cast<int>(text.size()),
                                          nullptr, 0, nullptr, ansi ? &substituted : nullptr);
    if (!length) return Error();
    if (substituted) return HRESULT_FROM_WIN32(ERROR_NO_UNICODE_TRANSLATION);
    bytes.resize(prefix + length);
    if (!WideCharToMultiByte(page, flags, text.data(), static_cast<int>(text.size()),
                             bytes.data() + prefix, length, nullptr, ansi ? &substituted : nullptr))
        return Error();
    return substituted ? HRESULT_FROM_WIN32(ERROR_NO_UNICODE_TRANSLATION) : S_OK;
}

HRESULT WriteAll(HANDLE file, const std::string& bytes) {
    for (size_t offset = 0; offset < bytes.size();) {
        const DWORD length = static_cast<DWORD>(bytes.size() - offset);
        DWORD written = 0;
        if (!WriteFile(file, bytes.data() + offset, length, &written, nullptr)) return Error();
        if (!written) return HRESULT_FROM_WIN32(ERROR_WRITE_FAULT);
        offset += written;
    }
    return FlushFileBuffers(file) ? S_OK : Error();
}

bool StillOriginal(const Document& document, HANDLE file, bool verifyBytes) {
    BY_HANDLE_FILE_INFORMATION now{};
    if (!GetFileInformationByHandle(file, &now) ||
        now.dwFileAttributes & (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_REPARSE_POINT) ||
        !SameIdentity(document.info, now) || document.info.nFileSizeHigh != now.nFileSizeHigh ||
        document.info.nFileSizeLow != now.nFileSizeLow ||
        CompareFileTime(&document.info.ftLastWriteTime, &now.ftLastWriteTime) != 0)
        return false;
    if (!verifyBytes) return true;
    std::string bytes;
    return SUCCEEDED(ReadSnapshot(file, now, bytes)) && bytes == document.bytes;
}

constexpr HRESULT changed = HRESULT_FROM_WIN32(ERROR_FILE_INVALID);
}

HRESULT Load(const std::wstring& path, Document& document, std::wstring& text) {
    File source{CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr,
                            OPEN_EXISTING, FILE_FLAG_SEQUENTIAL_SCAN, nullptr)};
    if (source.handle == INVALID_HANDLE_VALUE) return Error();
    HRESULT result = ReadSnapshot(source.handle, document.info, document.bytes);
    if (FAILED(result)) return result;
    result = LoadViewerText(path, text);
    if (FAILED(result)) return result;
    document.path = path;
    document.encoding = DetectEncoding(document.bytes);
    document.newline = DetectNewline(text);

    // Follow links for reading the comparison. Replace only a regular file
    // whose opened identity we can validate later.
    const DWORD attributes = GetFileAttributesW(path.c_str());
    document.editable = attributes != INVALID_FILE_ATTRIBUTES &&
        !(attributes & (FILE_ATTRIBUTE_REPARSE_POINT | FILE_ATTRIBUTE_READONLY)) &&
        KnownIdentity(document.info);
    return S_OK;
}

bool SameFile(const Document& left, const Document& right) {
    return SameIdentity(left.info, right.info) || !_wcsicmp(left.path.c_str(), right.path.c_str());
}

HRESULT Save(Document& document, std::wstring_view text, std::wstring& recoveredFile) {
    constexpr DWORD openLeaf = FILE_FLAG_OPEN_REPARSE_POINT;
    recoveredFile.clear();
    if (!document.editable) return HRESULT_FROM_WIN32(ERROR_NOT_SUPPORTED);
    std::string bytes;
    HRESULT result = Encode(document.encoding, text, bytes);
    if (FAILED(result)) return result;
    if (bytes.size() > maxFileBytes) return HRESULT_FROM_WIN32(ERROR_FILE_TOO_LARGE);
    if (bytes == document.bytes) return S_FALSE;

    File original{CreateFileW(document.path.c_str(), GENERIC_READ, sharing, nullptr,
                              OPEN_EXISTING, openLeaf, nullptr)};
    if (original.handle == INVALID_HANDLE_VALUE) {
        const DWORD code = GetLastError();
        return code == ERROR_FILE_NOT_FOUND || code == ERROR_PATH_NOT_FOUND ? changed : Error();
    }
    if (!StillOriginal(document, original.handle, true)) return changed;

    GUID id{};
    result = CoCreateGuid(&id);
    if (FAILED(result)) return result;
    wchar_t suffix[40]{};
    if (!StringFromGUID2(id, suffix, ARRAYSIZE(suffix))) return E_UNEXPECTED;
    const auto directory = document.path.substr(0, document.path.find_last_of(L"\\/") + 1);
    const auto temporary = directory + L"~DvouPanel-" + suffix + L".tmp";
    const auto backup = directory + L"~DvouPanel-" + suffix + L".bak";
    File staged{CreateFileW(temporary.c_str(), GENERIC_WRITE, 0, nullptr,
                           CREATE_NEW, FILE_ATTRIBUTE_NORMAL, nullptr)};
    if (staged.handle == INVALID_HANDLE_VALUE) return Error();
    result = WriteAll(staged.handle, bytes);
    BY_HANDLE_FILE_INFORMATION writtenInfo{};
    if (SUCCEEDED(result) && !GetFileInformationByHandle(staged.handle, &writtenInfo)) result = Error();
    staged.Close();
    if (FAILED(result)) {
        DeleteFileW(temporary.c_str());
        return result;
    }

    File latest{CreateFileW(document.path.c_str(), FILE_READ_ATTRIBUTES, sharing, nullptr,
                           OPEN_EXISTING, openLeaf, nullptr)};
    if (latest.handle == INVALID_HANDLE_VALUE || !StillOriginal(document, latest.handle, false)) {
        DeleteFileW(temporary.c_str());
        return changed;
    }
    latest.Close();
    original.Close();
    if (!ReplaceFileW(document.path.c_str(), temporary.c_str(), backup.c_str(), 0, nullptr, nullptr)) {
        result = Error();
        if (GetFileAttributesW(backup.c_str()) != INVALID_FILE_ATTRIBUTES) recoveredFile = backup;
        // Prefer leaving both copies intact if the replacement moved a name before failing.
        if (recoveredFile.empty()) DeleteFileW(temporary.c_str());
        return result;
    }

    File replaced{CreateFileW(backup.c_str(), GENERIC_READ, sharing, nullptr,
                             OPEN_EXISTING, openLeaf, nullptr)};
    File current{CreateFileW(document.path.c_str(), FILE_READ_ATTRIBUTES, sharing, nullptr,
                            OPEN_EXISTING, openLeaf, nullptr)};
    BY_HANDLE_FILE_INFORMATION currentInfo{};
    const bool ours = current.handle != INVALID_HANDLE_VALUE &&
        GetFileInformationByHandle(current.handle, &currentInfo) && SameIdentity(writtenInfo, currentInfo);
    const bool replacedExpected = replaced.handle != INVALID_HANDLE_VALUE &&
        StillOriginal(document, replaced.handle, true);
    replaced.Close();
    current.Close();
    if (!replacedExpected) {
        if (ours && ReplaceFileW(document.path.c_str(), backup.c_str(), nullptr, 0, nullptr, nullptr))
            return changed;
        recoveredFile = backup;
        return changed;
    }
    if (!DeleteFileW(backup.c_str())) recoveredFile = backup;
    if (!ours) return changed;
    document.info = currentInfo;
    document.bytes = std::move(bytes);
    return S_OK;
}
}
