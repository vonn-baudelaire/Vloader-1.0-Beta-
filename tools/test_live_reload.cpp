#include "../jni/live_reload.h"
#include <cassert>
#include <cstdio>
int main() {
    using namespace vloader_live;
    assert(ValidRow(0) && ValidRow(4) && !ValidRow(5) && !ValidRow(-1));
    auto ids = ParseDisabled("model:benson, hud:fist,,data:timecyc.dat\r");
    assert(ids.size() == 3 && ids[0] == "model:benson" &&
           ids[1] == "hud:fist" && ids[2] == "data:timecyc.dat");
    assert(ParseDisabled("").empty());
    assert(FormatDisabled(ids) ==
           "model:benson,hud:fist,data:timecyc.dat");
    
    assert(DecideModelRestore(true, 0) == ModelRestore::kRestoreNow);
    assert(DecideModelRestore(true, 1) == ModelRestore::kDeferLoaded);
    assert(DecideModelRestore(true, 3) == ModelRestore::kDeferLoaded);
    assert(DecideModelRestore(false, 0) == ModelRestore::kNotRedirected);
    assert(DecideMapTileOff(true) == MapTileOff::kRemoveOursThenStock);
    assert(DecideMapTileOff(false) == MapTileOff::kLeave);
    
    using PSF = PlayerSkinForce;
    assert(DecidePlayerSkinForce(true,102,102,true,false,false,1,true)==PSF::kForce); 
    assert(DecidePlayerSkinForce(true,102,102,false,true,false,1,true)==PSF::kForce); 
    assert(DecidePlayerSkinForce(true,102,102,true,false,true,1,true)==PSF::kForce);
    assert(DecidePlayerSkinForce(false,102,102,true,false,false,1,true)==PSF::kNoNeed); 
    assert(DecidePlayerSkinForce(true,106,102,true,false,false,1,true)==PSF::kNoNeed); 
    assert(DecidePlayerSkinForce(true,-1,102,true,false,false,1,true)==PSF::kNoNeed); 
    assert(DecidePlayerSkinForce(true,102,102,false,false,false,1,true)==PSF::kNoNeed); 
    assert(DecidePlayerSkinForce(true,102,102,true,true,false,1,true)==PSF::kNoNeed); 
    assert(DecidePlayerSkinForce(true,102,102,true,false,false,0,true)==PSF::kDefer); 
    assert(DecidePlayerSkinForce(true,102,102,true,false,false,1,false)==PSF::kDefer); 
    
    using HF = HeavyForce;
    assert(HeavyCategorySupported("weapon") && HeavyCategorySupported("vehicle") &&
           HeavyCategorySupported("toys") &&
           HeavyCategorySupported("skin") && !HeavyCategorySupported("hud"));
    
    
    assert(!HeavyCategorySupported("environment"));
    assert(!HeavyEnvLiveRebuild22());
    
    
    assert(HudCustomTextureName22("fist")=="vl_fist");
    assert(HudCaptureDictFirst23());
    
    assert(!HudItemToggleable25("fist"));
    assert(HudItemToggleable25("sitem16") && HudItemToggleable25("font1"));
    assert(!DisabledIdAllowed25("hud:fist"));
    assert(DisabledIdAllowed25("hud:sitem16") &&
           DisabledIdAllowed25("model:benson"));
    assert(!HudSwapWritesStockObject());
    assert(HudCustomTextureName22("radar_toreno")=="vl_radar_toreno");
    assert(HudCustomTextureName22(std::string(40,'a')).size()==31);
    assert(DecideHeavyForce(true,336,true,false,false,1,true,true)==HF::kForce); 
    assert(DecideHeavyForce(true,499,false,true,true,1,true,true)==HF::kForce); 
    assert(DecideHeavyForce(true,5408,true,false,false,1,true,true)==HF::kForce); 
    assert(DecideHeavyForce(true,3026,false,true,true,1,true,true)==HF::kForce); 
    assert(DecideHeavyForce(true,102,false,true,true,1,true,true)==HF::kForce); 
    assert(DecideHeavyForce(true,336,true,true,false,1,true,true)==HF::kNoNeed);
    assert(DecideHeavyForce(true,336,false,false,false,1,true,true)==HF::kNoNeed);
    assert(DecideHeavyForce(true,336,true,false,false,0,true,true)==HF::kNoNeed);
    assert(DecideHeavyForce(true,336,true,false,false,2,true,true)==HF::kDefer);
    assert(DecideHeavyForce(true,336,true,false,false,1,false,true)==HF::kDefer);
    assert(DecideHeavyForce(true,336,true,false,false,1,true,false)==HF::kDefer);
    assert(DecideHeavyForce(false,336,true,false,false,1,true,true)==HF::kNoNeed);
    
    
    
    assert(DataAddrInLib(0x60F1AC44ULL,0x605C0000ULL,
                         0x60C70000ULL,0x61000000ULL,true,true));
    assert(!DataAddrInLib(0x60F1AC44ULL,0x605C0000ULL,
                          0x60C70000ULL,0x61000000ULL,true,false));
    assert(!DataAddrInLib(0x60F1AC44ULL,0x605C0000ULL,
                          0x60C70000ULL,0x61000000ULL,false,true));
    assert(!DataAddrInLib(0x1000ULL,0x605C0000ULL,
                          0x0ULL,0x61000000ULL,true,true));
    assert(!DataAddrInLib(0x62000000ULL,0x605C0000ULL,
                          0x60C70000ULL,0x61000000ULL,true,true));
    
    
    assert(DataAddrInLibBss(0x60F1AC44ULL,0x605C0000ULL,7024640ULL,
                            0x60C73000ULL,0x61000000ULL,true,true,false,true));
    assert(!DataAddrInLibBss(0x60F1AC44ULL,0x605C0000ULL,7024640ULL,
                             0x60E00000ULL,0x61000000ULL,true,true,false,true));
    assert(!DataAddrInLibBss(0x60F1AC44ULL,0x605C0000ULL,7024640ULL,
                             0x60C73000ULL,0x61000000ULL,true,false,false,true));
    assert(!DataAddrInLibBss(0x60F1AC44ULL,0x605C0000ULL,7024640ULL,
                             0x60C73000ULL,0x61000000ULL,true,true,false,false));
    
    assert(HeavyPoolSizeOk("vehicle",2000)); 
    assert(HeavyPoolSizeOk("object",10000));
    assert(!HeavyPoolSizeOk("vehicle",10001));
    assert(!HeavyPoolSizeOk("object",0));
    assert(HeavyPoolUsable(0,0));
    assert(HeavyPoolUsable(12,12));
    assert(!HeavyPoolUsable(12,0));
    
    
    
    {
        std::vector<ElfSegment> segs = {
            {0x0ULL, 0x6B0000ULL, 5, 1},        
            {0x8F0000ULL, 0x80000ULL, 6, 1},    
            {0x970000ULL, 0x100000ULL, 6, 1},   
            {0x0ULL, 0x1000ULL, 6, 2},          
        };
        const unsigned long long base = 0x62FC0000ULL;
        assert(AddrInElfLoadSegment(base + 0x95AC44ULL, base, segs,
                                    true, false));   
        assert(!AddrInElfLoadSegment(base + 0x95AC44ULL, base, segs,
                                     false, true));  
        assert(AddrInElfLoadSegment(base + 0x40D440ULL, base, segs,
                                    false, true));   
        assert(!AddrInElfLoadSegment(base + 0x40D440ULL, base, segs,
                                     true, false));  
        assert(!AddrInElfLoadSegment(base + 0x800000ULL, base, segs,
                                     true, false));  
        assert(!AddrInElfLoadSegment(base - 0x1000ULL, base, segs,
                                     true, false));
        assert(!AddrInElfLoadSegment(base + 0x95AC44ULL, base, {},
                                     true, false));
    }
    
    assert(DecideWeaponClone(1,0,false)==WeaponClone::kForce);
    assert(DecideWeaponClone(0,1,true)==WeaponClone::kForce);
    assert(DecideWeaponClone(0,0,true)==WeaponClone::kForce);
    assert(DecideWeaponClone(0,1,false)==
           WeaponClone::kDeferNoCloneProof);
    assert(DecideWeaponClone(0,0,false)==
           WeaponClone::kDeferNoCloneProof);
    assert(HeavyScanPoolFor("vehicle","vehicle"));
    assert(!HeavyScanPoolFor("vehicle","building"));
    assert(!HeavyScanPoolFor("vehicle","ped"));
    assert(HeavyScanPoolFor("weapon","ped")&&HeavyScanPoolFor("weapon","object"));
    assert(HeavyScanPoolFor("environment","building"));
    assert(!HeavyScanPoolFor("skin","vehicle"));
    
    assert(EntityVtableSlotAcceptable(true,false,true,false));   
    assert(EntityVtableSlotAcceptable(true,true,false,false));   
    assert(EntityVtableSlotAcceptable(true,false,false,true));   
    assert(!EntityVtableSlotAcceptable(true,false,false,false)); 
    assert(!EntityVtableSlotAcceptable(false,false,true,false)); 
    
    assert(DecideAnimDirectLoad(true,true));
    assert(!DecideAnimDirectLoad(false,true));
    assert(!DecideAnimDirectLoad(true,false));
    
    assert(DecideHudRasterSwap(false,true,true,true)==HudRasterSwap::kSwap);
    assert(DecideHudRasterSwap(true,false,true,true)==HudRasterSwap::kSwap);
    assert(DecideHudRasterSwap(true,true,true,true)==HudRasterSwap::kNoNeed);
    assert(DecideHudRasterSwap(false,false,true,true)==HudRasterSwap::kNoNeed);
    assert(DecideHudRasterSwap(false,true,false,true)==HudRasterSwap::kSkipNoCustom);
    assert(DecideHudRasterSwap(false,true,true,false)==HudRasterSwap::kSkipNoStock);
    
    assert(DecideAnimStockLoad(false,true,true));
    assert(!DecideAnimStockLoad(true,true,true));
    assert(!DecideAnimStockLoad(false,false,true));
    assert(!DecideAnimStockLoad(false,true,false));
    
    assert(DecideHudStockCapture(false,false));
    assert(!DecideHudStockCapture(true,false));
    assert(!DecideHudStockCapture(false,true));
    assert(AnimReloadPasses()==1);
    assert(AnimFixTotalTimeAfterLoad(true,true));
    assert(!AnimFixTotalTimeAfterLoad(false,true));
    assert(DecideHudStockCaptureTrusted(false,true));
    assert(!DecideHudStockCaptureTrusted(true,true));
    assert(!DecideHudStockCaptureTrusted(false,false));
    assert(HeavyEnvStride(false)==60);
    assert(HeavyEnvStride(true)==96);
    
    assert(DecideHudStockCapture21(false,true,true));
    assert(!DecideHudStockCapture21(false,true,false));
    assert(!DecideHudStockCapture21(true,true,true));
    assert(!HudSwapWritesStockObject());
    assert(HeavyEnvScanComplete21(true,true));
    assert(!HeavyEnvScanComplete21(false,true));
    assert(!HeavyEnvScanComplete21(true,false));
    assert(HeavyEnvUseGetter(true));
    assert(!HeavyEnvUseGetter(false));
    puts("test_live_reload PASS");
    return 0;
}
