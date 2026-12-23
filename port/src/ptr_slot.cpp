#include "ptr_slot.hpp"

#include <unordered_map>
#include <vector>

namespace
{
// Handles are indices plus one, released with the level only: its scripts name a few hundred objects.
std::vector<void*>& Pointers()
{
    static std::vector<void*> sPointers;
    return sPointers;
}

std::unordered_map<const void*, uint32_t>& Handles()
{
    static std::unordered_map<const void*, uint32_t> sHandles;
    return sHandles;
}

// The last states of the objects that are gone.
std::vector<std::vector<char>>& Copies()
{
    static std::vector<std::vector<char>> sCopies;
    return sCopies;
}
} // namespace

uint32_t PtrSlot_Handle(const void* p)
{
    if (!p)
    {
        return 0;
    }
    auto it = Handles().find(p);
    if (it != Handles().end())
    {
        return it->second;
    }
    Pointers().push_back(const_cast<void*>(p));
    const uint32_t handle = static_cast<uint32_t>(Pointers().size());
    Handles().emplace(p, handle);
    return handle;
}

void* PtrSlot_Pointer(uint32_t handle)
{
    if (handle == 0)
    {
        return nullptr;
    }
    // A value the game never stored, as the file's own: the pointer it would be on a 32-bit target.
    if (handle > Pointers().size())
    {
        return reinterpret_cast<void*>(static_cast<uintptr_t>(handle));
    }
    return Pointers()[handle - 1];
}

void PtrSlot_Gone(const void* p, size_t size)
{
    auto it = Handles().find(p);
    if (it == Handles().end())
    {
        return; // no script names it
    }
    const char* bytes = static_cast<const char*>(p);
    Copies().emplace_back(bytes, bytes + size);
    Pointers()[it->second - 1] = Copies().back().data();
    Handles().erase(it);
}

void PtrSlot_Clear()
{
    Pointers().clear();
    Handles().clear();
    Copies().clear();
}

bool PtrSlot_Exists(uint32_t handle)
{
    return Handles().count(PtrSlot_Pointer(handle)) != 0;
}
