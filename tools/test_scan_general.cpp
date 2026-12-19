

#include "../jni/scan_logic.h"
#include <cassert>
#include <cstdio>
#include <map>
#include <string>
using namespace vloader_scan;

int main()
{
    
    assert(IsModelExt(".dff") && IsModelExt(".txd") && IsModelExt(".png"));
    assert(!IsModelExt(".col"));
    assert(std::string(UnsupportedReason(".col")).find("collision") != std::string::npos);
    assert(std::string(UnsupportedReason(".ipl")).find("replace") != std::string::npos);
    assert(std::string(UnsupportedReason(".rar")).find("ekstrak") != std::string::npos);
    assert(std::string(UnsupportedReason(".ifp")).find("anim/") != std::string::npos);
    assert(std::string(UnsupportedReason(".txt")).empty());
    assert(std::string(UnsupportedReason(".ini")).empty());
    assert(std::string(UnsupportedReason(".dff")).empty());

    
    assert(PngIsModelEntry("fam1", ""));            
    
    
    assert(!PngIsModelEntry("fam1", "pack"));
    assert(!PngIsModelEntry("body_bak", "benson")); 
    assert(PngIsModelEntry("benson", "benson"));    

    
    std::map<std::string, std::string> perFile;
    perFile[SkinFileKey("laeexaminerbuild1", ".dff")] = "environment";
    perFile[SkinFileKey("tempstuff_lae", ".txd")] = "environment/alhambra";
    perFile[SkinFileKey("fam1", ".dff")] = "skin/pack/sub";
    perFile[SkinFileKey("fam1", ".txd")] = "skin";
    assert(ChooseSkinDir(perFile["fam1.dff"], "skin", "skins") == "skin/pack/sub");
    assert(ChooseSkinDir(perFile["fam1.txd"], "skin/pack/sub", "skins") == "skin");
    assert(ChooseSkinDir("", "skin", "skins") == "skin");
    assert(ChooseSkinDir("", "", "skins") == "skins");
    assert(kMaxPackDepth == 3);

    printf("test_scan_general PASS\n");
    return 0;
}
