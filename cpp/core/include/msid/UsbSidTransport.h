// USBSID-Pico transport: SID register writes to one or more USBSID-Pico boards over USB.
// Port of usbsid.py. Flusher and Engine address SIDs as base + register; logical SID n sits at
// kSynthBase + 0x20 * n and this transport maps an address back to (logical SID, register).
// Boards come from USBSID-Pico's driver library (USBSID_Manager C interface, loaded at run time)
// behind UsbSidBackend, so the transport is testable without a board.
#pragma once

#include "msid/Flusher.h"

#include <cstdint>
#include <memory>
#include <string>
#include <vector>

namespace msid {

struct UsbSidBoard
{
    int index = 0;
    std::string serial;
    int numSids = 0, fmoplSid = -1, pcbVersion = -1;
};

struct UsbSidSlot
{
    int board = 0, localSlot = 0;
    int sidType = 0;   // 0 unknown, 1 n/a, 2 MOS8580, 3 MOS6581, 4 FMopl
    std::string typeName() const;
};

class UsbSidBackend
{
public:
    virtual ~UsbSidBackend() = default;
    virtual std::vector<UsbSidBoard> boards() = 0;
    virtual std::vector<UsbSidSlot> slots() = 0;      // one per logical SID, in logical order
    virtual void writeRing (int logicalSid, uint8_t reg, uint8_t val) = 0;
    virtual void flushAll() = 0;
    virtual bool anyBoardLost() = 0;
    virtual void close() = 0;                          // mute, reset, release the boards; idempotent
};

class UsbSidTransport : public Transport
{
public:
    static constexpr uint16_t kSynthBase = 0xD400, kSidStride = 0x20;

    static std::vector<uint16_t> synthBases (size_t n);

    /// Takes over an opened backend. Throws TransportError if it reports no SIDs.
    explicit UsbSidTransport (std::unique_ptr<UsbSidBackend> backend);
    ~UsbSidTransport() override { close(); }

    /// True when the USBSID-Pico driver library can be loaded.
    static bool driverAvailable();
    /// Opens attached boards (only `serials`, in that order, if given) through the driver library.
    /// Throws TransportError when the library is missing or too old, or no board opens.
    /// clockHz: SID clock to set on the boards (0 = leave as is).
    static std::unique_ptr<UsbSidTransport> open (const std::vector<std::string>& serials = {}, long clockHz = 0);
    /// Serials of attached boards (empty when the library is missing).
    static std::vector<std::string> enumerate();

    size_t sidCount() const { return slots_.size(); }
    const std::vector<UsbSidBoard>& boards() const { return boards_; }
    const std::vector<UsbSidSlot>& slots() const { return slots_; }
    std::string describe() const;

    void write (uint16_t address, const std::vector<uint8_t>& data) override;
    void beginFlush() override;
    void endFlush() override;
    void close() override;

private:
    std::unique_ptr<UsbSidBackend> backend_;
    std::vector<UsbSidBoard> boards_;
    std::vector<UsbSidSlot> slots_;
};

} // namespace msid
