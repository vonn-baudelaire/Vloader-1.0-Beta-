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
        return "collision .col is not supported yet (stock collision stays in use)";
    if (extLower == ".ipl" || extLower == ".ide")
        return "map placement .ipl/.ide is not supported yet (same-name model replacement only)";
    if (extLower == ".img")
        return ".img archives are not supported yet (extract the DFF/TXD files into a category folder)";
    if (extLower == ".rar" || extLower == ".zip" || extLower == ".7z")
        return "archives are not extracted by the engine (extract first, put DFF/TXD in a category folder)";
    if (extLower == ".asi" || extLower == ".cleo" || extLower == ".cs" ||
        extLower == ".s")
        return ".asi/CLEO scripts are not supported yet";
    if (extLower == ".ifp")
        return "anim .ifp files belong in vloader/anim/, not a model folder";
    if (extLower == ".fxp" || extLower == ".fxs")
        return "effect .fxp/.fxs files belong in vloader/effect/, not a model folder";
    if (extLower == ".dat" || extLower == ".cfg")
        return "data files belong in vloader/data/ (only timecyc/colorcycle are applied so far)";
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
