// One bridge per C64U: an exclusive lock on a file named after the host, holding the owner's
// process id. macOS shares it with bridge.py (/tmp + flock); Windows uses LockFileEx in %TEMP%.
// Locks are per open file, so two plug-ins in one host process also keep out of each other's way.
#pragma once

#include <cstdint>
#include <string>

class InstanceLock
{
public:
    InstanceLock() = default;
    ~InstanceLock() { release(); }
    InstanceLock (const InstanceLock&) = delete;
    InstanceLock& operator= (const InstanceLock&) = delete;

    /// Takes the lock at path (UTF-8). False if someone else holds it: holder is then their
    /// process id, or "?". True too if the file can't be opened at all, so that never blocks playing.
    bool acquire (const std::string& path, std::string& holder);
    void release();

private:
    std::intptr_t handle = -1;
};
