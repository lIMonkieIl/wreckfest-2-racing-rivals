// Shared lock for installing hooks on functions that several mods hook.
// Use this same header in every mod. Hold the lock from creating the hooks until
// they are enabled, so each mod chains onto the previous mod's hook instead of
// overwriting it.
#pragma once
#include <windows.h>

#include <string>

namespace modhooks {

inline std::wstring LockName() {
    return L"Local\\Wf2ModHookLockV1-" + std::to_wstring(GetCurrentProcessId());
}

class Lock {
public:
    Lock() {
        handle_ = CreateMutexW(nullptr, FALSE, LockName().c_str());
        if (!handle_) return;
        const DWORD result = WaitForSingleObject(handle_, 30000);
        held_ = result == WAIT_OBJECT_0 || result == WAIT_ABANDONED;
    }
    Lock(const Lock&) = delete;
    Lock& operator=(const Lock&) = delete;
    ~Lock() {
        if (held_) ReleaseMutex(handle_);
        if (handle_) CloseHandle(handle_);
    }

    bool Held() const { return held_; }

private:
    HANDLE handle_ = nullptr;
    bool held_ = false;
};

} // namespace modhooks
