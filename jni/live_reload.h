#pragma once


#include <string>
#include <vector>
namespace vloader_live {
inline const char* RowName(int row) {
    switch (row) {
        case 0: return "Model Loader";
        case 1: return "HUD & Map";
        case 2: return "Effect";
        case 3: return "Animasi";
        case 4: return "Data / Timecyc";
        default: return "?";
    }
}
inline bool ValidRow(int row) { return row >= 0 && row < 5; }



inline std::vector<std::string> ParseDisabled(const std::string& raw) {
    std::vector<std::string> out;
    size_t pos = 0;
    while (pos <= raw.size()) {
        size_t comma = raw.find(',', pos);
        std::string tok = raw.substr(
            pos, comma == std::string::npos ? std::string::npos : comma - pos);
        size_t b = tok.find_first_not_of(" \t\r\n");
        size_t e = tok.find_last_not_of(" \t\r\n");
        if (b != std::string::npos) out.push_back(tok.substr(b, e - b + 1));
        if (comma == std::string::npos) break;
        pos = comma + 1;
    }
    return out;
}
inline std::string FormatDisabled(const std::vector<std::string>& ids) {
    std::string out;
    for (size_t i = 0; i < ids.size(); ++i) {
        if (i) out += ",";
        out += ids[i];
    }
    return out;
}




enum class ModelRestore { kRestoreNow, kDeferLoaded, kNotRedirected };
inline ModelRestore DecideModelRestore(bool redirected, int streamStatus) {
    if (!redirected) return ModelRestore::kNotRedirected;
    return streamStatus == 0 ? ModelRestore::kRestoreNow
                             : ModelRestore::kDeferLoaded;
}







enum class PlayerSkinForce { kForce, kDefer, kNoNeed };
inline PlayerSkinForce DecidePlayerSkinForce(
        bool isSkinCategory, int playerModelId, int modelId,
        bool redirected, bool wantOn, bool pendingRestore,
        int streamStatus, bool symbolsOk) {
    if (!isSkinCategory || modelId < 0 || playerModelId != modelId)
        return PlayerSkinForce::kNoNeed;
    if (redirected == wantOn && !pendingRestore)
        return PlayerSkinForce::kNoNeed;
    if (!symbolsOk || streamStatus != 1)
        return PlayerSkinForce::kDefer;
    return PlayerSkinForce::kForce;
}
enum class HeavyForce { kForce, kDefer, kNoNeed };
inline bool HeavyCategorySupported(const std::string& category) {
    
    
    
    
    
    
    
    
    
    return category == "skin" || category == "weapon" ||
           category == "vehicle" || category == "toys";
}
inline bool HeavyEnvLiveRebuild22() { return false; }











inline std::string HudCustomTextureName22(const std::string& lower) {
    std::string n = "vl_" + lower;
    if (n.size() > 31) n.resize(31);
    return n;
}
inline HeavyForce DecideHeavyForce(
        bool supportedCategory, int modelId, bool redirected,
        bool wantOn, bool pendingApply, int streamStatus,
        bool symbolsOk, bool scanComplete) {
    if (!supportedCategory || modelId < 0)
        return HeavyForce::kNoNeed;
    if (redirected == wantOn && !pendingApply)
        return HeavyForce::kNoNeed;
    
    
    if (streamStatus != 1)
        return streamStatus == 0 ? HeavyForce::kNoNeed
                                 : HeavyForce::kDefer;
    if (!symbolsOk || !scanComplete)
        return HeavyForce::kDefer;
    return HeavyForce::kForce;
}







inline bool DataAddrInLib(unsigned long long addr,
                          unsigned long long base,
                          unsigned long long mapLo,
                          unsigned long long mapHi,
                          bool readable, bool libPath) {
    return addr >= base && readable && libPath &&
           addr >= mapLo && addr < mapHi;
}





inline bool DataAddrInLibBss(unsigned long long addr,
                             unsigned long long base,
                             unsigned long long fileLen,
                             unsigned long long mapLo,
                             unsigned long long mapHi,
                             bool readable, bool writable,
                             bool libPath, bool anonymous) {
    if (!readable || !writable || !(libPath || anonymous)) return false;
    if (addr < base || addr >= base + fileLen + (16ULL << 20)) return false;
    if (addr < mapLo || addr >= mapHi) return false;
    return libPath || mapLo <= base + fileLen + 0x10000ULL;
}










struct ElfSegment {
    unsigned long long vaddr = 0;
    unsigned long long memsz = 0;
    unsigned flags = 0;
    unsigned type = 0;
};
inline bool AddrInElfLoadSegment(
        unsigned long long addr, unsigned long long base,
        const std::vector<ElfSegment>& segments,
        bool needWritable, bool needExecutable) {
    if (!base || addr < base) return false;
    unsigned long long off = addr - base;
    for (const ElfSegment& seg : segments) {
        if (seg.type != 1   || seg.memsz == 0) continue;
        if (off < seg.vaddr || off >= seg.vaddr + seg.memsz) continue;
        if (!(seg.flags & 4u  )) return false;
        if (needWritable && !(seg.flags & 2u  )) return false;
        if (needExecutable && !(seg.flags & 1u  )) return false;
        return true;
    }
    return false;
}





enum class WeaponClone { kForce, kDeferNoCloneProof };
inline WeaponClone DecideWeaponClone(int weaponPeds, int entities,
                                     bool holderScanDone) {
    if (weaponPeds > 0) return WeaponClone::kForce;
    if (holderScanDone) return WeaponClone::kForce;
    (void)entities;
    return WeaponClone::kDeferNoCloneProof;
}






inline bool HeavyScanPoolFor(const std::string& cat, const char* pool) {
    std::string p = pool;
    if (p == "ped") return cat == "skin" || cat == "weapon";
    if (p == "vehicle") return cat == "vehicle";
    if (p == "object") return cat == "weapon" || cat == "toys" || cat == "environment";
    if (p == "building" || p == "dummy") return cat == "environment";
    return false;
}



inline bool HeavyPoolSizeOk(const char* pool, int size) {
    std::string p = pool;
    if (p == "ped") return size >= 10 && size <= 5000;
    if (p == "vehicle") return size >= 10 && size <= 10000;
    if (p == "object") return size >= 10 && size <= 40000;
    if (p == "building") return size >= 100 && size <= 100000;
    if (p == "dummy") return size >= 10 && size <= 100000;
    return false;
}
inline bool HeavyPoolUsable(int occupied, int valid) {
    return occupied == 0 || valid > 0;
}



enum class MapTileOff { kRemoveOursThenStock, kLeave };
inline MapTileOff DecideMapTileOff(bool slotIsOurs) {
    return slotIsOurs ? MapTileOff::kRemoveOursThenStock
                      : MapTileOff::kLeave;
}








inline bool EntityVtableSlotAcceptable(bool executable, bool gtasaLib,
                                       bool sampLib, bool sameLibAsVtable) {
    return executable && (gtasaLib || sampLib || sameLibAsVtable);
}









inline bool DecideAnimDirectLoad(bool itemOn, bool hasLoadFn) {
    return itemOn && hasLoadFn;
}






enum class HudRasterSwap { kSwap, kSkipNoCustom, kSkipNoStock, kNoNeed };
inline HudRasterSwap DecideHudRasterSwap(bool wantOn, bool showingCustom,
                                         bool hasCustom, bool hasStock) {
    if (wantOn == showingCustom) return HudRasterSwap::kNoNeed;
    if (!hasCustom) return HudRasterSwap::kSkipNoCustom;
    if (!hasStock) return HudRasterSwap::kSkipNoStock;
    return HudRasterSwap::kSwap;
}



inline bool DecideAnimStockLoad(bool itemOn, bool hasStockExtracted,
                                bool hasLoadFn) {
    return !itemOn && hasStockExtracted && hasLoadFn;
}


inline bool HeavyEnvUseGetter(bool hasGetter) { return hasGetter; }



inline bool DecideHudStockCapture(bool hasCustom, bool captured) {
    return !hasCustom && !captured;
}







inline int AnimReloadPasses() { return 1; }
inline bool AnimFixTotalTimeAfterLoad(bool hasCalcFn, bool hasBlock) {
    return hasCalcFn && hasBlock;
}






inline bool DecideHudStockCaptureTrusted(bool isOurs, bool hasRaster) {
    return !isOurs && hasRaster;
}




inline int HeavyEnvStride(bool is64) { return is64 ? 96 : 60; }









inline bool DecideHudStockCapture21(bool isOurs, bool hasRaster,
                                    bool nameMatches) {
    return !isOurs && hasRaster && nameMatches;
}
inline bool HudSwapWritesStockObject() { return false; }




inline bool HudCaptureDictFirst23() { return true; }





inline bool HeavyEnvScanComplete21(bool building, bool object) {
    return building && object;
}










inline bool HudItemToggleable25(const std::string& name) {
    return name != "fist";
}
inline bool DisabledIdAllowed25(const std::string& id) {
    return id != "hud:fist";
}
} 
