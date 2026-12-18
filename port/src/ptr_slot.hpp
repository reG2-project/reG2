// A pointer kept in a 4-byte slot of a game file's data (the .scr script's object variables), for
// 64-bit targets: the slot holds a handle, a table holds the pointer and the types it was stored as.
// A handle the game never made, or one read as a type it wasn't stored as, is null: the script's
// numbers, its counters included, can be any (port/docs/netcode.md, "Security").
#pragma once

#include <stdint.h>

uint32_t PtrSlot_NewType();
uint32_t PtrSlot_Handle(const void* p, uint32_t type);
void* PtrSlot_Pointer(uint32_t handle, uint32_t type);

template <typename T> uint32_t PtrSlot_Type()
{
    static const uint32_t sType = PtrSlot_NewType();
    return sType;
}

template <typename T> struct PtrSlot32
{
    uint32_t mHandle;

    operator T*() const
    {
        return static_cast<T*>(PtrSlot_Pointer(mHandle, PtrSlot_Type<T>()));
    }

    T* operator->() const
    {
        return static_cast<T*>(PtrSlot_Pointer(mHandle, PtrSlot_Type<T>()));
    }

    PtrSlot32& operator=(T* p)
    {
        mHandle = PtrSlot_Handle(p, PtrSlot_Type<T>());
        return *this;
    }
};
