// Host test Beta 1.0 UI7: rantai find callback + fallback lowercase.
// Bukti UI6 James: toys putih sembuh (chain served 4796), tersisa
// Motorcycle Helmet 4: TexFind miss HelmetMap2 di kedua callback;
// tekstur stok MatClothes.txd namanya helmetmap2 lowercase.
// Bukti UI5 James: libsamp pasang callback 18:59:56, libGTASA
// pasang lagi 18:59:59, guard lama membuang callback SA-MP ->
// tekstur stok toys/hats tertentu NULL -> putih.
#include "../jni/texfind_chain.h"
#include <cassert>
#include <cstdio>
#include <cstring>

static int g_sampHits = 0, g_gameHits = 0;
static void* SampFind(const char* name)
{
    g_sampHits++;
    // Dictionary SA-MP: hanya nama toys stok tertentu.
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
    assert(c.Call("samp_hat", &by) == nullptr && by == -1); // kosong
    assert(!c.Add(nullptr, &OurFind));
    assert(!c.Add(&OurFind, &OurFind)); // anti rekursi
    assert(c.Add(&SampFind, &OurFind)); // libsamp dulu (UI5 18:59:56)
    assert(!c.Add(&SampFind, &OurFind)); // dedupe
    assert(c.Add(&GameFind, &OurFind)); // libGTASA (18:59:59)
    assert(c.size() == 2);

    // Setter terakhir utama: nama dunia dilayani game (indeks 1),
    // callback SA-MP tidak dipanggil.
    g_sampHits = g_gameHits = 0;
    assert(c.Call("world_rock", &by) == reinterpret_cast<void*>(0x6A11));
    assert(by == 1 && g_gameHits == 1 && g_sampHits == 0);

    // Nama stok SA-MP: game NULL -> fallback SA-MP (indeks 0).
    // Inilah yang hilang di guard lama (hanya simpan terakhir).
    assert(c.Call("samp_hat", &by) == reinterpret_cast<void*>(0x5A11));
    assert(by == 0);
    assert(c.Call("samp_beanie", &by) == reinterpret_cast<void*>(0x5A11));
    assert(by == 0);

    // Nama tidak dikenal siapa pun: tetap NULL (putih stok asli).
    assert(c.Call("tidak_ada", &by) == nullptr && by == -1);

    // UI7 HelmetMap2: exact case NULL di kedua callback (bukti
    // log UI6), retry lowercase ketemu di dictionary SA-MP.
    assert(c.Call("HelmetMap2", &by) == nullptr && by == -1);
    assert(c.CallLower("HelmetMap2", &by) == reinterpret_cast<void*>(0x5A11));
    assert(by == 0);
    // Nama sudah lowercase: tidak di-retry (hasil pasti sama),
    // callback tidak dipanggil lagi.
    g_sampHits = g_gameHits = 0;
    assert(c.CallLower("helmetmap2", &by) == nullptr && by == -1);
    assert(g_sampHits == 0 && g_gameHits == 0);
    // MakeLower: berubah hanya bila ada huruf besar, nama
    // kepanjangan ditolak (jangan tebak potongan nama).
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
