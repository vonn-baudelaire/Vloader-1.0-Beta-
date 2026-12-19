// Beta 1.0 UI9: logika scan generik (host-testable).
// Latar: audit alhambra.rar (laeexaminerbuild1.dff +
// tempstuff_lae.txd) terbukti ke-load di James UI7, dan tidak ada
// nama model contoh yang di-hardcode di jalur loader. Celah
// generalisasi yang ditemukan audit kode, bukan tebakan:
//  1. Scan folder kategori hanya 1 level pack; pack mod yang
//     bersarang lebih dalam (kategori/pack/sub/model.dff) diam-diam
//     terabaikan.
//  2. Satu folder per nama model (g_SkinDirs[base]): DFF dan TXD
//     pasangan yang terpisah folder (mis. DFF di environment/,
//     TXD di environment/pack/) salah satu tidak ketemu.
//  3. File mod di root vloader/ atau ekstensi yang belum didukung
//     (.col/.ipl/.ide/arsip) terabaikan tanpa jejak di status,
//     user tidak tahu kenapa mod-nya tidak jalan.
// Header ini murni klasifikasi; main.cpp yang melakukan I/O.
#pragma once
#include <string>

namespace vloader_scan {

// Kedalaman subfolder pack maksimum di bawah folder kategori.
// 3 = kategori/a/b/c/model.dff masih terbaca; lebih dalam dari
// itu dianggap bukan layout mod (hindari scan folder backup
// raksasa / loop symlink).
inline constexpr int kMaxPackDepth = 3;

inline bool IsModelExt(const std::string& extLower)
{
    return extLower == ".dff" || extLower == ".txd" || extLower == ".png";
}

// Ekstensi file mod GTA yang dikenal tapi BELUM didukung loader
// model. Return alasan + petunjuk penempatan, "" bila bukan
// file mod yang dikenal (readme/txt/ini diam saja).
inline const char* UnsupportedReason(const std::string& extLower)
{
    if (extLower == ".col")
        return "collision .col belum didukung (collision stok tetap dipakai)";
    if (extLower == ".ipl" || extLower == ".ide")
        return "penempatan map .ipl/.ide belum didukung (hanya replace model bernama sama)";
    if (extLower == ".img")
        return "arsip .img belum didukung (ekstrak DFF/TXD-nya ke folder kategori)";
    if (extLower == ".rar" || extLower == ".zip" || extLower == ".7z")
        return "arsip belum diekstrak mesin (ekstrak dulu, taruh DFF/TXD di folder kategori)";
    if (extLower == ".asi" || extLower == ".cleo" || extLower == ".cs" ||
        extLower == ".s")
        return "script .asi/CLEO belum didukung";
    if (extLower == ".ifp")
        return "anim .ifp tempatnya di vloader/anim/, bukan folder model";
    if (extLower == ".fxp" || extLower == ".fxs")
        return "effect .fxp/.fxs tempatnya di vloader/effect/, bukan folder model";
    if (extLower == ".dat" || extLower == ".cfg")
        return "file data tempatnya di vloader/data/ (yang diterapkan baru timecyc/colorcycle)";
    return "";
}

// PNG di dalam subfolder adalah tekstur per-model, kecuali namanya
// sama dengan folder langsung di atasnya (entri model layout pack
// lama skins/pack/fam1.png). parentLower = komponen terakhir rel.
inline bool PngIsModelEntry(const std::string& baseLower,
                            const std::string& parentLower)
{
    return parentLower.empty() || baseLower == parentLower;
}

// Kunci path per-file: DFF dan TXD nama sama boleh beda folder.
inline std::string SkinFileKey(const std::string& baseLower,
                               const std::string& extLower)
{
    return baseLower + extLower;
}

// Pilih folder file: per-file menang, lalu per-model lama, lalu
// folder skins fallback. String kosong = tidak ada.
inline std::string ChooseSkinDir(const std::string& perFileDir,
                                 const std::string& perModelDir,
                                 const std::string& fallbackDir)
{
    if (!perFileDir.empty()) return perFileDir;
    if (!perModelDir.empty()) return perModelDir;
    return fallbackDir;
}

} // namespace vloader_scan
