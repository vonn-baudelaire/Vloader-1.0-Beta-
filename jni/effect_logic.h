





#pragma once
#include <cctype>
#include <cstdint>
#include <cstring>
#include <string>
#include <vector>

namespace vloader_effect {

enum class FileKind { kOther, kPng, kTxd, kFxs, kFxp };

inline std::string LowerStr(std::string s)
{
    for (char& c : s) c = static_cast<char>(std::tolower((unsigned char)c));
    return s;
}

inline FileKind ClassifyFile(const std::string& fileName)
{
    std::string n = LowerStr(fileName);
    auto ends = [&](const char* ext) {
        size_t e = std::strlen(ext);
        return n.size() > e && n.compare(n.size() - e, e, ext) == 0;
    };
    if (ends(".png")) return FileKind::kPng;
    if (ends(".txd")) return FileKind::kTxd;
    if (ends(".fxs")) return FileKind::kFxs;
    if (ends(".fxp")) return FileKind::kFxp;
    return FileKind::kOther;
}



inline std::string TextureNameFromPath(const std::string& path)
{
    size_t slash = path.find_last_of("/\\");
    std::string base = slash == std::string::npos ? path : path.substr(slash + 1);
    size_t dot = base.find_last_of('.');
    if (dot != std::string::npos) base = base.substr(0, dot);
    if (base.size() > 31) base = base.substr(0, 31);
    return LowerStr(base);
}



inline std::string NormalizeRequestName(const char* name)
{
    if (!name || !*name) return std::string();
    std::string s(name);
    for (char& c : s) if (c == '\\') c = '/';
    return TextureNameFromPath(s);
}





inline int NormalizeRequestNameToBuffer(const char* name, char* buf,
                                        size_t cap)
{
    if (!name || !*name || !buf || cap < 2) return -1;
    const char* base = name;
    for (const char* s = name; *s; s++)
        if (*s == '/' || *s == '\\') base = s + 1;
    size_t len = 0;
    const char* end = base;
    for (const char* s = base; *s; s++) if (*s == '.') end = s;
    if (end == base) { while (*end) end++; }
    for (const char* s = base; s < end; s++)
    {
        if (len >= 31 || len + 1 >= cap) break;
        buf[len++] = static_cast<char>(
            std::tolower(static_cast<unsigned char>(*s)));
    }
    if (len == 0) return -1;
    buf[len] = '\0';
    return static_cast<int>(len);
}



inline bool IsFxsHeader(const std::string& firstLine)
{
    size_t i = 0;
    if (firstLine.size() >= 3 &&
        (unsigned char)firstLine[0] == 0xEF &&
        (unsigned char)firstLine[1] == 0xBB &&
        (unsigned char)firstLine[2] == 0xBF) i = 3;
    while (i < firstLine.size() &&
           std::isspace((unsigned char)firstLine[i])) i++;
    static const char* kHeader = "FX_SYSTEM_DATA:";
    return firstLine.compare(i, std::strlen(kHeader), kHeader) == 0;
}





inline std::vector<std::string> ExtractFxsTextures(const std::string& content)
{
    std::vector<std::string> out;
    size_t pos = 0;
    while (pos < content.size())
    {
        size_t nl = content.find('\n', pos);
        std::string line = content.substr(pos, nl == std::string::npos
                                              ? std::string::npos : nl - pos);
        pos = nl == std::string::npos ? content.size() : nl + 1;
        size_t i = 0;
        while (i < line.size() && std::isspace((unsigned char)line[i])) i++;
        std::string up = line.substr(i);
        for (char& c : up) c = static_cast<char>(std::toupper((unsigned char)c));
        if (up.rfind("TEXTURE", 0) != 0) continue;
        size_t colon = up.find(':');
        if (colon == std::string::npos || colon > 9) continue;
        std::string key = up.substr(0, colon);
        if (key != "TEXTURE" && key != "TEXTURE2" &&
            key != "TEXTURE3" && key != "TEXTURE4") continue;
        std::string val = line.substr(i + colon + 1);
        size_t b = val.find_first_not_of(" \t\r");
        if (b == std::string::npos) continue;
        size_t e = val.find_first_of(" \t\r", b);
        std::string name = LowerStr(val.substr(b, e == std::string::npos
                                                  ? std::string::npos : e - b));
        if (name.empty() || name == "null") continue;
        bool dup = false;
        for (const auto& o : out) if (o == name) dup = true;
        if (!dup) out.push_back(name);
    }
    return out;
}





inline bool IsFxpProject(const std::string& c, int* systemsOut = nullptr)
{
    if (systemsOut) *systemsOut = 0;
    if (c.size() < 64) return false;
    size_t i = 0;
    if (c.size() >= 3 && (unsigned char)c[0] == 0xEF &&
        (unsigned char)c[1] == 0xBB && (unsigned char)c[2] == 0xBF) i = 3;
    while (i < c.size() && std::isspace((unsigned char)c[i])) i++;
    static const char* kHead = "FX_PROJECT_DATA:";
    if (c.compare(i, std::strlen(kHead), kHead) != 0) return false;
    static const char* kEnd = "FX_PROJECT_DATA_END:";
    size_t tail = c.size() > 4096 ? c.size() - 4096 : 0;
    if (c.find(kEnd, tail) == std::string::npos) return false;
    int systems = 0;
    static const char* kSys = "FX_SYSTEM_DATA:";
    for (size_t pos = c.find(kSys); pos != std::string::npos;
         pos = c.find(kSys, pos + 1)) systems++;
    if (systemsOut) *systemsOut = systems;
    return systems >= 1;
}


inline uint64_t Fnv1a64(const std::string& c)
{
    uint64_t h = 1469598103934665603ull;
    for (unsigned char b : c) { h ^= b; h *= 1099511628211ull; }
    return h;
}

} 
