// A pointer kept in a 4-byte slot of a game file's data (the .scr script's object variables): the slot
// holds a handle, a table holds the pointer, or the last state of an object that is gone.
#pragma once

#include <stddef.h>
#include <stdint.h>

uint32_t PtrSlot_Handle(const void* p);
void* PtrSlot_Pointer(uint32_t handle);

// The object at p leaves its pool: a slot that names it keeps its last state (dead, despawned), which scripts
// still ask for long after, and not whatever gets its place in the pool next.
void PtrSlot_Gone(const void* p, size_t size);

// The level's scripts end, and their slots with them.
void PtrSlot_Clear();

// Whether a slot's object is in its pool: not one that is gone, nor an empty slot's
bool PtrSlot_Exists(uint32_t handle);

template <typename T> struct PtrSlot32
{
    uint32_t mHandle;

    operator T*() const
    {
        return static_cast<T*>(PtrSlot_Pointer(mHandle));
    }

    T* operator->() const
    {
        return static_cast<T*>(PtrSlot_Pointer(mHandle));
    }

    PtrSlot32& operator=(T* p)
    {
        mHandle = PtrSlot_Handle(p);
        return *this;
    }
};
