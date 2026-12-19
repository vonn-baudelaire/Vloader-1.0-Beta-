// Host test 0.9.35 timecyc_logic.h (ASan+UBSan).
#include "../jni/timecyc_logic.h"
#include <cassert>
#include <cstdio>
#include <fstream>
#include <sstream>
using namespace vloader_timecyc;
static std::string Rows(int n, int cols, const char* v = "1")
{
    std::string s;
    for (int i = 0; i < n; i++)
    { for (int c = 0; c < cols; c++) { if (c) s += ' '; s += v; } s += '\n'; }
    return s;
}
int main(int argc, char** argv)
{
    assert(ValidateTimecyc(Rows(184, 52)).valid);
    assert(ValidateTimecyc(Rows(184, 49)).valid); // PC
    assert(ValidateTimecyc("// komentar\n\n" + Rows(184, 52)).valid);
    assert(!ValidateTimecyc(Rows(183, 52)).valid); // pendek = crash game
    assert(!ValidateTimecyc(Rows(184, 20)).valid);
    assert(!ValidateTimecyc(Rows(184, 53)).valid);
    assert(!ValidateTimecyc(Rows(183, 52) + Rows(1, 52, "abc")).valid);
    assert(!ValidateTimecyc(Rows(183, 52) + Rows(1, 52, "nan")).valid);
    assert(!ValidateTimecyc("").valid);
    assert(ValidateColorcycle(Rows(184, 12, "0.5")).valid);
    assert(!ValidateColorcycle(Rows(183, 12)).valid);
    assert(!ValidateColorcycle("\n" + Rows(184, 12)).valid); // tanpa skip
    assert(!ValidateColorcycle(Rows(184, 11)).valid);
    assert(!ValidateColorcycle("").valid);
    if (argc > 1) // file asli Senja Ungu
    {
        std::ifstream in(argv[1], std::ios::binary);
        std::stringstream ss; ss << in.rdbuf();
        auto r = ValidateTimecyc(ss.str());
        std::printf("senja rows=%d cols=%d-%d valid=%d\n",
                    r.rows, r.minCols, r.maxCols, (int)r.valid);
        assert(r.valid && r.rows >= 184);
    }
    // 0.9.37 matcher redirect OpenFile sempit
    assert(ClassifyOpenPath("TIMECYC.DAT").kind == OpenKind::Timecyc);
    assert(ClassifyOpenPath("TIMECYC.DAT").bareInDataDir);
    assert(ClassifyOpenPath("DATA\\TIMECYC.DAT").kind == OpenKind::Timecyc);
    assert(!ClassifyOpenPath("DATA\\TIMECYC.DAT").bareInDataDir);
    assert(ClassifyOpenPath("data/timecyc.dat").kind == OpenKind::Timecyc);
    assert(ClassifyOpenPath("./data/colorcycle.dat").kind == OpenKind::Colorcycle);
    assert(ClassifyOpenPath("DATA\\COLORCYCLE.DAT").kind == OpenKind::Colorcycle);
    assert(ClassifyOpenPath("colorcycle.dat").kind == OpenKind::None);
    assert(ClassifyOpenPath("data/handling.cfg").kind == OpenKind::None);
    assert(ClassifyOpenPath("models/effects.fxp").kind == OpenKind::None);
    assert(ClassifyOpenPath("/storage/emulated/0/Android/media/x/timecyc.dat").kind == OpenKind::None);
    assert(ClassifyOpenPath("").kind == OpenKind::None);
    assert(ClassifyOpenPath(nullptr).kind == OpenKind::None);
    assert(IsReadOnlyMode("rb") && IsReadOnlyMode("r"));
    assert(!IsReadOnlyMode("wb") && !IsReadOnlyMode("r+") && !IsReadOnlyMode(""));
    assert(!IsReadOnlyMode(nullptr));
    std::printf("test_timecyc PASS\n");
    return 0;
}
