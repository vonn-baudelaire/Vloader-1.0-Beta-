// Vloader 0.9.28 (basis 0.9.24): logika murni lazy map (tanpa dependensi Android/AML)
// supaya bisa di-host-test dengan ASan/UBSan (tools/test_lazy_map.cpp).
// Dipakai main.cpp untuk: klasifikasi nama map, cap ukuran, cari satu
// tekstur di dalam TXD tanpa membaca seluruh file, dan baca dimensi PNG.
//
// Alasan lazy: mod map user ~180MB, 144 tile radar + fronten2 "map".
// Decode eager semua tile ke RGBA = 36MiB (256px) / 144MiB (512px) /
// 576MiB (1024px) CPU RAM sebelum game sempat jalan -> OOM/ANR/FPS
// drop di 32-bit. Lazy = index nama->path saja; satu tile di-decode
// saat RwTextureRead memintanya, RGBA CPU dibebaskan sesudah
// RwTexture dibuat, pointer Rw di-cache.
#pragma once

#include <cctype>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>

namespace vloader_lazy {

// Nama tekstur map GTA SA: radar00..radar143 (tile radar/pause map)
// dan "map" (tekstur peta pause di fronten2.txd). radardisc,
// radar_police, radarRingPlane BUKAN map: itu sprite HUD kecil yang
// tetap eager seperti 0.9.23 terbukti. radar + 2-3 digit diterima
// semua (radar144+ tidak ada di game, lazy pun tidak merugikan).
inline bool IsMapTextureName(const char* name)
{
    if (!name || !name[0]) return false;
    char low[40];
    size_t len = 0;
    for (; name[len] && len < sizeof(low) - 1; len++)
        low[len] = static_cast<char>(
            std::tolower(static_cast<unsigned char>(name[len])));
    if (name[len]) return false; // >39 char bukan nama map
    low[len] = '\0';
    if (std::strcmp(low, "map") == 0) return true;
    if (len < 7 || len > 8) return false; // radar + 2..3 digit
    if (std::memcmp(low, "radar", 5) != 0) return false;
    for (size_t i = 5; i < len; i++)
        if (!std::isdigit(static_cast<unsigned char>(low[i]))) return false;
    return true;
}

// Apa pun di bawah folder hud/map/ dianggap map (pack map user bisa
// memakai nama tekstur non-standar). Path memakai '/' (Android).
inline bool PathUnderHudMap(const std::string& path)
{
    return path.find("/hud/map/") != std::string::npos;
}

// map_max_size: bawaan 256 sejak 0.9.28. Bukti Nezuko 0.9.27:
// 144 tile 512 = 150011904 byte raster sekaligus, pause map
// garbled stripe RGB. 144 tile 256 = 36MiB, jauh lebih aman di
// 32-bit/Mali. User boleh naik ke 512 eksplisit, di atas itu
// ditolak; budget byte di main.cpp tetap menjaga total cache.
inline int ClampMapMaxSize(int v)
{
    if (v < 64) return 64;
    if (v > 512) return 512;
    return v;
}

// Cap efektif satu tile supaya total raster map tidak melewati
// budget: turunkan POT sampai muat, minimum 64. Dipakai sebelum
// decode (estimasi dari dimensi sumber yang sudah di-cap).
inline int EffectiveMapCap(int wantCap, int srcW, int srcH,
                           long long usedBytes, long long budgetBytes)
{
    int cap = ClampMapMaxSize(wantCap);
    if (budgetBytes <= 0) return cap;
    while (cap > 64)
    {
        int tw = srcW, th = srcH;
        // CappedDim dideklarasikan di bawah; hitung POT inline.
        auto capped = [](int v, int m) {
            int p = 1; while (p * 2 <= v && p < m) p *= 2; return p;
        };
        tw = capped(srcW, cap); th = capped(srcH, cap);
        long long est = static_cast<long long>(tw) * th * 4;
        if (usedBytes + est <= budgetBytes) break;
        cap /= 2;
    }
    return cap;
}

// Dimensi hasil cap power-of-two (perilaku CapSkinTexture lama):
// turun ke POT terbesar yang <= nilai dan <= maxSize.
inline int CappedDim(int v, int maxSize)
{
    int p = 1;
    while (p * 2 <= v && p < maxSize) p *= 2;
    return p;
}

struct TxdTexInfo {
    int w = 0;
    int h = 0;
    uint32_t rasterFormat = 0;
    uint32_t d3d = 0;
    uint32_t dataSize = 0;   // rasterSize level-0 (tanpa palette)
    uint64_t dataOff = 0;    // offset palette (bila ada) / data level-0
    int depth = 0;
    int numLevels = 0;
    int paletteBytes = 0;    // 1024 PAL8, 64 PAL4, 0 tanpa palette
    uint32_t platformId = 0;
};

// Palette TXD PC: PAL8 = 256 warna RGBA, PAL4 = 16 warna RGBA,
// terletak sesudah header 88 byte, sebelum rasterSize level-0.
// 0.9.27 mengabaikan ini: dataSize terbaca dari warna palette
// pertama dan pixel terbaca dari palette -> stripe garbled.
inline int TxdPaletteBytes(uint32_t rasterFormat)
{
    if (rasterFormat & 0x2000) return 256 * 4;
    if (rasterFormat & 0x4000) return 16 * 4;
    return 0;
}

// Byte per pixel raw dari rasterFormat+depth; 0 = tidak dikenal.
// 888 depth24 = 3 byte, depth32 = 4 byte (X8R8G8B8).
inline int TxdRawBpp(uint32_t rasterFormat, int depth)
{
    uint32_t fmt = rasterFormat & 0x0F00;
    if (fmt == 0x0500) return 4;                    // 8888
    if (fmt == 0x0600) return depth == 24 ? 3 : 4;  // 888
    if (fmt == 0x0400) return 1;                    // LUM8
    if (fmt == 0x0100 || fmt == 0x0200 || fmt == 0x0300 ||
        fmt == 0x0A00) return 2;                    // 1555/565/4444/555
    return 0;
}

// Cari SATU tekstur bernama wantLower (sudah lowercase) di TXD lewat
// fseek antar-header chunk; file TIDAK dibaca utuh. Nama duplikat:
// kemunculan TERAKHIR menang (paritas ParseTxdTextures eager dengan
// forceOverwrite). Semua offset divalidasi terhadap ukuran file dan
// batas chunk; chunk rusak/truncated menghentikan scan dengan aman.
inline bool FindTxdTexture(FILE* f, const char* wantLower, TxdTexInfo& out)
{
    if (!f || !wantLower || !wantLower[0]) return false;
    if (fseek(f, 0, SEEK_END) != 0) return false;
    long fileSizeL = ftell(f);
    if (fileSizeL < 12) return false;
    uint64_t fileSize = static_cast<uint64_t>(fileSizeL);
    bool found = false;
    uint64_t off = 0;
    while (off + 12 <= fileSize)
    {
        uint32_t hdr[3] = {0, 0, 0};
        if (fseek(f, static_cast<long>(off), SEEK_SET) != 0) break;
        if (fread(hdr, 4, 3, f) != 3) break;
        uint32_t type = hdr[0], size = hdr[1];
        if (type == 0x16) { off += 12; continue; } // dictionary: masuk
        if (size == 0) break;
        uint64_t chunkEnd = off + 12ull + size;
        if (chunkEnd > fileSize) break; // truncated/korup: berhenti aman
        if (type == 0x15 && size >= 104) // texture native
        {
            // struct di off+24 (lewati header chunk + header struct
            // chunk 0x01): name+8[32], rasterFormat+72, d3d+76,
            // w+80, h+82, dataSize+88, data level-0 di +92.
            uint8_t st[92];
            if (fseek(f, static_cast<long>(off + 24), SEEK_SET) == 0 &&
                fread(st, 1, sizeof(st), f) == sizeof(st))
            {
                char nm[33] = {0};
                std::memcpy(nm, st + 8, 32);
                for (int i = 0; nm[i]; i++)
                    nm[i] = static_cast<char>(std::tolower(
                        static_cast<unsigned char>(nm[i])));
                if (std::strcmp(nm, wantLower) == 0)
                {
                    TxdTexInfo info;
                    std::memcpy(&info.platformId, st, 4);
                    std::memcpy(&info.rasterFormat, st + 72, 4);
                    std::memcpy(&info.d3d, st + 76, 4);
                    uint16_t w = 0, h = 0;
                    std::memcpy(&w, st + 80, 2);
                    std::memcpy(&h, st + 82, 2);
                    info.w = w;
                    info.h = h;
                    info.depth = st[84];
                    info.numLevels = st[85];
                    info.paletteBytes = TxdPaletteBytes(info.rasterFormat);
                    // Layout: header88 [palette] rasterSize4 data.
                    uint64_t sizeOff = off + 24 + 88 +
                        static_cast<uint64_t>(info.paletteBytes);
                    uint32_t ds = 0;
                    if (sizeOff + 4 <= chunkEnd &&
                        fseek(f, static_cast<long>(sizeOff), SEEK_SET) == 0 &&
                        fread(&ds, 4, 1, f) == 1)
                    {
                        info.dataSize = ds;
                        info.dataOff = off + 24 + 88; // palette / size
                        if (sizeOff + 4 <= chunkEnd &&
                            info.dataSize <= chunkEnd - (sizeOff + 4))
                        {
                            out = info;
                            found = true; // lanjut scan: terakhir menang
                        }
                    }
                }
            }
        }
        off = chunkEnd;
    }
    return found;
}

// Byte data level-0 yang benar-benar dibutuhkan decoder, atau 0 bila
// format/dimensi tidak masuk akal. alphaMode: 0=DXT1, 1=DXT5/4,
// 2=DXT3/2, -1=uncompressed. Batas 32MiB: tile map terbesar yang
// wajar (4096 DXT5=16MiB, 2048 raw8888=16MiB) muat; 4096 raw8888
// (64MiB transient) ditolak supaya tidak OOM 32-bit.
inline uint64_t TxdNeededBytes(const TxdTexInfo& info, int alphaMode)
{
    if (info.w <= 0 || info.h <= 0 || info.w > 4096 || info.h > 4096)
        return 0;
    uint64_t needed = 0;
    if (alphaMode >= 0)
    {
        uint64_t blocksX = static_cast<uint64_t>((info.w + 3) / 4);
        uint64_t blocksY = static_cast<uint64_t>((info.h + 3) / 4);
        needed = blocksX * blocksY * (alphaMode ? 16u : 8u);
    }
    else if (info.paletteBytes > 0)
    {
        // Index palette: 1 byte/px (PAL8, PAL4 PC), atau nibble
        // terpaket 4-bit bila dataSize memang setengahnya.
        uint64_t px = static_cast<uint64_t>(info.w) *
                      static_cast<uint64_t>(info.h);
        needed = (info.dataSize >= px) ? px : (px + 1) / 2;
    }
    else
    {
        int bpp = TxdRawBpp(info.rasterFormat, info.depth);
        if (!bpp) return 0;
        needed = static_cast<uint64_t>(info.w) *
                 static_cast<uint64_t>(info.h) *
                 static_cast<uint64_t>(bpp);
    }
    if (needed == 0 || needed > (32ull << 20)) return 0;
    if (info.dataSize < needed) return 0;
    // Total yang dibaca dari dataOff: palette + rasterSize + data.
    return static_cast<uint64_t>(info.paletteBytes) + 4 + needed;
}

// Dimensi PNG dari IHDR tanpa decode (tolak tile raksasa sebelum
// alokasi RGBA). Mengembalikan false bila bukan PNG/IHDR rusak.
inline bool PngDimensions(const uint8_t* d, size_t size, int& w, int& h)
{
    static const uint8_t sig[8] = {137, 80, 78, 71, 13, 10, 26, 10};
    if (!d || size < 24 || std::memcmp(d, sig, 8) != 0) return false;
    if (std::memcmp(d + 12, "IHDR", 4) != 0) return false;
    auto be32 = [&](size_t off) -> uint32_t {
        return (uint32_t(d[off]) << 24) | (uint32_t(d[off + 1]) << 16) |
               (uint32_t(d[off + 2]) << 8) | uint32_t(d[off + 3]);
    };
    w = static_cast<int>(be32(16));
    h = static_cast<int>(be32(20));
    return w > 0 && h > 0;
}

// 0.9.27: indeks tile gRadarTextures[y*12+x], -1 di luar 12x12.
inline int TileIndex(int x, int y)
{
    if (x < 0 || x >= 12 || y < 0 || y >= 12) return -1;
    return y * 12 + x;
}

// Keputusan tulis tile langsung ke array game (0.9.27).
// current = isi gRadarTextures[idx], ours = RwTexture cache kita
// (nullptr bila belum decode), hasEntry = file tile user ter-index.
enum class TileAction { kOriginal, kAlreadyOurs, kWriteOurs, kDecodeThenWrite };
inline TileAction DecideTileAction(const void* current, const void* ours,
                                   bool hasEntry)
{
    if (!hasEntry) return TileAction::kOriginal;
    if (ours && current == ours) return TileAction::kAlreadyOurs;
    if (ours) return TileAction::kWriteOurs;
    return TileAction::kDecodeThenWrite;
}

} // namespace vloader_lazy
