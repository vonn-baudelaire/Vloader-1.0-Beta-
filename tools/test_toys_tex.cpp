




#include "../jni/perf_logic.h"
#include <cassert>
#include <cstdio>
#include <set>
#include <string>
#include <string_view>

static bool ShouldServe(const std::set<std::string, std::less<>>& names,
                        const char* name, bool prepDone)
{
    if (!name || !prepDone) return false;
    char buf[64];
    int len = vloader_perf::LowerNameToBuffer(name, buf, sizeof(buf));
    if (len <= 0) return false;
    return names.count(std::string_view(buf, (size_t)len)) > 0;
}

int main()
{
    std::set<std::string, std::less<>> names;
    
    names.insert("parapak");
    names.insert("neckgold_neckgold");
    
    names.insert("jalan_bd");

    assert(ShouldServe(names, "neckgold_neckgold", true));
    assert(ShouldServe(names, "NECKGOLD_NECKGOLD", true)); 
    assert(ShouldServe(names, "parapak", true));
    assert(!ShouldServe(names, "neckgold_neckgold", false)); 
    assert(!ShouldServe(names, "grille", true));   
    assert(!ShouldServe(names, "badge", true));
    assert(!ShouldServe(names, "fist", true));     
    assert(!ShouldServe(names, "", true));
    assert(!ShouldServe(names, nullptr, true));
    assert(!ShouldServe(names, "neckgold_neckgoldx", true));
    printf("test_toys_tex PASS\n");
    return 0;
}
