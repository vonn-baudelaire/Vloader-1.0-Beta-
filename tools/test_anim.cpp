// Host test 0.9.39 anim_logic.h (ASan+UBSan).
#include "../jni/anim_logic.h"
#include <cassert>
#include <cstdio>
#include <fstream>
#include <sstream>
using namespace vloader_anim;
static std::string Read(const char* p)
{
    std::ifstream in(p, std::ios::binary);
    std::stringstream ss; ss << in.rdbuf(); return ss.str();
}
int main(int argc, char** argv)
{
    // Matcher redirect sempit
    assert(ClassifyAnimPath("ANIM\\PED.IFP", false) == "ped.ifp");
    assert(ClassifyAnimPath("anim/dancing.ifp", false) == "dancing.ifp");
    assert(ClassifyAnimPath("./Anim/Dancing.IFP", false) == "dancing.ifp");
    assert(ClassifyAnimPath("dancing.ifp", false).empty());
    assert(ClassifyAnimPath("dancing.ifp", true) == "dancing.ifp");
    assert(ClassifyAnimPath("models/dancing.ifp", true).empty());
    assert(ClassifyAnimPath("anim/sub/dancing.ifp", true).empty());
    assert(ClassifyAnimPath("anim/dancing.dff", true).empty());
    assert(ClassifyAnimPath("/storage/emulated/0/anim/dancing.ifp", true).empty());
    assert(ClassifyAnimPath("", true).empty());
    assert(ClassifyAnimPath(nullptr, true).empty());
    assert(IsPedIfp("ped.ifp") && !IsPedIfp("dancing.ifp"));
    assert(!ValidateAnp3("").valid);
    {   // Partial IFP 1 animasi (mis. Anim 403): wajib diterima,
        // validasi tidak menuntut block penuh.
        std::string c;
        auto put32 = [&](unsigned v) {
            c += (char)(v & 255); c += (char)((v >> 8) & 255);
            c += (char)((v >> 16) & 255); c += (char)((v >> 24) & 255); };
        auto putname = [&](const char* n) {
            std::string s(n); s.resize(24, '\0'); c += s; };
        c += "ANP3"; put32(0); putname("partial"); put32(1);
        putname("only_anim"); put32(1); put32(16); put32(1);
        putname("Root"); put32(4); put32(1); put32(0);
        c.append(16, '\0');
        unsigned sz = (unsigned)c.size() - 8;
        c[4] = (char)(sz & 255); c[5] = (char)((sz >> 8) & 255);
        c[6] = (char)((sz >> 16) & 255); c[7] = (char)((sz >> 24) & 255);
        auto rp1 = ValidateAnp3(c);
        // Stacking: partial kedua block sama, nama sama belakangan
        // menang + animasi baru ikut; hasil tetap ANP3 valid.
        std::string c2 = c;
        // ganti nama animasi only_anim -> second_anim (panjang sama)
        size_t pos = c2.find("only_anim");
        c2.replace(pos, 9, "second_an");
        std::string merged = MergeAnp3("partial", {c, c2, c});
        auto rm = ValidateAnp3(merged);
        assert(rm.valid && rm.animations == 2);
        assert(rm.names[0] == "only_anim" && rm.names[1] == "second_an");
        assert(MergeAnp3("partial", {c, "rusak"}).empty());
        assert(rp1.valid && rp1.animations == 1 &&
               rp1.names.size() == 1 && rp1.names[0] == "only_anim");
    }
    assert(!ValidateAnp3(std::string(100, '\0')).valid);
    if (argc > 2) // dancing.ifp + ped.ifp asli VoN
    {
        std::string d = Read(argv[1]);
        auto rd = ValidateAnp3(d);
        std::printf("dancing block=%s anims=%d objects=%d frames=%lld valid=%d\n",
                    rd.block.c_str(), rd.animations, rd.objects,
                    rd.frames, (int)rd.valid);
        assert(rd.valid && rd.block == "DANCING" && rd.animations == 13);
        assert(rd.names.size() == 13 && rd.names[0] == "bd_clap");
        // Terpotong / ekor sampah / ukuran bohong = tolak
        assert(!ValidateAnp3(d.substr(0, d.size() - 1)).valid);
        assert(!ValidateAnp3(d + "x").valid);
        std::string bad = d; bad[0] = 'X';
        assert(!ValidateAnp3(bad).valid);
        bad = d; bad[4] = (char)(bad[4] + 1);
        assert(!ValidateAnp3(bad).valid);
        std::string p = Read(argv[2]);
        auto rp = ValidateAnp3(p);
        std::printf("ped block=%s anims=%d objects=%d frames=%lld valid=%d\n",
                    rp.block.c_str(), rp.animations, rp.objects,
                    rp.frames, (int)rp.valid);
        assert(rp.valid && rp.block == "ped" && rp.animations == 295);
        assert(!ValidateAnp3(p.substr(0, p.size() / 2)).valid);
    }
    std::printf("test_anim PASS\n");
    return 0;
}
