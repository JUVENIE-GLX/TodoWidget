#pragma once
#include "model.hpp"
#include <limits>

namespace todo {
inline std::wstring appDirectory() {
    std::wstring path(32768, L'\0');
    DWORD length = GetModuleFileNameW(nullptr, path.data(), DWORD(path.size()));
    if (!length || length >= path.size()) throw std::runtime_error("Application path");
    path.resize(length);
    path.resize(path.find_last_of(L"\\/"));
    return path;
}

inline std::wstring dataDirectory() {
    auto root = appDirectory();
    auto dir = root + L"\\_internal";
    auto attrs = GetFileAttributesW(dir.c_str());
    if (attrs != INVALID_FILE_ATTRIBUTES && (attrs & FILE_ATTRIBUTE_DIRECTORY)) return dir;
    if (attrs == INVALID_FILE_ATTRIBUTES && GetLastError() != ERROR_FILE_NOT_FOUND)
        throw std::runtime_error("Cannot access data folder");
    return root;
}

class Handle {
    HANDLE value;

  public:
    explicit Handle(HANDLE h = nullptr) : value(h) {}
    ~Handle() { close(); }
    Handle(const Handle&) = delete;
    Handle& operator=(const Handle&) = delete;
    HANDLE get() const { return value; }
    explicit operator bool() const { return value && value != INVALID_HANDLE_VALUE; }
    void close() {
        if (*this) CloseHandle(value);
        value = nullptr;
    }
};

// Reject external changes instead of silently replacing a file edited by another program.
struct Stamp {
    FILETIME modified{};
    DWORD size = 0;
    bool exists = false;
    bool operator==(const Stamp& other) const {
        return exists == other.exists && size == other.size && CompareFileTime(&modified, &other.modified) == 0;
    }
};

class JsonFile {
    std::wstring path;
    Stamp expected;
    bool needsFlush = false;

    DWORD inspect(Stamp& stamp) const {
        WIN32_FILE_ATTRIBUTE_DATA attr{};
        if (GetFileAttributesExW(path.c_str(), GetFileExInfoStandard, &attr)) {
            if (attr.nFileSizeHigh) return ERROR_FILE_TOO_LARGE;
            stamp = {attr.ftLastWriteTime, attr.nFileSizeLow, true};
            return ERROR_SUCCESS;
        }
        DWORD err = GetLastError();
        if (err != ERROR_FILE_NOT_FOUND) return err;
        stamp = {};
        return ERROR_SUCCESS;
    }

  public:
    explicit JsonFile(std::wstring name) : path(std::move(name)) {}

    Json read() {
        Handle file(CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING,
                                FILE_ATTRIBUTE_NORMAL, nullptr));
        if (!file) {
            if (GetLastError() == ERROR_FILE_NOT_FOUND) {
                expected = {};
                return Json::object();
            }
            throw std::runtime_error("Open failed");
        }
        if (inspect(expected) || !expected.exists || !expected.size)
            throw std::runtime_error("Unreadable JSON file");
        std::string data(expected.size, '\0');
        DWORD count = 0;
        if (!ReadFile(file.get(), data.data(), expected.size, &count, nullptr) || count != expected.size)
            throw std::runtime_error("Read failed");
        Json result = Json::parse(data);
        if (!result.is_object()) throw std::runtime_error("Expected JSON object");
        return result;
    }

    // Each change publishes a complete file with a same-directory rename.
    // A failed write cannot truncate the last valid version.
    DWORD save(const std::string& data, bool deferFlush = false) {
        if (data.size() > std::numeric_limits<DWORD>::max()) return ERROR_FILE_TOO_LARGE;
        auto tmp = path + L"." + std::to_wstring(GetCurrentProcessId()) + L"." +
                   std::to_wstring(GetTickCount64()) + L".tmp";
        DWORD flags = FILE_ATTRIBUTE_NORMAL;
        if (!deferFlush) flags |= FILE_FLAG_WRITE_THROUGH;
        Handle file(CreateFileW(tmp.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_NEW, flags, nullptr));
        if (!file) return GetLastError();
        DWORD count = 0, error = ERROR_SUCCESS;
        if (!WriteFile(file.get(), data.data(), DWORD(data.size()), &count, nullptr))
            error = GetLastError();
        else if (count != data.size())
            error = ERROR_WRITE_FAULT;
        file.close();

        // A concurrent metadata query, preview or indexer can briefly block
        // a Windows rename with ACCESS_DENIED as well as SHARING_VIOLATION.
        for (int attempt = 0; !error; ++attempt) {
            Stamp current;
            error = inspect(current);
            if (!error) {
                if (!(current == expected)) {
                    error = ERROR_REVISION_MISMATCH;
                    break;
                }
                if (MoveFileExW(tmp.c_str(), path.c_str(), MOVEFILE_REPLACE_EXISTING)) {
                    needsFlush = deferFlush;
                    return inspect(expected);
                }
                error = GetLastError();
            }
            if (attempt >= 7 || (error != ERROR_SHARING_VIOLATION && error != ERROR_ACCESS_DENIED &&
                                 error != ERROR_LOCK_VIOLATION))
                break;
            auto attr = GetFileAttributesW(path.c_str());
            if (attr != INVALID_FILE_ATTRIBUTES && (attr & FILE_ATTRIBUTE_READONLY)) break;
            Sleep(1u << attempt);
            error = ERROR_SUCCESS;
        }
        DeleteFileW(tmp.c_str());
        return error;
    }

    // Coalesce physical disk flushes without delaying the visible JSON update.
    // Only the serial writer (or the closing UI after it has drained) calls this.
    DWORD flush() {
        if (!needsFlush) return ERROR_SUCCESS;
        Handle f(CreateFileW(path.c_str(), GENERIC_WRITE,
                             FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING,
                             FILE_ATTRIBUTE_NORMAL, nullptr));
        if (!f) return GetLastError();
        if (!FlushFileBuffers(f.get())) return GetLastError();
        needsFlush = false;
        return ERROR_SUCCESS;
    }
};

constexpr UINT saveResult = WM_APP + 10;

// One worker owns the file. At most one newer snapshot is pending. The UI
// never waits for disk I/O except on exit, and a stale save cannot finish last.
class SaveQueue {
    JsonFile& file;
    HWND owner;
    SRWLOCK lock = SRWLOCK_INIT;
    PTP_WORK work = nullptr;
    std::string pending;
    bool running = false, syncRequested = false;
    DWORD lastError = ERROR_SUCCESS;

    static void CALLBACK worker(PTP_CALLBACK_INSTANCE, void* context, PTP_WORK) {
        static_cast<SaveQueue*>(context)->drain();
    }
    void drain() {
        for (;;) {
            std::string data;
            AcquireSRWLockExclusive(&lock);
            if (pending.empty() && !syncRequested) {
                running = false;
                ReleaseSRWLockExclusive(&lock);
                return;
            }
            pending.swap(data);
            if (data.empty()) syncRequested = false;
            ReleaseSRWLockExclusive(&lock);
            if (data.empty() && lastError) continue;
            DWORD error;
            try {
                error = data.empty() ? file.flush() : file.save(data, true);
            } catch (...) {
                error = ERROR_NOT_ENOUGH_MEMORY;
            }
            if (lastError != error) {
                lastError = error;
                PostMessageW(owner, saveResult, error, 0);
            }
        }
    }

  public:
    SaveQueue(JsonFile& f, HWND h) : file(f), owner(h) {
        work = CreateThreadpoolWork(worker, this, nullptr);
        if (!work) throw std::runtime_error("Save worker");
    }
    ~SaveQueue() {
        wait();
        CloseThreadpoolWork(work);
    }
    SaveQueue(const SaveQueue&) = delete;
    SaveQueue& operator=(const SaveQueue&) = delete;
    void submit(std::string data) {
        AcquireSRWLockExclusive(&lock);
        if (data.empty())
            syncRequested = true;
        else
            pending.swap(data);
        bool start = !running;
        running = true;
        ReleaseSRWLockExclusive(&lock);
        if (start) SubmitThreadpoolWork(work);
    }
    void requestFlush() { submit({}); }
    DWORD wait() {
        WaitForThreadpoolWorkCallbacks(work, FALSE);
        return lastError ? lastError : file.flush();
    }
};
} // namespace todo
