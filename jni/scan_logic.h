














#pragma once
#include <string>

namespace vloader_scan {





inline constexpr int kMaxPackDepth = 3;

inline bool IsModelExt(const std::string& extLower)
{
    return extLower == ".dff" || extLower == ".txd" || extLower == ".png";
}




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




inline bool PngIsModelEntry(const std::string& baseLower,
                            const std::string& parentLower)
{
    return parentLower.empty() || baseLower == parentLower;
}


inline std::string SkinFileKey(const std::string& baseLower,
                               const std::string& extLower)
{
    return baseLower + extLower;
}



inline std::string ChooseSkinDir(const std::string& perFileDir,
                                 const std::string& perModelDir,
                                 const std::string& fallbackDir)
{
    if (!perFileDir.empty()) return perFileDir;
    if (!perModelDir.empty()) return perModelDir;
    return fallbackDir;
}

} 
