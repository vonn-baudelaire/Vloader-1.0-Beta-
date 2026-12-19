






#include "../jni/texfind_chain.h"
#include <cassert>
#include <cstdio>
#include <cstring>

static int g_sampHits = 0, g_gameHits = 0;
static void* SampFind(const char* name)
{
    g_sampHits++;
    
    if (name && (std::strcmp(name, "samp_hat") == 0 ||
                 std::strcmp(name, "samp_beanie") == 0 ||
                 std::strcmp(name, "helmetmap2") == 0))
        return reinterpret_cast<void*>(0x5A11);
    return nullptr;
}
static void* GameFind(const char* name)
{
    g_gameHits++;
    if (name && std::strcmp(name, "world_rock") == 0)
        return reinterpret_cast<void*>(0x6A11);
    return nullptr;
}
static void* OurFind(const char*) { return reinterpret_cast<void*>(0xBAD); }

int main()
{
    using namespace vloader_texfind;
    Chain c;
    int by = -2;
    assert(c.Call("samp_hat", &by) == nullptr && by == -1); 
    assert(!c.Add(nullptr, &OurFind));
    assert(!c.Add(&OurFind, &OurFind)); 
    assert(c.Add(&SampFind, &OurFind)); 
    assert(!c.Add(&SampFind, &OurFind)); 
    assert(c.Add(&GameFind, &OurFind)); 
    assert(c.size() == 2);

    
    
    g_sampHits = g_gameHits = 0;
    assert(c.Call("world_rock", &by) == reinterpret_cast<void*>(0x6A11));
    assert(by == 1 && g_gameHits == 1 && g_sampHits == 0);

    
    
    assert(c.Call("samp_hat", &by) == reinterpret_cast<void*>(0x5A11));
    assert(by == 0);
    assert(c.Call("samp_beanie", &by) == reinterpret_cast<void*>(0x5A11));
    assert(by == 0);

    
    assert(c.Call("tidak_ada", &by) == nullptr && by == -1);

    
    
    assert(c.Call("HelmetMap2", &by) == nullptr && by == -1);
    assert(c.CallLower("HelmetMap2", &by) == reinterpret_cast<void*>(0x5A11));
    assert(by == 0);
    
    
    g_sampHits = g_gameHits = 0;
    assert(c.CallLower("helmetmap2", &by) == nullptr && by == -1);
    assert(g_sampHits == 0 && g_gameHits == 0);
    
    
    char buf[64];
    assert(Chain::MakeLower("HelmetMap2", buf, sizeof(buf)));
    assert(std::strcmp(buf, "helmetmap2") == 0);
    assert(!Chain::MakeLower("helmetmap2", buf, sizeof(buf)));
    assert(!Chain::MakeLower(nullptr, buf, sizeof(buf)));
    char tiny[4];
    assert(!Chain::MakeLower("HelmetMap2", tiny, sizeof(tiny)));
    printf("test_texfind_chain PASS\n");
    return 0;
}
