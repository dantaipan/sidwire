#include "msid/UsbSidTransport.h"

namespace msid {

std::string UsbSidSlot::typeName() const
{
    switch (sidType)
    {
        case 1: return "n/a";
        case 2: return "8580";
        case 3: return "6581";
        case 4: return "FMopl";
        default: return "unknown";
    }
}

std::vector<uint16_t> UsbSidTransport::synthBases (size_t n)
{
    std::vector<uint16_t> out;
    for (size_t i = 0; i < n; ++i)
        out.push_back (static_cast<uint16_t> (kSynthBase + kSidStride * i));
    return out;
}

UsbSidTransport::UsbSidTransport (std::unique_ptr<UsbSidBackend> backend) : backend_ (std::move (backend))
{
    if (! backend_)
        throw TransportError ("no USBSID backend");
    boards_ = backend_->boards();
    slots_ = backend_->slots();
    if (slots_.empty())
    {
        backend_->close();
        throw TransportError ("the USBSID-Pico boards report no SIDs");
    }
}

std::string UsbSidTransport::describe() const
{
    std::string s = std::to_string (boards_.size()) + " board(s)";
    for (size_t i = 0; i < slots_.size(); ++i)
        s += (i ? ", SID " : ": SID ") + std::to_string (i + 1) + " = " + slots_[i].typeName() + " on board "
             + std::to_string (slots_[i].board + 1);
    return s;
}

void UsbSidTransport::write (uint16_t address, const std::vector<uint8_t>& data)
{
    if (! backend_)
        throw TransportError ("USBSID transport is closed");
    if (address < kSynthBase)
        throw TransportError ("address is not one of the USBSID SIDs");
    const int logical = (address - kSynthBase) / kSidStride, reg = (address - kSynthBase) % kSidStride;
    if (logical >= static_cast<int> (slots_.size()))
        throw TransportError ("address is not one of the " + std::to_string (slots_.size()) + " USBSID SIDs");
    if (reg + static_cast<int> (data.size()) > kSidStride)
        throw TransportError ("write crosses a SID boundary");
    // the driver picks the board from the logical SID, the register picks the SID on that board
    const int base = slots_[static_cast<size_t> (logical)].localSlot * kSidStride + reg;
    for (size_t i = 0; i < data.size(); ++i)
        backend_->writeRing (logical, static_cast<uint8_t> (base + static_cast<int> (i)), data[i]);
}

void UsbSidTransport::beginFlush()
{
    if (backend_ && backend_->anyBoardLost())
        throw TransportError ("a USBSID-Pico was unplugged");
}

void UsbSidTransport::endFlush()
{
    if (backend_)
        backend_->flushAll();
}

void UsbSidTransport::close()
{
    if (auto b = std::move (backend_))
        b->close();
}

} // namespace msid
