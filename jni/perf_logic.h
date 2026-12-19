








#pragma once
#include <cctype>
#include <cstddef>
#include <cstdint>
#include <cstring>

namespace vloader_perf {





inline int ClampMapDecodePer100ms(int v)
{
    if (v < 1) return 1;
    if (v > 32) return 32;
    return v;
}






inline int ClampHudWaitMs(int v)
{
    if (v < 0) return 0;
    if (v > 1000) return 1000;
    return v;
}







inline int ClampTextureMaxSize(int v)
{
    if (v >= 1024) return 1024;
    if (v >= 512) return 512;
    return 256;
}

inline bool IsPowerOfTwo(int v) { return v > 0 && (v & (v - 1)) == 0; }







inline bool StrideSane(int32_t stride, int w)
{
    return w > 0 && stride >= w * 4 && stride <= w * 8 &&
           (stride % 4) == 0;
}




inline int LowerNameToBuffer(const char* name, char* buf, size_t cap)
{
    if (!name || !buf || cap < 2) return -1;
    size_t len = 0;
    for (; name[len]; len++)
    {
        if (len + 1 >= cap) return -1;
        buf[len] = static_cast<char>(
            std::tolower(static_cast<unsigned char>(name[len])));
    }
    if (len == 0) return -1;
    buf[len] = '\0';
    return static_cast<int>(len);
}




struct WindowBudget {
    long long windowStartMs = -1;
    int used = 0;
    bool TryAcquire(long long nowMs, long long windowMs, int maxPerWindow)
    {
        if (maxPerWindow < 1) maxPerWindow = 1;
        if (windowMs < 1) windowMs = 1;
        if (windowStartMs < 0 || nowMs - windowStartMs >= windowMs)
        {
            windowStartMs = nowMs;
            used = 0;
        }
        if (used >= maxPerWindow) return false;
        used++;
        return true;
    }
};

} 
