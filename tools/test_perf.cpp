// Host test 0.9.38 perf: logika ASLI jni/perf_logic.h +
// klasifikasi OpenFile no-alloc di jni/timecyc_logic.h +
// normalisasi effect di jni/effect_logic.h.
// Build: g++ -std=c++17 -Wall -Wextra -fsanitize=address,undefined
//        -fno-sanitize-recover=all tools/test_perf.cpp -o /tmp/test_perf
#include "../jni/perf_logic.h"
#include "../jni/timecyc_logic.h"
#include "../jni/effect_logic.h"

#include <cassert>
#include <cstdio>
#include <cstring>

using namespace vloader_perf;

int main()
{
    // Budget map: config tidak bisa mematikan regresi map.
    assert(ClampMapDecodePer100ms(0) == 1);
    assert(ClampMapDecodePer100ms(-5) == 1);
    assert(ClampMapDecodePer100ms(4) == 4);
    assert(ClampMapDecodePer100ms(999) == 32);

    // Tunggu HUD tidak pernah lagi 3 detik.
    assert(ClampHudWaitMs(-1) == 0);
    assert(ClampHudWaitMs(250) == 250);
    assert(ClampHudWaitMs(3000) == 1000);

    // Cap tekstur selalu POT 256/512/1024.
    assert(ClampTextureMaxSize(1024) == 1024);
    assert(ClampTextureMaxSize(4096) == 1024);
    assert(ClampTextureMaxSize(700) == 512);
    assert(ClampTextureMaxSize(512) == 512);
    assert(ClampTextureMaxSize(300) == 256);
    assert(ClampTextureMaxSize(0) == 256);
    assert(IsPowerOfTwo(256) && IsPowerOfTwo(1));
    assert(!IsPowerOfTwo(0) && !IsPowerOfTwo(300) && !IsPowerOfTwo(-4));

    // Stride raster: padding driver diterima, absurd ditolak.
    assert(StrideSane(1024, 256));
    assert(StrideSane(1088, 256)); // padding alignment
    assert(!StrideSane(512, 256));
    assert(!StrideSane(4096, 256));
    assert(!StrideSane(1026, 256));
    assert(!StrideSane(1024, 0));

    // Lowercase stack tanpa alokasi.
    char buf[40];
    assert(LowerNameToBuffer("Fist", buf, sizeof(buf)) == 4);
    assert(std::strcmp(buf, "fist") == 0);
    assert(LowerNameToBuffer("RADAR143", buf, sizeof(buf)) == 8);
    assert(LowerNameToBuffer("", buf, sizeof(buf)) == -1);
    assert(LowerNameToBuffer(nullptr, buf, sizeof(buf)) == -1);
    char small[4];
    assert(LowerNameToBuffer("fist", small, sizeof(small)) == -1);
    assert(LowerNameToBuffer("fis", small, sizeof(small)) == 3);

    // Budget jendela: 4 decode/100ms, jendela baru reset.
    WindowBudget b;
    assert(b.TryAcquire(1000, 100, 4));
    assert(b.TryAcquire(1010, 100, 4));
    assert(b.TryAcquire(1020, 100, 4));
    assert(b.TryAcquire(1099, 100, 4));
    assert(!b.TryAcquire(1099, 100, 4)); // burst ditahan
    assert(b.TryAcquire(1100, 100, 4));  // jendela baru
    assert(b.TryAcquire(5000, 100, 4));  // lompat jauh reset
    // 144 tile pada 4/100ms = 36 jendela = 3,6 detik bertahap,
    // bukan burst <1 detik seperti bukti 0.9.37.
    WindowBudget b2;
    int decoded = 0;
    for (long long t = 0; decoded < 144; t += 100)
        while (decoded < 144 && b2.TryAcquire(t, 100, 4)) decoded++;
    assert(decoded == 144);

    // OpenFile classify tetap exact sesudah optimasi no-alloc:
    // hanya timecyc/colorcycle yang dibelokkan, lain tidak.
    using vloader_timecyc::ClassifyOpenPath;
    using vloader_timecyc::OpenKind;
    assert(ClassifyOpenPath("TIMECYC.DAT").kind == OpenKind::Timecyc);
    assert(ClassifyOpenPath("TIMECYC.DAT").bareInDataDir);
    assert(ClassifyOpenPath("DATA\\TIMECYC.DAT").kind == OpenKind::Timecyc);
    assert(!ClassifyOpenPath("DATA\\TIMECYC.DAT").bareInDataDir);
    assert(ClassifyOpenPath("./data/colorcycle.dat").kind ==
           OpenKind::Colorcycle);
    assert(ClassifyOpenPath("data\\colorcycle.dat").kind ==
           OpenKind::Colorcycle);
    assert(ClassifyOpenPath("DATA\\HANDLING.CFG").kind == OpenKind::None);
    assert(ClassifyOpenPath("models\\effects.fxp").kind == OpenKind::None);
    assert(ClassifyOpenPath("/storage/emulated/0/timecyc.dat").kind ==
           OpenKind::None);
    assert(ClassifyOpenPath("xtimecyc.dat").kind == OpenKind::None);
    assert(ClassifyOpenPath("timecyc.dat.bak").kind == OpenKind::None);
    assert(ClassifyOpenPath("").kind == OpenKind::None);
    assert(ClassifyOpenPath(nullptr).kind == OpenKind::None);

    std::printf("test_perf PASS\n");
    return 0;
}
