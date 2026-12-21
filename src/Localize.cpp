#include "Localize.h"

#include <algorithm>
#include <atomic>
#include <memory>
#include <unordered_map>
#include <utility>

namespace {
constexpr DWORD maxCatalogBytes = 4 * 1024 * 1024;
constexpr int czechResource = 608;

struct Catalog {
    std::wstring name;
    std::unordered_map<std::wstring, std::wstring> values;
};

struct LanguageData {
    Catalog selected;
    std::wstring code;
};

// Controls and dialogs can retain translated pointers for as long as they live.
std::vector<std::unique_ptr<LanguageData>> loadedLanguages;
std::atomic<const LanguageData*> currentLanguage{nullptr};

std::wstring Unescape(std::wstring_view text) {
    std::wstring output;
    output.reserve(text.size());
    for (size_t i = 0; i < text.size(); ++i) {
        if (text[i] != L'\\' || i + 1 == text.size()) {
            output += text[i];
            continue;
        }
        switch (text[i + 1]) {
        case L'n': output += L'\n'; break;
        case L'r': output += L'\r'; break;
        case L't': output += L'\t'; break;
        case L'\\': output += L'\\'; break;
        default: output += text[i]; continue;
        }
        ++i;
    }
    return output;
}

void ParseCatalog(std::string_view bytes, Catalog& catalog) {
    if (bytes.substr(0, 3) == "\xEF\xBB\xBF") bytes.remove_prefix(3);
    if (bytes.empty() || bytes.size() > maxCatalogBytes) return;
    const int size = static_cast<int>(bytes.size());
    const int length = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, bytes.data(), size, nullptr, 0);
    if (!length) return;
    std::wstring contents(length, L'\0');
    MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, bytes.data(), size, contents.data(), length);
    std::wstring_view remaining(contents);
    while (!remaining.empty()) {
        auto line = remaining.substr(0, remaining.find(L'\n'));
        const auto consumed = std::min(remaining.size(), line.size() + 1);
        remaining.remove_prefix(consumed);
        if (!line.empty() && line.back() == L'\r') line.remove_suffix(1);
        if (line.empty() || line.front() == L'#') continue;
        const auto separator = line.find(L'\t');
        if (separator == 0 || separator == line.npos) continue;
        auto key = Unescape(line.substr(0, separator));
        auto value = Unescape(line.substr(separator + 1));
        if (key == L"@name") catalog.name = std::move(value);
        else if (!value.empty()) catalog.values.insert_or_assign(std::move(key), std::move(value));
    }
}

std::wstring LanguageDirectory() {
    std::wstring path(512, L'\0');
    while (path.size() <= 32768) {
        const DWORD length = GetModuleFileNameW(nullptr, path.data(), static_cast<DWORD>(path.size()));
        if (!length) return {};
        if (length < path.size()) {
            path.resize(length);
            const auto slash = path.find_last_of(L"\\/");
            return slash == path.npos ? std::wstring{} : path.substr(0, slash + 1) + L"lang\\";
        }
        path.resize(std::min<size_t>(32768, path.size() * 2));
        if (length == 32768) return {};
    }
    return {};
}

void LoadCatalog(const std::wstring& directory, std::wstring_view code, Catalog& catalog) {
    if (directory.empty() || !IsLanguageCode(code)) return;
    const auto path = directory + std::wstring(code) + L".lng";
    const HANDLE file = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_DELETE,
                                    nullptr, OPEN_EXISTING, FILE_FLAG_SEQUENTIAL_SCAN, nullptr);
    if (file == INVALID_HANDLE_VALUE) return;
    LARGE_INTEGER size{};
    std::string bytes;
    if (GetFileSizeEx(file, &size) && size.QuadPart > 0 && size.QuadPart <= maxCatalogBytes)
        bytes.resize(static_cast<size_t>(size.QuadPart));
    DWORD read = 0;
    const bool loaded = !bytes.empty() && ReadFile(file, bytes.data(), static_cast<DWORD>(bytes.size()),
                                                    &read, nullptr) && read == bytes.size();
    CloseHandle(file);
    if (loaded) ParseCatalog(bytes, catalog);
}

void LoadEmbeddedCzech(Catalog& catalog) {
    const auto handle = FindResourceW(nullptr, MAKEINTRESOURCEW(czechResource), RT_RCDATA);
    if (!handle) return;
    const auto resource = LoadResource(nullptr, handle);
    if (resource) {
        const auto* bytes = static_cast<const char*>(LockResource(resource));
        const DWORD size = SizeofResource(nullptr, handle);
        if (bytes && size) ParseCatalog(std::string_view(bytes, size), catalog);
    }
}

void TranslateWindow(HWND control) {
    const int length = GetWindowTextLengthW(control);
    if (length <= 0) return;
    std::wstring text(static_cast<size_t>(length) + 1, L'\0');
    const int read = GetWindowTextW(control, text.data(), length + 1);
    text.resize(read);
    const PCWSTR translated = L10n(text.c_str());
    if (text != translated) SetWindowTextW(control, translated);
}
}

void InitializeLanguage(std::wstring_view requestedCode) {
    std::wstring code(requestedCode);
    if (!IsLanguageCode(code)) {
        code = PRIMARYLANGID(GetUserDefaultUILanguage()) == LANG_CZECH ? L"cs" : L"en";
    }
    auto language = std::make_unique<LanguageData>();
    language->code = code;
    if (_wcsicmp(code.c_str(), L"en") != 0) {
        if (_wcsicmp(code.c_str(), L"cs") == 0) LoadEmbeddedCzech(language->selected);
        LoadCatalog(LanguageDirectory(), code, language->selected);
    }
    const auto* next = language.get();
    loadedLanguages.push_back(std::move(language));
    currentLanguage.store(next);
}

std::wstring CurrentLanguageCode() {
    const auto* language = currentLanguage.load();
    return language ? language->code : L"en";
}

DWORD LocalizedSystemMessageLanguage() {
    auto code = CurrentLanguageCode();
    std::replace(code.begin(), code.end(), L'_', L'-');
    wchar_t localeName[LOCALE_NAME_MAX_LENGTH]{};
    const LCID locale = ResolveLocaleName(code.c_str(), localeName, ARRAYSIZE(localeName))
        ? LocaleNameToLCID(localeName, 0) : 0;
    if (locale) return LANGIDFROMLCID(locale);
    return MAKELANGID(LANG_ENGLISH, SUBLANG_ENGLISH_US);
}

std::vector<LanguageChoice> AvailableLanguages() {
    std::vector<LanguageChoice> choices{{L"cs", L"Čeština"}, {L"en", L"English"}};
    const auto directory = LanguageDirectory();
    if (directory.empty()) return choices;
    WIN32_FIND_DATAW entry{};
    const auto find = FindFirstFileW((directory + L"*.lng").c_str(), &entry);
    if (find == INVALID_HANDLE_VALUE) return choices;
    do {
        if (entry.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) continue;
        std::wstring code(entry.cFileName);
        if (code.size() <= 4) continue;
        code.resize(code.size() - 4);
        if (!IsLanguageCode(code) || _wcsicmp(code.c_str(), L"en") == 0) continue;
        Catalog catalog;
        LoadCatalog(directory, code, catalog);
        if (catalog.name.empty()) continue;
        auto prior = std::find_if(choices.begin(), choices.end(), [&](const LanguageChoice& choice) {
            return _wcsicmp(choice.code.c_str(), code.c_str()) == 0;
        });
        if (prior == choices.end()) choices.push_back({std::move(code), std::move(catalog.name)});
        else prior->name = std::move(catalog.name);
    } while (FindNextFileW(find, &entry));
    FindClose(find);
    std::sort(choices.begin(), choices.end(), [](const LanguageChoice& a, const LanguageChoice& b) {
        return a.name < b.name;
    });
    return choices;
}

PCWSTR L10n(PCWSTR englishSource) {
    const auto* language = currentLanguage.load();
    if (!language || !englishSource || !*englishSource) return englishSource;
    const auto found = language->selected.values.find(englishSource);
    return found == language->selected.values.end() ? englishSource : found->second.c_str();
}

void LocalizeDialog(HWND dialog) {
    TranslateWindow(dialog);
    EnumChildWindows(dialog, [](HWND control, LPARAM) -> BOOL {
        wchar_t type[16]{};
        GetClassNameW(control, type, ARRAYSIZE(type));
        if (!_wcsicmp(type, L"Button") || !_wcsicmp(type, L"Static")) TranslateWindow(control);
        return TRUE;
    }, 0);
}
