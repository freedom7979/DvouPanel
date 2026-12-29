#include "Registry.h"

#include <objbase.h>

#include <algorithm>
#include <cstring>
#include <iterator>
#include <limits>
#include <memory>
#include <new>
#include <utility>

namespace Registry {
namespace {
struct Hive {
    PCWSTR name;
    PCWSTR alias;
    HKEY handle;
};

const Hive hives[]{
    {L"HKEY_CLASSES_ROOT", L"HKCR", HKEY_CLASSES_ROOT},
    {L"HKEY_CURRENT_USER", L"HKCU", HKEY_CURRENT_USER},
    {L"HKEY_LOCAL_MACHINE", L"HKLM", HKEY_LOCAL_MACHINE},
    {L"HKEY_USERS", L"HKU", HKEY_USERS},
    {L"HKEY_CURRENT_CONFIG", L"HKCC", HKEY_CURRENT_CONFIG},
};

constexpr std::wstring_view rootPrefix(Root);
constexpr size_t maxKeyName = 255;
constexpr size_t maxValueName = 16383;
constexpr size_t maxRegistryPath = 32767;
constexpr DWORD maxValueBytes = 1024 * 1024;
constexpr size_t previewCharacters = 4096;

struct CloseKey {
    void operator()(std::remove_pointer_t<HKEY>* key) const {
        for (const auto& hive : hives) {
            if (hive.handle == key) return;
        }
        RegCloseKey(key);
    }
};
using Key = std::unique_ptr<std::remove_pointer_t<HKEY>, CloseKey>;

bool Equal(std::wstring_view a, std::wstring_view b) {
    if (a.size() != b.size()) return false;
    return a.empty() || CompareStringOrdinal(a.data(), static_cast<int>(a.size()),
                                            b.data(), static_cast<int>(b.size()), TRUE) == CSTR_EQUAL;
}

bool ValidKeyName(std::wstring_view name) {
    return !name.empty() && name.size() <= maxKeyName && name.find(L'\\') == name.npos &&
        name.find(L'\0') == name.npos;
}

bool ValidValueName(std::wstring_view name) {
    return name.size() <= maxValueName && name.find(L'\0') == name.npos;
}

const Hive* FindHive(std::wstring_view name) {
    for (const auto& hive : hives) {
        if (Equal(name, hive.name) || Equal(name, hive.alias)) return &hive;
    }
    return nullptr;
}

struct Location {
    const Hive* hive;
    std::wstring_view subkey;
};

Location Locate(std::wstring_view canonical) {
    if (canonical.size() <= rootPrefix.size()) return {};
    const auto location = canonical.substr(rootPrefix.size() + 1);
    const auto separator = location.find(L'\\');
    return {FindHive(location.substr(0, separator)),
            separator == location.npos ? std::wstring_view{} : location.substr(separator + 1)};
}

LSTATUS OpenRaw(HKEY parent, PCWSTR path, DWORD options, REGSAM access, Key& key) {
    HKEY raw = nullptr;
    const auto status = RegOpenKeyExW(parent, path, options, access, &raw);
    if (status == ERROR_SUCCESS) key.reset(raw);
    return status;
}

bool IsRegistryLink(HKEY key) {
    DWORD type = REG_NONE;
    return RegQueryValueExW(key, L"SymbolicLinkValue", nullptr, &type, nullptr, nullptr) == ERROR_SUCCESS &&
           type == REG_LINK;
}

LSTATUS OpenChecked(HKEY parent, PCWSTR leaf, REGSAM access, Key& key) {
    const auto status = OpenRaw(parent, leaf, REG_OPTION_OPEN_LINK, access | KEY_QUERY_VALUE, key);
    if (status == ERROR_SUCCESS && IsRegistryLink(key.get())) return ERROR_NOT_SUPPORTED;
    return status;
}

LSTATUS OpenForMutation(const Location& location, REGSAM access, Key& key) {
    if (!location.hive) return ERROR_INVALID_NAME;
    if (location.subkey.empty()) return OpenRaw(location.hive->handle, L"", 0, access, key);

    // Keep every path component on the requested branch. A registry link can point outside it.
    HKEY parent = location.hive->handle;
    auto remaining = location.subkey;
    while (!remaining.empty()) {
        const auto separator = remaining.find(L'\\');
        const std::wstring leaf(remaining.substr(0, separator));
        Key next;
        const bool last = separator == remaining.npos;
        const auto status = OpenChecked(parent, leaf.c_str(), last ? access : KEY_QUERY_VALUE, next);
        if (status != ERROR_SUCCESS) return status;
        key = std::move(next);
        if (last) return ERROR_SUCCESS;
        parent = key.get();
        remaining.remove_prefix(separator + 1);
    }
    return ERROR_INVALID_NAME;
}

bool Cancelled(const std::atomic<bool>* cancel) {
    return cancel && cancel->load(std::memory_order_relaxed);
}

LSTATUS ReadRawValue(HKEY key, PCWSTR name, DWORD& type, std::vector<BYTE>& bytes,
                     DWORD limit = maxValueBytes) {
    for (int attempt = 0; attempt < 3; ++attempt) {
        DWORD length = 0;
        auto status = RegQueryValueExW(key, name, nullptr, &type, nullptr, &length);
        if (status != ERROR_SUCCESS) return status;
        if (length > limit) return ERROR_FILE_TOO_LARGE;
        bytes.resize(std::max<DWORD>(length, 1));
        status = RegQueryValueExW(key, name, nullptr, &type, bytes.data(), &length);
        if (status == ERROR_MORE_DATA) continue;
        if (status == ERROR_SUCCESS) bytes.resize(length);
        return status;
    }
    return ERROR_MORE_DATA;
}

std::wstring WideValue(const std::vector<BYTE>& data) {
    std::wstring text(data.size() / sizeof(wchar_t), L'\0');
    if (!text.empty()) std::memcpy(text.data(), data.data(), text.size() * sizeof(wchar_t));
    return text;
}

constexpr wchar_t hexDigits[] = L"0123456789ABCDEF";

std::wstring HexNumber(ULONGLONG number, size_t digits) {
    std::wstring text(digits + 2, L'0');
    text[1] = L'x';
    for (size_t i = text.size(); i-- > 2;) {
        text[i] = hexDigits[number & 0xF];
        number >>= 4;
    }
    return text;
}

template<typename Number>
std::wstring FormatNumber(const std::vector<BYTE>& data, bool preview) {
    if (data.size() != sizeof(Number)) return {};
    Number number{};
    std::memcpy(&number, data.data(), sizeof(number));
    auto formatted = HexNumber(number, sizeof(Number) * 2);
    if (preview) formatted += L" (" + std::to_wstring(number) + L")";
    return formatted;
}

std::wstring HexBytes(const std::vector<BYTE>& data, size_t limit) {
    const auto count = std::min(data.size(), limit);
    std::wstring result;
    result.reserve(count * 3);
    for (size_t i = 0; i < count; ++i) {
        if (i) result.push_back(L' ');
        result.push_back(hexDigits[data[i] >> 4]);
        result.push_back(hexDigits[data[i] & 0xF]);
    }
    if (count < data.size()) result += L" …";
    return result;
}

bool MultiStringText(const std::wstring& storage, PCWSTR separator, std::wstring& text, bool editing) {
    if (storage.empty() || storage.back() != L'\0') return false;
    if (storage.size() == 1) return storage.front() == L'\0';
    if (storage[storage.size() - 2] != L'\0') return false;
    const size_t last = storage.size() - 1;
    if (last == 1 && storage.front() == L'\0') return true;
    size_t position = 0;
    while (position < last) {
        const size_t end = storage.find(L'\0', position);
        if (end == position || end >= last) return false;
        const std::wstring_view item(storage.data() + position, end - position);
        if (editing && item.find_first_of(L"\r\n") != item.npos) return false;
        if (position) text += separator;
        text += item;
        position = end + 1;
    }
    return true;
}

std::wstring FormatData(DWORD type, const std::vector<BYTE>& data, size_t limit) {
    std::wstring text;
    switch (type) {
    case REG_SZ:
    case REG_EXPAND_SZ:
    case REG_LINK:
        text = WideValue(data);
        if (const auto end = text.find(L'\0'); end != text.npos) text.resize(end);
        break;
    case REG_MULTI_SZ:
        if (!MultiStringText(WideValue(data), L" | ", text, false))
            return HexBytes(data, limit / 3);
        break;
    case REG_DWORD:
        text = FormatNumber<DWORD>(data, true);
        break;
    case REG_QWORD:
        text = FormatNumber<ULONGLONG>(data, true);
        break;
    default:
        return HexBytes(data, limit / 3);
    }
    if (text.size() > limit) {
        text.resize(limit);
        text += L" …";
    }
    return text;
}

bool FormatEditable(DWORD type, const std::vector<BYTE>& bytes, std::wstring& text) {
    switch (type) {
    case REG_SZ:
    case REG_EXPAND_SZ: {
        if (bytes.size() % sizeof(wchar_t)) return false;
        auto value = WideValue(bytes);
        if (value.empty() || value.find(L'\0') != value.size() - 1) return false;
        value.pop_back();
        text = std::move(value);
        return true;
    }
    case REG_MULTI_SZ:
        return bytes.size() % sizeof(wchar_t) == 0 && MultiStringText(WideValue(bytes), L"\r\n", text, true);
    case REG_DWORD:
        text = FormatNumber<DWORD>(bytes, false);
        return !text.empty();
    case REG_QWORD:
        text = FormatNumber<ULONGLONG>(bytes, false);
        return !text.empty();
    case REG_BINARY:
        text = HexBytes(bytes, bytes.size());
        return true;
    default:
        return false;
    }
}

int Digit(wchar_t character) {
    if (character >= L'0' && character <= L'9') return character - L'0';
    if (character >= L'a' && character <= L'f') return character - L'a' + 10;
    if (character >= L'A' && character <= L'F') return character - L'A' + 10;
    return -1;
}

template<typename Number>
bool EncodeNumber(std::wstring_view text, std::vector<BYTE>& bytes) {
    const auto first = text.find_first_not_of(L" \t\r\n");
    if (first == text.npos) return false;
    const auto last = text.find_last_not_of(L" \t\r\n");
    text = text.substr(first, last - first + 1);
    unsigned base = 10;
    if (text.size() >= 2 && text[0] == L'0' && (text[1] == L'x' || text[1] == L'X')) {
        text.remove_prefix(2);
        base = 16;
    }
    if (text.empty()) return false;
    Number number = 0;
    for (const auto character : text) {
        const auto digit = Digit(character);
        if (digit < 0 || static_cast<unsigned>(digit) >= base) return false;
        const auto value = static_cast<Number>(digit);
        if (number > (std::numeric_limits<Number>::max() - value) / base) return false;
        number = number * base + value;
    }
    bytes.resize(sizeof(number));
    std::memcpy(bytes.data(), &number, sizeof(number));
    return true;
}

bool EncodeBinary(std::wstring_view text, std::vector<BYTE>& bytes) {
    while (!text.empty()) {
        const size_t start = text.find_first_not_of(L" \t\r\n");
        if (start == text.npos) return true;
        text.remove_prefix(start);
        const size_t end = text.find_first_of(L" \t\r\n");
        const auto part = text.substr(0, end);
        if (part.size() != 2 || Digit(part[0]) < 0 || Digit(part[1]) < 0) return false;
        if (bytes.size() == maxValueBytes) return false;
        bytes.push_back(static_cast<BYTE>(Digit(part[0]) * 16 + Digit(part[1])));
        if (end == text.npos) return true;
        text.remove_prefix(end);
    }
    return true;
}

bool EncodeValue(DWORD type, std::wstring_view text, std::vector<BYTE>& bytes) {
    if (text.find(L'\0') != text.npos) return false;
    if (type == REG_DWORD) return EncodeNumber<DWORD>(text, bytes);
    if (type == REG_QWORD) return EncodeNumber<ULONGLONG>(text, bytes);
    if (type == REG_BINARY) return EncodeBinary(text, bytes);
    if (text.size() > maxValueBytes / sizeof(wchar_t)) return false;

    std::wstring storage;
    if (type == REG_MULTI_SZ) {
        while (!text.empty()) {
            const auto end = text.find_first_of(L"\r\n");
            const auto line = text.substr(0, end);
            if (line.empty()) return false;
            storage += line;
            storage.push_back(L'\0');
            if (end == text.npos) break;
            const auto newline = text[end] == L'\r' && end + 1 < text.size() && text[end + 1] == L'\n' ? 2 : 1;
            text.remove_prefix(end + newline);
        }
        if (storage.empty()) storage.push_back(L'\0');
    } else {
        storage = text;
    }
    storage.push_back(L'\0');
    const auto length = storage.size() * sizeof(wchar_t);
    if (length > maxValueBytes) return false;
    bytes.resize(length);
    std::memcpy(bytes.data(), storage.data(), length);
    return true;
}

LSTATUS EnumerateKeys(HKEY key, std::vector<std::wstring>& names, const std::atomic<bool>* cancel) {
    for (DWORD i = 0; !Cancelled(cancel); ++i) {
        wchar_t name[maxKeyName + 1]{};
        DWORD length = static_cast<DWORD>(std::size(name));
        const auto status = RegEnumKeyExW(key, i, name, &length, nullptr, nullptr, nullptr, nullptr);
        if (status == ERROR_NO_MORE_ITEMS) return ERROR_SUCCESS;
        if (status != ERROR_SUCCESS) return status;
        names.emplace_back(name, length);
    }
    return ERROR_CANCELLED;
}

LSTATUS EnumerateValues(HKEY key, std::vector<Entry>& entries, const std::atomic<bool>* cancel,
                        std::wstring_view dataQuery) {
    std::vector<wchar_t> name(maxValueName + 1);
    std::vector<BYTE> bytes;
    for (DWORD i = 0; !Cancelled(cancel); ++i) {
        DWORD nameLength = static_cast<DWORD>(name.size());
        DWORD type = REG_NONE;
        auto status = RegEnumValueW(key, i, name.data(), &nameLength, nullptr, &type, nullptr, nullptr);
        if (status == ERROR_NO_MORE_ITEMS) return ERROR_SUCCESS;
        if (status != ERROR_SUCCESS) return status;
        status = ReadRawValue(key, name.data(), type, bytes);
        if (status == ERROR_FILE_NOT_FOUND) continue;
        Entry entry{std::wstring(name.data(), nameLength), false, type, L"…"};
        if (status == ERROR_SUCCESS) {
            entry.data = FormatData(type, bytes, dataQuery.empty() ? previewCharacters : maxValueBytes * size_t{3});
            if (!dataQuery.empty() && !entry.data.empty()) {
                entry.dataMatches = FindStringOrdinal(FIND_FROMSTART, entry.data.data(),
                    static_cast<int>(entry.data.size()), dataQuery.data(), static_cast<int>(dataQuery.size()), TRUE) >= 0;
                if (entry.data.size() > previewCharacters) {
                    entry.data.resize(previewCharacters);
                    entry.data += L" …";
                }
            }
        }
        entries.push_back(std::move(entry));
    }
    return ERROR_CANCELLED;
}

LSTATUS RemoveSubtree(HKEY parent, PCWSTR name, bool remove, unsigned depth) {
    if (depth > 512) return ERROR_INVALID_NAME;
    Key key;
    const auto opened = OpenChecked(parent, name, KEY_ENUMERATE_SUB_KEYS | DELETE, key);
    if (opened != ERROR_SUCCESS) return opened;
    std::vector<std::wstring> children;
    const auto enumerated = EnumerateKeys(key.get(), children, nullptr);
    if (enumerated != ERROR_SUCCESS) return enumerated;
    for (const auto& child : children) {
        const auto status = RemoveSubtree(key.get(), child.c_str(), remove, depth + 1);
        if (status != ERROR_SUCCESS) return status;
    }
    return remove ? RegDeleteKeyW(parent, name) : ERROR_SUCCESS;
}

std::wstring ExportFilePath(const std::wstring& path) {
    if (path.size() < MAX_PATH || path.rfind(L"\\\\?\\", 0) == 0) return path;
    if (path.rfind(L"\\\\", 0) == 0) return L"\\\\?\\UNC\\" + path.substr(2);
    return L"\\\\?\\" + path;
}

class ExportWriter {
public:
    explicit ExportWriter(std::wstring path) : path_(std::move(path)) {
        buffer_.reserve(bufferSize);
        file_ = CreateFileW(path_.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, nullptr);
        if (file_ == INVALID_HANDLE_VALUE) status_ = GetLastError();
        else ownsPath_ = true;
    }

    ~ExportWriter() {
        if (file_ != INVALID_HANDLE_VALUE) CloseHandle(file_);
        if (ownsPath_) DeleteFileW(path_.c_str());
    }

    ExportWriter(const ExportWriter&) = delete;
    ExportWriter& operator=(const ExportWriter&) = delete;

    LSTATUS Status() const { return status_; }

    void Text(std::wstring_view text) {
        if (status_ != ERROR_SUCCESS) return;
        buffer_ += text;
        if (buffer_.size() >= bufferSize) Flush();
    }

    LSTATUS Commit(const std::wstring& destination) {
        Flush();
        if (status_ == ERROR_SUCCESS && !FlushFileBuffers(file_)) status_ = GetLastError();
        if (file_ != INVALID_HANDLE_VALUE) CloseHandle(file_);
        file_ = INVALID_HANDLE_VALUE;
        if (status_ != ERROR_SUCCESS) return status_;
        if (!MoveFileExW(path_.c_str(), destination.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH))
            return GetLastError();
        ownsPath_ = false;
        return ERROR_SUCCESS;
    }

private:
    void Flush() {
        if (status_ != ERROR_SUCCESS || buffer_.empty()) return;
        DWORD written = 0;
        const auto requested = static_cast<DWORD>(buffer_.size() * sizeof(wchar_t));
        if (!WriteFile(file_, buffer_.data(), requested, &written, nullptr)) status_ = GetLastError();
        else if (written != requested) status_ = ERROR_WRITE_FAULT;
        buffer_.clear();
    }

    static constexpr size_t bufferSize = 32768;
    std::wstring path_;
    std::wstring buffer_;
    HANDLE file_ = INVALID_HANDLE_VALUE;
    LSTATUS status_ = ERROR_SUCCESS;
    bool ownsPath_ = false;
};

void QuoteExportText(ExportWriter& writer, std::wstring_view text) {
    writer.Text(L"\"");
    while (!text.empty()) {
        const auto special = text.find_first_of(L"\\\"");
        writer.Text(text.substr(0, special));
        if (special == text.npos) break;
        writer.Text(text[special] == L'\\' ? L"\\\\" : L"\\\"");
        text.remove_prefix(special + 1);
    }
    writer.Text(L"\"");
}

void ExportBytes(ExportWriter& writer, DWORD type, const std::vector<BYTE>& data) {
    if (type == REG_BINARY) writer.Text(L"hex:");
    else {
        auto digits = HexNumber(type, sizeof(type) * 2);
        const auto first = digits.find_first_not_of(L'0', 2);
        writer.Text(L"hex(");
        writer.Text(first == digits.npos ? L"0" : std::wstring_view(digits).substr(first));
        writer.Text(L"):");
    }
    for (size_t i = 0; i < data.size() && writer.Status() == ERROR_SUCCESS; ++i) {
        if (i) writer.Text(i % 24 ? L"," : L",\\\r\n  ");
        const wchar_t byte[]{hexDigits[data[i] >> 4], hexDigits[data[i] & 0xF]};
        writer.Text(std::wstring_view(byte, std::size(byte)));
    }
}

LSTATUS ExportValue(ExportWriter& writer, std::wstring_view name, DWORD type, const std::vector<BYTE>& data) {
    if (name.find_first_of(L"\r\n") != name.npos) return ERROR_INVALID_NAME;
    if (name.empty()) writer.Text(L"@");
    else QuoteExportText(writer, name);
    writer.Text(L"=");
    if (type == REG_DWORD && data.size() == sizeof(DWORD)) {
        writer.Text(L"dword:");
        const auto number = FormatNumber<DWORD>(data, false);
        writer.Text(std::wstring_view(number).substr(2));
    } else if (type == REG_SZ && !data.empty() && data.size() % sizeof(wchar_t) == 0) {
        const auto text = WideValue(data);
        const auto plain = std::wstring_view(text).substr(0, text.size() - 1);
        if (text.back() == L'\0' && plain.find(L'\0') == plain.npos && plain.find_first_of(L"\r\n") == plain.npos)
            QuoteExportText(writer, plain);
        else ExportBytes(writer, type, data);
    } else ExportBytes(writer, type, data);
    writer.Text(L"\r\n");
    return writer.Status();
}

LSTATUS ExportHeading(ExportWriter& writer, std::wstring_view path) {
    if (path.find_first_of(L"\r\n") != path.npos) return ERROR_INVALID_NAME;
    writer.Text(L"[");
    writer.Text(path);
    writer.Text(L"]\r\n");
    return writer.Status();
}

LSTATUS ExportValues(ExportWriter& writer, HKEY key) {
    std::vector<wchar_t> name(maxValueName + 1);
    std::vector<BYTE> bytes;
    for (DWORD row = 0; ; ++row) {
        DWORD nameLength = static_cast<DWORD>(name.size());
        auto status = RegEnumValueW(key, row, name.data(), &nameLength, nullptr, nullptr, nullptr, nullptr);
        if (status == ERROR_NO_MORE_ITEMS) return ERROR_SUCCESS;
        if (status != ERROR_SUCCESS) return status;
        DWORD type = REG_NONE;
        status = ReadRawValue(key, name.data(), type, bytes, MAXDWORD);
        if (status != ERROR_SUCCESS) return status;
        status = ExportValue(writer, std::wstring_view(name.data(), nameLength), type, bytes);
        if (status != ERROR_SUCCESS) return status;
    }
}

LSTATUS ExportBranch(ExportWriter& writer, HKEY key, const std::wstring& path, unsigned depth) {
    if (depth > 512) return ERROR_INVALID_NAME;
    auto status = ExportHeading(writer, path);
    if (status != ERROR_SUCCESS) return status;
    status = ExportValues(writer, key);
    if (status != ERROR_SUCCESS) return status;
    writer.Text(L"\r\n");
    if (writer.Status() != ERROR_SUCCESS) return writer.Status();

    std::vector<std::wstring> children;
    status = EnumerateKeys(key, children, nullptr);
    if (status != ERROR_SUCCESS) return status;
    for (const auto& child : children) {
        Key next;
        // A .reg file cannot recreate a registry link. Never follow one outside the selected branch.
        status = OpenChecked(key, child.c_str(), KEY_ENUMERATE_SUB_KEYS, next);
        if (status != ERROR_SUCCESS) return status;
        status = ExportBranch(writer, next.get(), path + L'\\' + child, depth + 1);
        if (status != ERROR_SUCCESS) return status;
    }
    return ERROR_SUCCESS;
}
}

bool IsPath(std::wstring_view path) {
    return path.size() >= rootPrefix.size() && Equal(path.substr(0, rootPrefix.size()), rootPrefix) &&
        (path.size() == rootPrefix.size() || path[rootPrefix.size()] == L'\\');
}

std::wstring Normalize(std::wstring_view path) {
    if (path.size() > maxRegistryPath || !IsPath(path) || path.find(L'\0') != path.npos) return {};
    while (path.back() == L'\\') path.remove_suffix(1);
    if (path.size() == rootPrefix.size()) return Root;
    auto location = path.substr(rootPrefix.size() + 1);
    const auto firstSeparator = location.find(L'\\');
    const auto* hive = FindHive(location.substr(0, firstSeparator));
    if (!hive) return {};
    std::wstring result = std::wstring(Root) + L'\\' + hive->name;
    if (firstSeparator == location.npos) return result;
    auto keys = location.substr(firstSeparator + 1);
    auto remaining = keys;
    while (!remaining.empty()) {
        const auto end = remaining.find(L'\\');
        if (!ValidKeyName(remaining.substr(0, end))) return {};
        if (end == remaining.npos) break;
        remaining.remove_prefix(end + 1);
    }
    result += L'\\';
    result += keys;
    return result.size() <= maxRegistryPath ? result : std::wstring{};
}

std::wstring Parent(std::wstring_view path) {
    auto normalized = Normalize(path);
    const auto separator = normalized.rfind(L'\\');
    if (separator == normalized.npos) return {};
    normalized.resize(separator);
    return normalized;
}

std::wstring Child(std::wstring_view path, std::wstring_view name) {
    const auto normalized = Normalize(path);
    if (normalized.empty() || !ValidKeyName(name)) return {};
    return Normalize(normalized + L'\\' + std::wstring(name));
}

std::wstring Label(std::wstring_view path) {
    auto normalized = Normalize(path);
    const auto separator = normalized.rfind(L'\\');
    if (separator != normalized.npos) normalized.erase(0, separator + 1);
    return normalized;
}

bool IsHive(std::wstring_view path) {
    const auto normalized = Normalize(path);
    const auto location = Locate(normalized);
    return location.hive && location.subkey.empty();
}

HRESULT Enumerate(std::wstring_view path, std::vector<Entry>& entries,
                  const std::atomic<bool>* cancel, bool includeValues, std::wstring_view dataQuery) {
    entries.clear();
    const auto normalized = Normalize(path);
    if (Cancelled(cancel)) return HRESULT_FROM_WIN32(ERROR_CANCELLED);
    if (normalized == Root) {
        for (const auto& hive : hives) entries.push_back({hive.name, true, REG_NONE, {}});
        return S_OK;
    }
    const auto location = Locate(normalized);
    if (!location.hive) return HRESULT_FROM_WIN32(ERROR_INVALID_NAME);
    const std::wstring subkey(location.subkey);
    const DWORD options = cancel ? REG_OPTION_OPEN_LINK : 0;
    Key key;
    auto keyStatus = OpenRaw(location.hive->handle, subkey.c_str(), options, KEY_ENUMERATE_SUB_KEYS, key);
    std::vector<std::wstring> names;
    if (keyStatus == ERROR_SUCCESS) keyStatus = EnumerateKeys(key.get(), names, cancel);
    for (auto& name : names) entries.push_back({std::move(name), true, REG_NONE, {}});
    if (!includeValues || Cancelled(cancel)) {
        return HRESULT_FROM_WIN32(Cancelled(cancel) ? ERROR_CANCELLED : keyStatus);
    }

    Key valueKey;
    auto valueStatus = OpenRaw(location.hive->handle, subkey.c_str(), options, KEY_QUERY_VALUE, valueKey);
    if (valueStatus == ERROR_SUCCESS) valueStatus = EnumerateValues(valueKey.get(), entries, cancel, dataQuery);
    if (Cancelled(cancel)) return HRESULT_FROM_WIN32(ERROR_CANCELLED);
    if (keyStatus != ERROR_SUCCESS && valueStatus != ERROR_SUCCESS) return HRESULT_FROM_WIN32(keyStatus);
    return keyStatus == ERROR_SUCCESS && valueStatus == ERROR_SUCCESS ? S_OK : S_FALSE;
}

PCWSTR TypeLabel(DWORD type) {
    switch (type) {
    case REG_NONE: return L"REG_NONE";
    case REG_SZ: return L"REG_SZ";
    case REG_EXPAND_SZ: return L"REG_EXPAND_SZ";
    case REG_BINARY: return L"REG_BINARY";
    case REG_DWORD: return L"REG_DWORD";
    case REG_DWORD_BIG_ENDIAN: return L"REG_DWORD_BIG_ENDIAN";
    case REG_LINK: return L"REG_LINK";
    case REG_MULTI_SZ: return L"REG_MULTI_SZ";
    case REG_RESOURCE_LIST: return L"REG_RESOURCE_LIST";
    case REG_FULL_RESOURCE_DESCRIPTOR: return L"REG_FULL_RESOURCE_DESCRIPTOR";
    case REG_RESOURCE_REQUIREMENTS_LIST: return L"REG_RESOURCE_REQUIREMENTS_LIST";
    case REG_QWORD: return L"REG_QWORD";
    default: return L"";
    }
}

HRESULT CreateKey(std::wstring_view parent, std::wstring_view name) {
    if (!ValidKeyName(name) || Child(parent, name).empty()) return HRESULT_FROM_WIN32(ERROR_INVALID_NAME);
    const auto locationText = Normalize(parent);
    const auto location = Locate(locationText);
    Key key;
    const auto opened = OpenForMutation(location, KEY_CREATE_SUB_KEY, key);
    if (opened != ERROR_SUCCESS) return HRESULT_FROM_WIN32(opened);
    const std::wstring leaf(name);
    HKEY created = nullptr;
    DWORD disposition = 0;
    auto status = RegCreateKeyExW(key.get(), leaf.c_str(), 0, nullptr, REG_OPTION_NON_VOLATILE, KEY_READ,
                                  nullptr, &created, &disposition);
    if (status == ERROR_CHILD_MUST_BE_VOLATILE) {
        status = RegCreateKeyExW(key.get(), leaf.c_str(), 0, nullptr, REG_OPTION_VOLATILE, KEY_READ,
                                 nullptr, &created, &disposition);
    }
    if (status != ERROR_SUCCESS) return HRESULT_FROM_WIN32(status);
    RegCloseKey(created);
    return disposition == REG_CREATED_NEW_KEY ? S_OK : HRESULT_FROM_WIN32(ERROR_ALREADY_EXISTS);
}

HRESULT RenameKey(std::wstring_view path, std::wstring_view name) {
    const auto normalized = Normalize(path);
    const auto location = Locate(normalized);
    if (!location.hive || location.subkey.empty()) return HRESULT_FROM_WIN32(ERROR_ACCESS_DENIED);
    if (!ValidKeyName(name) || Child(Parent(normalized), name).empty()) return HRESULT_FROM_WIN32(ERROR_INVALID_NAME);
    const std::wstring leaf(name);
    if (Label(normalized) == name) return S_OK;
    Key key;
    const auto opened = OpenForMutation(location, KEY_WRITE | DELETE, key);
    if (opened != ERROR_SUCCESS) return HRESULT_FROM_WIN32(opened);
    const auto status = RegRenameKey(key.get(), nullptr, leaf.c_str());
    return HRESULT_FROM_WIN32(status);
}

HRESULT DeleteKey(std::wstring_view path) {
    const auto normalized = Normalize(path);
    const auto location = Locate(normalized);
    if (!location.hive || location.subkey.empty()) return HRESULT_FROM_WIN32(ERROR_ACCESS_DENIED);
    const auto parent = Parent(normalized);
    const auto leaf = Label(normalized);
    Key key;
    const auto opened = OpenForMutation(Locate(parent), KEY_ENUMERATE_SUB_KEYS, key);
    if (opened != ERROR_SUCCESS) return HRESULT_FROM_WIN32(opened);
    // Check access and registry links throughout the branch before removing its first subkey.
    const auto checked = RemoveSubtree(key.get(), leaf.c_str(), false, 0);
    if (checked != ERROR_SUCCESS) return HRESULT_FROM_WIN32(checked);
    const auto status = RemoveSubtree(key.get(), leaf.c_str(), true, 0);
    return HRESULT_FROM_WIN32(status);
}

bool EditableType(DWORD type) {
    return type == REG_SZ || type == REG_EXPAND_SZ || type == REG_MULTI_SZ ||
        type == REG_DWORD || type == REG_QWORD || type == REG_BINARY;
}

HRESULT ReadValue(std::wstring_view path, std::wstring_view name, DWORD& type, std::wstring& data) {
    data.clear();
    if (!ValidValueName(name)) return HRESULT_FROM_WIN32(ERROR_INVALID_NAME);
    const auto normalized = Normalize(path);
    const auto location = Locate(normalized);
    if (!location.hive) return HRESULT_FROM_WIN32(ERROR_INVALID_NAME);
    const std::wstring subkey(location.subkey);
    Key key;
    const auto opened = OpenRaw(location.hive->handle, subkey.c_str(), 0, KEY_QUERY_VALUE, key);
    if (opened != ERROR_SUCCESS) return HRESULT_FROM_WIN32(opened);
    const std::wstring value(name);
    std::vector<BYTE> bytes;
    const auto status = ReadRawValue(key.get(), value.c_str(), type, bytes);
    if (status != ERROR_SUCCESS) return HRESULT_FROM_WIN32(status);
    if (!EditableType(type)) return HRESULT_FROM_WIN32(ERROR_NOT_SUPPORTED);
    return FormatEditable(type, bytes, data) ? S_OK : HRESULT_FROM_WIN32(ERROR_INVALID_DATA);
}

HRESULT WriteValue(std::wstring_view path, std::wstring_view name, DWORD type, std::wstring_view data, bool create) {
    if (!ValidValueName(name)) return HRESULT_FROM_WIN32(ERROR_INVALID_NAME);
    if (!EditableType(type)) return HRESULT_FROM_WIN32(ERROR_NOT_SUPPORTED);
    const auto normalized = Normalize(path);
    const auto location = Locate(normalized);
    if (!location.hive) return HRESULT_FROM_WIN32(ERROR_INVALID_NAME);
    Key key;
    const auto opened = OpenForMutation(location, KEY_SET_VALUE | KEY_QUERY_VALUE, key);
    if (opened != ERROR_SUCCESS) return HRESULT_FROM_WIN32(opened);
    const std::wstring value(name);
    DWORD existingType = REG_NONE;
    const auto exists = RegQueryValueExW(key.get(), value.c_str(), nullptr, &existingType, nullptr, nullptr);
    if (create) {
        if (exists == ERROR_SUCCESS) return HRESULT_FROM_WIN32(ERROR_ALREADY_EXISTS);
        if (exists != ERROR_FILE_NOT_FOUND) return HRESULT_FROM_WIN32(exists);
    } else {
        if (exists != ERROR_SUCCESS) return HRESULT_FROM_WIN32(exists);
        if (existingType != type) return HRESULT_FROM_WIN32(ERROR_UNSUPPORTED_TYPE);
        std::vector<BYTE> previous;
        const auto read = ReadRawValue(key.get(), value.c_str(), existingType, previous);
        if (read != ERROR_SUCCESS) return HRESULT_FROM_WIN32(read);
        std::wstring oldText;
        if (existingType != type || !FormatEditable(type, previous, oldText))
            return HRESULT_FROM_WIN32(ERROR_INVALID_DATA);
    }
    std::vector<BYTE> bytes;
    if (!EncodeValue(type, data, bytes)) return HRESULT_FROM_WIN32(ERROR_INVALID_DATA);
    const auto status = RegSetValueExW(key.get(), value.c_str(), 0, type,
                                      bytes.data(), static_cast<DWORD>(bytes.size()));
    return HRESULT_FROM_WIN32(status);
}

HRESULT DeleteValue(std::wstring_view path, std::wstring_view name) {
    if (!ValidValueName(name)) return HRESULT_FROM_WIN32(ERROR_INVALID_NAME);
    const auto normalized = Normalize(path);
    Key key;
    const auto opened = OpenForMutation(Locate(normalized), KEY_SET_VALUE, key);
    if (opened != ERROR_SUCCESS) return HRESULT_FROM_WIN32(opened);
    const std::wstring value(name);
    const auto status = RegDeleteValueW(key.get(), value.c_str());
    return HRESULT_FROM_WIN32(status);
}

HRESULT Export(std::wstring_view path, std::optional<std::wstring_view> value, const std::wstring& filePath) {
    try {
        if (filePath.empty() || (value && !ValidValueName(*value))) return E_INVALIDARG;
        const auto normalized = Normalize(path);
        const auto location = Locate(normalized);
        if (!location.hive) return HRESULT_FROM_WIN32(ERROR_INVALID_NAME);

        Key key;
        const std::wstring subkey(location.subkey);
        const REGSAM access = value ? KEY_QUERY_VALUE : KEY_QUERY_VALUE | KEY_ENUMERATE_SUB_KEYS;
        auto status = OpenRaw(location.hive->handle, subkey.c_str(), 0, access, key);
        if (status != ERROR_SUCCESS) return HRESULT_FROM_WIN32(status);

        GUID id{};
        const HRESULT generated = CoCreateGuid(&id);
        if (FAILED(generated)) return generated;
        wchar_t suffix[40]{};
        StringFromGUID2(id, suffix, ARRAYSIZE(suffix));
        const auto temporary = filePath.substr(0, filePath.find_last_of(L"\\/") + 1) +
                               L"~DvouPanel-" + suffix + L".tmp";
        ExportWriter writer(ExportFilePath(temporary));
        if (writer.Status() != ERROR_SUCCESS) return HRESULT_FROM_WIN32(writer.Status());
        writer.Text(L"\uFEFFWindows Registry Editor Version 5.00\r\n\r\n");

        const auto keyPath = normalized.substr(rootPrefix.size() + 1);
        if (value) {
            const std::wstring name(*value);
            DWORD type = REG_NONE;
            std::vector<BYTE> data;
            status = ReadRawValue(key.get(), name.c_str(), type, data, MAXDWORD);
            if (status == ERROR_SUCCESS) status = ExportHeading(writer, keyPath);
            if (status == ERROR_SUCCESS) status = ExportValue(writer, name, type, data);
            writer.Text(L"\r\n");
        } else status = ExportBranch(writer, key.get(), keyPath, 0);
        if (status != ERROR_SUCCESS) return HRESULT_FROM_WIN32(status);
        status = writer.Commit(ExportFilePath(filePath));
        return HRESULT_FROM_WIN32(status);
    } catch (const std::bad_alloc&) {
        return E_OUTOFMEMORY;
    }
}
}
