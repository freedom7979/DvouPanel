#pragma once

#include <windows.h>
#include <shobjidl.h>

#include <memory>
#include <string>
#include <vector>

struct TransferResult {
    HRESULT result;
    bool move;
    std::wstring source, destination;
};

struct TransferJobInfo {
    UINT_PTR id;
    bool move, active;
    std::wstring source, destination;
};

class TransferQueue {
public:
    TransferQueue();
    ~TransferQueue();
    TransferQueue(const TransferQueue&) = delete;
    TransferQueue& operator=(const TransferQueue&) = delete;

    // Notifies owner when the queue changes. S_FALSE means the source view has no
    // selection. ERROR_DIRECTORY means the destination is virtual, and
    // COPYENGINE_E_SAME_FILE means the two views show the same folder. On
    // success, queuedBehindAnother reports whether a transfer was already pending.
    HRESULT Enqueue(HWND owner, UINT notification, IExplorerBrowser* source,
                    IExplorerBrowser* destination, bool move, bool& queuedBehindAnother);
    size_t Pending() const;
    std::vector<TransferJobInfo> Jobs() const;
    bool RemoveWaiting(UINT_PTR id);
    // ERROR_CANCELLED can follow a partial transfer.
    std::vector<TransferResult> TakeCompleted();

private:
    class State;
    std::unique_ptr<State> state_;
};
