// Host test 0.9.24 lazy map: logika ASLI dari jni/lazy_map.h
// (bukan salinan). Build:
//   g++ -std=c++17 -Wall -Wextra -fsanitize=address,undefined
//       -fno-sanitize-recover=all tools/test_lazy_map.cpp -o /tmp/test_lazy_map
#include "../jni/lazy_map.h"

#include <cassert>
#include <cstdio>
#include <vector>

using namespace vloader_lazy;

static void Put32(std::vector<uint8_t>& d, size_t off, uint32_t v)
{ std::memcpy(d.data() + off, &v, 4); }
static void Put16(std::vector<uint8_t>& d, size_t off, uint16_t v)
{ std::memcpy(d.data() + off, &v, 2); }

// Bangun satu chunk texture native 0x15 seperti layout TXD yang
// dibaca ParseTxdTextures: header chunk, header struct chunk,
// struct 92 byte (name+8, rasterFormat+72, d3d+76, w+80, h+82,
// dataSize+88), lalu data level-0.
static std::vector<uint8_t> TexChunk(const char* name, int w, int h,
                                     uint32_t d3d, uint32_t rasterFormat,
                                     uint32_t dataSize, uint8_t fill)
{
    std::vector<uint8_t> c(12 + 12 + 92 + dataSize, fill);
    Put32(c, 0, 0x15);
    Put32(c, 4, static_cast<uint32_t>(12 + 92 + dataSize));
    Put32(c, 8, 0x1803FFFF);
    Put32(c, 12, 0x01);
    Put32(c, 16, 92 + dataSize);
    size_t st = 24;
    std::memset(c.data() + st + 8, 0, 32);
    std::memcpy(c.data() + st + 8, name, std::strlen(name));
    Put32(c, st + 72, rasterFormat);
    Put32(c, st + 76, d3d);
    Put16(c, st + 80, static_cast<uint16_t>(w));
    Put16(c, st + 82, static_cast<uint16_t>(h));
    Put32(c, st + 88, dataSize);
    return c;
}

static FILE* TmpFile(const std::vector<uint8_t>& d)
{
    FILE* f = tmpfile();
    assert(f);
    if (!d.empty()) assert(fwrite(d.data(), 1, d.size(), f) == d.size());
    rewind(f);
    return f;
}

int main()
{
    // Klasifikasi nama: tile map ya, sprite HUD kecil bukan.
    assert(IsMapTextureName("radar00"));
    assert(IsMapTextureName("radar143"));
    assert(IsMapTextureName("RADAR07"));
    assert(IsMapTextureName("map"));
    assert(IsMapTextureName("Map"));
    assert(!IsMapTextureName("radardisc"));
    assert(!IsMapTextureName("radar_police"));
    assert(!IsMapTextureName("radarRingPlane"));
    assert(!IsMapTextureName("radar1"));     // GTA selalu 2-3 digit
    assert(!IsMapTextureName("radar0000"));
    assert(!IsMapTextureName("fist"));
    assert(!IsMapTextureName("font1"));
    assert(!IsMapTextureName("map2"));
    assert(!IsMapTextureName(""));
    assert(!IsMapTextureName(nullptr));

    assert(PathUnderHudMap("/x/monetloader/vloader/hud/map/radar00.png"));
    assert(PathUnderHudMap("/x/vloader/hud/map/pack/fronten2.txd"));
    assert(!PathUnderHudMap("/x/vloader/hud/radar/radardisc.png"));
    assert(!PathUnderHudMap("/x/vloader/hud/mapx/radar00.png"));

    // Cap 0.9.28: bawaan 256, naik eksplisit maks 512.
    assert(ClampMapMaxSize(256) == 256);
    assert(ClampMapMaxSize(512) == 512);
    assert(ClampMapMaxSize(1024) == 512);
    assert(ClampMapMaxSize(4096) == 512);
    // Budget byte: 144 tile 256 = 36MiB muat 64MiB; 512 turun.
    assert(EffectiveMapCap(256, 512, 512, 36ll << 20, 64ll << 20) == 256);
    assert(EffectiveMapCap(512, 512, 512, 63ll << 20, 64ll << 20) == 512);
    assert(EffectiveMapCap(512, 512, 512, 67000000ll, 64ll << 20) == 128);
    assert(EffectiveMapCap(512, 512, 512, 0, 64ll << 20) == 512);
    assert(ClampMapMaxSize(0) == 64);
    assert(CappedDim(1024, 512) == 512);
    assert(CappedDim(512, 512) == 512);
    assert(CappedDim(256, 512) == 256);
    assert(CappedDim(300, 512) == 256);
    assert(CappedDim(2048, 1024) == 1024);
    assert(CappedDim(1024, 1024) == 1024);
    // Aritmetika risiko eager 144 tile (alasan lazy):
    assert(144ull * 256 * 256 * 4 == 36ull << 20);
    assert(144ull * 512 * 512 * 4 == 144ull << 20);
    assert(144ull * 1024 * 1024 * 4 == 576ull << 20);

    // TXD sintetis: dictionary + fist (bukan map) + radar00 lama +
    // map (fronten2) + radar00 baru (duplikat, terakhir menang).
    const uint32_t DXT5 = 0x35545844, DXT1 = 0x31545844;
    std::vector<uint8_t> txd;
    auto append = [&](const std::vector<uint8_t>& c) {
        txd.insert(txd.end(), c.begin(), c.end());
    };
    std::vector<uint8_t> dict(12, 0);
    Put32(dict, 0, 0x16); Put32(dict, 4, 0);
    append(dict);
    append(TexChunk("fist", 128, 128, DXT5, 0x0500, 128 * 128, 0x11));
    append(TexChunk("radar00", 256, 256, DXT1, 0x0500, 256 * 256 / 2, 0x22));
    append(TexChunk("map", 1024, 1024, DXT5, 0x0500, 1024 * 1024, 0x33));
    size_t lastRadarOff = txd.size();
    append(TexChunk("radar00", 512, 512, DXT5, 0x0500, 512 * 512, 0x44));

    FILE* f = TmpFile(txd);
    TxdTexInfo info;
    assert(FindTxdTexture(f, "radar00", info));
    assert(info.w == 512 && info.h == 512); // terakhir menang
    assert(info.dataOff == lastRadarOff + 24 + 88);
    assert(TxdNeededBytes(info, 1) == 512ull * 512 + 4); // +rasterSize
    assert(FindTxdTexture(f, "map", info));
    assert(info.w == 1024 && TxdNeededBytes(info, 1) == 1024ull * 1024 + 4);
    assert(FindTxdTexture(f, "fist", info) && info.w == 128);
    assert(!FindTxdTexture(f, "radar99", info));
    fclose(f);

    // dataSize lebih kecil dari kebutuhan level-0 -> ditolak.
    TxdTexInfo bad = info;
    bad.w = 512; bad.h = 512; bad.dataSize = 100;
    assert(TxdNeededBytes(bad, 1) == 0);
    // Raw 8888 4096 = 64MiB transient -> ditolak; 2048 diterima.
    bad.w = 4096; bad.h = 4096; bad.rasterFormat = 0x0500;
    bad.dataSize = 0xFFFFFFFFu;
    assert(TxdNeededBytes(bad, -1) == 0);
    bad.w = 2048; bad.h = 2048;
    assert(TxdNeededBytes(bad, -1) == 2048ull * 2048 * 4 + 4);
    bad.w = 8192; bad.h = 16;
    assert(TxdNeededBytes(bad, 1) == 0);

    // Chunk truncated: scan berhenti aman, tidak baca lewat EOF.
    std::vector<uint8_t> trunc = txd;
    trunc.resize(trunc.size() - 1000);
    f = TmpFile(trunc);
    assert(FindTxdTexture(f, "map", info));      // sebelum potongan
    assert(!FindTxdTexture(f, "radar00", info) || info.w == 256);
    fclose(f);
    // File sampah/kosong.
    f = TmpFile(std::vector<uint8_t>(64, 0xFF));
    assert(!FindTxdTexture(f, "map", info));
    fclose(f);
    f = TmpFile({});
    assert(!FindTxdTexture(f, "map", info));
    fclose(f);

    // PNG IHDR.
    uint8_t png[24] = {137, 80, 78, 71, 13, 10, 26, 10,
                       0, 0, 0, 13, 'I', 'H', 'D', 'R',
                       0, 0, 4, 0, 0, 0, 2, 0}; // 1024x512
    int pw = 0, ph = 0;
    assert(PngDimensions(png, sizeof(png), pw, ph) && pw == 1024 && ph == 512);
    png[0] = 0;
    assert(!PngDimensions(png, sizeof(png), pw, ph));
    assert(!PngDimensions(png, 10, pw, ph));

    // Palette PAL8: header88 + palette1024 + rasterSize + index.
    {
        std::vector<uint8_t> pc(12 + 12 + 88 + 1024 + 4 + 64 * 64, 0);
        Put32(pc, 0, 0x15);
        Put32(pc, 4, static_cast<uint32_t>(12 + 88 + 1024 + 4 + 64 * 64));
        Put32(pc, 12, 0x01);
        Put32(pc, 16, static_cast<uint32_t>(88 + 1024 + 4 + 64 * 64));
        size_t st = 24;
        std::memcpy(pc.data() + st + 8, "radar00", 7);
        Put32(pc, st + 72, 0x2500); // PAL8|8888
        Put32(pc, st + 76, 0);
        Put16(pc, st + 80, 64); Put16(pc, st + 82, 64);
        pc[st + 84] = 8; pc[st + 85] = 1;
        Put32(pc, st + 88 + 1024, 64 * 64);
        FILE* pf = TmpFile(pc);
        TxdTexInfo pi;
        assert(FindTxdTexture(pf, "radar00", pi));
        assert(pi.paletteBytes == 1024 && pi.depth == 8);
        assert(pi.dataSize == 64u * 64u);
        assert(pi.dataOff == 24 + 88);
        assert(TxdNeededBytes(pi, -1) == 1024 + 4 + 64ull * 64);
        fclose(pf);
        assert(TxdPaletteBytes(0x2500) == 1024);
        assert(TxdPaletteBytes(0x4500) == 64);
        assert(TxdPaletteBytes(0x0500) == 0);
        assert(TxdRawBpp(0x0600, 24) == 3 && TxdRawBpp(0x0600, 32) == 4);
        assert(TxdRawBpp(0x0400, 8) == 1 && TxdRawBpp(0x0F00, 32) == 0);
    }
    std::printf("LAZY MAP HOST TEST PASS\n");
    // 0.9.27 tile array: indeks + keputusan + simulasi refcount.
    assert(TileIndex(0, 0) == 0);
    assert(TileIndex(11, 0) == 11);
    assert(TileIndex(0, 1) == 12);
    assert(TileIndex(11, 11) == 143);
    assert(TileIndex(-1, 0) == -1 && TileIndex(12, 0) == -1);
    assert(TileIndex(0, -1) == -1 && TileIndex(0, 12) == -1);
    int stock = 0, oursTex = 0;
    assert(DecideTileAction(nullptr, nullptr, false) == TileAction::kOriginal);
    assert(DecideTileAction(&stock, nullptr, false) == TileAction::kOriginal);
    assert(DecideTileAction(nullptr, nullptr, true) == TileAction::kDecodeThenWrite);
    assert(DecideTileAction(&stock, nullptr, true) == TileAction::kDecodeThenWrite);
    assert(DecideTileAction(nullptr, &oursTex, true) == TileAction::kWriteOurs);
    assert(DecideTileAction(&stock, &oursTex, true) == TileAction::kWriteOurs);
    assert(DecideTileAction(&oursTex, &oursTex, true) == TileAction::kAlreadyOurs);
    // Simulasi array+refcount paritas Request/Remove asli:
    // tulis kita = Pin +1, Remove game = Destroy -1, ref dasar
    // cache = 1 menjaga hidup; siklus tulis/hapus seimbang.
    void* tiles[144] = {};
    int ref = 1; // ref dasar cache
    for (int cycle = 0; cycle < 100; cycle++)
    {
        int idx = TileIndex(cycle % 12, (cycle / 12) % 12);
        tiles[idx] = &oursTex; ref++;       // WriteMapTile + Pin
        assert(tiles[idx] == &oursTex);
        tiles[idx] = nullptr; ref--;        // RemoveMapSection Destroy
        assert(ref == 1);
    }
    printf("HOST MAPTILE PASS\n");

    return 0;
}
