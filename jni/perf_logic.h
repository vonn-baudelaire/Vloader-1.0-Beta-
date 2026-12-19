// Vloader 0.9.38: logika perf murni (host-testable, tanpa Android/AML).
// Bukti 0.9.37 Nezuko (Vloader-47576b95.zip): timecyc served=2 +
// effect FXP 180 + map served=208 decoded=144, tapi ANR sekali.
// Log sesi terakhir: 144 tile map ter-decode dalam <1 detik di
// thread game (map_decode_ms=545, maks 9ms/tile) + upload raster
// 37MiB sekaligus. Budget jendela di bawah menyebar decode tile
// supaya satu frame/pause tidak menanggung semuanya; tile yang
// ditunda jatuh ke stok dulu lalu diganti permintaan berikutnya
// (RequestMapSection dipanggil per frame), regresi map utuh.
#pragma once
#include <cctype>
#include <cstddef>
#include <cstdint>
#include <cstring>

namespace vloader_perf {

// Decode tile per jendela 100ms. Bawaan 4 (~16ms CPU/100ms worst
// case tile 4ms) -> 144 tile terisi ~3,6 detik bertahap, bukan
// burst 545ms. Minimum 1: config tidak bisa mematikan map
// (aturan 0.9.32). Maksimum 32 untuk device kuat eksplisit.
inline int ClampMapDecodePer100ms(int v)
{
    if (v < 1) return 1;
    if (v > 32) return 32;
    return v;
}

// Tunggu decode HUD di thread game. Dulu 3000ms = tersangka ANR
// langsung (input tidak diproses selama menunggu). Bawaan 250ms:
// decode HUD contoh VoN 117ms, jadi normal tetap keburu; device
// lambat jatuh ke sprite stok sesi itu, bukan ANR. 0 = tidak
// pernah menunggu. Maksimum 1000ms.
inline int ClampHudWaitMs(int v)
{
    if (v < 0) return 0;
    if (v > 1000) return 1000;
    return v;
}

// Cap tekstur model/HUD/effect. Bawaan 1024 = perilaku terbukti.
// User device lemah boleh turun eksplisit ke 512/256 (kualitas
// turun, RAM/GPU turun 4x/16x). Di bawah 256 ditolak supaya
// font/HUD tidak hancur; di atas 1024 ditolak (NPOT/raksasa
// rawan driver GPU mobile). Hasil selalu power-of-two: raster
// NPOT adalah sumber masalah klasik Mali/Adreno/PowerVR lama.
inline int ClampTextureMaxSize(int v)
{
    if (v >= 1024) return 1024;
    if (v >= 512) return 512;
    return 256;
}

inline bool IsPowerOfTwo(int v) { return v > 0 && (v & (v - 1)) == 0; }

// Stride raster Rw masuk akal untuk RGBA8888 lebar w: minimal
// w*4, kelipatan 4, tidak absurd. Driver GPU boleh mem-padding
// baris raster (alignment); menyalin datar w*h*4 mengabaikan
// stride = stripe garbled (bukti map 0.9.27) dan di driver lain
// bisa menulis melewati baris terakhir. Tidak masuk akal ->
// pemanggil fallback memcpy datar (perilaku lama terbukti).
inline bool StrideSane(int32_t stride, int w)
{
    return w > 0 && stride >= w * 4 && stride <= w * 8 &&
           (stride % 4) == 0;
}

// Lowercase nama ke buffer stack tanpa alokasi. Return panjang,
// atau -1 bila kosong/terlalu panjang untuk buffer (nama tekstur
// GTA maks 32 char; pemanggil meneruskan ke fungsi asli).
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

// Budget decode jendela tetap. TIDAK thread-safe sendiri:
// pemanggil memegang mutex map (semua jalur decode tile sudah
// di bawah g_MapMutex). nowMs monotonik (steady_clock).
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

} // namespace vloader_perf
