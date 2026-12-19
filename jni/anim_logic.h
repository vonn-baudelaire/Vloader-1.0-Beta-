








#pragma once
#include <cctype>
#include <cstdint>
#include <cstring>
#include <string>
#include <vector>

namespace vloader_anim {

struct Result {
    bool valid = false;
    std::string block;
    int animations = 0;
    int objects = 0;
    long long frames = 0;
    std::vector<std::string> names;
};

inline uint32_t U32(const std::string& c, size_t off)
{
    const unsigned char* p =
        reinterpret_cast<const unsigned char*>(c.data() + off);
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) |
           ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}





inline bool FixedName(const std::string& c, size_t off,
                      std::string* out)
{
    if (off + 24 > c.size()) return false;
    size_t len = 0;
    while (len < 24 && c[off + len] != '\0') len++;
    if (len == 0 || len == 24) return false; 
    for (size_t i = 0; i < len; i++)
    {
        unsigned char ch = (unsigned char)c[off + i];
        if (ch < 0x20 || ch > 0x7E) return false;
    }
    if (out) *out = c.substr(off, len);
    return true;
}

inline Result ValidateAnp3(const std::string& c)
{
    Result r;
    if (c.size() < 36 || c.size() > (16u << 20)) return r;
    if (c.compare(0, 4, "ANP3") != 0) return r;
    
    
    if ((uint64_t)U32(c, 4) + 8 != (uint64_t)c.size()) return r;
    if (!FixedName(c, 8, &r.block)) return r;
    uint32_t anims = U32(c, 32);
    if (anims == 0 || anims > 4096) return r;
    size_t off = 36;
    for (uint32_t i = 0; i < anims; i++)
    {
        std::string name;
        if (!FixedName(c, off, &name)) return r;
        if (off + 36 > c.size()) return r;
        uint32_t objects = U32(c, off + 24);
        uint32_t dataSize = U32(c, off + 28);
        uint32_t unk = U32(c, off + 32);
        if (objects == 0 || objects > 256) return r;
        if (unk > 1) return r;
        if ((uint64_t)dataSize > (uint64_t)c.size()) return r;
        r.names.push_back(name);
        off += 36;
        for (uint32_t j = 0; j < objects; j++)
        {
            if (!FixedName(c, off, nullptr)) return r;
            if (off + 36 > c.size()) return r;
            uint32_t type = U32(c, off + 24);
            uint32_t frames = U32(c, off + 28);
            uint32_t bone = U32(c, off + 32);
            if (type != 3 && type != 4) return r;
            if (frames == 0 || frames > 100000) return r;
            
            if (bone > 100000 && bone != 0xFFFFFFFFu) return r;
            uint64_t frameBytes = (uint64_t)frames * (type == 4 ? 16 : 10);
            off += 36;
            if ((uint64_t)off + frameBytes > (uint64_t)c.size()) return r;
            off += (size_t)frameBytes;
            r.objects++;
            r.frames += frames;
        }
        r.animations++;
    }
    
    r.valid = (off == c.size());
    if (!r.valid) { r.names.clear(); }
    return r;
}

inline std::string LowerStr(std::string s)
{
    for (char& ch : s)
        ch = static_cast<char>(std::tolower((unsigned char)ch));
    return s;
}






inline std::string ClassifyAnimPath(const char* path, bool allowBare)
{
    if (!path || !*path) return std::string();
    std::string p(path);
    for (char& ch : p) if (ch == '\\') ch = '/';
    p = LowerStr(p);
    while (p.rfind("./", 0) == 0) p = p.substr(2);
    std::string base;
    if (p.rfind("anim/", 0) == 0) base = p.substr(5);
    else if (allowBare && p.find('/') == std::string::npos) base = p;
    else return std::string();
    if (base.empty() || base.find('/') != std::string::npos)
        return std::string();
    if (base.size() <= 4 ||
        base.compare(base.size() - 4, 4, ".ifp") != 0)
        return std::string();
    for (char ch : base)
    {
        unsigned char u = (unsigned char)ch;
        if (!(std::isalnum(u) || ch == '_' || ch == '-' || ch == '.'))
            return std::string();
    }
    return base;
}

inline bool IsPedIfp(const std::string& baseLower)
{
    return baseLower == "ped.ifp";
}






struct RawAnim { std::string name; std::string bytes; };
inline bool SplitAnp3(const std::string& c, std::string* block,
                      std::vector<RawAnim>* out)
{
    auto r = ValidateAnp3(c);
    if (!r.valid) return false;
    if (block) *block = r.block;
    size_t off = 36;
    for (int i = 0; i < r.animations; i++)
    {
        size_t start = off;
        std::string name;
        FixedName(c, off, &name);
        uint32_t objects = U32(c, off + 24);
        off += 36;
        for (uint32_t j = 0; j < objects; j++)
        {
            uint32_t type = U32(c, off + 24);
            uint32_t frames = U32(c, off + 28);
            off += 36 + (size_t)frames * (type == 4 ? 16 : 10);
        }
        if (out) out->push_back({name, c.substr(start, off - start)});
    }
    return off == c.size();
}
inline std::string MergeAnp3(const std::string& block,
                             const std::vector<std::string>& contents)
{
    std::vector<RawAnim> merged;
    for (const auto& c : contents)
    {
        std::vector<RawAnim> raws;
        if (!SplitAnp3(c, nullptr, &raws)) return std::string();
        for (auto& ra : raws)
        {
            bool replaced = false;
            for (auto& m : merged)
                if (LowerStr(m.name) == LowerStr(ra.name))
                { m.bytes = ra.bytes; replaced = true; break; }
            if (!replaced) merged.push_back(ra);
        }
    }
    if (merged.empty() || merged.size() > 4096) return std::string();
    std::string out = "ANP3";
    auto put32 = [&](uint32_t v) {
        out += (char)(v & 255); out += (char)((v >> 8) & 255);
        out += (char)((v >> 16) & 255); out += (char)((v >> 24) & 255); };
    put32(0);
    std::string bn = block; bn.resize(24, '\0'); out += bn;
    put32((uint32_t)merged.size());
    for (const auto& m : merged) out += m.bytes;
    uint32_t sz = (uint32_t)out.size() - 8;
    out[4] = (char)(sz & 255); out[5] = (char)((sz >> 8) & 255);
    out[6] = (char)((sz >> 16) & 255); out[7] = (char)((sz >> 24) & 255);
    return ValidateAnp3(out).valid ? out : std::string();
}

} 
