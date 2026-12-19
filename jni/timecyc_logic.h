// 0.9.35 timecyc/colorcycle loader: validasi murni (host-testable).
// Riset Ghidra (TIMECYC_RESEARCH.md): CTimeCycle::Initialise
// membaca tepat 184 baris (23 cuaca x 8 jam) TANPA guard;
// file pendek = sscanf(NULL) crash. Android timecyc 52 kolom
// (PC 49 diterima, kolom mobile mewarisi), colorcycle mobile
// 184 x 12 float TANPA skip komentar/kosong.
#pragma once
#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdlib>
#include <string>
#include <vector>

namespace vloader_timecyc {

struct Result {
    bool valid = false;
    int rows = 0;
    int minCols = 0;
    int maxCols = 0;
};

inline std::vector<std::string> Tokens(const std::string& line)
{
    std::vector<std::string> out;
    std::string cur;
    for (char ch : line)
    {
        if (ch == ' ' || ch == '\t' || ch == ',' || ch == '\r')
        { if (!cur.empty()) { out.push_back(cur); cur.clear(); } }
        else cur += ch;
    }
    if (!cur.empty()) out.push_back(cur);
    return out;
}

inline bool FiniteNumber(const std::string& t)
{
    if (t.empty()) return false;
    char* end = nullptr;
    double v = std::strtod(t.c_str(), &end);
    return end && *end == '\0' && std::isfinite(v);
}

inline std::vector<std::string> Lines(const std::string& text)
{
    std::vector<std::string> lines;
    size_t pos = 0;
    while (pos < text.size())
    {
        size_t eol = text.find('\n', pos);
        lines.push_back(text.substr(pos, eol == std::string::npos
                                        ? std::string::npos : eol - pos));
        pos = (eol == std::string::npos) ? text.size() : eol + 1;
    }
    return lines;
}

// Timecyc: baris komentar '/' dan kosong dilewati parser game.
// 184 baris data pertama wajib 49-52 kolom, semua numerik finite.
inline Result ValidateTimecyc(const std::string& text)
{
    Result r;
    r.minCols = 1 << 30;
    for (const auto& line : Lines(text))
    {
        size_t b = line.find_first_not_of(" \t\r");
        if (b == std::string::npos || line[b] == '/') continue;
        auto tok = Tokens(line);
        if (tok.empty()) continue;
        r.rows++;
        if (r.rows > 184) break; // ekstra tidak dibaca game
        r.minCols = std::min(r.minCols, (int)tok.size());
        r.maxCols = std::max(r.maxCols, (int)tok.size());
        if (tok.size() < 49 || tok.size() > 52) return r;
        for (const auto& t : tok) if (!FiniteNumber(t)) return r;
    }
    if (r.rows == 0) r.minCols = 0;
    r.valid = r.rows >= 184;
    return r;
}

// Colorcycle: TIDAK ada skip komentar/kosong di parser game;
// 184 baris pertama wajib tepat 12 float numerik finite.
inline Result ValidateColorcycle(const std::string& text)
{
    Result r;
    r.minCols = 1 << 30;
    for (const auto& line : Lines(text))
    {
        if (r.rows >= 184) break;
        auto tok = Tokens(line);
        r.rows++;
        r.minCols = std::min(r.minCols, (int)tok.size());
        r.maxCols = std::max(r.maxCols, (int)tok.size());
        if (tok.size() != 12) return r;
        for (const auto& t : tok) if (!FiniteNumber(t)) return r;
    }
    if (r.rows == 0) r.minCols = 0;
    r.valid = r.rows >= 184;
    return r;
}

// 0.9.37: klasifikasi path CFileMgr::OpenFile untuk redirect
// sempit. Bukti 0.9.36 Nezuko: salinan loose lowercase+uppercase
// applied + reload Initialise selesai, visual tetap stok ->
// file loose tidak terlihat game (OBB/root lain menang).
// Riset Ghidra: Initialise melakukan SetDir("DATA") lalu
// OpenFile("TIMECYC.DAT","rb"), SetDir("") lalu
// OpenFile("data/colorcycle.dat","rb"). Jadi bentuk yang sah
// hanya varian persis dua path itu (case/backslash bebas,
// awalan "./" bebas); path lain TIDAK PERNAH dibelokkan.
enum class OpenKind { None, Timecyc, Colorcycle };
struct OpenMatch {
    OpenKind kind = OpenKind::None;
    // true bila bentuk bare "TIMECYC.DAT" (SetDir DATA aktif,
    // traversal relatif butuh satu "../" ekstra).
    bool bareInDataDir = false;
};
// 0.9.38 perf: hook OpenFile dipanggil untuk SEMUA file game;
// versi lama mengalokasi std::string + lowercase seluruh path
// tiap panggilan. Sekarang tanpa alokasi: gerbang panjang dulu
// (hanya 11/16/19 char + awalan "./" yang mungkin cocok), lalu
// banding case-insensitive per char. Semantik identik persis.
inline bool EqPathCI(const char* a, const char* b)
{
    for (; *a && *b; a++, b++)
    {
        char ca = *a == '\\' ? '/' : *a;
        if (std::tolower(static_cast<unsigned char>(ca)) != *b)
            return false;
    }
    return *a == '\0' && *b == '\0';
}
inline OpenMatch ClassifyOpenPath(const char* path)
{
    OpenMatch m;
    if (!path || !*path) return m;
    const char* p = path;
    while (p[0] == '.' && (p[1] == '/' || p[1] == '\\')) p += 2;
    size_t len = 0;
    while (p[len]) { len++; if (len > 19) return m; }
    if (len == 11 && EqPathCI(p, "timecyc.dat"))
    { m.kind = OpenKind::Timecyc; m.bareInDataDir = true; }
    else if (len == 16 && EqPathCI(p, "data/timecyc.dat"))
        m.kind = OpenKind::Timecyc;
    else if (len == 19 && EqPathCI(p, "data/colorcycle.dat"))
        m.kind = OpenKind::Colorcycle;
    return m;
}
// Mode tulis tidak pernah dibelokkan (jangan timpa file user).
inline bool IsReadOnlyMode(const char* mode)
{
    if (!mode || !*mode) return false;
    bool hasR = false;
    for (const char* s = mode; *s; s++)
    {
        if (*s == 'r') hasR = true;
        if (*s == 'w' || *s == 'a' || *s == '+') return false;
    }
    return hasR;
}

} // namespace vloader_timecyc
