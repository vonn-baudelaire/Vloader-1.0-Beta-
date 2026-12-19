




#include "../jni/perf_logic.h"
#include "../jni/timecyc_logic.h"
#include "../jni/effect_logic.h"

#include <cassert>
#include <cstdio>
#include <cstring>

using namespace vloader_perf;

int main()
{
    
    assert(ClampMapDecodePer100ms(0) == 1);
    assert(ClampMapDecodePer100ms(-5) == 1);
    assert(ClampMapDecodePer100ms(4) == 4);
    assert(ClampMapDecodePer100ms(999) == 32);

    
    assert(ClampHudWaitMs(-1) == 0);
    assert(ClampHudWaitMs(250) == 250);
    assert(ClampHudWaitMs(3000) == 1000);

    
    assert(ClampTextureMaxSize(1024) == 1024);
    assert(ClampTextureMaxSize(4096) == 1024);
    assert(ClampTextureMaxSize(700) == 512);
    assert(ClampTextureMaxSize(512) == 512);
    assert(ClampTextureMaxSize(300) == 256);
    assert(ClampTextureMaxSize(0) == 256);
    assert(IsPowerOfTwo(256) && IsPowerOfTwo(1));
    assert(!IsPowerOfTwo(0) && !IsPowerOfTwo(300) && !IsPowerOfTwo(-4));

    
    assert(StrideSane(1024, 256));
    assert(StrideSane(1088, 256)); 
    assert(!StrideSane(512, 256));
    assert(!StrideSane(4096, 256));
    assert(!StrideSane(1026, 256));
    assert(!StrideSane(1024, 0));

    
    char buf[40];
    assert(LowerNameToBuffer("Fist", buf, sizeof(buf)) == 4);
    assert(std::strcmp(buf, "fist") == 0);
    assert(LowerNameToBuffer("RADAR143", buf, sizeof(buf)) == 8);
    assert(LowerNameToBuffer("", buf, sizeof(buf)) == -1);
    assert(LowerNameToBuffer(nullptr, buf, sizeof(buf)) == -1);
    char small[4];
    assert(LowerNameToBuffer("fist", small, sizeof(small)) == -1);
    assert(LowerNameToBuffer("fis", small, sizeof(small)) == 3);

    
    WindowBudget b;
    assert(b.TryAcquire(1000, 100, 4));
    assert(b.TryAcquire(1010, 100, 4));
    assert(b.TryAcquire(1020, 100, 4));
    assert(b.TryAcquire(1099, 100, 4));
    assert(!b.TryAcquire(1099, 100, 4)); 
    assert(b.TryAcquire(1100, 100, 4));  
    assert(b.TryAcquire(5000, 100, 4));  
    
    
    WindowBudget b2;
    int decoded = 0;
    for (long long t = 0; decoded < 144; t += 100)
        while (decoded < 144 && b2.TryAcquire(t, 100, 4)) decoded++;
    assert(decoded == 144);

    
    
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
