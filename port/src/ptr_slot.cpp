#include "ptr_slot.hpp"

#include <unordered_map>
#include <vector>

namespace
{
struct Slot
{
    void* mPointer;
    uint32_t mTypes; // a bit by PtrSlot_Type
};

// Handles are indices plus one, never released: the objects live in the game's pools, so the table
// stays small.
std::vector<Slot>& Slots()
{
    static std::vector<Slot> sSlots;
    return sSlots;
}

std::unordered_map<const void*, uint32_t>& Handles()
{
    static std::unordered_map<const void*, uint32_t> sHandles;
    return sHandles;
}
} // namespace

uint32_t PtrSlot_NewType()
{
    static uint32_t sTypes = 0;
    return sTypes++ % 32;
}

uint32_t PtrSlot_Handle(const void* p, uint32_t type)
{
    if (!p)
    {
        return 0;
    }
    auto it = Handles().find(p);
    if (it != Handles().end())
    {
        Slots()[it->second - 1].mTypes |= 1u << type;
        return it->second;
    }
    Slots().push_back({const_cast<void*>(p), 1u << type});
    const uint32_t handle = static_cast<uint32_t>(Slots().size());
    Handles().emplace(p, handle);
    return handle;
}

void* PtrSlot_Pointer(uint32_t handle, uint32_t type)
{
    if (handle == 0 || handle > Slots().size() || !(Slots()[handle - 1].mTypes & 1u << type))
    {
        return nullptr;
    }
    return Slots()[handle - 1].mPointer;
}
