// Host test 0.9.31 effect_logic.h (ASan+UBSan).
#include "../jni/effect_logic.h"
#include <cassert>
#include <cstdio>
using namespace vloader_effect;
int main()
{
    assert(ClassifyFile("fire.PNG") == FileKind::kPng);
    assert(ClassifyFile("particle.txd") == FileKind::kTxd);
    assert(ClassifyFile("explosion.fxs") == FileKind::kFxs);
    assert(ClassifyFile("effects.fxp") == FileKind::kFxp);
    assert(ClassifyFile("readme.txt") == FileKind::kOther);
    assert(ClassifyFile(".png") == FileKind::kOther);
    assert(TextureNameFromPath("/sdcard/vloader/effect/Fire.PNG") == "fire");
    assert(TextureNameFromPath("a\\b\\Smoke_01.png") == "smoke_01");
    assert(TextureNameFromPath("abcdefghijklmnopqrstuvwxyz0123456789.png").size() == 31);
    assert(NormalizeRequestName("models\\effects\\FIRE") == "fire");
    assert(NormalizeRequestName(nullptr).empty());
    assert(NormalizeRequestName("").empty());
    assert(IsFxsHeader("FX_SYSTEM_DATA:"));
    assert(IsFxsHeader("  FX_SYSTEM_DATA: explosion"));
    assert(IsFxsHeader("\xEF\xBB\xBF" "FX_SYSTEM_DATA:"));
    assert(!IsFxsHeader("FX_SYSTEM"));
    assert(!IsFxsHeader(""));
    assert(!IsFxsHeader("particle.txd"));
    // 0.9.31: teargas.fxs VoN merujuk memek1 (tidak ada PNG-nya)
    auto tex = ExtractFxsTextures(
        "FX_SYSTEM_DATA:\nTEXTURE: memek1\nTEXTURE2: NULL\n"
        "TEXTURE: memek1\n  TEXTURE3: Smoke\nTEXTURE4: null\n");
    assert(tex.size() == 2 && tex[0] == "memek1" && tex[1] == "smoke");
    assert(ExtractFxsTextures("TEXTURE: NULL\n").empty());
    assert(ExtractFxsTextures("").empty());
    int systems = 0;
    assert(IsFxpProject("FX_PROJECT_DATA:\r\nFX_SYSTEM_DATA:\nNAME: xxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxx\nFX_PROJECT_DATA_END:\n", &systems) && systems == 1);
    assert(!IsFxpProject("FX_SYSTEM_DATA:\nFX_PROJECT_DATA_END:\n"));
    assert(!IsFxpProject("FX_PROJECT_DATA:\nFX_SYSTEM_DATA:\n")); // terpotong
    assert(!IsFxpProject(""));
    assert(Fnv1a64("abc") != Fnv1a64("abd"));
    std::printf("test_effect PASS\n");
    return 0;
}
