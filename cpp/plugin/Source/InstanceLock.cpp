#include "InstanceLock.h"

#ifdef _WIN32
 #ifndef WIN32_LEAN_AND_MEAN
  #define WIN32_LEAN_AND_MEAN
 #endif
 #ifndef NOMINMAX
  #define NOMINMAX
 #endif
 #include <windows.h>
#else
 #include <fcntl.h>
 #include <sys/file.h>
 #include <unistd.h>
#endif

namespace {
std::string trimmed (const char* s)
{
    std::string t (s);
    auto b = t.find_first_not_of (" \t\r\n");
    auto e = t.find_last_not_of (" \t\r\n");
    return b == std::string::npos ? std::string() : t.substr (b, e - b + 1);
}
} // namespace

#ifdef _WIN32

bool InstanceLock::acquire (const std::string& path, std::string& holder)
{
    release();
    int wlen = MultiByteToWideChar (CP_UTF8, 0, path.c_str(), -1, nullptr, 0);
    std::wstring wpath ((size_t) (wlen > 0 ? wlen : 1), L'\0');
    MultiByteToWideChar (CP_UTF8, 0, path.c_str(), -1, wpath.data(), wlen);
    HANDLE h = CreateFileW (wpath.c_str(), GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                            nullptr, OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h == INVALID_HANDLE_VALUE)
        return true;
    // lock a byte range past the pid, so the holder's pid can still be read
    OVERLAPPED at {};
    at.Offset = 1024;
    if (! LockFileEx (h, LOCKFILE_EXCLUSIVE_LOCK | LOCKFILE_FAIL_IMMEDIATELY, 0, 1, 0, &at))
    {
        char buf[32] = {};
        DWORD n = 0;
        OVERLAPPED from {};
        ReadFile (h, buf, sizeof buf - 1, &n, &from);
        auto who = n > 0 ? trimmed (buf) : std::string();
        holder = who.empty() ? "?" : who;
        CloseHandle (h);
        return false;
    }
    auto pid = std::to_string (GetCurrentProcessId());
    SetFilePointer (h, 0, nullptr, FILE_BEGIN);
    SetEndOfFile (h);
    DWORD written = 0;
    WriteFile (h, pid.data(), (DWORD) pid.size(), &written, nullptr);
    handle = (std::intptr_t) h;
    return true;
}

void InstanceLock::release()
{
    if (handle != -1)
    {
        OVERLAPPED at {};
        at.Offset = 1024;
        UnlockFileEx ((HANDLE) handle, 0, 1, 0, &at);
        CloseHandle ((HANDLE) handle);
        handle = -1;
    }
}

#else

bool InstanceLock::acquire (const std::string& path, std::string& holder)
{
    release();
    int fd = ::open (path.c_str(), O_RDWR | O_CREAT, 0644);
    if (fd < 0)
        return true;   // can't lock (odd /tmp): don't block playing
    if (::flock (fd, LOCK_EX | LOCK_NB) != 0)
    {
        char buf[32] = {};
        auto n = ::pread (fd, buf, sizeof buf - 1, 0);
        auto who = n > 0 ? trimmed (buf) : std::string();
        holder = who.empty() ? "?" : who;
        ::close (fd);
        return false;
    }
    auto pid = std::to_string ((int) ::getpid());
    // the holder pid is advisory: a failed write leaves the lock itself intact
    const bool wrote = ::ftruncate (fd, 0) == 0 && ::pwrite (fd, pid.data(), pid.size(), 0) >= 0;
    (void) wrote;
    handle = fd;
    return true;
}

void InstanceLock::release()
{
    if (handle >= 0)
    {
        ::flock ((int) handle, LOCK_UN);
        ::close ((int) handle);
        handle = -1;
    }
}

#endif
