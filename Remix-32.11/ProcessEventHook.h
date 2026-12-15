#pragma once

#include <cstdint>

namespace PumpkinProjectile
{
    constexpr uintptr_t ProcessEventRva = 0x1655C14;
    constexpr uintptr_t ProcessEventVft = 0x46;
    inline bool bProjectilePumpkinReplace = true;
    inline float ProjectileCollisionScale = 2.5f;

    void Log(const char* Module, const char* Fmt, ...);
    void Install();
    void SyncHitboxVelocities(); // keeps grapple hitboxes moving with their projectile
    void ClearObjectCaches();

    // Runs before every ProcessEvent call; return true to swallow the call (used to hold back win-screen RPCs).
    inline bool (*PreProcessEventFilter)(void* Object, void* Function, void* Params) = nullptr;    // forget cached object/class pointers (called before garbage collection)
}