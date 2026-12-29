#include "Sync.h"
#include "DialogAppearance.h"
#include "Localize.h"
#include "Compare.h"
#include "DiffViewer.h"
#include "resource.h"

#include <commctrl.h>
#include <objbase.h>
#include <shlobj.h>
#include <atomic>
#include <array>
#include <limits>
#include <map>
#include <memory>
#include <set>
#include <string_view>
#include <system_error>
#include <thread>
#include <vector>

namespace {
enum class Kind { LeftOnly, RightOnly, Identical, Different, Unavailable };
enum class Direction { None, Right, Left };
constexpr PCWSTR states[]{L"Left only", L"Right only", L"Identical content", L"Different content", L"Cannot compare"};
constexpr UINT_PTR jobTimer = 1;
constexpr UINT listKeyPressed = WM_APP + 1;
constexpr UINT layoutAfterDpiChange = WM_APP + 2;
constexpr DWORD expectedChange = ERROR_FILE_INVALID;
constexpr DWORD reparse = FILE_ATTRIBUTE_REPARSE_POINT;
constexpr DWORD directory = FILE_ATTRIBUTE_DIRECTORY;
constexpr std::array<int, 4> filterIds{IDC_SYNC_SHOW_LEFT, IDC_SYNC_SHOW_RIGHT,
                                       IDC_SYNC_SHOW_EQUAL, IDC_SYNC_SHOW_DIFFERENT};
constexpr std::array<int, 7> scanInputIds{IDC_SYNC_LEFT, IDC_SYNC_RIGHT, IDC_SYNC_PICK_LEFT,
    IDC_SYNC_PICK_RIGHT, IDC_SYNC_RECURSIVE, IDC_SYNC_CONTENT, IDC_SYNC_IGNORE_TIME};
constexpr std::array<int, 21> layoutIds{IDC_SYNC_LEFT, IDC_SYNC_RIGHT, IDC_SYNC_PICK_LEFT,
    IDC_SYNC_PICK_RIGHT, IDC_SYNC_LABEL_RIGHT, IDC_SYNC_COMPARE_GROUP, IDC_SYNC_FILTER_GROUP,
    IDC_SYNC_RECURSIVE, IDC_SYNC_CONTENT, IDC_SYNC_IGNORE_TIME, IDC_SYNC_SHOW_LEFT,
    IDC_SYNC_SHOW_EQUAL, IDC_SYNC_SHOW_DIFFERENT, IDC_SYNC_SHOW_RIGHT, IDC_SYNC_REFRESH,
    IDC_SYNC_ROWS, IDC_SYNC_SUMMARY, IDC_SYNC_LTR, IDC_SYNC_RTL, IDC_SYNC_APPLY, IDCANCEL};

struct HandleCloser {
    void operator()(HANDLE handle) const { CloseHandle(handle); }
};
using Handle = std::unique_ptr<void, HandleCloser>;

Handle Open(PCWSTR path, DWORD access, DWORD sharing, DWORD flags) {
    HANDLE handle = CreateFileW(path, access, sharing, nullptr, OPEN_EXISTING, flags, nullptr);
    return Handle(handle == INVALID_HANDLE_VALUE ? nullptr : handle);
}

std::wstring Join(const std::wstring& parent, std::wstring_view child) {
    if (child.empty()) return parent;
    if (!parent.empty() && parent.back() == L'\\') return parent + std::wstring(child);
    return parent + L'\\' + std::wstring(child);
}

int ComparePath(std::wstring_view left, std::wstring_view right) {
    if (left.empty()) return right.empty() ? CSTR_EQUAL : CSTR_LESS_THAN;
    if (right.empty()) return CSTR_GREATER_THAN;
    return CompareStringOrdinal(left.data(), static_cast<int>(left.size()), right.data(),
                                static_cast<int>(right.size()), TRUE);
}

bool ContainsPath(std::wstring_view parent, std::wstring_view child) {
    while (!parent.empty() && parent.back() == L'\\') parent.remove_suffix(1);
    while (!child.empty() && child.back() == L'\\') child.remove_suffix(1);
    return parent.empty() || (child.size() >= parent.size() &&
        ComparePath(parent, child.substr(0, parent.size())) == CSTR_EQUAL &&
        (child.size() == parent.size() || child[parent.size()] == L'\\'));
}

struct PathLess {
    using is_transparent = void;
    bool operator()(std::wstring_view left, std::wstring_view right) const {
        return ComparePath(left, right) == CSTR_LESS_THAN;
    }
};

struct Stamp {
    DWORD sizeHigh, sizeLow;
    FILETIME created, written;
};

template<typename Data>
Stamp FileStamp(const Data& data) {
    return {data.nFileSizeHigh, data.nFileSizeLow, data.ftCreationTime, data.ftLastWriteTime};
}

bool SameStamp(const Stamp& first, const Stamp& second) {
    return first.sizeHigh == second.sizeHigh && first.sizeLow == second.sizeLow &&
           CompareFileTime(&first.created, &second.created) == 0 &&
           CompareFileTime(&first.written, &second.written) == 0;
}

struct Row {
    std::wstring relative;
    std::wstring rightRelative;
    Kind kind = Kind::Unavailable;
    Stamp left{}, right{};
    bool hasLeft = false, hasRight = false;
    DWORD error = ERROR_SUCCESS;
    Direction direction = Direction::None;
};

struct CompareOptions {
    bool recursive = true, contents = true, ignoreTime = true;
};

struct Scan {
    std::wstring leftRoot, rightRoot;
    std::vector<Row> rows;
    size_t unreadable = 0, skippedLinks = 0;
    DWORD fatal = ERROR_SUCCESS;
};

struct CopyReport {
    size_t copied = 0, failed = 0, changed = 0;
    DWORD firstError = ERROR_SUCCESS;
    std::wstring firstPath;
};

struct Job {
    std::atomic_bool canceled{false};
    std::atomic_bool ready{false};
    bool copying = false;
    Scan scan;
    CopyReport copied;
};

struct Context {
    Context(const std::wstring& left, const std::wstring& right, const ExternalTool& comparison)
        : left(left), right(right), comparison(comparison) {}
    std::wstring left, right;
    ExternalTool comparison;
    bool copiedAny = false;
    std::shared_ptr<Job> job;
    Scan current;
    CompareOptions options;
    std::vector<size_t> visibleRows;
    std::map<std::wstring, Row, PathLess> previousPlan;
    std::wstring lastCopy;
    SIZE initialSize{};
    int minimumHeight = 0;
    std::array<RECT, layoutIds.size()> controlBounds{};
    UINT initialDpi = 96, dpi = 96;
    size_t planned = 0;
    bool comparisonReady = false, canPlan = false;
};

std::wstring ErrorCode(DWORD code) {
    wchar_t* description = nullptr;
    FormatMessageW(FORMAT_MESSAGE_ALLOCATE_BUFFER | FORMAT_MESSAGE_FROM_SYSTEM |
        FORMAT_MESSAGE_IGNORE_INSERTS, nullptr, code, LocalizedSystemMessageLanguage(),
        reinterpret_cast<LPWSTR>(&description), 0, nullptr);
    std::wstring text = description ? description : L10n(L"Windows error ") + std::to_wstring(code);
    LocalFree(description);
    const auto last = text.find_last_not_of(L" \r\n\t");
    if (last != std::wstring::npos) text.resize(last + 1);
    return text;
}

DWORD ResolveRoot(const std::wstring& directoryPath, std::wstring& finalPath,
                  BY_HANDLE_FILE_INFORMATION& identity) {
    auto handle = Open(directoryPath.c_str(), FILE_READ_ATTRIBUTES,
                       FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, FILE_FLAG_BACKUP_SEMANTICS);
    if (!handle || !GetFileInformationByHandle(handle.get(), &identity)) return GetLastError();
    if (!(identity.dwFileAttributes & directory)) return ERROR_DIRECTORY;
    for (DWORD volume : {VOLUME_NAME_GUID, VOLUME_NAME_DOS}) {
        wchar_t finalName[32768];
        const DWORD length = GetFinalPathNameByHandleW(handle.get(), finalName, ARRAYSIZE(finalName),
                                                      FILE_NAME_NORMALIZED | volume);
        if (length && length < ARRAYSIZE(finalName)) {
            finalPath.assign(finalName, length);
            return ERROR_SUCCESS;
        }
    }
    return ERROR_BAD_PATHNAME;
}

bool SameRoot(const BY_HANDLE_FILE_INFORMATION& left, const BY_HANDLE_FILE_INFORMATION& right) {
    return (left.nFileIndexHigh || left.nFileIndexLow) &&
        left.dwVolumeSerialNumber == right.dwVolumeSerialNumber &&
        left.nFileIndexHigh == right.nFileIndexHigh && left.nFileIndexLow == right.nFileIndexLow;
}

struct Tree {
    std::map<std::wstring, Stamp, PathLess> files;
    std::map<std::wstring, DWORD, PathLess> errors;
    std::set<std::wstring, PathLess> directories;
};

void ReadTree(const std::wstring& root, Tree& tree, Scan& report, bool recursive,
              const std::atomic_bool& canceled) {
    std::vector<std::wstring> pending{L""};
    while (!pending.empty() && !canceled.load()) {
        auto relative = std::move(pending.back());
        pending.pop_back();
        const auto absolute = Join(root, relative);
        const DWORD attributes = GetFileAttributesW(absolute.c_str());
        if (attributes == INVALID_FILE_ATTRIBUTES || !(attributes & directory) || (attributes & reparse)) {
            tree.errors.emplace(std::move(relative), ERROR_ACCESS_DENIED);
            ++report.unreadable;
            continue;
        }
        WIN32_FIND_DATAW found{};
        HANDLE iterator = FindFirstFileExW(Join(absolute, L"*").c_str(), FindExInfoBasic, &found,
                                          FindExSearchNameMatch, nullptr, FIND_FIRST_EX_LARGE_FETCH);
        if (iterator == INVALID_HANDLE_VALUE) {
            const auto code = GetLastError();
            if (code != ERROR_FILE_NOT_FOUND) {
                tree.errors.emplace(std::move(relative), code);
                ++report.unreadable;
            }
            continue;
        }
        DWORD status = ERROR_NO_MORE_FILES;
        for (;;) {
            if (canceled.load()) break;
            const std::wstring_view name(found.cFileName);
            if (name != L"." && name != L"..") {
                const auto child = relative.empty() ? std::wstring(name) : Join(relative, name);
                if (found.dwFileAttributes & reparse) {
                    tree.errors.emplace(child, ERROR_NOT_SUPPORTED);
                    ++report.skippedLinks;
                } else if (found.dwFileAttributes & directory) {
                    tree.directories.emplace(child);
                    if (recursive) pending.push_back(child);
                }
                else if (!tree.files.emplace(child, FileStamp(found)).second) {
                    tree.errors.emplace(child, ERROR_DUP_NAME);
                    ++report.unreadable;
                }
            }
            if (!FindNextFileW(iterator, &found)) {
                status = GetLastError();
                break;
            }
        }
        FindClose(iterator);
        if (status != ERROR_NO_MORE_FILES) {
            tree.errors.emplace(std::move(relative), status);
            ++report.unreadable;
        }
    }
}

DWORD ItemError(const Tree& tree, std::wstring_view path) {
    if (tree.errors.empty()) return ERROR_SUCCESS;
    for (;;) {
        const auto error = tree.errors.find(path);
        if (error != tree.errors.end()) return error->second;
        if (path.empty()) return ERROR_SUCCESS;
        const auto slash = path.find_last_of(L'\\');
        path = slash == path.npos ? std::wstring_view{} : path.substr(0, slash);
    }
}

void ScanFolders(Job& job, const std::wstring& leftPath, const std::wstring& rightPath,
                 const CompareOptions& options) {
    auto& result = job.scan;
    BY_HANDLE_FILE_INFORMATION leftInfo{}, rightInfo{};
    result.fatal = ResolveRoot(leftPath, result.leftRoot, leftInfo);
    if (!result.fatal) result.fatal = ResolveRoot(rightPath, result.rightRoot, rightInfo);
    if (result.fatal) return;
    if (SameRoot(leftInfo, rightInfo) || ContainsPath(result.leftRoot, result.rightRoot) ||
        ContainsPath(result.rightRoot, result.leftRoot)) {
        result.fatal = ERROR_CIRCULAR_DEPENDENCY;
        return;
    }
    Tree left, right;
    ReadTree(result.leftRoot, left, result, options.recursive, job.canceled);
    ReadTree(result.rightRoot, right, result, options.recursive, job.canceled);
    auto l = left.files.begin();
    auto r = right.files.begin();
    while ((l != left.files.end() || r != right.files.end()) && !job.canceled.load()) {
        const int compare = l == left.files.end() ? CSTR_GREATER_THAN :
            r == right.files.end() ? CSTR_LESS_THAN : ComparePath(l->first, r->first);
        Row row;
        if (compare != CSTR_GREATER_THAN) {
            row.relative = l->first;
            row.left = l++->second;
            row.hasLeft = true;
        }
        if (compare != CSTR_LESS_THAN) {
            row.rightRelative = r->first;
            row.right = r++->second;
            row.hasRight = true;
        }
        if (row.relative.empty()) row.relative = row.rightRelative;
        row.error = ItemError(left, row.relative);
        if (!row.error) row.error = ItemError(right, row.relative);
        if (!row.error && ((!row.hasLeft && left.directories.find(row.relative) != left.directories.end()) ||
            (!row.hasRight && right.directories.find(row.relative) != right.directories.end())))
            row.error = ERROR_DIRECTORY;
        if (row.error) row.kind = Kind::Unavailable;
        else if (compare == CSTR_LESS_THAN) row.kind = Kind::LeftOnly;
        else if (compare == CSTR_GREATER_THAN) row.kind = Kind::RightOnly;
        else {
            bool identical = row.left.sizeHigh == row.right.sizeHigh && row.left.sizeLow == row.right.sizeLow &&
                (options.ignoreTime || CompareFileTime(&row.left.written, &row.right.written) == 0);
            const HRESULT equal = identical && options.contents
                ? CompareFileContents(Join(result.leftRoot, row.relative),
                    Join(result.rightRoot, row.rightRelative), identical, &job.canceled)
                : S_OK;
            if (FAILED(equal)) {
                row.error = HRESULT_FACILITY(equal) == FACILITY_WIN32 ? HRESULT_CODE(equal) : ERROR_READ_FAULT;
                row.kind = Kind::Unavailable;
            } else row.kind = identical ? Kind::Identical : Kind::Different;
        }
        result.rows.push_back(std::move(row));
    }
}

DWORD LockDirectory(const std::wstring& path, bool create, std::vector<Handle>& locks) {
    if (create && !CreateDirectoryW(path.c_str(), nullptr) && GetLastError() != ERROR_ALREADY_EXISTS)
        return GetLastError();
    auto handle = Open(path.c_str(), FILE_READ_ATTRIBUTES, FILE_SHARE_READ | FILE_SHARE_WRITE,
                       FILE_FLAG_BACKUP_SEMANTICS | FILE_FLAG_OPEN_REPARSE_POINT);
    if (!handle) return GetLastError();
    BY_HANDLE_FILE_INFORMATION info{};
    if (!GetFileInformationByHandle(handle.get(), &info)) return GetLastError();
    if (!(info.dwFileAttributes & directory) || (info.dwFileAttributes & reparse)) return ERROR_DIRECTORY;
    locks.push_back(std::move(handle));
    return ERROR_SUCCESS;
}

DWORD LockParents(const std::wstring& root, const std::wstring& relative, bool create,
                  std::vector<Handle>& locks) {
    DWORD result = LockDirectory(root, false, locks);
    for (size_t slash = relative.find(L'\\'); !result && slash != relative.npos;
         slash = relative.find(L'\\', slash + 1))
        result = LockDirectory(Join(root, std::wstring_view(relative).substr(0, slash)), create, locks);
    return result;
}

bool Matches(HANDLE handle, const Stamp& expected) {
    BY_HANDLE_FILE_INFORMATION info{};
    return GetFileInformationByHandle(handle, &info) &&
           !(info.dwFileAttributes & (directory | reparse)) && SameStamp(FileStamp(info), expected);
}

bool Missing(DWORD code) { return code == ERROR_FILE_NOT_FOUND || code == ERROR_PATH_NOT_FOUND; }

DWORD CALLBACK CopyProgress(LARGE_INTEGER, LARGE_INTEGER, LARGE_INTEGER, LARGE_INTEGER,
                            DWORD, DWORD, HANDLE, HANDLE, LPVOID data) {
    return static_cast<const std::atomic_bool*>(data)->load() ? PROGRESS_CANCEL : PROGRESS_CONTINUE;
}

DWORD CopyRow(const Row& row, const std::wstring& sourceRoot, const std::wstring& targetRoot,
              bool rightward, std::atomic_bool& canceled) {
    const auto& from = rightward || row.rightRelative.empty() ? row.relative : row.rightRelative;
    const auto& to = !rightward || row.rightRelative.empty() ? row.relative : row.rightRelative;
    const auto source = Join(sourceRoot, from);
    const auto target = Join(targetRoot, to);
    const bool replacing = row.kind == Kind::Different;

    std::vector<Handle> directories;
    DWORD error = LockParents(sourceRoot, from, false, directories);
    if (!error) error = LockParents(targetRoot, to, true, directories);
    if (error) return error;
    auto sourceLock = Open(source.c_str(), GENERIC_READ, FILE_SHARE_READ, FILE_FLAG_OPEN_REPARSE_POINT);
    if (!sourceLock) return GetLastError();
    if (!Matches(sourceLock.get(), rightward ? row.left : row.right)) return expectedChange;

    auto targetLock = Open(target.c_str(), FILE_READ_ATTRIBUTES,
                           FILE_SHARE_READ | FILE_SHARE_DELETE, FILE_FLAG_OPEN_REPARSE_POINT);
    if (replacing) {
        if (!targetLock || !Matches(targetLock.get(), rightward ? row.right : row.left))
            return expectedChange;
    } else {
        if (targetLock) return expectedChange;
        error = GetLastError();
        if (!Missing(error)) return error;
        error = ERROR_SUCCESS;
    }

    GUID id{};
    if (FAILED(CoCreateGuid(&id))) return ERROR_GEN_FAILURE;
    wchar_t name[40]{};
    if (!StringFromGUID2(id, name, ARRAYSIZE(name))) return ERROR_GEN_FAILURE;
    const auto parent = target.substr(0, target.find_last_of(L'\\') + 1);
    const auto temporary = parent + L"~DvouPanel-" + name + L".tmp";
    const bool staged = CopyFileExW(source.c_str(), temporary.c_str(), CopyProgress, &canceled,
                                    nullptr, COPY_FILE_FAIL_IF_EXISTS);
    if (!staged) {
        error = GetLastError();
    } else if (canceled.load()) {
        error = ERROR_CANCELLED;
    } else if (replacing) {
        auto current = Open(target.c_str(), FILE_READ_ATTRIBUTES, FILE_SHARE_READ | FILE_SHARE_DELETE,
                            FILE_FLAG_OPEN_REPARSE_POINT);
        BY_HANDLE_FILE_INFORMATION original{}, fresh{};
        if (!current || !GetFileInformationByHandle(targetLock.get(), &original) ||
            !GetFileInformationByHandle(current.get(), &fresh) || !SameRoot(original, fresh) ||
            !Matches(current.get(), rightward ? row.right : row.left)) error = expectedChange;
    }
    // The target stays protected from writers until just before publication.
    // MoveFileEx needs both target handles closed to replace the directory entry.
    targetLock.reset();
    if (!error && !MoveFileExW(temporary.c_str(), target.c_str(),
                               MOVEFILE_WRITE_THROUGH | (replacing ? MOVEFILE_REPLACE_EXISTING : 0)))
        error = GetLastError();
    if (error && (staged || (error != ERROR_FILE_EXISTS && error != ERROR_ALREADY_EXISTS))) {
        SetFileAttributesW(temporary.c_str(), FILE_ATTRIBUTE_NORMAL);
        DeleteFileW(temporary.c_str());
    }
    return error;
}

void CopyRows(Job& job, const std::wstring& left, const std::wstring& right,
              const std::vector<Row>& rows) {
    auto& result = job.copied;
    for (const auto& row : rows) {
        if (job.canceled.load()) break;
        const bool rightward = row.direction == Direction::Right;
        const DWORD code = CopyRow(row, rightward ? left : right, rightward ? right : left,
                                   rightward, job.canceled);
        if (!code) ++result.copied;
        else if (code == expectedChange) ++result.changed;
        else if (!job.canceled.load()) {
            ++result.failed;
            if (!result.firstError) {
                result.firstError = code;
                result.firstPath = row.relative;
            }
        }
    }
}

void SetInfo(HWND dialog, const std::wstring& text) {
    SetDlgItemTextW(dialog, IDC_SYNC_SUMMARY, text.c_str());
}

bool Checked(HWND dialog, int id) { return IsDlgButtonChecked(dialog, id) == BST_CHECKED; }

std::wstring ReadPath(HWND dialog, int id) {
    HWND edit = GetDlgItem(dialog, id);
    std::wstring path(static_cast<size_t>(GetWindowTextLengthW(edit)) + 1, L'\0');
    path.resize(GetWindowTextW(edit, path.data(), static_cast<int>(path.size())));
    if (path.size() > 2 && path.front() == L'"' && path.back() == L'"')
        path = path.substr(1, path.size() - 2);
    return path;
}

bool IsAbsolute(std::wstring_view path) {
    return path.size() >= 3 && ((path[0] == L'\\' && path[1] == L'\\') ||
        (path[1] == L':' && (path[2] == L'\\' || path[2] == L'/')));
}

void BrowseRoot(HWND dialog, int side) {
    IFileOpenDialog* picker = nullptr;
    HRESULT result = CoCreateInstance(CLSID_FileOpenDialog, nullptr, CLSCTX_INPROC_SERVER,
                                      IID_PPV_ARGS(&picker));
    if (FAILED(result)) return;
    FILEOPENDIALOGOPTIONS options{};
    if (SUCCEEDED(picker->GetOptions(&options)))
        picker->SetOptions(options | FOS_PICKFOLDERS | FOS_FORCEFILESYSTEM | FOS_PATHMUSTEXIST);
    picker->SetTitle(side == IDC_SYNC_LEFT ? L10n(L"Choose left folder") : L10n(L"Choose right folder"));
    const auto path = ReadPath(dialog, side);
    IShellItem* item = nullptr;
    if (IsAbsolute(path) && SUCCEEDED(SHCreateItemFromParsingName(path.c_str(), nullptr, IID_PPV_ARGS(&item)))) {
        picker->SetFolder(item);
        item->Release();
        item = nullptr;
    }
    if (SUCCEEDED(picker->Show(dialog)) && SUCCEEDED(picker->GetResult(&item))) {
        PWSTR selected = nullptr;
        if (SUCCEEDED(item->GetDisplayName(SIGDN_FILESYSPATH, &selected))) {
            SetDlgItemTextW(dialog, side, selected);
            CoTaskMemFree(selected);
        }
        item->Release();
    }
    picker->Release();
}

void AllowActions(HWND dialog, const Context& context, bool enabled) {
    for (int id : scanInputIds) EnableWindow(GetDlgItem(dialog, id), enabled);
    for (int id : filterIds) EnableWindow(GetDlgItem(dialog, id), enabled);
    for (int id : {IDC_SYNC_LTR, IDC_SYNC_RTL})
        EnableWindow(GetDlgItem(dialog, id), enabled && context.canPlan);
    const auto applyLabel = context.planned
        ? L10n(L"Apply plan (") + std::to_wstring(context.planned) + L")…"
        : std::wstring(L10n(L"Apply plan…"));
    SetDlgItemTextW(dialog, IDC_SYNC_APPLY, applyLabel.c_str());
    EnableWindow(GetDlgItem(dialog, IDC_SYNC_APPLY), enabled && context.planned != 0);
    EnableWindow(GetDlgItem(dialog, IDC_SYNC_REFRESH), enabled);
    SetDlgItemTextW(dialog, IDCANCEL, enabled ? L10n(L"Close") : L10n(L"Stop"));
}

template<typename Operation>
void StartJob(HWND dialog, Context& context, bool copying, Operation operation) {
    auto job = std::make_shared<Job>();
    job->copying = copying;
    context.job = job;
    AllowActions(dialog, context, false);
    SetInfo(dialog, copying ? L10n(L"Copying selected differences…") : context.options.recursive
        ? L10n(L"Comparing files and subfolders…") : L10n(L"Comparing files…"));
    try {
        std::thread([job, operation = std::move(operation)]() mutable {
            try {
                operation(*job);
            } catch (const std::bad_alloc&) {
                if (job->copying) {
                    ++job->copied.failed;
                    job->copied.firstError = ERROR_NOT_ENOUGH_MEMORY;
                } else job->scan.fatal = ERROR_NOT_ENOUGH_MEMORY;
            } catch (...) {
                if (job->copying) {
                    ++job->copied.failed;
                    job->copied.firstError = ERROR_GEN_FAILURE;
                } else job->scan.fatal = ERROR_GEN_FAILURE;
            }
            job->ready.store(true, std::memory_order_release);
        }).detach();
    } catch (const std::system_error&) {
        context.job.reset();
        AllowActions(dialog, context, true);
        SetInfo(dialog, L10n(L"Could not start the operation."));
    }
}

void ResetRows(HWND dialog, Context& context) {
    ListView_SetItemCount(GetDlgItem(dialog, IDC_SYNC_ROWS), 0);
    context.current = {};
    context.visibleRows.clear();
    context.planned = 0;
    context.comparisonReady = false;
    context.canPlan = false;
}

void BeginScan(HWND dialog, Context& context, bool preservePlan = false) {
    context.previousPlan.clear();
    if (preservePlan) {
        for (const auto& row : context.current.rows)
            if (row.direction != Direction::None) context.previousPlan.emplace(row.relative, row);
    }
    ResetRows(dialog, context);
    context.left = ReadPath(dialog, IDC_SYNC_LEFT);
    context.right = ReadPath(dialog, IDC_SYNC_RIGHT);
    if (!IsAbsolute(context.left) || !IsAbsolute(context.right)) {
        SetInfo(dialog, L10n(L"Enter the full paths to the left and right folders."));
        AllowActions(dialog, context, true);
        return;
    }
    context.options = {Checked(dialog, IDC_SYNC_RECURSIVE), Checked(dialog, IDC_SYNC_CONTENT),
                       Checked(dialog, IDC_SYNC_IGNORE_TIME)};
    StartJob(dialog, context, false,
        [left = context.left, right = context.right, options = context.options](Job& job) {
            ScanFolders(job, left, right, options);
    });
}

bool CanSetDirection(const Row& row, Direction direction) {
    if (direction == Direction::None) return row.direction != Direction::None;
    return row.kind == Kind::Different ||
        (direction == Direction::Right ? row.kind == Kind::LeftOnly : row.kind == Kind::RightOnly);
}

void SetDirection(Context& context, Row& row, Direction direction) {
    if (row.direction == direction || !CanSetDirection(row, direction)) return;
    if (row.direction == Direction::None) ++context.planned;
    if (direction == Direction::None) --context.planned;
    row.direction = direction;
}

Row* VisibleRow(Context& context, int index) {
    if (index < 0 || static_cast<size_t>(index) >= context.visibleRows.size()) return nullptr;
    return &context.current.rows[context.visibleRows[index]];
}

void PlanRows(HWND dialog, Context& context, Direction direction) {
    HWND list = GetDlgItem(dialog, IDC_SYNC_ROWS);
    if (ListView_GetSelectedCount(list)) {
        int index = -1;
        while ((index = ListView_GetNextItem(list, index, LVNI_SELECTED)) >= 0)
            if (auto* row = VisibleRow(context, index)) SetDirection(context, *row, direction);
    } else {
        // Bulk planning fills unassigned entries so a plan can be completed in both directions.
        for (const auto index : context.visibleRows) {
            auto& row = context.current.rows[index];
            if (row.direction == Direction::None) SetDirection(context, row, direction);
        }
    }
    InvalidateRect(list, nullptr, FALSE);
    AllowActions(dialog, context, true);
}

void BeginCopy(HWND dialog, Context& context) {
    if (!context.planned) return;
    std::vector<Row> chosen;
    chosen.reserve(context.planned);
    size_t replacing = 0;
    size_t rightward = 0;
    size_t shown = 0;
    for (const auto index : context.visibleRows)
        if (context.current.rows[index].direction != Direction::None) ++shown;
    for (const auto& row : context.current.rows) {
        if (row.direction == Direction::None) continue;
        if (row.kind == Kind::Different) ++replacing;
        if (row.direction == Direction::Right) ++rightward;
        chosen.push_back(row);
    }
    std::wstring detail = L10n(L"Left: ") + context.left + L10n(L"\nRight: ") + context.right +
        L10n(L"\n\nCopy to the right: ") + std::to_wstring(rightward) +
        L10n(L"\nCopy to the left: ") + std::to_wstring(chosen.size() - rightward) +
        L10n(L"\n\nNew files: ") + std::to_wstring(chosen.size() - replacing) +
        L10n(L"\nFiles to replace: ") + std::to_wstring(replacing);
    if (shown != chosen.size())
        detail += L10n(L"\nHidden by filter: ") + std::to_wstring(chosen.size() - shown);
    if (MessageBoxW(dialog, detail.c_str(), L10n(L"Confirm synchronization"), MB_YESNO | MB_DEFBUTTON2 |
                    MB_ICONQUESTION) != IDYES) return;
    StartJob(dialog, context, true, [left = context.current.leftRoot, right = context.current.rightRoot,
                                    chosen = std::move(chosen)](Job& job) {
        CopyRows(job, left, right, chosen);
    });
}

constexpr size_t KindIndex(Kind kind) { return static_cast<size_t>(kind); }

PCWSTR StateLabel(const Context& context, Kind kind) {
    if (context.options.contents && context.options.ignoreTime) return L10n(states[KindIndex(kind)]);
    if (kind == Kind::Identical) return L10n(L"Matching");
    if (kind == Kind::Different) return L10n(L"Different");
    return L10n(states[KindIndex(kind)]);
}

void ShowFilteredRows(HWND dialog, Context& context) {
    if (!context.comparisonReady) return;
    HWND list = GetDlgItem(dialog, IDC_SYNC_ROWS);
    ListView_SetItemCount(list, 0);
    context.visibleRows.clear();
    context.canPlan = false;
    std::array<size_t, ARRAYSIZE(states)> counts{};
    std::array<bool, filterIds.size()> filters{};
    for (size_t i = 0; i < filterIds.size(); ++i) filters[i] = Checked(dialog, filterIds[i]);
    for (size_t i = 0; i < context.current.rows.size(); ++i) {
        const auto kind = context.current.rows[i].kind;
        const auto index = KindIndex(kind);
        ++counts[index];
        if (index < filters.size() && !filters[index]) continue;
        context.visibleRows.push_back(i);
        if (kind == Kind::LeftOnly || kind == Kind::RightOnly || kind == Kind::Different)
            context.canPlan = true;
    }

    std::wstring summary = L10n(L"Showing ") + std::to_wstring(context.visibleRows.size()) + L10n(L" of ") +
                           std::to_wstring(context.current.rows.size()) + L"    ";
    for (size_t i = 0; i < counts.size(); ++i) {
        if (i) summary += L"    ";
        summary += StateLabel(context, static_cast<Kind>(i)) + (L": " + std::to_wstring(counts[i]));
    }
    if (context.current.skippedLinks || context.current.unreadable)
        summary += L10n(L"\r\nInaccessible folders or conflicts: ") + std::to_wstring(context.current.unreadable) +
                   L10n(L"    Skipped links: ") + std::to_wstring(context.current.skippedLinks);
    if (!context.lastCopy.empty()) summary = context.lastCopy + L"\r\n" + summary;
    ListView_SetItemCount(list, static_cast<int>(context.visibleRows.size()));
    SetInfo(dialog, summary);
    AllowActions(dialog, context, true);
}

void RestorePlan(Context& context) {
    for (auto& row : context.current.rows) {
        auto found = context.previousPlan.find(row.relative);
        if (found == context.previousPlan.end()) continue;
        const auto& original = found->second;
        if (row.kind == original.kind && row.hasLeft == original.hasLeft && row.hasRight == original.hasRight &&
            row.rightRelative == original.rightRelative &&
            (!row.hasLeft || SameStamp(row.left, original.left)) &&
            (!row.hasRight || SameStamp(row.right, original.right)))
            SetDirection(context, row, original.direction);
    }
    context.previousPlan.clear();
}

void JobFinished(HWND dialog, Context& context) {
    auto job = context.job;
    if (!job || !job->ready.load(std::memory_order_acquire)) return;
    context.job.reset();
    if (job->copying) {
        const auto& result = job->copied;
        context.copiedAny |= result.copied != 0;
        context.lastCopy = L10n(L"Copied: ") + std::to_wstring(result.copied) +
            L10n(L"  Changed since comparison, skipped: ") + std::to_wstring(result.changed) +
            L10n(L"  Errors: ") + std::to_wstring(result.failed);
        if (job->canceled.load()) context.lastCopy += L10n(L"  Canceled.");
        if (result.firstError) {
            const auto message = context.lastCopy + L"\n\n" + result.firstPath + L"\n" +
                                 ErrorCode(result.firstError);
            MessageBoxW(dialog, message.c_str(), L10n(L"Folder synchronization"), MB_OK | MB_ICONWARNING);
        }
        BeginScan(dialog, context);
        return;
    }
    if (job->canceled.load()) {
        SetInfo(dialog, L10n(L"Comparison stopped."));
        AllowActions(dialog, context, true);
        return;
    }
    if (job->scan.fatal) {
        SetInfo(dialog, job->scan.fatal == ERROR_CIRCULAR_DEPENDENCY
            ? L10n(L"Choose two separate folders that are not nested within one another.")
            : L10n(L"Could not compare the folders. ") + ErrorCode(job->scan.fatal));
        AllowActions(dialog, context, true);
        return;
    }
    context.current = std::move(job->scan);
    if (context.current.rows.size() > static_cast<size_t>(std::numeric_limits<int>::max())) {
        AllowActions(dialog, context, true);
        SetInfo(dialog, L10n(L"The result exceeds the list capacity."));
        return;
    }
    context.comparisonReady = true;
    RestorePlan(context);
    ShowFilteredRows(dialog, context);
}

void PreviewRow(HWND dialog, Context& context, int index) {
    const auto* row = context.job ? nullptr : VisibleRow(context, index);
    if (!row || row->kind != Kind::Different) return;
    bool saved = false;
    const bool external = !context.comparison.program.empty();
    const auto left = Join(external ? context.left : context.current.leftRoot, row->relative);
    const auto right = Join(external ? context.right : context.current.rightRoot, row->rightRelative);
    const auto result = external ? LaunchExternalTool(context.comparison, left, right)
        : ShowFileComparison(dialog, left, right, &saved);
    if (FAILED(result)) {
        const DWORD code = HRESULT_FACILITY(result) == FACILITY_WIN32
            ? HRESULT_CODE(result) : static_cast<DWORD>(result);
        const auto text = L10n(L"Could not open the comparison.\n\n") + ErrorCode(code);
        MessageBoxW(dialog, text.c_str(), L10n(L"Compare files"), MB_OK | MB_ICONWARNING);
    }
    if (saved) {
        context.lastCopy = L10n(L"The comparison has been refreshed after saving. The plan retains the steps that still apply.");
        BeginScan(dialog, context, true);
    }
}

void ChooseDirection(HWND dialog, Context& context, int index, POINT screenPoint) {
    auto* row = context.job ? nullptr : VisibleRow(context, index);
    if (!row || (!CanSetDirection(*row, Direction::Right) && !CanSetDirection(*row, Direction::Left)))
        return;
    HMENU menu = CreatePopupMenu();
    if (!menu) return;
    const auto item = [&](Direction direction, UINT id, PCWSTR label) {
        const UINT active = CanSetDirection(*row, direction) ? MF_ENABLED : MF_GRAYED;
        const UINT checked = row->direction == direction ? MF_CHECKED : MF_UNCHECKED;
        AppendMenuW(menu, MF_STRING | active | checked, id, label);
    };
    item(Direction::Right, 1, L10n(L"Copy to the &right  →"));
    item(Direction::Left, 2, L10n(L"Copy to the &left  ←"));
    item(Direction::None, 3, L10n(L"&Clear direction"));
    const UINT command = TrackPopupMenu(menu, TPM_RETURNCMD | TPM_NONOTIFY | TPM_RIGHTBUTTON,
                                        screenPoint.x, screenPoint.y, 0, dialog, nullptr);
    DestroyMenu(menu);
    if (!command) return;
    constexpr Direction choices[]{Direction::None, Direction::Right, Direction::Left, Direction::None};
    SetDirection(context, *row, choices[command]);
    ListView_RedrawItems(GetDlgItem(dialog, IDC_SYNC_ROWS), index, index);
    AllowActions(dialog, context, true);
}

LRESULT CALLBACK SyncListProcedure(HWND list, UINT message, WPARAM wParam, LPARAM lParam,
                                   UINT_PTR, DWORD_PTR) {
    if (message == WM_GETDLGCODE && lParam) {
        const auto* key = reinterpret_cast<const MSG*>(lParam);
        if (key->message == WM_KEYDOWN && (key->wParam == VK_RETURN || key->wParam == VK_SPACE))
            return DefSubclassProc(list, message, wParam, lParam) | DLGC_WANTMESSAGE;
    }
    if (message == WM_KEYDOWN && (wParam == VK_RETURN || wParam == VK_SPACE)) {
        if (!(lParam & (1L << 30))) SendMessageW(GetParent(list), listKeyPressed, wParam, 0);
        return 0;
    }
    return DefSubclassProc(list, message, wParam, lParam);
}

void InitList(HWND dialog) {
    HWND list = GetDlgItem(dialog, IDC_SYNC_ROWS);
    ListView_SetExtendedListViewStyle(list, LVS_EX_FULLROWSELECT | LVS_EX_DOUBLEBUFFER | LVS_EX_LABELTIP);
    const PCWSTR headings[]{L10n(L"Left name"), L10n(L"Size (B)"), L10n(L"Modified"), L10n(L"Status and direction"),
                               L10n(L"Modified"), L10n(L"Size (B)"), L10n(L"Right name")};
    for (int i = 0; i < static_cast<int>(ARRAYSIZE(headings)); ++i) {
        LVCOLUMNW column{};
        column.mask = LVCF_TEXT | LVCF_FMT;
        column.fmt = i == 1 || i == 5 ? LVCFMT_RIGHT : i == 3 ? LVCFMT_CENTER : LVCFMT_LEFT;
        column.pszText = const_cast<LPWSTR>(headings[i]);
        ListView_InsertColumn(list, i, &column);
    }
    SetWindowSubclass(list, SyncListProcedure, 1, 0);
}

std::wstring Bytes(const Stamp& value) {
    return std::to_wstring((static_cast<ULONGLONG>(value.sizeHigh) << 32) | value.sizeLow);
}

std::wstring Date(const Stamp& value) {
    SYSTEMTIME utc{}, local{};
    if (!FileTimeToSystemTime(&value.written, &utc) ||
        !SystemTimeToTzSpecificLocalTime(nullptr, &utc, &local)) return {};
    wchar_t day[32], time[32];
    if (!GetDateFormatEx(LOCALE_NAME_USER_DEFAULT, DATE_SHORTDATE, &local, nullptr,
                         day, ARRAYSIZE(day), nullptr) ||
        !GetTimeFormatEx(LOCALE_NAME_USER_DEFAULT, TIME_NOSECONDS, &local, nullptr,
                         time, ARRAYSIZE(time))) return {};
    return std::wstring(day) + L" " + time;
}

std::wstring CellText(const Context& context, const Row& row, int column) {
    switch (column) {
    case 0: return row.hasLeft ? row.relative : L"";
    case 1: return row.hasLeft ? Bytes(row.left) : L"";
    case 2: return row.hasLeft ? Date(row.left) : L"";
    case 3: {
        std::wstring text = StateLabel(context, row.kind);
        if (row.error) text += L" (" + std::to_wstring(row.error) + L")";
        if (row.direction == Direction::Right) text = L"→  " + text;
        if (row.direction == Direction::Left) text = L"←  " + text;
        return text;
    }
    case 4: return row.hasRight ? Date(row.right) : L"";
    case 5: return row.hasRight ? Bytes(row.right) : L"";
    case 6: return row.hasRight ? row.rightRelative : L"";
    }
    return {};
}

void SizeWindow(HWND dialog, const Context& context, int width, int height) {
    const auto scale = [&context](LONG pixels) { return MulDiv(pixels, context.dpi, context.initialDpi); };
    const int dx = width - scale(context.initialSize.cx);
    const int dy = height - scale(context.initialSize.cy);
    const int leftDx = dx / 2;
    const int rightDx = dx - leftDx;
    for (size_t i = 0; i < layoutIds.size(); ++i) {
        const int id = layoutIds[i];
        const auto& original = context.controlBounds[i];
        RECT bounds{scale(original.left), scale(original.top), scale(original.right), scale(original.bottom)};
        switch (id) {
        case IDC_SYNC_LEFT: case IDC_SYNC_COMPARE_GROUP:
            bounds.right += leftDx;
            break;
        case IDC_SYNC_PICK_LEFT: case IDC_SYNC_REFRESH: case IDC_SYNC_LABEL_RIGHT:
        case IDC_SYNC_SHOW_LEFT: case IDC_SYNC_SHOW_EQUAL: case IDC_SYNC_SHOW_DIFFERENT: case IDC_SYNC_SHOW_RIGHT:
            OffsetRect(&bounds, leftDx, 0);
            break;
        case IDC_SYNC_RIGHT: case IDC_SYNC_FILTER_GROUP:
            OffsetRect(&bounds, leftDx, 0);
            bounds.right += rightDx;
            break;
        case IDC_SYNC_PICK_RIGHT:
            OffsetRect(&bounds, dx, 0);
            break;
        case IDC_SYNC_ROWS:
            bounds.right += dx;
            bounds.bottom += dy;
            break;
        case IDC_SYNC_SUMMARY:
            bounds.right += dx;
            OffsetRect(&bounds, 0, dy);
            break;
        case IDC_SYNC_LTR: case IDC_SYNC_RTL:
            OffsetRect(&bounds, 0, dy);
            break;
        case IDC_SYNC_APPLY: case IDCANCEL:
            OffsetRect(&bounds, dx, dy);
            break;
        }
        MoveWindow(GetDlgItem(dialog, id), bounds.left, bounds.top,
                   bounds.right - bounds.left, bounds.bottom - bounds.top, TRUE);
        if (id == IDC_SYNC_ROWS) {
            HWND list = GetDlgItem(dialog, IDC_SYNC_ROWS);
            RECT area{};
            GetClientRect(list, &area);
            const int available = std::max(0, static_cast<int>(area.right) -
                GetSystemMetricsForDpi(SM_CXVSCROLL, context.dpi));
            constexpr int edge[]{0, 21, 30, 42, 58, 70, 79, 100};
            for (int column = 0; column + 1 < static_cast<int>(ARRAYSIZE(edge)); ++column)
                ListView_SetColumnWidth(list, column,
                    available * edge[column + 1] / 100 - available * edge[column] / 100);
        }
    }
}

void FitInitialHeight(HWND dialog, const Context& context) {
    RECT bounds{};
    MONITORINFO monitor{};
    monitor.cbSize = sizeof(monitor);
    if (!GetWindowRect(dialog, &bounds) ||
        !GetMonitorInfoW(MonitorFromWindow(dialog, MONITOR_DEFAULTTONEAREST), &monitor)) return;
    const LONG height = bounds.bottom - bounds.top;
    const LONG available = monitor.rcWork.bottom - monitor.rcWork.top;
    if (height <= available) return;
    const LONG minimum = height - context.initialSize.cy + context.minimumHeight;
    const LONG fitting = std::max(minimum, available);
    SetWindowPos(dialog, nullptr, bounds.left, monitor.rcWork.top, bounds.right - bounds.left,
                 fitting, SWP_NOZORDER | SWP_NOACTIVATE);
}

INT_PTR CALLBACK Dialog(HWND dialog, UINT message, WPARAM wParam, LPARAM lParam) {
    auto* context = reinterpret_cast<Context*>(GetWindowLongPtrW(dialog, DWLP_USER));
    if (message == WM_INITDIALOG) {
        LocalizeDialog(dialog);
        context = reinterpret_cast<Context*>(lParam);
        SetWindowLongPtrW(dialog, DWLP_USER, reinterpret_cast<LONG_PTR>(context));
        SetDlgItemTextW(dialog, IDC_SYNC_LEFT, context->left.c_str());
        SetDlgItemTextW(dialog, IDC_SYNC_RIGHT, context->right.c_str());
        SendDlgItemMessageW(dialog, IDC_SYNC_LEFT, EM_LIMITTEXT, 32767, 0);
        SendDlgItemMessageW(dialog, IDC_SYNC_RIGHT, EM_LIMITTEXT, 32767, 0);
        for (int id : {IDC_SYNC_RECURSIVE, IDC_SYNC_CONTENT, IDC_SYNC_IGNORE_TIME})
            CheckDlgButton(dialog, id, BST_CHECKED);
        for (int id : filterIds) CheckDlgButton(dialog, id, BST_CHECKED);
        InitList(dialog);
        RECT area{};
        GetClientRect(dialog, &area);
        context->initialDpi = context->dpi = GetDpiForWindow(dialog);
        context->initialSize = {area.right, area.bottom};
        RECT rows{};
        GetWindowRect(GetDlgItem(dialog, IDC_SYNC_ROWS), &rows);
        context->minimumHeight = area.bottom - (rows.bottom - rows.top) + MulDiv(100, context->initialDpi, 96);
        for (size_t i = 0; i < layoutIds.size(); ++i) {
            RECT& control = context->controlBounds[i];
            GetWindowRect(GetDlgItem(dialog, layoutIds[i]), &control);
            MapWindowPoints(nullptr, dialog, reinterpret_cast<POINT*>(&control), 2);
        }
        SizeWindow(dialog, *context, area.right, area.bottom);
        FitInitialHeight(dialog, *context);
        DialogAppearance::Apply(dialog);
        if (!SetTimer(dialog, jobTimer, 90, nullptr)) {
            EndDialog(dialog, -2);
            return TRUE;
        }
        BeginScan(dialog, *context);
        return TRUE;
    }
    if (!context) return FALSE;
    if (DialogAppearance::IsColorMessage(message)) return DialogAppearance::Colors(message, wParam, lParam);
    switch (message) {
    case AppearanceChanged:
        DialogAppearance::Apply(dialog);
        return TRUE;
    case WM_TIMER:
        if (wParam == jobTimer) JobFinished(dialog, *context);
        return TRUE;
    case WM_SIZE:
        if (wParam != SIZE_MINIMIZED && context->initialSize.cx)
            SizeWindow(dialog, *context, LOWORD(lParam), HIWORD(lParam));
        return TRUE;
    case WM_DPICHANGED:
        context->dpi = HIWORD(wParam);
        // Let the dialog manager update native control fonts and resize the window first.
        PostMessageW(dialog, layoutAfterDpiChange, 0, 0);
        return FALSE;
    case layoutAfterDpiChange:
        if (!IsIconic(dialog)) {
            RECT area{};
            GetClientRect(dialog, &area);
            SizeWindow(dialog, *context, area.right, area.bottom);
        }
        return TRUE;
    case WM_GETMINMAXINFO:
        if (context->initialSize.cx) {
            auto* info = reinterpret_cast<MINMAXINFO*>(lParam);
            RECT bounds{0, 0, MulDiv(context->initialSize.cx, context->dpi, context->initialDpi),
                              MulDiv(context->minimumHeight, context->dpi, context->initialDpi)};
            AdjustWindowRectExForDpi(&bounds, static_cast<DWORD>(GetWindowLongPtrW(dialog, GWL_STYLE)),
                FALSE, static_cast<DWORD>(GetWindowLongPtrW(dialog, GWL_EXSTYLE)), context->dpi);
            info->ptMinTrackSize = {bounds.right - bounds.left, bounds.bottom - bounds.top};
        }
        return TRUE;
    case WM_NOTIFY: {
        auto* notice = reinterpret_cast<NMHDR*>(lParam);
        if (notice->idFrom != IDC_SYNC_ROWS) return FALSE;
        if (notice->code == NM_DBLCLK) {
            PreviewRow(dialog, *context, reinterpret_cast<NMITEMACTIVATE*>(lParam)->iItem);
            return TRUE;
        }
        if (notice->code == NM_RCLICK) {
            const auto& activation = *reinterpret_cast<NMITEMACTIVATE*>(lParam);
            POINT screenPoint = activation.ptAction;
            ClientToScreen(notice->hwndFrom, &screenPoint);
            ChooseDirection(dialog, *context, activation.iItem, screenPoint);
            return TRUE;
        }
        if (notice->code != LVN_GETDISPINFOW) return FALSE;
        auto& item = reinterpret_cast<NMLVDISPINFOW*>(lParam)->item;
        const auto* row = VisibleRow(*context, item.iItem);
        if (!(item.mask & LVIF_TEXT) || !item.pszText || item.cchTextMax <= 0 || !row) return FALSE;
        const auto text = CellText(*context, *row, item.iSubItem);
        lstrcpynW(item.pszText, text.c_str(), item.cchTextMax);
        return TRUE;
    }
    case listKeyPressed:
    case WM_CONTEXTMENU: {
        HWND list = GetDlgItem(dialog, IDC_SYNC_ROWS);
        if (message == WM_CONTEXTMENU && (reinterpret_cast<HWND>(wParam) != list || lParam != -1))
            return FALSE;
        const int index = ListView_GetNextItem(list, -1, LVNI_FOCUSED);
        if (message == listKeyPressed && wParam == VK_RETURN) {
            PreviewRow(dialog, *context, index);
        } else {
            RECT bounds{};
            if (index >= 0 && ListView_GetItemRect(list, index, &bounds, LVIR_BOUNDS)) {
                POINT screenPoint{bounds.left + 10, bounds.bottom};
                ClientToScreen(list, &screenPoint);
                ChooseDirection(dialog, *context, index, screenPoint);
            }
        }
        return TRUE;
    }
    case WM_COMMAND: {
        const int id = LOWORD(wParam);
        const int notification = HIWORD(wParam);
        if (id == IDCANCEL) {
            if (context->job) {
                context->job->canceled.store(true);
                SetInfo(dialog, L10n(L"Stopping the current operation…"));
            } else EndDialog(dialog, context->copiedAny ? IDOK : IDCANCEL);
        } else if (!context->job) {
            if (id == IDC_SYNC_REFRESH) {
                context->lastCopy.clear();
                BeginScan(dialog, *context);
            } else if (id == IDC_SYNC_LTR || id == IDC_SYNC_RTL) {
                PlanRows(dialog, *context, id == IDC_SYNC_LTR ? Direction::Right : Direction::Left);
            } else if (id == IDC_SYNC_APPLY) {
                BeginCopy(dialog, *context);
            } else if (id == IDC_SYNC_PICK_LEFT || id == IDC_SYNC_PICK_RIGHT) {
                BrowseRoot(dialog, id == IDC_SYNC_PICK_LEFT ? IDC_SYNC_LEFT : IDC_SYNC_RIGHT);
            } else if (notification == BN_CLICKED && id >= IDC_SYNC_SHOW_LEFT && id <= IDC_SYNC_SHOW_RIGHT) {
                ShowFilteredRows(dialog, *context);
            } else if (context->initialSize.cx &&
                ((notification == EN_CHANGE && (id == IDC_SYNC_LEFT || id == IDC_SYNC_RIGHT)) ||
                (notification == BN_CLICKED && id >= IDC_SYNC_RECURSIVE && id <= IDC_SYNC_IGNORE_TIME))) {
                ResetRows(dialog, *context);
                context->lastCopy.clear();
                AllowActions(dialog, *context, true);
                SetInfo(dialog, L10n(L"Comparison options changed. Choose Compare."));
            }
        }
        return TRUE;
    }
    case WM_CLOSE:
        if (context->job && context->job->copying) {
            context->job->canceled.store(true);
            SetInfo(dialog, L10n(L"Stopping the copy…"));
            return TRUE;
        }
        if (context->job) context->job->canceled.store(true);
        EndDialog(dialog, context->copiedAny ? IDOK : IDCANCEL);
        return TRUE;
    }
    return FALSE;
}
}

HRESULT ShowFolderSync(HWND owner, const std::wstring& left, const std::wstring& right, const ExternalTool& comparison) {
    Context context(left, right, comparison);
    const auto result = DialogBoxParamW(GetModuleHandleW(nullptr), MAKEINTRESOURCEW(IDD_SYNC_FOLDERS),
                                       owner, Dialog, reinterpret_cast<LPARAM>(&context));
    if (result == -1) return HRESULT_FROM_WIN32(GetLastError());
    if (result == -2) return HRESULT_FROM_WIN32(ERROR_NO_SYSTEM_RESOURCES);
    return result == IDOK ? S_OK : S_FALSE;
}
