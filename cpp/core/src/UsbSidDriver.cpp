// UsbSidBackend over the USBSID-Pico driver's shared library (libusbsiddrv, its USBSID_Manager
// C interface), loaded at run time. No driver source, libusb headers or link step in this build.
//
// Lookup order: USBSID_LIB (full path), the directories lib/lib, lib/bin, lib, bin and "." beside
// module holding this code (app or plug-in binary), then, except on Windows, the system library path.
// A loaded library stays loaded until the process ends.
#include "msid/UsbSidTransport.h"

#include <cstdlib>
#include <cstring>
#include <mutex>

#if defined(_WIN32)
 #ifndef WIN32_LEAN_AND_MEAN
  #define WIN32_LEAN_AND_MEAN
 #endif
 #include <windows.h>
#else
 #include <dlfcn.h>
#endif

namespace msid {
namespace {

constexpr size_t kSerialLen = 64, kPortPathLen = 8, kSocketConfigLen = 12;   // USBSID_*_LEN

struct CBoardInfo   // USBSIDboardinfo
{
    char serial[kSerialLen];
    int index, numsids, fmoplsid, pcbversion;
    bool socketconfigValid;
    uint8_t socketconfig[kSocketConfigLen];
};
struct CSlot { int boardIndex, localSlot, sidType; };   // USBSIDlogicalslot
struct CDevInfo   // USBSIDdevinfo
{
    char serial[kSerialLen];
    uint8_t bus, portPathLen, portPath[kPortPathLen];
};

#if defined(_WIN32)
using LibHandle = HMODULE;
/** Load library by path, resolving its imports from its own folder and System32 only. */
LibHandle openLib (const std::string& path)
{
    char full[MAX_PATH * 2];
    const DWORD n = GetFullPathNameA (path.c_str(), sizeof full, full, nullptr);
    if (n == 0 || n >= sizeof full)
        return nullptr;
    return LoadLibraryExA (full, nullptr, LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR | LOAD_LIBRARY_SEARCH_SYSTEM32);
}
void* findSym (LibHandle h, const char* n) { return reinterpret_cast<void*> (GetProcAddress (h, n)); }
void closeLib (LibHandle h) { FreeLibrary (h); }
constexpr char kSep = '\\';
const char* const kLibNames[] = { "usbsiddrv.dll", "libusbsiddrv.dll" };

std::string moduleDir()
{
    HMODULE m = nullptr;
    if (! GetModuleHandleExA (GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                              reinterpret_cast<LPCSTR> (&moduleDir), &m))
        return {};
    char buf[MAX_PATH * 2];
    DWORD n = GetModuleFileNameA (m, buf, sizeof buf);
    std::string p (buf, n);
    auto cut = p.find_last_of ("\\/");
    return cut == std::string::npos ? std::string() : p.substr (0, cut);
}
#else
using LibHandle = void*;
LibHandle openLib (const std::string& path) { return dlopen (path.c_str(), RTLD_NOW | RTLD_LOCAL); }
void* findSym (LibHandle h, const char* n) { return dlsym (h, n); }
void closeLib (LibHandle h) { dlclose (h); }
constexpr char kSep = '/';
 #if defined(__APPLE__)
const char* const kLibNames[] = { "libusbsiddrv.dylib" };
 #else
const char* const kLibNames[] = { "libusbsiddrv.so", "libusbsiddrv.so.2" };
 #endif

std::string moduleDir()
{
    Dl_info info;
    if (! dladdr (reinterpret_cast<void*> (&moduleDir), &info) || info.dli_fname == nullptr)
        return {};
    std::string p (info.dli_fname);
    auto cut = p.find_last_of ('/');
    return cut == std::string::npos ? std::string() : p.substr (0, cut);
}
#endif

/// Resolved C entry points of the driver library.
struct Api
{
    LibHandle lib = nullptr;
    void* (*create) () = nullptr;
    void (*destroy) (void*) = nullptr;
    bool (*openAll) (void*, const char* const*, size_t, bool, bool) = nullptr;
    void (*closeAll) (void*) = nullptr;
    int (*totalSids) (void*) = nullptr;
    int (*boardCount) (void*) = nullptr;
    bool (*boardInfo) (void*, int, CBoardInfo*) = nullptr;
    bool (*logicalSlot) (void*, int, CSlot*) = nullptr;
    void (*writeRing) (void*, int, uint8_t, uint8_t) = nullptr;
    void (*flushAll) (void*) = nullptr;
    void (*resetAll) (void*) = nullptr;
    void (*unmuteAll) (void*) = nullptr;
    void (*muteAll) (void*) = nullptr;
    bool (*anyLost) (void*) = nullptr;
    void (*setClock) (void*, long, bool) = nullptr;
    int (*enumerate) (CDevInfo*, int) = nullptr;
};

template <typename F>
bool bind (LibHandle h, const char* name, F& out)
{
    out = reinterpret_cast<F> (findSym (h, name));
    return out != nullptr;
}

/// Loads the library and resolves every entry point. Throws TransportError with what went wrong.
std::shared_ptr<Api> loadApi()
{
    static std::mutex lock;
    // never destroyed: unloading during static destruction can deadlock a plug-in host
    static auto& cached = *new std::shared_ptr<Api>();
    const std::lock_guard<std::mutex> guard (lock);
    if (cached != nullptr)
        return cached;

    std::vector<std::string> tries;
    if (const char* env = std::getenv ("USBSID_LIB"); env != nullptr && *env != '\0')
        tries.push_back (env);
    if (auto dir = moduleDir(); ! dir.empty())
        for (const char* sub : { "lib/lib", "lib/bin", "lib", "bin", "." })
            for (const char* name : kLibNames)
                tries.push_back (dir + kSep + sub + kSep + name);
#if ! defined(_WIN32)
    // bare names on Windows would search folders outside this installation
    for (const char* name : kLibNames)
        tries.push_back (name);
#endif

    LibHandle h = nullptr;
    for (const auto& t : tries)
        if ((h = openLib (t)) != nullptr)
            break;
    if (h == nullptr)
        throw TransportError ("USBSID driver library (libusbsiddrv) not found: set USBSID_LIB to its path, "
                              "or put it in lib/ beside the app");

    auto api = std::shared_ptr<Api> (new Api, [] (Api* a) { if (a->lib) closeLib (a->lib); delete a; });
    api->lib = h;
    const bool ok = bind (h, "create_USBSIDMgr", api->create) && bind (h, "close_USBSIDMgr", api->destroy)
        && bind (h, "openall_USBSIDMgr", api->openAll) && bind (h, "closeall_USBSIDMgr", api->closeAll)
        && bind (h, "totalsids_USBSIDMgr", api->totalSids) && bind (h, "boardcount_USBSIDMgr", api->boardCount)
        && bind (h, "getboardinfo_USBSIDMgr", api->boardInfo) && bind (h, "getlogicalslot_USBSIDMgr", api->logicalSlot)
        && bind (h, "writering_USBSIDMgr", api->writeRing) && bind (h, "flushall_USBSIDMgr", api->flushAll)
        && bind (h, "resetallregistersall_USBSIDMgr", api->resetAll) && bind (h, "unmuteall_USBSIDMgr", api->unmuteAll)
        && bind (h, "muteall_USBSIDMgr", api->muteAll) && bind (h, "anyboardlost_USBSIDMgr", api->anyLost)
        && bind (h, "setclockrateall_USBSIDMgr", api->setClock) && bind (h, "enumerate_USBSID", api->enumerate);
    if (! ok)
        throw TransportError ("the USBSID driver library is too old: update libusbsiddrv (v2.2.0 or newer)");
    cached = api;
    return api;
}

class DriverBackend : public UsbSidBackend
{
public:
    DriverBackend (std::shared_ptr<Api> api, const std::vector<std::string>& serials, long clockHz) : api_ (std::move (api))
    {
        mgr_ = api_->create();
        if (mgr_ == nullptr)
            throw TransportError ("cannot allocate the USBSID manager");
        std::vector<const char*> ptrs;
        for (const auto& s : serials)
            ptrs.push_back (s.c_str());
        if (! api_->openAll (mgr_, ptrs.empty() ? nullptr : ptrs.data(), ptrs.size(), true, false))
        {
            api_->destroy (mgr_);
            mgr_ = nullptr;
            throw TransportError (std::string ("no USBSID-Pico opened") + (serials.empty() ? "" : " (wanted a listed serial)")
                                  + ": is it plugged in, and do you have USB permission (udev rules)?");
        }
        if (clockHz > 0)
            api_->setClock (mgr_, clockHz, false);
        api_->resetAll (mgr_);
        api_->unmuteAll (mgr_);
    }
    ~DriverBackend() override { close(); }

    std::vector<UsbSidBoard> boards() override
    {
        std::vector<UsbSidBoard> out;
        for (int i = 0, n = api_->boardCount (mgr_); i < n; ++i)
        {
            CBoardInfo b {};
            if (api_->boardInfo (mgr_, i, &b))
                out.push_back ({ i, std::string (b.serial, strnlen (b.serial, kSerialLen)), b.numsids, b.fmoplsid, b.pcbversion });
        }
        return out;
    }
    std::vector<UsbSidSlot> slots() override
    {
        std::vector<UsbSidSlot> out;
        for (int i = 0, n = api_->totalSids (mgr_); i < n; ++i)
        {
            CSlot s {};
            if (api_->logicalSlot (mgr_, i, &s))
                out.push_back ({ s.boardIndex, s.localSlot, s.sidType });
        }
        return out;
    }
    void writeRing (int logicalSid, uint8_t reg, uint8_t val) override { api_->writeRing (mgr_, logicalSid, reg, val); }
    void flushAll() override { api_->flushAll (mgr_); }
    bool anyBoardLost() override { return api_->anyLost (mgr_); }
    void close() override
    {
        if (mgr_ == nullptr)
            return;
        api_->muteAll (mgr_);
        api_->resetAll (mgr_);
        api_->closeAll (mgr_);
        api_->destroy (mgr_);
        mgr_ = nullptr;
    }

private:
    std::shared_ptr<Api> api_;
    void* mgr_ = nullptr;
};

} // namespace

bool UsbSidTransport::driverAvailable()
{
    try { return loadApi() != nullptr; }
    catch (const TransportError&) { return false; }
}

std::unique_ptr<UsbSidTransport> UsbSidTransport::open (const std::vector<std::string>& serials, long clockHz)
{
    return std::make_unique<UsbSidTransport> (std::make_unique<DriverBackend> (loadApi(), serials, clockHz));
}

std::vector<std::string> UsbSidTransport::enumerate()
{
    std::vector<std::string> out;
    try
    {
        auto api = loadApi();
        std::vector<CDevInfo> devs (16);
        int n = api->enumerate (devs.data(), static_cast<int> (devs.size()));
        for (int i = 0; i < n && i < static_cast<int> (devs.size()); ++i)
            out.emplace_back (devs[static_cast<size_t> (i)].serial, strnlen (devs[static_cast<size_t> (i)].serial, kSerialLen));
    }
    catch (const TransportError&) {}
    return out;
}

} // namespace msid
