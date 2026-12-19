// Vloader engine-only (open-source candidate, held — not published)
// Loader engine without any UI: no ImGui, no Lua, no chat command.
// Configure via monetloader/vloader/config.ini; status/log files
// are written next to it. Live-reload engine paths remain in the
// source but have no UI trigger in this build.

#include <mod/amlmod.h>
#include <mod/logger.h>
#include "lazy_map.h" // 0.9.24: klasifikasi/cari tile map lazy (host-testable)
#include "effect_logic.h" // 0.9.30: klasifikasi/normalisasi effect (host-testable)
#include "timecyc_logic.h" // 0.9.35: validasi timecyc/colorcycle (host-testable)
#include "perf_logic.h" // 0.9.38: budget decode/clamp perf (host-testable)
#include "anim_logic.h" // 0.9.39: validasi ANP3 anim (host-testable)
#include "texfind_chain.h" // Beta 1.0 UI6: rantai find callback asli
#include "live_reload.h" // Beta 1.0 UI8: reload live per baris
#include "scan_logic.h" // Beta 1.0 UI9: scan generik (host-testable)
#include <string_view>

#include <algorithm>
#include <array>
#include <atomic>
#include <cerrno>
#include <chrono>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <ctime>
#include <functional>
#include <dirent.h>
#include <map>
#include <condition_variable>
#include <mutex>
#include <sys/resource.h>
#include <unordered_map>
#include <unordered_set>
#include <set>
#include <string>
#include <sys/stat.h>
#include <sys/system_properties.h>
#include <thread>
#include <unistd.h>
#include <vector>
#include <zlib.h> // 0.9.4: inflate IDAT PNG (libz bawaan Android)

MYMOD(net.von.vloader, Vloader, 1.0, VoN)

static const char* kVersion = "1.0-beta-engine";

static std::recursive_mutex g_Mutex;
static bool g_PreLoad = false;
static bool g_AllModsLoaded = false;
static bool g_DelayedStarted = false;
static bool g_PathsReady = false;

static std::string g_DataPath;
static std::string g_StorageRoot = "/storage/emulated/0";
static std::string g_PackageDerived;
static std::string g_ProcessCmdline;
static std::string g_ChosenMonetloader;
static std::string g_VloaderDir;
static std::string g_SkinsDir;
static std::string g_FallbackDir; // <dataPath>/Vloader
static std::vector<std::string> g_LogPaths;
static std::vector<std::string> g_EarlyLog;

// ---------------------------------------------------------------- util

static std::string ToLower(std::string s)
{
    std::transform(s.begin(), s.end(), s.begin(),
                   [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return s;
}

static std::string TrimTrailingSlash(std::string s)
{
    while (s.size() > 1 && s.back() == '/') s.pop_back();
    return s;
}

static std::string Join(const std::string& a, const std::string& b)
{
    if (a.empty()) return b;
    if (a.back() == '/') return a + b;
    return a + "/" + b;
}

static bool StatPath(const std::string& path, struct stat& st)
{
    return stat(path.c_str(), &st) == 0;
}

static bool IsDir(const std::string& path)
{
    struct stat st{};
    return StatPath(path, st) && S_ISDIR(st.st_mode);
}

static bool IsFile(const std::string& path)
{
    struct stat st{};
    return StatPath(path, st) && S_ISREG(st.st_mode);
}

static bool CanAccess(const std::string& path, int mode)
{
    return access(path.c_str(), mode) == 0;
}

static bool MkdirRecursive(const std::string& path)
{
    if (path.empty() || IsDir(path)) return true;
    std::string cur;
    size_t i = 0;
    if (path[0] == '/') { cur = "/"; i = 1; }
    while (i <= path.size())
    {
        size_t slash = path.find('/', i);
        std::string part = path.substr(i, slash == std::string::npos ? std::string::npos : slash - i);
        if (!part.empty() && part != ".")
        {
            cur = (cur == "/" || cur.empty()) ? cur + part : cur + "/" + part;
            if (mkdir(cur.c_str(), 0755) != 0 && errno != EEXIST)
            {
                // Tetap lanjut: komponen berikutnya mungkin tetap bisa dibuat,
                // dan hasil akhirnya dicek ulang oleh pemanggil.
            }
        }
        if (slash == std::string::npos) break;
        i = slash + 1;
    }
    return IsDir(path);
}

static bool WriteWholeFile(const std::string& path, const std::string& content)
{
    FILE* f = fopen(path.c_str(), "w");
    if (!f) return false;
    fwrite(content.data(), 1, content.size(), f);
    fclose(f);
    return true;
}

static std::string ReadWholeFile(const std::string& path, size_t maxBytes = 65536)
{
    FILE* f = fopen(path.c_str(), "rb");
    if (!f) return "";
    std::string out;
    char buf[4096];
    size_t n;
    while ((n = fread(buf, 1, sizeof(buf), f)) > 0 && out.size() < maxBytes)
        out.append(buf, n);
    fclose(f);
    return out;
}

static std::string NowString()
{
    // 0.9.38 perf: cache per detik per thread. Burst log map
    // (144 baris/detik) tidak lagi localtime_r+strftime per baris.
    thread_local std::time_t cachedT = 0;
    thread_local std::string cached;
    std::time_t t = std::time(nullptr);
    if (t == cachedT && !cached.empty()) return cached;
    struct tm tmv{};
    localtime_r(&t, &tmv);
    char buf[64];
    strftime(buf, sizeof(buf), "%Y-%m-%d %H:%M:%S", &tmv);
    cachedT = t;
    cached = buf;
    return cached;
}

static std::string GetProp(const char* name)
{
    char buf[PROP_VALUE_MAX] = {0};
    int len = __system_property_get(name, buf);
    if (len <= 0) return "";
    return std::string(buf, static_cast<size_t>(len));
}

static std::string ReadCmdline()
{
    std::string raw = ReadWholeFile("/proc/self/cmdline", 4096);
    for (char& c : raw) if (c == '\0') c = ' ';
    while (!raw.empty() && raw.back() == ' ') raw.pop_back();
    return raw;
}

// ---------------------------------------------------------------- logging

// 0.9.17 ANR fix: VLog lama fopen/fwrite/fclose per baris ke DUA
// path log (~360 baris startup x2 = ~720 open/close di thread
// utama OnModLoad) + logger logcat per baris. Sekarang baris
// dibuffer di memori dan di-flush per 16KB / milestone
// (FlushLog), satu path utama saja sesudah folder MonetLoader
// terpilih. verbose_log=1 mengembalikan log per-file/per-tekstur
// + maps dump + logcat; bawaan mati.
static std::string g_LogBuffer;
static bool g_VerboseLog = false;
static void FlushLogLocked()
{
    if (g_LogBuffer.empty() || g_LogPaths.empty()) return;
    for (const std::string& p : g_LogPaths)
    {
        FILE* f = fopen(p.c_str(), "a");
        if (f) { fwrite(g_LogBuffer.data(), 1, g_LogBuffer.size(), f); fclose(f); }
    }
    g_LogBuffer.clear();
}
static void FlushLog()
{
    std::lock_guard<std::recursive_mutex> lock(g_Mutex);
    FlushLogLocked();
}
static void VLog(const char* fmt, ...)
{
    char buf[2048];
    va_list args;
    va_start(args, fmt);
    vsnprintf(buf, sizeof(buf), fmt, args);
    va_end(args);
    std::lock_guard<std::recursive_mutex> lock(g_Mutex);
    if (g_VerboseLog) logger->Info("%s", buf);
    std::string line = "[" + NowString() + "] [Vloader] " + buf + "\n";
    if (g_LogPaths.empty()) { g_EarlyLog.push_back(line); return; }
    g_LogBuffer += line;
    if (g_LogBuffer.size() >= 65536) FlushLogLocked();
}
static void VLogV(const char* fmt, ...)
{
    if (!g_VerboseLog) return;
    char buf[2048];
    va_list args;
    va_start(args, fmt);
    vsnprintf(buf, sizeof(buf), fmt, args);
    va_end(args);
    VLog("%s", buf);
}
static void FlushEarlyLog()
{
    for (const std::string& p : g_LogPaths)
    {
        struct stat st{};
        if (stat(p.c_str(), &st) == 0 && st.st_size > 256 * 1024)
        {
            FILE* f = fopen(p.c_str(), "w");
            if (f) fclose(f);
        }
    }
    if (g_EarlyLog.empty() || g_LogPaths.empty()) return;
    for (const std::string& line : g_EarlyLog) g_LogBuffer += line;
    g_EarlyLog.clear();
    FlushLogLocked();
}

// ---------------------------------------------------------------- probing

struct Candidate
{
    std::string monetloaderPath;
    bool exists = false;
    bool isDir = false;
    bool readable = false;
    bool writable = false;
    bool hasVloaderDir = false;
    int statErrno = 0;
};

static std::vector<Candidate> g_Candidates;

static void ParseDataPath()
{
    const char* dp = aml->GetAndroidDataPath();
    g_DataPath = dp ? TrimTrailingSlash(dp) : "";
    g_ProcessCmdline = ReadCmdline();

    const std::string marker = "/Android/data/";
    size_t pos = g_DataPath.find(marker);
    if (pos != std::string::npos)
    {
        g_StorageRoot = g_DataPath.substr(0, pos);
        if (g_StorageRoot.empty()) g_StorageRoot = "/storage/emulated/0";
        size_t pkgStart = pos + marker.size();
        size_t pkgEnd = g_DataPath.find('/', pkgStart);
        g_PackageDerived = g_DataPath.substr(pkgStart,
            pkgEnd == std::string::npos ? std::string::npos : pkgEnd - pkgStart);
    }
    // Paket dari cmdline biasanya nama proses game yang sebenarnya.
    // Itu petunjuk tambahan kalau paket launcher != paket game.
}

static std::vector<std::string> BuildCandidatePaths()
{
    std::vector<std::string> out;
    auto add = [&](const std::string& p) {
        std::string t = TrimTrailingSlash(p);
        if (!t.empty() && std::find(out.begin(), out.end(), t) == out.end())
            out.push_back(t);
    };

    const std::string media = g_StorageRoot + "/Android/media/";
    if (!g_PackageDerived.empty()) add(media + g_PackageDerived + "/monetloader");
    // Paket proses dari cmdline (ambil token pertama, buang akhiran :proses)
    {
        std::string first = g_ProcessCmdline.substr(0, g_ProcessCmdline.find(' '));
        size_t colon = first.find(':');
        if (colon != std::string::npos) first = first.substr(0, colon);
        if (first.find('.') != std::string::npos) add(media + first + "/monetloader");
    }
    // Client yang dikenal VoN + kandidat umum
    add(media + "com.nezukosamp.game/monetloader");       // Nezuko
    add(media + "com.sampmobilerp.game/monetloader");     // James
    add(media + "ro.alynsampmobile.launcher/monetloader");// Alyn
    add(media + "zan.gtasa.multiplayer/monetloader");     // Zan
    add(media + "sampfile/monetloader");                  // Alyn/James lama
    add(media + "com.rockstargames.gtasa/monetloader");   // GTA SA offline
    // Fallback lama di Android/data
    if (!g_DataPath.empty()) add(g_DataPath + "/monetloader");
    if (!g_PackageDerived.empty())
        add(g_StorageRoot + "/Android/data/" + g_PackageDerived + "/monetloader");
    return out;
}

static void ProbeCandidates()
{
    g_Candidates.clear();
    for (const std::string& path : BuildCandidatePaths())
    {
        Candidate c;
        c.monetloaderPath = path;
        struct stat st{};
        if (StatPath(path, st))
        {
            c.exists = true;
            c.isDir = S_ISDIR(st.st_mode);
            c.readable = CanAccess(path, R_OK | X_OK);
            c.writable = CanAccess(path, W_OK | X_OK);
            c.hasVloaderDir = IsDir(Join(path, "vloader"));
        }
        else
        {
            c.statErrno = errno;
        }
        g_Candidates.push_back(c);
        VLogV("Kandidat: %s | exists=%d dir=%d read=%d write=%d vloader/=%d%s",
             c.monetloaderPath.c_str(), c.exists, c.isDir, c.readable, c.writable,
             c.hasVloaderDir,
             c.exists ? "" : (std::string(" (") + strerror(c.statErrno) + ")").c_str());
    }
}

static std::string ChooseMonetloader()
{
    // Restore standalone: paket proses ini selalu memakai foldernya
    // sendiri, dibuat otomatis bila belum ada. VLOADER.lua tidak
    // menentukan path dan tidak diperlukan.
    if (!g_PackageDerived.empty())
        return g_StorageRoot + "/Android/media/" + g_PackageDerived + "/monetloader";
    for (const Candidate& c : g_Candidates)
        if (c.exists && c.isDir && c.hasVloaderDir) return c.monetloaderPath;
    for (const Candidate& c : g_Candidates)
        if (c.exists && c.isDir && c.writable) return c.monetloaderPath;
    if (!g_Candidates.empty()) return g_Candidates[0].monetloaderPath;
    return g_StorageRoot + "/Android/media/monetloader";
}

// ---------------------------------------------------------------- skins scan

struct SkinInfo
{
    bool dff = false;
    bool txd = false;
    bool png = false;
    std::string dir;      // subfolder pack ("" = langsung di folder kategori)
    std::string category; // skin/vehicle/weapon/environment/toys
};
static std::map<std::string, std::string> g_SkinDirs; // nama -> folder penuh file
// UI9: folder per-file (base+ext) supaya DFF/TXD pasangan yang
// terpisah folder pack tetap ketemu; g_SkinDirs lama tetap fallback.
static std::map<std::string, std::string> g_SkinFileDirs;
// UI9: file mod yang terabaikan + alasannya, untuk status.ini
// [ignored_files]. Dulu diam-diam hilang: user mengira loader
// rusak padahal file salah folder / ekstensi belum didukung.
static std::map<std::string, std::string> g_IgnoredFiles;
static void NoteIgnoredFile(const std::string& relPath, const std::string& reason)
{
    if (g_IgnoredFiles.size() >= 64) return;
    if (g_IgnoredFiles.emplace(relPath, reason).second)
        VLog("File terabaikan %s: %s", relPath.c_str(), reason.c_str());
}

static void ScanSkinDir(const std::string& dirPath, const std::string& rel,
                        const std::string& category,
                        std::map<std::string, SkinInfo>& skins,
                        int& dffCount, int& txdCount, int& pngCount,
                        int depth = vloader_scan::kMaxPackDepth)
{
    DIR* dir = opendir(dirPath.c_str());
    if (!dir) return;
    struct dirent* entry = nullptr;
    while ((entry = readdir(dir)) != nullptr)
    {
        std::string name = entry->d_name;
        if (name == "." || name == "..") continue;
        std::string full = Join(dirPath, name);
        if (depth > 0 && IsDir(full))
        {
            // UI9: pack bersarang sampai kMaxPackDepth level
            // (kategori/pack/sub/model.dff). Dulu hanya 1 level,
            // sisanya terabaikan diam-diam.
            ScanSkinDir(full, rel.empty() ? name : rel + "/" + name,
                        category, skins, dffCount, txdCount, pngCount,
                        depth - 1);
            continue;
        }
        if (!IsFile(full)) continue;
        std::string lower = ToLower(name);
        size_t dot = lower.rfind('.');
        if (dot == std::string::npos) continue;
        std::string ext = lower.substr(dot);
        std::string base = lower.substr(0, dot);
        if (!vloader_scan::IsModelExt(ext))
        {
            const char* why = vloader_scan::UnsupportedReason(ext);
            if (why[0])
                NoteIgnoredFile(category + "/" +
                                (rel.empty() ? name : rel + "/" + name), why);
            continue;
        }
        // 0.9.4: PNG di folder per-model (vehicle/benson/body_bak.png)
        // adalah tekstur, bukan model. Hanya PNG yang namanya sama
        // dengan folder langsung di atasnya yang entri model.
        {
            size_t slash = rel.rfind('/');
            std::string parent = slash == std::string::npos
                                     ? rel : rel.substr(slash + 1);
            if (ext == ".png" &&
                !vloader_scan::PngIsModelEntry(base, ToLower(parent)))
                continue;
        }
        // 0.9.6: environment/ adalah nama utama, object/ alias lama.
        // File sama di kedua folder = satu model, jangan dihitung dua
        // kali dan jangan saling menimpa (yang pertama, object/, tetap
        // dipakai; environment/ menang hanya bila isinya beda ext).
        if (skins.count(base) &&
            ((skins[base].category == "environment" && category == "environment") ||
             (skins[base].category == "toys" && category == "toys")) &&
            ((ext == ".dff" && skins[base].dff) ||
             (ext == ".txd" && skins[base].txd) ||
             (ext == ".png" && skins[base].png)))
        {
            VLog("Model %s [%s] duplikat alias di %s, dilewati (dedupe)",
                 base.c_str(), category.c_str(), dirPath.c_str());
            continue;
        }
        if (skins.count(base) && skins[base].dir != rel)
            VLog("Peringatan: skin '%s' ada di dua folder ('%s' dan '%s'), yang terakhir dipakai",
                 base.c_str(), skins[base].dir.c_str(), rel.c_str());
        skins[base].dir = rel;
        skins[base].category = category;
        g_SkinDirs[base] = dirPath;
        g_SkinFileDirs[vloader_scan::SkinFileKey(base, ext)] = dirPath;
        if (ext == ".dff") { skins[base].dff = true; dffCount++; }
        else if (ext == ".txd") { skins[base].txd = true; txdCount++; }
        else { skins[base].png = true; pngCount++; }
        struct stat st{};
        long long size = StatPath(full, st) ? static_cast<long long>(st.st_size) : -1;
        VLogV("Model file [%s]: %s%s (%lld bytes)", category.c_str(),
             rel.empty() ? "" : (rel + "/").c_str(), name.c_str(), size);
    }
    closedir(dir);
}

static std::map<std::string, SkinInfo> ScanSkins(int& dffCount, int& txdCount, int& pngCount)
{
    std::map<std::string, SkinInfo> skins;
    dffCount = txdCount = pngCount = 0;
    // Folder kategori di vloader/: skin, vehicle, weapon,
    // environment, toys. "skins" lama = skin, "object" lama =
    // environment (alias, keduanya dipindai + dedupe di atas).
    // toys = model object tempel SA-MP (ID 18631-19999); resolusi
    // nama->ID generik via CModelInfo::GetModelInfo seperti kategori
    // lain, jadi nama model apa pun yang dikenal game bisa diganti.
    const struct { const char* folder; const char* category; } cats[] = {
        {"skin", "skin"}, {"skins", "skin"},
        {"vehicle", "vehicle"}, {"weapon", "weapon"},
        {"object", "environment"}, {"environment", "environment"},
        {"toys", "toys"},
    };
    // UI9: file mod di root vloader/ tidak dimuat (kategori tidak
    // diketahui: timing/transform beda per kategori), tapi sekarang
    // dicatat di status + log dengan petunjuk folder yang benar,
    // bukan hilang diam-diam.
    if (DIR* root = opendir(g_VloaderDir.c_str()))
    {
        struct dirent* entry = nullptr;
        while ((entry = readdir(root)) != nullptr)
        {
            std::string name = entry->d_name;
            if (name == "." || name == "..") continue;
            if (!IsFile(Join(g_VloaderDir, name))) continue;
            std::string lower = ToLower(name);
            size_t dot = lower.rfind('.');
            if (dot == std::string::npos) continue;
            std::string ext = lower.substr(dot);
            if (lower == "logo.png") continue; // logo UI bawaan paket
            if (vloader_scan::IsModelExt(ext))
                NoteIgnoredFile(name,
                    "di root vloader/, pindah ke folder kategori "
                    "(skin/vehicle/weapon/environment/toys)");
            else if (const char* why = vloader_scan::UnsupportedReason(ext);
                     why[0])
                NoteIgnoredFile(name, why);
        }
        closedir(root);
    }
    for (const auto& c : cats)
    {
        std::string dir = Join(g_VloaderDir, c.folder);
        if (IsDir(dir))
            ScanSkinDir(dir, "", c.category, skins, dffCount, txdCount, pngCount);
    }
    // 0.9.5: folder PNG per-model untuk SEMUA kategori, dibuat
    // otomatis supaya user tinggal isi gambar, contoh:
    // skin/fam1/<nama-tekstur>.png, vehicle/benson/body_bak.png,
    // weapon/desert_eagle/<nama>.png, environment/laeroad01/<nama>.png,
    // toys/<model>/<nama>.png.
    for (const auto& kv : skins)
        if (kv.second.dff)
            MkdirRecursive(Join(Join(g_VloaderDir, kv.second.category), kv.first));
    return skins;
}

// ---------------------------------------------------------------- libs

struct LibInfo
{
    uintptr_t base = 0;
    uintptr_t length = 0;
};

static LibInfo ProbeLib(const char* name)
{
    LibInfo info;
    info.base = aml->GetLib(name);
    if (info.base) info.length = aml->GetLibLength(name);
    VLog("%s base=0x%llX length=%llu", name,
         static_cast<unsigned long long>(info.base),
         static_cast<unsigned long long>(info.length));
    return info;
}

static void LogMapsMatches()
{
    if (!g_VerboseLog) return; // 0.9.17: maps dump hanya verbose
    std::string maps = ReadWholeFile("/proc/self/maps", 1 << 20);
    const char* needles[] = {"libGTASA", "samp", "SAMP", "libAML", "monet", "libVloader"};
    std::vector<std::string> seen;
    size_t pos = 0;
    while (pos < maps.size())
    {
        size_t eol = maps.find('\n', pos);
        std::string line = maps.substr(pos, eol == std::string::npos ? std::string::npos : eol - pos);
        pos = (eol == std::string::npos) ? maps.size() : eol + 1;
        for (const char* n : needles)
        {
            if (line.find(n) != std::string::npos)
            {
                size_t slash = line.find('/');
                std::string path = slash == std::string::npos ? line : line.substr(slash);
                if (std::find(seen.begin(), seen.end(), path) == seen.end())
                {
                    seen.push_back(path);
                    VLogV("maps: %s", path.c_str());
                }
                break;
            }
        }
        if (seen.size() >= 24) break;
    }
    if (seen.empty()) VLogV("maps: tidak ada libGTASA/libsamp/libAML/monet yang cocok");
}

// ---------------------------------------------------------------- engine Gate 1
// Replace DFF model yang sudah ada (mis. fam1.dff) lewat arsip IMG buatan
// sendiri + CStreaming::LoadCdDirectory. TXD sengaja BELUM ikut di tahap ini
// supaya kalau bentuk model berubah, kita tahu redirect streaming bekerja
// sebelum berurusan dengan tekstur mobile.
//
// Semua panggilan AML di sini API lama (<= AML 1.0.1) demi James (AML 1.2.1).
// Simbol game di-resolve manual lewat GetSym, tanpa include aml-psdk,
// supaya tidak ada static initializer psdk yang jalan sebelum waktunya.

struct StreamingInfoLayout
{
    int16_t  m_nextIndex;
    int16_t  m_prevIndex;
    int16_t  m_nextModelOnCd;
    uint8_t  m_flags;
    uint8_t  m_image;
    uint32_t m_cdPosn;
    uint32_t m_cdSize;
    uint8_t  m_status;
    uint8_t  m_pad[3];
};
static_assert(sizeof(StreamingInfoLayout) == 0x14, "CStreamingInfo harus 0x14");

struct StreamingFileLayout
{
    char    m_name[40];
    bool    m_bRegister;
    int32_t m_lsn;
};
static_assert(sizeof(StreamingFileLayout) == 0x30, "CStreamingFile harus 0x30");

typedef void (*LoadCdDirectoryFn)();
typedef void (*LoadCdDirectory1Fn)(const char* pDirName, int imgIndex);
typedef int  (*AddImageToListFn)(const char* pImageName, bool bRegisterFiles);
typedef void* (*GetModelInfoFn)(const char* pName, int* pIndex);
typedef void (*RemoveModelFn)(int index);
typedef void (*RequestModelFn)(int index, int flags);
typedef int  (*FindTxdSlotFn)(const char* pName);
typedef void (*LoadAllRequestedModelsFn)(bool bOnlyPriorityRequests);
// 0.9.10 diag env freeze: bracket convert/atomic/geometry.
typedef int (*ConvertBufferToObjectFn)(char* buffer, int modelId, int a3);
typedef int (*LoadAtomicFileFn)(void* stream, unsigned int modelId);
typedef void* (*RpGeometryStreamReadFn)(void* stream);
struct CVectorLayout { float x, y, z; };
typedef void* (*CreateCarForScriptFn)(int modelId, CVectorLayout pos, unsigned char mission);
typedef CVectorLayout (*FindPlayerCoorsFn)(int playerId);
typedef void* (*FindPlayerPedFn)(int playerId);
typedef void (*PedSetModelIndexFn)(void* ped, unsigned int modelId);
typedef void (*PedDeleteRwObjectFn)(void* ped);
typedef void* (*PoolGetFn)(int handle);
typedef void (*WeaponModelFn)(void* ped, int modelId);
typedef void (*EntitySetModelIndexFn)(void* entity, unsigned int modelId);
typedef void (*EntityDeleteRwObjectFn)(void* entity);
typedef void (*GameProcessFn)();
// UI11: layout CPool<T> GTA SA mobile: objects, flags, size,
// firstFree. Offset size/firstFree mengikuti lebar pointer
// (arm64 16/20, arm32 8/12); dibuktikan disassembly Alyn arm64
// CPools::Initialise + getter, dan divalidasi runtime per pool.
struct PoolLayout {
    void* objects;
    uint8_t* flags;
    int32_t size;
    int32_t firstFree;
};
static_assert(sizeof(PoolLayout) == 2 * sizeof(void*) + 8,
              "CPool layout harus objects+flags+size+firstFree");

static LoadCdDirectoryFn  g_OrigLoadCdDirectory = nullptr;
static LoadCdDirectory1Fn g_LoadCdDirectory1 = nullptr;
static AddImageToListFn   g_AddImageToList = nullptr;
static GetModelInfoFn     g_GetModelInfo = nullptr;
static RemoveModelFn      g_RemoveModel = nullptr;
static RequestModelFn     g_RequestModel = nullptr;
static RequestModelFn     g_OrigRequestModel = nullptr;
static RemoveModelFn      g_OrigRemoveModel = nullptr;
static bool g_DiagHookInstalled = false;
static std::map<int, std::string> g_DiagVloaderIds; // id -> nama model Vloader
static std::map<int, std::string> g_DiagVloaderCats; // 0.9.8: id -> kategori
static std::map<int, void*> g_DiagModelInfoPtrs; // 0.9.13: id -> CBaseModelInfo*
static void LogModelInfoFields(const char* when, const std::string& name,
                               int id, void* info);
static LoadAllRequestedModelsFn g_OrigLoadAllRequestedModels = nullptr;
static ConvertBufferToObjectFn g_OrigConvertBufferToObject = nullptr;
static LoadAtomicFileFn g_OrigLoadAtomicFile = nullptr;
static RpGeometryStreamReadFn g_OrigRpGeometryStreamRead = nullptr;
static std::atomic<int> g_DiagEnvConvertId{-1};
static void DiagRefreshVloaderIds();
static FindTxdSlotFn      g_FindTxdSlot = nullptr;
static LoadAllRequestedModelsFn g_LoadAllRequestedModels = nullptr;
static CreateCarForScriptFn g_OrigCreateCarForScript = nullptr;
static CreateCarForScriptFn g_CreateCarForScript = nullptr;
static FindPlayerCoorsFn g_FindPlayerCoors = nullptr;
static FindPlayerPedFn g_FindPlayerPed = nullptr;
static PedSetModelIndexFn g_OrigPedSetModelIndex = nullptr;
static PedDeleteRwObjectFn g_PedDeleteRwObject = nullptr;
static bool g_PedHookInstalled = false;
// UI10: skin yang sedang dipakai pemain, dilacak dari hook
// CPed::SetModelIndex (jalur ganti skin game/SA-MP sendiri),
// bukan tebakan offset field entitas.
static std::atomic<int> g_PlayerModelId{-1};
static std::atomic<void*> g_PlayerPedPtr{nullptr};
static std::atomic<int> g_PlayerSkinForceCount{0};
static std::atomic<int> g_PlayerSkinForceLast{0}; // 1 stok 2 custom -1 gagal
// UI17 heavy live rebuild: pool + weapon tracking + counter bukti.
static void** g_PedPoolVar = nullptr;
static void** g_VehiclePoolVar = nullptr;
static void** g_ObjectPoolVar = nullptr;
static void** g_BuildingPoolVar = nullptr;
static void** g_DummyPoolVar = nullptr;
static PoolGetFn g_GetPed = nullptr;
static PoolGetFn g_GetVehicle = nullptr;
static PoolGetFn g_GetObject = nullptr;
static PoolGetFn g_GetBuilding = nullptr; // UI18 getter resmi, bukan stride tebak
static PoolGetFn g_GetDummy = nullptr;
static WeaponModelFn g_OrigAddWeaponModel = nullptr;
static WeaponModelFn g_OrigRemoveWeaponModel = nullptr;
static uintptr_t g_EntitySetModelIndexAddr = 0;
static uintptr_t g_EntitySetNoCreateAddr = 0;
static uintptr_t g_EntityCreateRwObjectAddr = 0;
static uintptr_t g_EntityDeleteRwObjectAddr = 0;
static bool g_HeavyHookInstalled = false;
static std::atomic<int> g_HeavySymbolsMask{0};
static std::atomic<int> g_HeavyForceCount{0};
static std::atomic<int> g_HeavyForceFail{0};
static std::atomic<int> g_HeavyForceDefer{0};
static std::atomic<int> g_HeavyEntitiesRebuilt{0};
static std::atomic<int> g_HeavyWeaponRebuilt{0};
static std::atomic<int> g_HeavyBuildingStride{0};
static std::atomic<int> g_HeavyDummyStride{0};
static std::atomic<int> g_HeavyLastModel{-1};
static std::atomic<int> g_HeavyLastEntities{0};
static std::atomic<int> g_HeavyLastResult{0}; // 1 stok 2 custom -1 gagal -2 defer
static std::mutex g_WeaponTrackMutex;
static std::map<void*, int> g_WeaponModelByPed;
static std::map<void*, int> g_TrackedCars;
static std::mutex g_TrackedCarsMutex;
static std::atomic<int> g_HeavyScanMs{0};
static std::atomic<int> g_WeaponHookAddCalls{0};
static std::atomic<int> g_WeaponHookRemoveCalls{0};
static std::atomic<int> g_HeavyModelIdOffset{0};
static std::atomic<int> g_HeavyElfSegments{0};
static std::atomic<int> g_HeavyVtableExact{0};
static std::atomic<int> g_HeavyVtableRelaxed{0};
static std::atomic<int> g_HeavyVtableSamp{0};
static std::atomic<int> g_WeaponHolderScanDone{0};
static std::atomic<int> g_WeaponHolderFound{0};
static GameProcessFn g_OrigGameProcess = nullptr;
static bool g_OfflineHookInstalled = false;
static bool g_CarHookInstalled = false;
static uintptr_t          g_GtasaBase = 0;

static std::string g_ImgPath;
static bool g_ImgBuilt = false;
// 0.9.17 ANR fix: kerja berat startup (decode TXD/PNG, sanitize/
// compact/normalize DFF, tulis IMG 10MB) jalan di thread latar,
// bukan sinkron di thread utama OnModLoad (bukti log 0.9.16:
// OnModLoad 20:24:42 -> tekstur siap 20:24:44, PNG 20 file besar
// sampai 3264px; Android ANR dialog "tidak menanggapi" walau game
// jalan). Redirect/callback tekstur digerbang g_PrepDone.
static std::atomic<bool> g_PrepStarted{false};
static std::atomic<bool> g_PrepDone{false};
static std::atomic<long long> g_PrepMs{0};
static std::atomic<int> g_ImgCacheHit{0};
static bool g_TexCallbackInstalled = false;
static long long g_ImgFileBytes = 0; // 0.9.13: ukuran file IMG sesudah padding sektor
static long long g_ImgPadBytes = 0;  // 0.9.13: total byte nol padding sektor
static bool g_HookInstalled = false;
static bool g_Applied = false;
static bool g_AnyApplied = false; // 0.8.8: autotest jalan walau sebagian ditunda
// 0.9.1: redirect fase awal khusus vehicle. Bukti online 0.9.0
// Alyn: server spawn benson 17:33:50, redirect telat 17:33:51,
// benson status=1 menunggu_unload selamanya (kendaraan pemain
// hidup); taxi baru terapan sesudah unload alami 17:34:47.
// Weapon/skin/object tetap telat 15 detik (online aman: server
// memberi weapon sesudah join). Autotest hanya sesudah fase telat.
static bool g_VehicleEarlyDone = false;
static bool g_WeaponEarlyDone = false;
static bool g_ToysEarlyDone = false; // 0.9.18: toys awal +3s
static bool g_EnvEarlyDone = false; // UI13: environment awal +3s
static bool g_LateRedirectDone = false;
// 0.8.2: ApplyRedirect HANYA di thread game (hook CGame::Process).
// Bukti 0.8.1 offline: delayed thread memanggil AddImageToList +
// RemoveModel (chromegun/cuntgun/desert_eagle/m4/taxi yang sudah
// loaded) lalu crash detik kemudian; tidak ada model Vloader yang
// di-RequestModel sebelum crash. RemoveModel/AddImageToList dari
// thread engine balapan dengan thread streaming game -> heap
// corruption (cocok stack lama DeleteCollisionModel via
// RemoveModel). Thread delayed/hook lain hanya memasang flag ini.
static std::atomic<bool> g_RedirectPending{false};
static std::atomic<int> g_RedirectSource{0}; // 1=manual 2=LoadCdDirectory
static std::atomic<bool> g_GameHookInstalled{false};
static std::atomic<bool> g_RedirectFallbackUsed{false}; // 0.9.2: hook game absen di 32-bit
static int  g_ImageIndex = -1;
static int  g_LoadCdCalls = 0;
static std::map<std::string, bool>        g_ConfigEnabled;
static std::map<std::string, std::string> g_ConfigRaw;
static std::map<std::string, std::string> g_SkinState;    // nama -> status terapan
static std::map<std::string, uint32_t>    g_ExpectedPosn; // nama -> sektor di vloader.img
static std::map<std::string, uint32_t>    g_ExpectedSize; // nama -> ukuran sektor

// Beta 1.0 UI8 reload live: gerbang aktif per baris (awal dari
// config, diubah ikon reload UI tanpa relog) + item nonaktif
// per mod (disabled_items di config). Eksekusi reload SELALU di
// thread game (HookedGameProcess), UI hanya memasang bitmask.
static std::atomic<bool> g_LiveModel{true}, g_LiveHudMap{true};
static std::atomic<bool> g_LiveEffect{true}, g_LiveAnim{true};
static std::atomic<bool> g_LiveData{true};
static std::atomic<int> g_LiveReloadPending{0}; // bitmask baris
static std::atomic<int> g_LiveReloadCount[5];
static std::mutex g_DisabledMutex;
static std::set<std::string> g_DisabledItems;
static std::atomic<int> g_DisabledCount{0};
static bool ItemDisabled(const std::string& id)
{
    // UI25: hud:fist tidak pernah nonaktif (label teks saja).
    if (!vloader_live::DisabledIdAllowed25(id)) return false;
    if (g_DisabledCount.load(std::memory_order_relaxed) == 0) return false;
    std::lock_guard<std::mutex> lk(g_DisabledMutex);
    return g_DisabledItems.count(id) != 0;
}
static bool LiveRowEnabled(int row)
{
    switch (row) {
        case 0: return g_LiveModel.load();
        case 1: return g_LiveHudMap.load();
        case 2: return g_LiveEffect.load();
        case 3: return g_LiveAnim.load();
        case 4: return g_LiveData.load();
        default: return true;
    }
}
// StreamingInfo asli sebelum redirect pertama (untuk restore live).
struct OrigStreamInfo { int id = -1; uint8_t image = 0;
                        uint32_t cdPosn = 0, cdSize = 0; };
static std::map<std::string, OrigStreamInfo> g_OrigStream; // file .dff
static std::set<std::string> g_PendingModelRestore; // menunggu unload
static void ExecuteLiveReload(int row); // definisi dekat HookedGameProcess

// Data diagnostik terakhir, untuk menulis ulang status.ini dari hook
static std::map<std::string, SkinInfo> g_LastSkins;
static int g_LastDff = 0, g_LastTxd = 0, g_LastPng = 0;
static LibInfo g_LastGtasa, g_LastSamp;
static bool g_LastWritable = false, g_LastWriteTest = false;

static void WriteStatus(const char* phase,
                        const LibInfo& gtasa, const LibInfo& samp,
                        const std::map<std::string, SkinInfo>& skins,
                        int dffCount, int txdCount, int pngCount,
                        bool monetWritable, bool writeTestOk);

static void RefreshStatusFile(const char* phase)
{
    WriteStatus(phase, g_LastGtasa, g_LastSamp, g_LastSkins,
                g_LastDff, g_LastTxd, g_LastPng, g_LastWritable, g_LastWriteTest);
}

#if defined(__aarch64__)
static const uintptr_t kAddrInfoForModel = 0x84DBD0;
static const uintptr_t kAddrFiles        = 0x84B5D0;
static const uintptr_t kAddrIsInit       = 0x84AAA0;
#else
static const uintptr_t kAddrInfoForModel = 0x677DD8;
static const uintptr_t kAddrFiles        = 0x676AC4;
static const uintptr_t kAddrIsInit       = 0x676524;
#endif

template <typename T>
static T ResolveSym(void* handle, const char* name)
{
    uintptr_t addr = aml->GetSym(handle, name);
    VLogV("Resolve %s -> 0x%llX", name, static_cast<unsigned long long>(addr));
    return reinterpret_cast<T>(addr);
}

static bool ResolveGameSymbols()
{
    if (g_LoadCdDirectory1 && g_AddImageToList) return true;
    void* handle = aml->GetLibHandle("libGTASA.so");
    g_GtasaBase = aml->GetLib("libGTASA.so");
    VLog("libGTASA handle=%p base=0x%llX", handle,
         static_cast<unsigned long long>(g_GtasaBase));
    if (!handle || !g_GtasaBase) return false;
    g_LoadCdDirectory1 = ResolveSym<LoadCdDirectory1Fn>(handle, "_ZN10CStreaming15LoadCdDirectoryEPKci");
    g_AddImageToList   = ResolveSym<AddImageToListFn>(handle, "_ZN10CStreaming14AddImageToListEPKcb");
    g_GetModelInfo     = ResolveSym<GetModelInfoFn>(handle, "_ZN10CModelInfo12GetModelInfoEPKcPi");
    g_RemoveModel      = ResolveSym<RemoveModelFn>(handle, "_ZN10CStreaming11RemoveModelEi");
    g_RequestModel     = ResolveSym<RequestModelFn>(handle, "_ZN10CStreaming12RequestModelEii");
    g_FindTxdSlot      = ResolveSym<FindTxdSlotFn>(handle, "_ZN9CTxdStore11FindTxdSlotEPKc");
    g_LoadAllRequestedModels = ResolveSym<LoadAllRequestedModelsFn>(
        handle, "_ZN10CStreaming22LoadAllRequestedModelsEb");
    g_CreateCarForScript = ResolveSym<CreateCarForScriptFn>(
        handle, "_ZN8CCarCtrl18CreateCarForScriptEi7CVectorh");
    g_FindPlayerCoors = ResolveSym<FindPlayerCoorsFn>(
        handle, "_Z15FindPlayerCoorsi");
    g_FindPlayerPed = ResolveSym<FindPlayerPedFn>(
        handle, "_Z13FindPlayerPedi");
    g_PedDeleteRwObject = ResolveSym<PedDeleteRwObjectFn>(
        handle, "_ZN4CPed14DeleteRwObjectEv");
    if (!g_PedDeleteRwObject)
        g_PedDeleteRwObject = ResolveSym<PedDeleteRwObjectFn>(
            handle, "_ZN7CEntity14DeleteRwObjectEv");
    return g_LoadCdDirectory1 && g_AddImageToList;
}

static StreamingInfoLayout* InfoForModel(int modelId)
{
    if (!g_GtasaBase || modelId < 0 || modelId > 30000) return nullptr;
    // PLT slot: *(base+addr) adalah pointer ke array CStreamingInfo
    StreamingInfoLayout* array =
        *reinterpret_cast<StreamingInfoLayout**>(g_GtasaBase + kAddrInfoForModel);
    if (!array) return nullptr;
    return &array[modelId];
}

static bool StreamingInitialised()
{
    if (!g_GtasaBase) return false;
    int32_t* slot = *reinterpret_cast<int32_t**>(g_GtasaBase + kAddrIsInit);
    return slot && *slot != 0;
}

static void LogImageList(const char* when)
{
    if (!g_GtasaBase) return;
    StreamingFileLayout* files =
        *reinterpret_cast<StreamingFileLayout**>(g_GtasaBase + kAddrFiles);
    if (!files) { VLog("ms_files null (%s)", when); return; }
    for (int i = 0; i < 16; i++)
    {
        if (files[i].m_name[0] == '\0')
        {
            VLog("ms_files[%d] kosong (%s) - slot bebas pertama", i, when);
            break;
        }
        VLog("ms_files[%d] = %.40s register=%d lsn=%d (%s)",
             i, files[i].m_name, files[i].m_bRegister, files[i].m_lsn, when);
    }
}

static void EnsureDefaultConfig()
{
    std::string path = Join(g_VloaderDir, "config.ini");
    if (IsFile(path)) return;
    static const char* kDefaultConfig =
        "; Vloader Beta 1.0 UI - config siap salin\n"
        "[offline]\noffline_autotest=0\n"
        "allow_weapon=1\nallow_object=1\nallow_environment=1\nallow_toys=1\n"
        "allow_hud=1\nmap_lazy=1\nmap_max_size=256\nmap_max_bytes=67108864\n"
        "vehicle_delay_sec=3\nweapon_delay_sec=3\ntoys_delay_sec=3\nenv_delay_sec=3\nlate_delay_sec=15\n"
        "png_textures=1\ndata_apply=0\ndata_apply_timecyc=1\ntimecyc_reload=1\ntimecyc_redirect=1\n"
        "env_placeholder=1\nenv_compact=1\nenv_variant=0\ndiag_hooks=0\nverbose_log=0\n"
        "toys_normalize=1\ntoys_variant=3\nallow_effect=1\neffect_fxp=1\neffect_wait_ms=0\n"
        "map_decode_per_100ms=4\nhud_wait_ms=250\ntexture_max_size=1024\n"
        "allow_anim=1\nanim_redirect=1\nallow_anim_ped=0\nanim_direct_load=1\n"
        "anim_direct_delay_sec=5\nanim_order=\ndisabled_items=\n";
    if (WriteWholeFile(path, kDefaultConfig))
        VLog("config.ini bawaan dibuat otomatis (Beta 1.0 UI, tanpa Lua)");
    else
        VLog("config.ini bawaan gagal dibuat; memakai nilai bawaan mesin");
}

static void ParseConfig()
{
    g_ConfigEnabled.clear();
    g_ConfigRaw.clear(); // 0.9.15: jangan warisi nilai config basi
    std::string cfg = ReadWholeFile(Join(g_VloaderDir, "config.ini"), 8192);
    size_t pos = 0;
    while (pos < cfg.size())
    {
        size_t eol = cfg.find('\n', pos);
        std::string line = cfg.substr(pos, eol == std::string::npos ? std::string::npos : eol - pos);
        pos = (eol == std::string::npos) ? cfg.size() : eol + 1;
        size_t eq = line.find('=');
        if (eq == std::string::npos) continue;
        std::string key = ToLower(line.substr(0, eq));
        std::string val = line.substr(eq + 1);
        while (!key.empty() && (key.back() == ' ' || key.back() == '\r')) key.pop_back();
        while (!val.empty() && (val.back() == ' ' || val.back() == '\r')) val.pop_back();
        if (!key.empty() && key[0] != ';' && key[0] != '[')
        {
            g_ConfigEnabled[key] = !(val == "0" || val == "false");
            g_ConfigRaw[key] = val;
        }
    }
    VLog("config.ini: %zu entri toggle terbaca", g_ConfigEnabled.size());
    static bool liveInit = false;
    if (!liveInit)
    {
        liveInit = true;
        auto cfgOn = [](const char* k, int d) {
            auto it = g_ConfigRaw.find(k);
            return it == g_ConfigRaw.end() ? d != 0 : atoi(it->second.c_str()) != 0;
        };
        g_LiveModel.store(cfgOn("allow_weapon", 1) &&
                          cfgOn("allow_environment", cfgOn("allow_object", 1)) &&
                          cfgOn("allow_toys", 1));
        g_LiveHudMap.store(cfgOn("allow_hud", 1));
        g_LiveEffect.store(cfgOn("allow_effect", 1));
        g_LiveAnim.store(cfgOn("allow_anim", 1));
        g_LiveData.store(cfgOn("data_apply_timecyc", 0));
        auto dit = g_ConfigRaw.find("disabled_items");
        if (dit != g_ConfigRaw.end())
        {
            std::lock_guard<std::mutex> lk(g_DisabledMutex);
            for (const auto& id : vloader_live::ParseDisabled(dit->second))
                if (vloader_live::DisabledIdAllowed25(ToLower(id)))
                    g_DisabledItems.insert(ToLower(id));
            g_DisabledCount.store((int)g_DisabledItems.size());
        }
        VLog("UI8 live awal: model=%d hud=%d effect=%d anim=%d data=%d item_nonaktif=%zu",
             g_LiveModel.load(), g_LiveHudMap.load(), g_LiveEffect.load(),
             g_LiveAnim.load(), g_LiveData.load(), g_DisabledItems.size());
    }
}

static bool SkinEnabled(const std::string& name)
{
    auto it = g_ConfigEnabled.find(name);
    return it == g_ConfigEnabled.end() || it->second;
}

static std::string ConfigStr(const char* key, const char* def)
{
    auto it = g_ConfigRaw.find(key);
    return it == g_ConfigRaw.end() ? std::string(def) : it->second;
}
static int ConfigInt(const char* key, int def)
{
    auto it = g_ConfigRaw.find(key);
    if (it == g_ConfigRaw.end()) return def;
    int v = atoi(it->second.c_str());
    return v;
}

// 0.8.3: kategori weapon/object dinonaktifkan secara bawaan.
// Bukti tes offline 0.8.2: loading selesai dan pemain bisa jalan,
// tapi chat error "Could not load model 355/365/348/349/342/359
// attempt limit exceeded (50)" untuk model weapon (termasuk
// desert_eagle 348 dan chromegun 349 dari Vloader), lalu crash
// fault 0xDEAD10C0 dengan Last File Vloader\vloader.img sebelum
// autotest spawn. Weapon/object belum pernah terbukti load di
// device sejak dikenalkan; skin+vehicle yang sudah terbukti.
// 0.8.7: semua kategori aktif secara bawaan. Bukti 0.8.6 offline:
// benson 499 spawn /v 499, model custom ter-load dan dikendarai
// tanpa crash; redirect late thread game 4/5, taxi menunggu_unload
// (traffic taxi sudah loaded, ditunda tanpa RemoveModel, sesuai
// desain). Weapon/object sekarang ikut di-pack/redirect dengan
// mekanisme late+deferral yang sama. Matikan per kategori bila
// perlu isolasi: allow_weapon=0 / allow_object=0 di config.ini.
[[maybe_unused]] static bool CategoryAllowed(const std::string& category)
{
    if (category == "weapon") return ConfigInt("allow_weapon", 1) != 0;
    // environment: allow_environment baru, fallback allow_object lama.
    if (category == "environment")
        return ConfigInt("allow_environment",
                         ConfigInt("allow_object", 1)) != 0;
    if (category == "toys") return ConfigInt("allow_toys", 1) != 0;
    return true;
}

// Bangun vloader.img (format IMG VER2) berisi DFF+TXD skin yang aktif.
// Return jumlah entri; 0 kalau tidak ada skin / gagal.
static std::string ReadSkinFile(const std::string& fileNameLower)
{
    std::string base = fileNameLower.substr(0, fileNameLower.rfind('.'));
    // UI9: folder per-file dulu (DFF/TXD boleh beda folder pack),
    // lalu folder per-model lama.
    auto fit = g_SkinFileDirs.find(fileNameLower);
    auto dit = g_SkinDirs.find(base);
    std::string fileDir = vloader_scan::ChooseSkinDir(
        fit != g_SkinFileDirs.end() ? fit->second : "",
        dit != g_SkinDirs.end() ? dit->second : "", "");
    if (!fileDir.empty())
    {
        std::string data = ReadWholeFile(
            Join(fileDir, fileNameLower), 64u << 20);
        if (data.size() >= 12) return data;
        // nama file asli mungkin beda kapital: cari di folder itu
        DIR* d2 = opendir(fileDir.c_str());
        if (d2)
        {
            struct dirent* e2 = nullptr;
            while ((e2 = readdir(d2)) != nullptr)
            {
                if (ToLower(e2->d_name) == fileNameLower)
                {
                    data = ReadWholeFile(Join(fileDir, e2->d_name), 64u << 20);
                    break;
                }
            }
            closedir(d2);
            if (data.size() >= 12) return data;
        }
    }
    std::string data = ReadWholeFile(Join(g_SkinsDir, fileNameLower), 64u << 20);
    if (data.size() >= 12) return data;
    DIR* dir = opendir(g_SkinsDir.c_str());
    if (dir)
    {
        struct dirent* e = nullptr;
        while ((e = readdir(dir)) != nullptr)
        {
            if (ToLower(e->d_name) == fileNameLower)
            {
                data = ReadWholeFile(Join(g_SkinsDir, e->d_name), 64u << 20);
                break;
            }
        }
        closedir(dir);
    }
    return data;
}

// Bersihkan DFF PC sebelum dipack: buang extension/plugin PC yang tidak
// didukung RenderWare mobile. 0.7.2 membuang Specular+Reflection dan
// kendaraan akhirnya bisa di-load di semua client, tapi Alyn masih
// crash saat kendaraan ditampilkan di textdraw preview (pipeline render
// preview beda dari render dunia). Di 0.7.3 daftar buang diperluas ke
// plugin efek PC lain: PipelineSet, 2dfx, Night Vertex Colors,
// Collision Model tertanam, Mesh Extension, dan MatFX (material
// effects/env-map). Yang DIPERTAHANKAN: BinMesh (0x50E, pembagian
// material), Skin (0x116), HAnim (0x11E), Frame name (0x253F2FE).
// Kalau struktur tidak valid, DFF asli dipakai tanpa perubahan.
// PERINGATAN ID: 0x253F2FE adalah Frame/node name (wheel_rf_dummy,
// door_lf_dummy, nama tulang ped, dst) dan TIDAK BOLEH dibuang; di
// 0.7.1 ID ini sempat salah dikira Specular dan ikut ter-strip.
static int g_DffStripped = 0;
static bool SanitizeChunk(const std::string& d, size_t off, size_t end,
                          std::string& out, int depth)
{
    if (depth > 16 || off + 12 > end) return false;
    uint32_t type = 0, size = 0, ver = 0;
    memcpy(&type, d.data() + off, 4);
    memcpy(&size, d.data() + off + 4, 4);
    memcpy(&ver, d.data() + off + 8, 4);
    if (off + 12 + size > end) return false;
    // 0.7.3 membuang enam tipe sekaligus (PipelineSet/2dfx/Night/
    // Collision/MeshExt/MatFX) dan kendaraan crash di SEMUA client:
    // PipelineSet dan Collision itu data struktural yang dibutuhkan
    // game. 0.7.4 kembali ke daftar 0.7.2 yang terbukti jalan di dunia
    // (Specular+Reflection) ditambah SATU tersangka texdraw preview:
    // MatFX env-map. Satu perubahan per build supaya hasil tes jelas.
    static const uint32_t kStrip[] = {
        0x253F2F6, // Specular Material
        0x253F2FC, // Reflection Material
        0x00000120, // MatFX (material effects / env map)
    };
    for (uint32_t t : kStrip)
    {
        if (type == t)
        {
            g_DffStripped++;
            return true; // dibuang
        }
    }
    static const uint32_t kContainers[] = {
        0x10, // Clump
        0x0E, // FrameList
        0x0F, // Geometry
        0x14, // Atomic
        0x1A, // GeometryList
        0x08, // MaterialList
        0x07, // Material
        0x06, // Texture
        0x03, // Extension
    };
    bool container = false;
    for (uint32_t c : kContainers) if (c == type) container = true;
    if (!container)
    {
        out.append(d, off, 12 + size);
        return true;
    }
    std::string payload;
    size_t cur = off + 12, pend = off + 12 + size;
    while (cur < pend)
    {
        if (cur + 12 > pend) return false;
        uint32_t csize = 0;
        memcpy(&csize, d.data() + cur + 4, 4);
        if (cur + 12 + csize > pend) return false;
        if (!SanitizeChunk(d, cur, pend, payload, depth + 1)) return false;
        cur += 12 + csize;
    }
    uint32_t newSize = static_cast<uint32_t>(payload.size());
    out.append(reinterpret_cast<const char*>(&type), 4);
    out.append(reinterpret_cast<const char*>(&newSize), 4);
    out.append(reinterpret_cast<const char*>(&ver), 4);
    out += payload;
    return true;
}

static std::string SanitizeDff(const std::string& data, const std::string& fileName)
{
    g_DffStripped = 0;
    std::string out;
    out.reserve(data.size());
    if (!SanitizeChunk(data, 0, data.size(), out, 0) || out.size() < 12)
    {
        VLog("DFF %s struktur tidak bisa dibersihkan, pakai asli", fileName.c_str());
        return data;
    }
    if (g_DffStripped > 0)
        VLog("DFF %s dibersihkan: %d extension plugin PC dibuang, %zu -> %zu bytes",
             fileName.c_str(), g_DffStripped, data.size(), out.size());
    return out;
}


// ------------------------------------------------- 0.9.8 env compact
// Bukti freeze laeroad01 (0.9.6 DAN 0.9.7, Nezuko): tekstur TXD
// pasangan sudah dimuat 0.9.7 (txd_files_loaded=10, 26 tekstur
// laeroads2s decode, missing hilang), taxi aman, tapi mendekati
// area model tetap freeze. Log berhenti sesudah DIAG RequestModel
// 5391 status=0 lalu status=3, tanpa TexFind untuk teksturnya:
// freeze di dalam load/convert DFF, sebelum material/tekstur
// dibaca. Bedah byte-level laeroad01.dff vs model yang load:
//  - 1 geometry, fmt 0x1002e (POSITIONS|TEXTURED|PRELIT|LIGHT,
//    TANPA normals), 1002 tri, 9658 vert, 17 material.
//  - HANYA 2645 vert ter-referensi triangle/BinMesh; 7013 vert
//    sisanya semua di (0,0,0) prelit hitam (padding exporter).
//  - Semua triangle materialId=0 padahal 17 material; pembagian
//    material yang benar hanya ada di BinMesh (17 mesh).
//  - BinMesh/MeshExt/NightVC valid: NightVC magic nonzero +
//    9658 warna persis (Ghidra Alyn: plugin ExtraVertColour
//    terpasang, stream-read mengalokasi 2 buffer nvert*4).
//  - Sanitizer tidak mengubah file ini sama sekali (tidak ada
//    Specular/Reflection/MatFX), jadi IMG = DFF asli byte-per-byte.
// Transform KHUSUS environment/toys (env_compact=1, bisa dimatikan):
// buang vert tak ter-referensi + remap indeks triangle/BinMesh,
// perbaiki triangle materialId dari BinMesh, subset prelit/UV/
// morph verts+normals/warna NightVC mengikuti remap yang sama.
// Layout geometry harus persis ter-parse; kalau tidak, DFF asli
// dipakai tanpa perubahan. Skin/vehicle/weapon tidak disentuh.
static int g_EnvCompactModels = 0;
static int g_EnvCompactVertsOld = 0;
static int g_EnvCompactVertsNew = 0;

static uint32_t Rd32At(const std::string& d, size_t off)
{
    uint32_t v = 0;
    if (off + 4 <= d.size()) memcpy(&v, d.data() + off, 4);
    return v;
}
static void Wr32(std::string& out, uint32_t v)
{
    out.append(reinterpret_cast<const char*>(&v), 4);
}
static void WrChunkHeader(std::string& out, uint32_t type, uint32_t size,
                          uint32_t ver)
{
    Wr32(out, type); Wr32(out, size); Wr32(out, ver);
}

// 0.9.10 env-matrix: compact terbukti jalan di 0.9.9 (status
// env_compact_models=1, verts 9658->2645, IMG 48 sektor) tapi
// freeze laeroad01 tetap, log berhenti di RequestModel 5391
// status=3 tanpa TexFind teksturnya dan tanpa bracket LoadAll.
// Jadi padding vert/materialId BUKAN penyembuh. Matriks variant
// via config env_variant (ganti angka + restart game, tanpa
// download ulang), khusus environment/toys:
//  0 = compact saja, prelit/NightVC/BinMesh/MeshExt DIPERTAHANKAN
//      (0.9.14 BAWAAN: env load terbukti Nezuko 0.9.13 sesudah fix
//      padding IMG; variant5 membuang prelit/NightVC -> jalan hitam)
//  1 = compact + strip NightVC 0x253F2F9
//  2 = compact + strip MeshExtension 0x253F2FD
//  3 = compact + strip BinMesh 0x50E (materialId sudah diperbaiki)
//  4 = compact + tambah normals terhitung (prelit/NightVC tetap)
//  5 = compact + SEMUA (strip Night/MeshExt/BinMesh, buang
//      prelit, tambah normals) -> format seperti bat 0x10036
//  6 = TANPA compact + semua (isolasi bug compact sendiri)
//  7 = compact + buang prelit + tambah normals (Night/BinMesh tetap)
// env_compact=0 = DFF asli tanpa transform apa pun (baseline raw).
struct EnvXform
{
    bool compact = true;
    bool stripNight = false;
    bool stripMeshExt = false;
    bool stripBinMesh = false;
    bool addNormals = false;
    bool removePrelit = false;
};
static EnvXform EnvXformForVariant(int variant)
{
    EnvXform x;
    switch (variant)
    {
    case 1: x.stripNight = true; break;
    case 2: x.stripMeshExt = true; break;
    case 3: x.stripBinMesh = true; break;
    case 4: x.addNormals = true; break;
    case 5:
        x.stripNight = x.stripMeshExt = x.stripBinMesh = true;
        x.removePrelit = x.addNormals = true;
        break;
    case 6:
        x.compact = false;
        x.stripNight = x.stripMeshExt = x.stripBinMesh = true;
        x.removePrelit = x.addNormals = true;
        break;
    case 7: x.removePrelit = x.addNormals = true; break;
    default: break; // 0 = compact saja
    }
    return x;
}
static const char* EnvVariantName(int variant)
{
    switch (variant)
    {
    case 1: return "compact+stripNightVC";
    case 2: return "compact+stripMeshExt";
    case 3: return "compact+stripBinMesh";
    case 4: return "compact+normals";
    case 5: return "compact+SEMUA(noPrelit+normals+stripNight/MeshExt/BinMesh)";
    case 6: return "TANPAcompact+SEMUA";
    case 7: return "compact+noPrelit+normals";
    default: return "compact-saja";
    }
}

// Transform satu chunk Geometry (off menunjuk header chunk).
// Return false = tidak diubah / tidak aman diubah.
static bool CompactGeometryChunk(const std::string& d, size_t off,
                                 std::string& out, const EnvXform& xf)
{
    uint32_t type = Rd32At(d, off), size = Rd32At(d, off + 4);
    uint32_t ver = Rd32At(d, off + 8);
    if (type != 0x0F || off + 12 + size > d.size()) return false;
    size_t end = off + 12 + size;
    // Kumpulkan child langsung.
    struct Kid { uint32_t type, size, ver; size_t off; };
    std::vector<Kid> kids;
    for (size_t cur = off + 12; cur < end; )
    {
        if (cur + 12 > end) return false;
        Kid k{Rd32At(d, cur), Rd32At(d, cur + 4), Rd32At(d, cur + 8), cur};
        if (cur + 12 + k.size > end) return false;
        kids.push_back(k);
        cur += 12 + k.size;
    }
    const Kid* st = nullptr;
    const Kid* ext = nullptr;
    for (const auto& k : kids)
    {
        if (k.type == 0x01 && !st) st = &k;
        if (k.type == 0x03 && !ext) ext = &k;
    }
    if (!st) return false;
    size_t base = st->off + 12;
    if (st->size < 16) return false;
    uint32_t fmt = Rd32At(d, base), ntri = Rd32At(d, base + 4);
    uint32_t nvert = Rd32At(d, base + 8), nmorph = Rd32At(d, base + 12);
    if (fmt & 0x01000000) return false; // native, jangan sentuh
    if (!nvert || !ntri || !nmorph || nmorph > 16) return false;
    // 0.9.11 guard: tolak geometry absurd sebelum alokasi besar.
    if (nvert > (1u << 20) || ntri > (1u << 20)) return false;
    uint32_t uvsets = (fmt >> 16) & 0xFF;
    if (!uvsets && (fmt & 0x80)) uvsets = 2;
    else if (!uvsets && (fmt & 0x04)) uvsets = 1;
    if (uvsets > 8) return false;
    // Layout struct harus persis.
    size_t expect = 16;
    size_t prelitOff = 0, uvOff = 0, triOff = 0;
    if (fmt & 0x08) { prelitOff = expect; expect += (size_t)nvert * 4; }
    uvOff = expect; expect += (size_t)uvsets * nvert * 8;
    triOff = expect; expect += (size_t)ntri * 8;
    std::vector<size_t> morphDataOff;
    for (uint32_t m = 0; m < nmorph; m++)
    {
        if (base + expect + 24 > base + st->size) return false;
        uint32_t hasV = Rd32At(d, base + expect + 16);
        uint32_t hasN = Rd32At(d, base + expect + 20);
        morphDataOff.push_back(expect);
        expect += 24 + (hasV ? (size_t)nvert * 12 : 0) +
                  (hasN ? (size_t)nvert * 12 : 0);
    }
    if (expect != st->size) return false;
    // Extension: BinMesh + NightVC; Skin = batal (bukan env murni).
    // 0.9.9: indeks, BUKAN pointer ke variabel loop lokal. Di 0.9.8
    // binmesh/night = &k (Kid lokal loop) sehingga sesudah loop
    // keduanya menunjuk Kid terakhir; parse BinMesh membaca chunk
    // yang salah dan CompactGeometryChunk selalu gagal di device
    // (env_compact_models=0 walau env_compact=1). Harness Python
    // tidak menangkapnya karena logika Python benar.
    int binmeshIdx = -1;
    int nightIdx = -1;
    std::vector<Kid> extKids;
    if (ext)
    {
        for (size_t cur = ext->off + 12; cur < ext->off + 12 + ext->size; )
        {
            if (cur + 12 > ext->off + 12 + ext->size) return false;
            Kid k{Rd32At(d, cur), Rd32At(d, cur + 4), Rd32At(d, cur + 8), cur};
            if (cur + 12 + k.size > ext->off + 12 + ext->size) return false;
            if (k.type == 0x116) return false; // Skin plugin
            if (k.type == 0x50E) binmeshIdx = (int)extKids.size();
            if (k.type == 0x253F2F9) nightIdx = (int)extKids.size();
            extKids.push_back(k);
            cur += 12 + k.size;
        }
    }
    // Referensi vert + peta material BinMesh.
    std::vector<char> referenced(nvert, 0);
    struct Tri { uint16_t v2, v1, mat, v3; };
    std::vector<Tri> tris(ntri);
    for (uint32_t i = 0; i < ntri; i++)
    {
        size_t p = base + triOff + (size_t)i * 8;
        memcpy(&tris[i], d.data() + p, 8);
        if (tris[i].v1 >= nvert || tris[i].v2 >= nvert ||
            tris[i].v3 >= nvert) return false;
        referenced[tris[i].v1] = referenced[tris[i].v2] =
            referenced[tris[i].v3] = 1;
    }
    std::map<std::array<uint32_t, 3>, uint32_t> matMap;
    bool matAmbiguous = false;
    struct Mesh { uint32_t mat; std::vector<uint32_t> idx; };
    std::vector<Mesh> meshes;
    uint32_t binFlags = 0;
    const Kid* binmesh = binmeshIdx >= 0 ? &extKids[binmeshIdx] : nullptr;
    const Kid* night = nightIdx >= 0 ? &extKids[nightIdx] : nullptr;
    if (binmesh)
    {
        size_t p = binmesh->off + 12;
        if (binmesh->size < 12) return false;
        binFlags = Rd32At(d, p);
        uint32_t nmesh = Rd32At(d, p + 4), total = Rd32At(d, p + 8);
        p += 12;
        uint32_t sum = 0;
        for (uint32_t i = 0; i < nmesh; i++)
        {
            if (p + 8 > binmesh->off + 12 + binmesh->size) return false;
            uint32_t ni = Rd32At(d, p), mat = Rd32At(d, p + 4);
            p += 8;
            if (ni % 3 || p + (size_t)ni * 4 >
                binmesh->off + 12 + binmesh->size) return false;
            Mesh mesh; mesh.mat = mat;
            for (uint32_t j = 0; j < ni; j++)
            {
                uint32_t idx = Rd32At(d, p + (size_t)j * 4);
                if (idx >= nvert) return false;
                referenced[idx] = 1;
                mesh.idx.push_back(idx);
            }
            for (uint32_t j = 0; j + 2 < ni; j += 3)
            {
                std::array<uint32_t, 3> key = {mesh.idx[j], mesh.idx[j + 1],
                                               mesh.idx[j + 2]};
                std::sort(key.begin(), key.end());
                auto it = matMap.find(key);
                if (it != matMap.end() && it->second != mat)
                    matAmbiguous = true;
                matMap[key] = mat;
            }
            sum += ni;
            p += (size_t)ni * 4;
            meshes.push_back(std::move(mesh));
        }
        if (sum != total || p != binmesh->off + 12 + binmesh->size)
            return false;
    }
    if (!xf.compact)
        for (uint32_t i = 0; i < nvert; i++) referenced[i] = 1;
    uint32_t newVert = 0;
    for (char r : referenced) if (r) newVert++;
    bool matFixNeeded = false;
    if (binmesh && !matAmbiguous)
        for (const auto& t : tris)
        {
            std::array<uint32_t, 3> key = {t.v1, t.v2, t.v3};
            std::sort(key.begin(), key.end());
            auto it = matMap.find(key);
            if (it != matMap.end() && it->second != t.mat)
                matFixNeeded = true;
        }
    bool anyXform = xf.stripNight || xf.stripMeshExt ||
                    xf.stripBinMesh || xf.addNormals || xf.removePrelit;
    if (newVert == nvert && !matFixNeeded && !anyXform) return false;
    if (!newVert) return false;
    // NightVC harus persis magic + nvert warna (atau nvert warna).
    size_t nightColorOff = 0;
    bool nightMagic = false;
    if (night)
    {
        if (night->size == 4 + (size_t)nvert * 4)
        {
            nightMagic = true;
            nightColorOff = night->off + 12 + 4;
        }
        else if (night->size == (size_t)nvert * 4)
            nightColorOff = night->off + 12;
        else return false;
    }
    std::vector<uint32_t> remap(nvert, 0xFFFFFFFF);
    std::vector<uint32_t> keep;
    for (uint32_t i = 0; i < nvert; i++)
        if (referenced[i]) { remap[i] = (uint32_t)keep.size(); keep.push_back(i); }
    // Struct baru. 0.9.10: fmt bisa berubah (buang prelit 0x08,
    // tambah normals 0x10). Normals dihitung dari triangle
    // (urutan v1,v2,v3 memberi nz positif mayoritas di laeroad01).
    uint32_t newFmt = fmt;
    if (xf.removePrelit) newFmt &= ~0x08u;
    if (xf.addNormals) newFmt |= 0x10u;
    std::string newStruct;
    Wr32(newStruct, newFmt); Wr32(newStruct, ntri);
    Wr32(newStruct, newVert); Wr32(newStruct, nmorph);
    if ((fmt & 0x08) && !xf.removePrelit)
        for (uint32_t old : keep)
            newStruct.append(d, base + prelitOff + (size_t)old * 4, 4);
    for (uint32_t s2 = 0; s2 < uvsets; s2++)
        for (uint32_t old : keep)
            newStruct.append(d, base + uvOff +
                             ((size_t)s2 * nvert + old) * 8, 8);
    for (const auto& t : tris)
    {
        uint32_t mat = t.mat;
        if (binmesh && !matAmbiguous)
        {
            std::array<uint32_t, 3> key = {t.v1, t.v2, t.v3};
            std::sort(key.begin(), key.end());
            auto it = matMap.find(key);
            if (it != matMap.end()) mat = it->second;
        }
        uint16_t nt[4] = {(uint16_t)remap[t.v2], (uint16_t)remap[t.v1],
                          (uint16_t)mat, (uint16_t)remap[t.v3]};
        newStruct.append(reinterpret_cast<const char*>(nt), 8);
    }
    for (uint32_t m = 0; m < nmorph; m++)
    {
        size_t mo = base + morphDataOff[m];
        uint32_t hasV = Rd32At(d, mo + 16), hasN = Rd32At(d, mo + 20);
        newStruct.append(d, mo, 16); // bsphere
        Wr32(newStruct, hasV);
        Wr32(newStruct, (hasN || xf.addNormals) ? 1 : 0);
        size_t p = mo + 24;
        // 0.9.11 FIX crash startup 0.9.10 (SIGBUS BUS_ADRALN di
        // CompactGeometryChunk, OnModLoad): offset morph verts
        // laeroad01 align 1 mod 4 di dalam string DFF, jadi
        // reinterpret_cast<const float*> + deref = unaligned float
        // load, fatal di ARM32 (host x86 menoleransi, makanya host
        // test 0.9.10 lolos). Baca float HANYA via memcpy.
        size_t vertsOff = 0;
        bool hasVerts = false;
        if (hasV)
        {
            vertsOff = p;
            hasVerts = true;
            for (uint32_t old : keep)
                newStruct.append(d, p + (size_t)old * 12, 12);
            p += (size_t)nvert * 12;
        }
        if (hasN && !xf.addNormals)
        {
            for (uint32_t old : keep)
                newStruct.append(d, p + (size_t)old * 12, 12);
        }
        else if (xf.addNormals)
        {
            // Normals per-vertex dari triangle (area-weighted).
            std::vector<std::array<double, 3>> acc(nvert, {0, 0, 0});
            if (hasVerts)
            {
                auto rdVert = [&](uint32_t vi, float out[3]) {
                    memcpy(out, d.data() + vertsOff + (size_t)vi * 12, 12);
                };
                for (const auto& t : tris)
                {
                    float A[3], B[3], C[3];
                    rdVert(t.v1, A); rdVert(t.v2, B); rdVert(t.v3, C);
                    double u[3] = {B[0]-A[0], B[1]-A[1], B[2]-A[2]};
                    double w[3] = {C[0]-A[0], C[1]-A[1], C[2]-A[2]};
                    double cr[3] = {u[1]*w[2]-u[2]*w[1],
                                    u[2]*w[0]-u[0]*w[2],
                                    u[0]*w[1]-u[1]*w[0]};
                    for (uint32_t vi : {t.v1, t.v2, t.v3})
                        for (int a = 0; a < 3; a++) acc[vi][a] += cr[a];
                }
            }
            for (uint32_t old : keep)
            {
                double l = std::sqrt(acc[old][0]*acc[old][0] +
                                     acc[old][1]*acc[old][1] +
                                     acc[old][2]*acc[old][2]);
                float nrm[3] = {0.0f, 0.0f, 1.0f};
                if (l > 1e-12)
                    for (int a = 0; a < 3; a++)
                        nrm[a] = (float)(acc[old][a] / l);
                newStruct.append(reinterpret_cast<const char*>(nrm), 12);
            }
        }
    }
    // Extension baru (BinMesh/NightVC diremap, lain apa adanya).
    std::string newExt;
    if (ext)
    {
        std::string payload;
        for (size_t ki = 0; ki < extKids.size(); ki++)
        {
            const Kid& k = extKids[ki];
            if ((xf.stripNight && k.type == 0x253F2F9) ||
                (xf.stripMeshExt && k.type == 0x253F2FD) ||
                (xf.stripBinMesh && k.type == 0x50E))
                continue; // 0.9.10 env-matrix strip
            if ((int)ki == binmeshIdx)
            {
                std::string bm;
                Wr32(bm, binFlags);
                Wr32(bm, (uint32_t)meshes.size());
                uint32_t total = 0;
                for (const auto& mesh : meshes) total += (uint32_t)mesh.idx.size();
                Wr32(bm, total);
                for (const auto& mesh : meshes)
                {
                    Wr32(bm, (uint32_t)mesh.idx.size());
                    Wr32(bm, mesh.mat);
                    for (uint32_t idx : mesh.idx) Wr32(bm, remap[idx]);
                }
                WrChunkHeader(payload, k.type, (uint32_t)bm.size(), k.ver);
                payload += bm;
            }
            else if ((int)ki == nightIdx)
            {
                std::string nc;
                if (nightMagic) nc.append(d, night->off + 12, 4);
                for (uint32_t old : keep)
                    nc.append(d, nightColorOff + (size_t)old * 4, 4);
                WrChunkHeader(payload, k.type, (uint32_t)nc.size(), k.ver);
                payload += nc;
            }
            else
                payload.append(d, k.off, 12 + k.size);
        }
        WrChunkHeader(newExt, ext->type, (uint32_t)payload.size(), ext->ver);
        newExt += payload;
    }
    std::string payload;
    for (const auto& k : kids)
    {
        if (&k == st)
        {
            WrChunkHeader(payload, k.type, (uint32_t)newStruct.size(), k.ver);
            payload += newStruct;
        }
        else if (ext && &k == ext)
            payload += newExt;
        else
            payload.append(d, k.off, 12 + k.size);
    }
    WrChunkHeader(out, type, (uint32_t)payload.size(), ver);
    out += payload;
    g_EnvCompactVertsOld += (int)nvert;
    g_EnvCompactVertsNew += (int)newVert;
    return true;
}

static bool CompactChunkRec(const std::string& d, size_t off, size_t end,
                            std::string& out, int depth, bool& changed,
                            const EnvXform& xf)
{
    if (depth > 16 || off + 12 > end) return false;
    uint32_t type = Rd32At(d, off), size = Rd32At(d, off + 4);
    uint32_t ver = Rd32At(d, off + 8);
    if (off + 12 + size > end) return false;
    if (type == 0x0F)
    {
        std::string compacted;
        if (CompactGeometryChunk(d, off, compacted, xf))
        {
            out += compacted;
            changed = true;
            return true;
        }
    }
    static const uint32_t kContainers[] = {
        0x10, 0x0E, 0x0F, 0x14, 0x1A, 0x08, 0x07, 0x06, 0x03,
    };
    bool container = false;
    for (uint32_t c : kContainers) if (c == type) container = true;
    if (!container)
    {
        out.append(d, off, 12 + size);
        return true;
    }
    std::string payload;
    size_t cur = off + 12, pend = off + 12 + size;
    while (cur < pend)
    {
        if (cur + 12 > pend) return false;
        uint32_t csize = Rd32At(d, cur + 4);
        if (cur + 12 + csize > pend) return false;
        if (!CompactChunkRec(d, cur, pend, payload, depth + 1, changed, xf))
            return false;
        cur += 12 + csize;
    }
    WrChunkHeader(out, type, (uint32_t)payload.size(), ver);
    out += payload;
    return true;
}

static std::string EnvCompactDff(const std::string& data,
                                 const std::string& fileName,
                                 const std::string& category)
{
    if (category != "environment" && category != "toys") return data;
    if (!ConfigInt("env_compact", 1))
    {
        VLog("DFF %s [%s] env-matrix DILEWATI: env_compact=0 di "
             "config.ini, DFF asli tanpa transform",
             fileName.c_str(), category.c_str());
        return data;
    }
    int variant = ConfigInt("env_variant", 0);
    if (variant < 0 || variant > 7) variant = 0;
    EnvXform xf = EnvXformForVariant(variant);
    std::string out;
    bool changed = false;
    int oldBefore = g_EnvCompactVertsOld, newBefore = g_EnvCompactVertsNew;
    if (!CompactChunkRec(data, 0, data.size(), out, 0, changed, xf) ||
        !changed || out.size() < 12)
    {
        g_EnvCompactVertsOld = oldBefore;
        g_EnvCompactVertsNew = newBefore;
        VLog("DFF %s [%s] env-matrix variant=%d (%s) DILEWATI: "
             "tidak ada geometry yang berubah/aman diubah (layout "
             "tidak persis, Skin plugin, atau sudah sesuai variant)",
             fileName.c_str(), category.c_str(), variant,
             EnvVariantName(variant));
        return data;
    }
    g_EnvCompactModels++;
    VLog("DFF %s [%s] env-matrix variant=%d (%s): vert %d -> %d, "
         "%zu -> %zu bytes", fileName.c_str(), category.c_str(),
         variant, EnvVariantName(variant),
         g_EnvCompactVertsOld - oldBefore,
         g_EnvCompactVertsNew - newBefore, data.size(), out.size());
    return out;
}


// 0.9.16 toys normalize (para_pack id=3026, Nezuko 0.9.15):
// redirect dff_ok, TexFind 'neckgold_neckgold' terlayani, tapi
// status tidak pernah 1: loop RequestModel flags=0xC status=2 ->
// RemoveModel, LoadAll keluar para_pack=2, textdraw putih.
// Bedah byte-level: geometry fmt 0x10037 (bit0 TRISTRIP) padahal
// BinMesh flags=0 (triangle list, 3174 indeks = 1058 tri persis),
// beda dari bat/desert 0x10036 + BinMesh flags=0 yang load aman.
// Plus ekor padding nol 763 byte sesudah clump. Geometry sendiri
// bersih (indeks/UV/normals/sphere valid, tekstur ada di TXD).
// Fix KHUSUS toys: samakan fmt ke triangle-list bila BinMesh
// flags=0, buang ekor sesudah chunk clump teratas. Kategori lain
// tidak disentuh sama sekali.
static int g_ToysNormalized = 0;
static bool ToysNormChunk(std::string& d, size_t off, size_t end,
                          int depth, bool& changed)
{
    if (depth > 16 || off + 12 > end) return false;
    uint32_t type = 0, size = 0;
    memcpy(&type, d.data() + off, 4);
    memcpy(&size, d.data() + off + 4, 4);
    if (off + 12 + size > end) return false;
    if (type == 0x0F) // Geometry: cek fmt vs BinMesh di extension
    {
        size_t cur = off + 12, pend = off + 12 + size;
        size_t fmtOff = 0; uint32_t fmt = 0; bool binList = false;
        while (cur + 12 <= pend)
        {
            uint32_t ct = 0, cs = 0;
            memcpy(&ct, d.data() + cur, 4);
            memcpy(&cs, d.data() + cur + 4, 4);
            if (cur + 12 + cs > pend) return false;
            if (ct == 0x01 && cs >= 4)
            {
                fmtOff = cur + 12;
                memcpy(&fmt, d.data() + fmtOff, 4);
            }
            if (ct == 0x03) // Extension: cari BinMesh 0x50E
            {
                size_t ecur = cur + 12, epend = cur + 12 + cs;
                while (ecur + 12 <= epend)
                {
                    uint32_t et = 0, es = 0;
                    memcpy(&et, d.data() + ecur, 4);
                    memcpy(&es, d.data() + ecur + 4, 4);
                    if (ecur + 12 + es > epend) return false;
                    if (et == 0x50E && es >= 4)
                    {
                        uint32_t binFlags = 0;
                        memcpy(&binFlags, d.data() + ecur + 12, 4);
                        binList = (binFlags == 0);
                    }
                    ecur += 12 + es;
                }
            }
            cur += 12 + cs;
        }
        if (fmtOff && binList && (fmt & 0x01))
        {
            uint32_t nf = fmt & ~0x01u;
            memcpy(&d[fmtOff], &nf, 4);
            changed = true;
        }
        return true;
    }
    static const uint32_t kCont[] = {0x10, 0x1A};
    bool cont = false;
    for (uint32_t c : kCont) if (c == type) cont = true;
    if (!cont) return true;
    size_t cur = off + 12, pend = off + 12 + size;
    while (cur < pend)
    {
        if (cur + 12 > pend) return false;
        uint32_t cs = 0;
        memcpy(&cs, d.data() + cur + 4, 4);
        if (cur + 12 + cs > pend) return false;
        if (!ToysNormChunk(d, cur, pend, depth + 1, changed))
            return false;
        cur += 12 + cs;
    }
    return cur == pend;
}

// 0.9.19 toys variant matrix (para_pack Convert hasil=0 di 0.9.18,
// neckgold terlayani): satu-satunya beda struktural tersisa vs
// bat/desert yang load adalah atomic extension RightToRender 0x1F
// (+MatFX yang sudah di-strip sanitizer), MeshExtension, texture
// filtering 0x11106 vs 0x10106, dan surface ambient/specular.
// toys_variant: 0=0.9.18, 1=strip RightToRender+MeshExt (GAGAL device),
// 3=DFF mentah = BAWAAN sejak 0.9.20 (para_pack Convert hasil=1 status=1
// Nezuko 0.9.19; variant 1/2 hasil=0). Transform toys JANGAN dijadikan bawaan lagi.
// 2=1+strip BinMesh, 3=DFF mentah (tanpa sanitize/compact/normalize,
// ditangani BuildImg), 4=1+normalisasi filter/surface seperti bat.
static bool ToysStripChunk(const std::string& d, size_t off, size_t end,
                           int depth, int variant, std::string& out,
                           bool& changed)
{
    if (depth > 16 || off + 12 > end) return false;
    uint32_t type = Rd32At(d, off), size = Rd32At(d, off + 4);
    uint32_t ver = Rd32At(d, off + 8);
    if (off + 12 + size > end) return false;
    bool strip = (variant >= 1 && (type == 0x1F || type == 0x253F2FD)) ||
                 (variant == 2 && type == 0x50E);
    if (strip) { changed = true; return true; }
    static const uint32_t kCont[] = {0x10,0x0E,0x0F,0x14,0x1A,0x08,0x07,0x06,0x03};
    bool cont = false;
    for (uint32_t c : kCont) if (c == type) cont = true;
    if (!cont) { out.append(d, off, 12 + size); return true; }
    std::string payload;
    size_t cur = off + 12, pend = off + 12 + size;
    while (cur < pend)
    {
        if (cur + 12 > pend) return false;
        uint32_t cs = Rd32At(d, cur + 4);
        if (cur + 12 + cs > pend) return false;
        if (!ToysStripChunk(d, cur, pend, depth + 1, variant, payload, changed))
            return false;
        cur += 12 + cs;
    }
    if (cur != pend) return false;
    WrChunkHeader(out, type, (uint32_t)payload.size(), ver);
    out += payload;
    return true;
}
static void ToysNormalizeMaterialTexture(std::string& d, size_t off,
                                         size_t end, int depth,
                                         bool& changed)
{
    if (depth > 16 || off + 12 > end) return;
    uint32_t type = Rd32At(d, off), size = Rd32At(d, off + 4);
    if (off + 12 + size > end) return;
    if (type == 0x07) // Material: struct payload ambient/specular/diffuse
    {
        size_t cur = off + 12, pend = off + 12 + size;
        while (cur + 12 <= pend)
        {
            uint32_t ct = Rd32At(d, cur), cs = Rd32At(d, cur + 4);
            if (cur + 12 + cs > pend) break;
            if (ct == 0x01 && cs >= 28)
            {
                float amb = 1.0f, spec = 0.0f, diff = 1.0f;
                memcpy(&d[cur + 12 + 16], &amb, 4);
                memcpy(&d[cur + 12 + 20], &spec, 4);
                memcpy(&d[cur + 12 + 24], &diff, 4);
                changed = true;
            }
            ToysNormalizeMaterialTexture(d, cur, pend, depth + 1, changed);
            cur += 12 + cs;
        }
        return;
    }
    if (type == 0x06) // Texture: struct filtering/addressing
    {
        size_t cur = off + 12, pend = off + 12 + size;
        while (cur + 12 <= pend)
        {
            uint32_t ct = Rd32At(d, cur), cs = Rd32At(d, cur + 4);
            if (cur + 12 + cs > pend) break;
            if (ct == 0x01 && cs >= 4)
            {
                uint32_t filtering = 0x10106;
                memcpy(&d[cur + 12], &filtering, 4);
                changed = true;
            }
            cur += 12 + cs;
        }
        return;
    }
    static const uint32_t kCont[] = {0x10,0x0E,0x0F,0x14,0x1A,0x08,0x03};
    bool cont = false;
    for (uint32_t c : kCont) if (c == type) cont = true;
    if (!cont) return;
    size_t cur = off + 12, pend = off + 12 + size;
    while (cur + 12 <= pend)
    {
        uint32_t cs = Rd32At(d, cur + 4);
        if (cur + 12 + cs > pend) return;
        ToysNormalizeMaterialTexture(d, cur, pend, depth + 1, changed);
        cur += 12 + cs;
    }
}
static std::string ToysNormalizeDff(const std::string& data,
                                    const std::string& fileName,
                                    const std::string& category)
{
    if (category != "toys" || data.size() < 12) return data;
    if (!ConfigInt("toys_normalize", 1)) return data;
    int variant = ConfigInt("toys_variant", 3);
    if (variant < 0 || variant > 4) variant = 3;
    if (variant == 3) return data; // 0.9.20 LOCK-IN: toys mentah terbukti Convert hasil=1 (para_pack Nezuko); sanitize/normalize/strip merusak convert
    std::string d = data;
    bool changed = false;
    if (variant == 1 || variant == 2 || variant == 4)
    {
        std::string stripped;
        bool stripChanged = false;
        int stripVariant = (variant == 4) ? 1 : variant;
        if (!ToysStripChunk(d, 0, d.size(), 0, stripVariant, stripped,
                            stripChanged) || stripped.size() < 12)
            return data;
        d = stripped;
        changed = changed || stripChanged;
    }
    if (variant == 4)
        ToysNormalizeMaterialTexture(d, 0, d.size(), 0, changed);
    if (!ToysNormChunk(d, 0, d.size(), 0, changed)) return data;
    uint32_t topSize = 0;
    memcpy(&topSize, d.data() + 4, 4);
    size_t clumpEnd = 12 + (size_t)topSize;
    size_t trimmed = 0;
    if (clumpEnd < d.size())
    {
        trimmed = d.size() - clumpEnd;
        d.resize(clumpEnd);
        changed = true;
    }
    if (changed)
    {
        g_ToysNormalized++;
        VLog("DFF %s [toys] toys-normalize variant=%d: fmt tristrip->list "
             "bila BinMesh list, ekor padding %zu byte dibuang, "
             "%zu -> %zu bytes", fileName.c_str(), variant, trimmed,
             data.size(), d.size());
    }
    return d;
}


// 0.9.17 ANR fix: cache vloader.img. Manifest berisi hash input
// (versi + config + nama/kategori/ukuran/mtime tiap DFF aktif)
// dan daftar entri sektor. Bila hash cocok DAN file IMG ada,
// ukurannya persis, header VER2 + direktori entri cocok, dan
// file berakhir di akhir sektor terakhir (aturan padding
// permanen 0.9.13), rebuild dilewati: tidak ada sanitize/
// compact/normalize/tulis 10MB ulang tiap launch.
static std::string SkinFilePath(const std::string& fileNameLower)
{
    std::string base = fileNameLower.substr(0, fileNameLower.rfind('.'));
    auto fit = g_SkinFileDirs.find(fileNameLower);
    auto dit = g_SkinDirs.find(base);
    std::string dir = vloader_scan::ChooseSkinDir(
        fit != g_SkinFileDirs.end() ? fit->second : "",
        dit != g_SkinDirs.end() ? dit->second : "", g_SkinsDir);
    std::string direct = Join(dir, fileNameLower);
    if (IsFile(direct)) return direct;
    DIR* d = opendir(dir.c_str());
    if (d)
    {
        struct dirent* e = nullptr;
        while ((e = readdir(d)) != nullptr)
            if (ToLower(e->d_name) == fileNameLower)
            { std::string r = Join(dir, e->d_name); closedir(d); return r; }
        closedir(d);
    }
    return direct;
}
static uint64_t ImgInputHash(const std::map<std::string, SkinInfo>& skins)
{
    uint64_t h = 1469598103934665603ull;
    auto mix = [&](const std::string& v) {
        for (unsigned char c : v) { h ^= c; h *= 1099511628211ull; }
        h ^= 0xff; h *= 1099511628211ull;
    };
    mix(kVersion);
    for (const auto& kv : g_ConfigRaw) { mix(kv.first); mix(kv.second); }
    for (const auto& kv : skins)
    {
        if (!kv.second.dff || !SkinEnabled(kv.first)) continue; // UI8: kategori digerbang live di redirect
        mix(kv.first); mix(kv.second.category);
        struct stat st{};
        std::string path = SkinFilePath(kv.first + ".dff");
        if (StatPath(path, st))
        {
            mix(std::to_string(static_cast<long long>(st.st_size)));
            mix(std::to_string(static_cast<long long>(st.st_mtime)));
#if defined(__linux__)
            mix(std::to_string(static_cast<long long>(st.st_mtim.tv_nsec)));
#endif
        }
        else mix("missing");
    }
    return h;
}
static bool TryImgCache(const std::map<std::string, SkinInfo>& skins,
                        const std::string& imgPath, uint64_t hash)
{
    std::string man = ReadWholeFile(imgPath + ".manifest", 65536);
    if (man.empty()) return false;
    std::map<std::string, std::string> kv;
    struct Ent { std::string name, cat; uint32_t sector = 0, sectors = 0; };
    std::vector<Ent> ents;
    size_t pos = 0;
    while (pos < man.size())
    {
        size_t eol = man.find('\n', pos);
        std::string line = man.substr(pos, eol == std::string::npos ? std::string::npos : eol - pos);
        pos = (eol == std::string::npos) ? man.size() : eol + 1;
        size_t eq = line.find('=');
        if (eq == std::string::npos) continue;
        std::string k = line.substr(0, eq), v = line.substr(eq + 1);
        if (k == "entry")
        {
            Ent en; char name[64] = {0}, cat[32] = {0};
            unsigned sec = 0, secs = 0;
            if (sscanf(v.c_str(), "%63[^,],%u,%u,%31s", name, &sec, &secs, cat) == 4)
            { en.name = name; en.cat = cat; en.sector = sec; en.sectors = secs; ents.push_back(en); }
        }
        else kv[k] = v;
    }
    if (kv["hash"] != std::to_string(hash) || ents.empty()) return false;
    long long imgBytes = atoll(kv["img_bytes"].c_str());
    struct stat st{};
    if (!StatPath(imgPath, st) || st.st_size != imgBytes || imgBytes % 2048 != 0)
        return false;
    // Validasi header + direktori + akhir sektor terakhir (pad rule).
    std::string hdr = ReadWholeFile(imgPath, 8 + 32 * ents.size());
    if (hdr.size() < 8 + 32 * ents.size() || hdr.compare(0, 4, "VER2") != 0)
        return false;
    uint32_t count = 0; memcpy(&count, hdr.data() + 4, 4);
    if (count != ents.size()) return false;
    uint32_t endSector = 0;
    for (size_t i = 0; i < ents.size(); i++)
    {
        const char* d = hdr.data() + 8 + 32 * i;
        uint32_t sec = 0; uint16_t secs = 0;
        memcpy(&sec, d, 4); memcpy(&secs, d + 4, 2);
        std::string nm(d + 8, 24); nm = nm.c_str();
        if (sec != ents[i].sector || secs != ents[i].sectors || nm != ents[i].name)
            return false;
        if (sec + secs > endSector) endSector = sec + secs;
    }
    if (static_cast<long long>(endSector) * 2048 != imgBytes) return false;
    g_ImgPath = imgPath;
    g_ImgFileBytes = imgBytes;
    g_ImgPadBytes = atoll(kv["img_pad_bytes"].c_str());
    g_EnvCompactModels = atoi(kv["env_compact_models"].c_str());
    g_EnvCompactVertsOld = atoi(kv["env_compact_verts_old"].c_str());
    g_EnvCompactVertsNew = atoi(kv["env_compact_verts_new"].c_str());
    g_ToysNormalized = atoi(kv["toys_normalized"].c_str());
    g_ExpectedPosn.clear(); g_ExpectedSize.clear();
    for (const auto& en : ents)
    {
        g_ExpectedPosn[en.name] = en.sector;
        g_ExpectedSize[en.name] = en.sectors;
        std::string base = en.name.substr(0, en.name.rfind('.'));
        g_SkinState[base] = "menunggu_streaming";
    }
    for (const auto& sk : skins)
        if (!sk.second.dff) g_SkinState[sk.first] = "tanpa_dff";
    g_ImgCacheHit.store(1);
    VLog("vloader.img cache HIT: %zu entri, %lld bytes, rebuild dilewati (0.9.17)",
         ents.size(), imgBytes);
    return true;
}
static void WriteImgManifest(const std::string& imgPath, uint64_t hash,
                             const std::vector<std::string>& entryLines)
{
    std::string m = "hash=" + std::to_string(hash) + "\n";
    m += "img_bytes=" + std::to_string(g_ImgFileBytes) + "\n";
    m += "img_pad_bytes=" + std::to_string(g_ImgPadBytes) + "\n";
    m += "env_compact_models=" + std::to_string(g_EnvCompactModels) + "\n";
    m += "env_compact_verts_old=" + std::to_string(g_EnvCompactVertsOld) + "\n";
    m += "env_compact_verts_new=" + std::to_string(g_EnvCompactVertsNew) + "\n";
    m += "toys_normalized=" + std::to_string(g_ToysNormalized) + "\n";
    for (const auto& l : entryLines) m += l;
    WriteWholeFile(imgPath + ".manifest", m);
}

static int BuildImg(const std::map<std::string, SkinInfo>& skins)
{
    std::string imgDirEarly = g_FallbackDir.empty() ? g_VloaderDir : g_FallbackDir;
    uint64_t inputHash = ImgInputHash(skins);
    if (TryImgCache(skins, Join(imgDirEarly, "vloader.img"), inputHash))
        return static_cast<int>(g_ExpectedPosn.size());
    g_ImgCacheHit.store(0);
    struct Entry { std::string name; std::string category; std::string data; uint32_t sector; uint32_t sectors; };
    std::vector<Entry> entries;
    for (const auto& kv : skins)
    {
        const std::string& name = kv.first;
        if (!kv.second.dff) { g_SkinState[name] = "tanpa_dff"; continue; }
        // UI8: semua kategori di-pack; aktif/mati per baris+item
        // digerbang live saat redirect (reload tanpa relog).
        if (!SkinEnabled(name)) { g_SkinState[name] = "nonaktif"; continue; }

        // 0.7.10: TXD TIDAK di-pack ke IMG dan tidak di-redirect.
        // Ghidra libGTASA: pool streaming ms_memoryAvailable hanya
        // 25,6MB dan accounting murni cdSize sektor. TXD PC tidak
        // pernah di-parse game mobile (CTxdStore stub, id TXD skip
        // parsing), tekstur datang dari callback Vloader yang baca
        // file .txd langsung. Tapi redirect TXD benson cdSize 9608
        // sektor = 19,68MB accounting, benson saja 97,4% pool, set
        // 12 model 156% pool. Load benson memaksa eviction massal
        // RemoveLoadedVehicle -> DeleteCollisionModel -> heap
        // corruption. Tanpa TXD di IMG accounting benson tinggal
        // DFF 5,25MB dan total set ~10,2MB.
        // Basis bersih: 0.7.5 persis + perubahan ini saja. Strip
        // UV2 (0.7.7) dan Collision (0.7.8) TIDAK dibawa; keduanya
        // sudah gugur dan Collision itu data struktural.
        const struct { const char* ext; uint32_t chunk; bool present; } parts[1] = {
            {".dff", 0x10, kv.second.dff},
        };
        bool anyOk = false;
        for (const auto& part : parts)
        {
            if (!part.present) continue;
            std::string fileName = name + part.ext;
            std::string data = ReadSkinFile(fileName);
            if (data.size() < 12)
            {
                VLog("File %s tidak bisa dibaca", fileName.c_str());
                continue;
            }
            uint32_t chunkType = 0;
            memcpy(&chunkType, data.data(), 4);
            if (chunkType != part.chunk)
            {
                VLog("File %s chunk tidak valid (0x%X, harap 0x%X), dilewati",
                     fileName.c_str(), chunkType, part.chunk);
                continue;
            }
            Entry en;
            en.name = fileName;
            en.category = kv.second.category;
            if (part.chunk == 0x10 && kv.second.category == "toys" &&
                ConfigInt("toys_variant", 3) == 3)
            {
                // 0.9.19 variant3: DFF toys mentah persis file user
                // (isolasi sanitize/compact/normalize), IMG pad tetap.
                en.data = data;
                VLog("DFF %s [toys] toys_variant=3 DFF mentah tanpa transform",
                     fileName.c_str());
            }
            else
            {
                en.data = (part.chunk == 0x10)
                    ? ToysNormalizeDff(EnvCompactDff(SanitizeDff(data, fileName),
                                    fileName, kv.second.category),
                                    fileName, kv.second.category)
                    : std::move(data);
            }
            en.sectors = static_cast<uint32_t>((en.data.size() + 2047) / 2048);
            entries.push_back(std::move(en));
            anyOk = true;
        }
        g_SkinState[name] = anyOk ? "menunggu_streaming" : "file_tidak_valid";
    }
    if (entries.empty())
    {
        VLog("Tidak ada DFF/TXD aktif untuk dipack ke IMG");
        return 0;
    }

    // 0.8.8: urutan IMG vehicle,skin,weapon,object (bukan alfabet).
    // Di 0.8.7 bat masuk sebelum benson sehingga offset benson
    // geser 99->390 dan benson crash saat load, padahal 0.8.6
    // (offset 99) spawn/dikendarai aman. Urutan ini mengembalikan
    // layout vehicle+skin seperti 0.8.6, weapon/object sesudahnya.
    auto catRank = [](const std::string& c) {
        if (c == "vehicle") return 0;
        if (c == "skin") return 1;
        if (c == "weapon") return 2;
        if (c == "toys") return 4;
        return 3; // environment
    };
    std::sort(entries.begin(), entries.end(),
              [&](const Entry& a, const Entry& b) {
                  int ra = catRank(a.category), rb = catRank(b.category);
                  return ra != rb ? ra < rb : a.name < b.name;
              });
    uint32_t headerBytes = 8 + 32 * static_cast<uint32_t>(entries.size());
    uint32_t sector = (headerBytes + 2047) / 2048;
    for (auto& en : entries)
    {
        en.sector = sector;
        sector += en.sectors;
        g_ExpectedPosn[en.name] = en.sector;
        g_ExpectedSize[en.name] = en.sectors;
    }

    std::string imgDir = g_FallbackDir.empty() ? g_VloaderDir : g_FallbackDir;
    g_ImgPath = Join(imgDir, "vloader.img");
    FILE* f = fopen(g_ImgPath.c_str(), "wb");
    if (!f)
    {
        VLog("Tidak bisa menulis %s (%s)", g_ImgPath.c_str(), strerror(errno));
        return 0;
    }
    fwrite("VER2", 1, 4, f);
    uint32_t count = static_cast<uint32_t>(entries.size());
    fwrite(&count, 4, 1, f);
    for (const auto& en : entries)
    {
        uint16_t size16 = static_cast<uint16_t>(en.sectors);
        fwrite(&en.sector, 4, 1, f);
        fwrite(&size16, 2, 1, f);
        fwrite(&size16, 2, 1, f);
        char nameBuf[24] = {0};
        strncpy(nameBuf, en.name.c_str(), sizeof(nameBuf) - 1);
        fwrite(nameBuf, 1, 24, f);
    }
    // 0.9.13 FIX env freeze (tersangka utama, bukti log 0.9.12):
    // laeroad01 selalu entri TERAKHIR IMG (rank environment
    // sesudah vehicle/skin/weapon) dan BuildImg lama hanya
    // menulis en.data.size() byte tanpa padding ke akhir sektor.
    // cdSize=47 sektor=96256 byte tapi file berakhir 711 byte
    // lebih awal (variant5: 95545 byte) -> baca CdStream melewati
    // EOF, status streaming macet 3 (reading), ConvertBufferToObject
    // tidak pernah terpanggil (bracket 0.9.11 tidak mencatat
    // Convert masuk), TexFind teksturnya tidak pernah jalan.
    // Semua transform DFF variant 0-7 freeze sama karena ukuran
    // file selalu kurang dari cdSize*2048 untuk entri terakhir.
    // Model lain aman karena entri sesudahnya mengisi padding-nya.
    // Fix: pad SETIAP entri dengan nol sampai sectors*2048.
    // 0.9.14 LOCK-IN (device-proven Nezuko 2026-12-15, report
    // Vloader_0_ltic.zip: img_pad_bytes=9218, Convert masuk/keluar
    // status=1, env tampil tanpa freeze): padding sektor ini
    // PERMANEN, jangan dihapus/diubah. Harness wajib sebelum
    // rilis apa pun: tools/verify_img_pad.py.
    g_ImgPadBytes = 0;
    static const char kZeros[2048] = {0};
    for (const auto& en : entries)
    {
        fseek(f, static_cast<long>(en.sector) * 2048L, SEEK_SET);
        fwrite(en.data.data(), 1, en.data.size(), f);
        size_t pad = static_cast<size_t>(en.sectors) * 2048 - en.data.size();
        if (pad > 0)
        {
            fwrite(kZeros, 1, pad, f);
            g_ImgPadBytes += static_cast<long long>(pad);
        }
    }
    long imgEnd = ftell(f);
    fclose(f);
    g_ImgFileBytes = imgEnd;
    // 0.9.14 regression guard: file IMG WAJIB berakhir persis di
    // akhir sektor terakhir (sector = sektor bebas berikutnya).
    if (imgEnd != static_cast<long>(sector) * 2048L)
        VLog("PERINGATAN IMG: ukuran file %ld != %ld (akhir sektor "
             "terakhir); padding sektor rusak, entri terakhir bisa "
             "freeze saat load!", imgEnd,
             static_cast<long>(sector) * 2048L);
    VLog("vloader.img dibuat: %s, %zu entri, %lld bytes (padding sektor %lld bytes)",
         g_ImgPath.c_str(), entries.size(), g_ImgFileBytes, g_ImgPadBytes);
    std::vector<std::string> entryLines;
    for (const auto& en : entries)
    {
        VLogV("  IMG entri %s sektor=%u ukuran=%u sektor", en.name.c_str(), en.sector, en.sectors);
        entryLines.push_back("entry=" + en.name + "," + std::to_string(en.sector) +
                             "," + std::to_string(en.sectors) + "," + en.category + "\n");
    }
    WriteImgManifest(g_ImgPath, inputHash, entryLines);
    return static_cast<int>(entries.size());
}

// 0.9.13 diag modelInfo/LOD/collision/TXD: dump mentah field
// CBaseModelInfo untuk environment/toys/weapon (bat pembanding
// atomic yang load aman vs laeroad01 building atomic).
// Interpretasi dari Ghidra Alyn arm64 ConvertBufferToObject:
// txd index = int16 di info+0x24, diteruskan ke
// CTxdStore::SetCurrentTxd; LoadAtomicFile: atomic ptr di
// atomicModelInfo+0x40, flags ushort +0x2c (SetAtomicModelInfoFlags,
// bit 0x80 = own col model), colModel ptr +0x30
// (DeleteCollisionModel/SetColModel, run-env913 2026-12-15).
// Offset arm32 TIDAK diasumsikan sama: dump u32 mentah saja,
// perbandingan bat vs laeroad01 di log yang menentukan field-nya.
// Semua baca via memcpy (alignment-safe, pelajaran 0.9.10).
static void LogModelInfoFields(const char* when, const std::string& name,
                               int id, void* info)
{
    if (!info) { VLog("  ModelInfoFields %s %s id=%d info=null", when, name.c_str(), id); return; }
    const uint8_t* base = static_cast<const uint8_t*>(info);
#if defined(__aarch64__)
    const int kDumpBytes = 0x50;
#else
    const int kDumpBytes = 0x34;
#endif
    char words[1024]; size_t used = 0;
    for (int off = 0; off < kDumpBytes; off += 4)
    {
        uint32_t w = 0; memcpy(&w, base + off, 4);
        int n = snprintf(words + used, sizeof(words) - used, " +%02X=%08X", off, w);
        if (n < 0 || used + static_cast<size_t>(n) >= sizeof(words)) break;
        used += static_cast<size_t>(n);
    }
    uintptr_t vtbl = 0; memcpy(&vtbl, base, sizeof(vtbl));
    long long vtblOff = (g_GtasaBase && vtbl >= g_GtasaBase)
        ? static_cast<long long>(vtbl - g_GtasaBase) : -1;
    int txdSlot = g_FindTxdSlot ? g_FindTxdSlot(name.c_str()) : -999;
#if defined(__aarch64__)
    int16_t txdIdx = 0; memcpy(&txdIdx, base + 0x24, 2);
    uint16_t atomicFlags = 0; memcpy(&atomicFlags, base + 0x2c, 2);
    void* atomicPtr = nullptr; memcpy(&atomicPtr, base + 0x40, sizeof(atomicPtr));
    VLog("  ModelInfoFields %s %s id=%d info=%p vtblOff=0x%llX txdIdx(+24)=%d "
         "atomicFlags(+2c)=0x%X atomicPtr(+40)=%p findTxdSlot=%d words:%s",
         when, name.c_str(), id, info, vtblOff, txdIdx, atomicFlags,
         atomicPtr, txdSlot, words);
#else
    VLog("  ModelInfoFields %s %s id=%d info=%p vtblOff=0x%llX findTxdSlot=%d words:%s",
         when, name.c_str(), id, info, vtblOff, txdSlot, words);
#endif
}

static void LogModelInfo(const char* when, const std::string& name)
{
    if (!g_GetModelInfo) return;
    int id = -1;
    void* info = g_GetModelInfo(name.c_str(), &id);
    VLog("Model %s (%s): info=%p id=%d", name.c_str(), when, info, id);
    if (info && id >= 0)
    {
        StreamingInfoLayout* si = InfoForModel(id);
        if (si)
            VLog("  StreamingInfo[%d] image=%u cdPosn=%u cdSize=%u status=%u flags=0x%X",
                 id, si->m_image, si->m_cdPosn, si->m_cdSize, si->m_status, si->m_flags);
        // 0.9.13: field modelInfo env/toys + weapon (bat pembanding)
        auto catIt = g_LastSkins.find(name);
        if (catIt != g_LastSkins.end() &&
            (catIt->second.category == "environment" ||
             catIt->second.category == "toys" ||
             catIt->second.category == "weapon"))
            LogModelInfoFields(when, name, id, info);
    }
}

// Cek satu entri IMG sudah menimpa StreamingInfo target atau belum.
static bool EntryRedirected(const std::string& fileName, int* outId, StreamingInfoLayout** outSi)
{
    std::string base = fileName.substr(0, fileName.size() - 4);
    bool isTxd = fileName.size() > 4 && fileName.compare(fileName.size() - 4, 4, ".txd") == 0;
    int id = -1;
    if (isTxd)
    {
        int slot = g_FindTxdSlot ? g_FindTxdSlot(base.c_str()) : -1;
        if (slot >= 0) id = 20000 + slot;
        VLog("TXD %s slot=%d streamingId=%d", base.c_str(), slot, id);
    }
    else
    {
        void* info = g_GetModelInfo ? g_GetModelInfo(base.c_str(), &id) : nullptr;
        if (!info) id = -1;
    }
    StreamingInfoLayout* si = (id >= 0) ? InfoForModel(id) : nullptr;
    if (outId) *outId = id;
    if (outSi) *outSi = si;
    if (!si) return false;
    auto it = g_ExpectedPosn.find(fileName);
    return it != g_ExpectedPosn.end()
        && si->m_image == g_ImageIndex
        && si->m_cdPosn == it->second;
}

static int CountRedirected()
{
    int ok = 0;
    for (const auto& kv : g_ExpectedPosn)
        if (EntryRedirected(kv.first, nullptr, nullptr)) ok++;
    return ok;
}


// ---------------------------------------------------------------- tekstur
// Di mobile, TXD PC tidak dipakai game: tekstur dicari by-name lewat
// RwTexture find callback (texdb). Kita bungkus callback itu: nama tekstur
// skin kita dibuatkan RwTexture dari TXD (DXT1/DXT5 didecode ke RGBA),
// nama lain diteruskan ke callback asli game.
struct SkinTexture { int w = 0; int h = 0; std::vector<uint8_t> rgba; };
static std::map<std::string, SkinTexture, std::less<>> g_SkinTextures; // nama lower -> RGBA (less<> = lookup string_view tanpa alokasi, 0.9.38)
static std::map<std::string, void*, std::less<>>       g_RwTextureCache;
static bool g_TexturesLoaded = false;
static int g_TxdFilesLoaded = 0;      // 0.9.7: semua .txd termasuk txd_only
static int g_EnvPlaceholders = 0;     // 0.9.7: placeholder tekstur hilang env/toys
// Beta 1.0 UI2: nama tekstur kategori toys/environment. Bukti report
// James 2026-12-17 23:42 (Vloader-773f8f75): para_pack redirect dff_ok,
// parapakx +2 tekstur di cache, tapi TexFind 'neckgold_neckgold' TIDAK
// pernah diminta dan backpack/helm toys tampil putih. Jalur tekstur
// attached-object di James melewati TexFind (sama pola HUD/map yang
// terbukti lewat texdb/RwTextureRead). Nama toys/env dilayani juga di
// hook RwTextureRead + GetTexture sebelum texdb; kategori lain tidak
// berubah (prioritas stok generik vehicle/skin/weapon tetap).
static std::set<std::string, std::less<>> g_ToysEnvTexNames;
static std::atomic<int> g_ToysTexReadServed{0};
static std::atomic<int> g_ToysTexDbServed{0};
// Beta 1.0 UI3: nama tekstur DFF per model toys/env (urutan material)
// + counter patch material langsung sesudah RpGeometryStreamRead.
static std::map<std::string, std::vector<std::string>> g_ModelTexNames;
// UI10 audit reload semua baris: pemilik tekstur model (nama
// tekstur -> model DFF yang mereferensikannya, generik vehicle*/
// remap* dikecualikan). Tekstur hanya dilayani bila baris Model
// aktif DAN minimal satu pemiliknya aktif; dulu per-item model
// tidak menggerbang tekstur sama sekali.
static std::map<std::string, std::set<std::string>, std::less<>> g_TexOwners;
static std::atomic<int> g_ToysMatSeen{0};
static std::atomic<int> g_ToysMatNull{0};
static std::atomic<int> g_ToysMatPatched{0};
static std::atomic<int> g_ToysMatOffset{-1}; // UI4: offset matList terbukti di device
// 0.9.20 HUD loader (hal kecil): vloader/hud/ + subfolder
// crosshair/radar/font/icons/map. PNG per nama tekstur + file .txd
// apa pun (hud.txd/fonts.txd/fronten2.txd/icons4.txd/radar00.txd..)
// didecode ke cache TexFind yang sama, prioritas tertinggi.
// Nama terbukti dari hud.txd contoh VoN: fist, siteM16, siterocket,
// radardisc, radarRingPlane, radar_* (ikon), arrow, skipicon;
// icons4.txd: heart, salogo64, diskmetal32, blugrad32.
static int g_HudTxdFiles = 0;
static int g_HudTextures = 0;
// 0.9.21: map HUD terpisah, diisi SINKRON kecil di OnModLoad
// (hud.txd+icons4.txd+3 PNG contoh VoN <1MB) lalu read-only.
// Bukti 0.9.20 Nezuko: 74 nama HUD masuk cache prep latar, tapi
// callback baru terpasang 21:39:13 di CGame::Process pertama,
// sesudah CHud/CFont/CRadar Initialise memuat sprite-nya; tidak
// ada TexFind fist/siteM16/radardisc/radar_*/font sesudah itu.
// Map terpisah = TexFind awal hanya baca map ini (tidak balapan
// thread latar yang menulis g_SkinTextures model).
static std::map<std::string, SkinTexture, std::less<>> g_HudSkinTextures;
static std::atomic<bool> g_HudLoaded{false};
static bool g_HudEarlyHookInstalled = false;
static std::string g_HudCallbackAt = "belum";
static std::atomic<int> g_HudServed{0};
static std::atomic<int> g_HudReadServed{0};      // 0.9.22: lewat hook RwTextureRead
static std::atomic<int> g_HudRasterSwap{0};      // UI18: entri HUD ter-swap raster
static std::atomic<int> g_HudRasterSwapFail{0};  // UI18: stok/custom tidak ketemu
static std::atomic<int> g_AnimStockExtracted{0}; // UI18: IFP stok dari IMG game
static std::atomic<int> g_AnimStockLoaded{0};    // UI18: direct-load stok sukses
static std::atomic<int> g_HudStockCaptured{0};   // UI19: stok HUD tertangkap sebelum custom
static std::atomic<int> g_AnimReloadLoads{0};    // UI20: direct-load anim saat reload (1x)
static std::atomic<int> g_AnimTotalTimeFixed{0}; // UI20: hierarchy CalcTotalTime sesudah load
static bool g_HudReadHookInstalled = false;
static bool g_MapGetTexHookInstalled = false; // 0.9.25
static std::atomic<int> g_MapGetTexServed{0}; // 0.9.25: lewat GetTexture
static std::atomic<int> g_MapGetTexCalls{0}; // 0.9.26 diag
static std::atomic<int> g_MapReqCalls{0}; // 0.9.26 diag
static bool g_MapReqHookInstalled = false;
static std::atomic<int> g_MapTileServed{0}; // 0.9.27: tulis gRadarTextures
static std::atomic<int> g_MapStreamCalls{0}; // 0.9.27 diag
static bool g_MapStreamHookInstalled = false;
// 0.9.29: pause freeze + model putih. Bukti 0.9.28 Nezuko: map
// jalan (served=272 decoded=144 bytes=37MiB) tapi pause map/
// pengaturan freeze tidak responsif; decode tile sinkron di thread
// game (total 1124ms, maks 76ms/tile) di hook Request/Stream, dan
// g_TexFindMutex dipegang selama decode map + panggilan TexFind
// asli -> load tekstur model asli ikut stall/putih. Fix: mutex
// map terpisah, TexFind asli di luar mutex, decode tile HANYA di
// thread latar predecode (prioritas rendah), Request/Stream hanya
// menulis tile yang sudah ter-decode, sweep Stream di-throttle.
static std::mutex g_MapMutex;
static std::atomic<bool> g_MapPredecodeDone{false};
static std::atomic<int> g_MapPredecoded{0};
static std::atomic<bool> g_MapPredecodeEnabled{false}; // 0.9.32
static std::map<std::string, std::string> g_HudTextureNames; // nama -> sumber
// 0.9.23 perf: indeks HUD hash FNV-1a lowercase, tanpa alokasi string
// di hook RwTextureRead/TexFind (jalur panas, dipanggil tiap tekstur).
// Nama di-scan sinkron murah di OnModLoad (header TXD + nama PNG),
// decode RGBA di thread latar; hook nama HUD menunggu hud_ready,
// nama non-HUD langsung diteruskan tanpa menunggu/mutex/log.
struct HudEntry {
    std::string name;
    const SkinTexture* tex = nullptr; // HUD eager saja; map lazy = nullptr
    std::atomic<void*> rw{nullptr};
    std::atomic<bool> logged{false};
    // 0.9.24 lazy map: index nama -> path sumber (PNG menang atas TXD,
    // sama seperti eager). Tile TIDAK di-decode saat scan/startup.
    bool isMap = false;
    // UI18: swap raster langsung untuk sprite HUD yang sudah
    // memegang RwTexture (fist/siteM16/radar_*/radardisc/font).
    // ReInitialise terbukti tidak membaca ulang sprite (UI17
    // hud_read_served tetap 72 sesudah 10x reload), jadi gerbang
    // saja tidak mengubah tampilan. Raster custom/stok disimpan
    // sekali, lalu dipasang ke KEDUA objek RwTexture (kita +
    // texdb stok) supaya pemegang mana pun tampil benar.
    void* stockRw = nullptr;
    void* customRaster = nullptr;
    void* stockRaster = nullptr;
    bool stockCaptured = false; // UI19: stok ditangkap SEBELUM custom dibuat
    std::atomic<long long> lastCaptureTryMs{0}; // UI21 throttle retry capture
    std::string requestedName;  // UI20: case persis permintaan game (siteM16, radar_CJ)
    bool hudRasterInit = false;
    bool hudShowingCustom = true;
    bool srcIsTxd = false;
    std::string srcPath;
    std::atomic<bool> mapFailed{false}; // decode gagal: jangan retry tiap frame
};
// 0.9.24 lazy map: config di-cache saat ScanHudNames (sebelum hook
// jalan) supaya jalur panas tidak membaca map config.
static std::atomic<bool> g_MapLazy{true};
static std::atomic<int> g_MapMaxSize{256};
static std::atomic<long long> g_MapMaxBytes{64ll << 20}; // 0.9.28 budget raster map
static std::atomic<int> g_MapIndexed{0};
static std::atomic<int> g_MapServed{0};       // total serve lazy (RwRead+TexFind)
static std::atomic<int> g_MapDecoded{0};      // tile unik berhasil di-decode
static std::atomic<int> g_MapFailed{0};
static std::atomic<long long> g_MapDecodeMs{0};     // total decode+create
static std::atomic<long long> g_MapDecodeMaxMs{0};  // tile terlama
static std::atomic<long long> g_MapBytes{0};        // total RGBA raster ter-cache
// 0.9.38 perf/stabilitas (bukti ANR sekali 0.9.37, burst decode
// 144 tile <1 detik di thread game): budget decode tile per
// 100ms, tunggu HUD terbatas, cap tekstur bisa diturunkan user
// device lemah. Semua di-cache dari config sebelum hook jalan;
// nilai bawaan = perilaku terbukti kecuali anti-burst/anti-ANR.
static std::atomic<int> g_MapDecodePer100ms{4};
static std::atomic<int> g_MapDecodeDeferred{0};
static vloader_perf::WindowBudget g_MapDecodeBudget; // di bawah g_MapMutex
static std::atomic<int> g_HudWaitMs{250};
static std::atomic<int> g_TextureMaxSize{1024};
static std::atomic<bool> g_DiagTexLog{false}; // cache diag_hooks>=2, jalur panas TexFind
static std::atomic<long long> g_CpuTextureBytesFreed{0};
// TXD yang SELURUH isinya tile map (mis. radar00.txd per tile):
// file-nya tidak dibaca eager sama sekali, bukan cuma decode-nya
// yang dilewati (144 file x ~1MB tetap 180MB IO startup).
static std::set<std::string> g_HudTxdAllMap;
static std::unordered_map<uint64_t, HudEntry> g_HudIndex;
static std::atomic<bool> g_HudReady{false};
static std::atomic<long long> g_HudDecodeMs{0};
static std::atomic<int> g_HudFistServed{0};
static std::mutex g_HudReadyMutex;
static std::condition_variable g_HudReadyCv;
static uint64_t HudHash(const char* name, size_t* outLen = nullptr)
{
    uint64_t h = 1469598103934665603ull; size_t len = 0;
    for (const unsigned char* c = reinterpret_cast<const unsigned char*>(name); *c; c++, len++)
    { h ^= static_cast<uint64_t>(std::tolower(*c)); h *= 1099511628211ull; }
    if (outLen) *outLen = len;
    return h;
}
static void LowerThreadPriority()
{ setpriority(PRIO_PROCESS, static_cast<id_t>(gettid()), 10); }

typedef void* (*RwTextureFindFn)(const char* name);
typedef RwTextureFindFn (*RwTextureGetFindFn)();
typedef int   (*RwTextureSetFindFn)(RwTextureFindFn fn);
typedef void* (*RwRasterCreateFn)(int w, int h, int depth, int flags);
typedef uint8_t* (*RwRasterLockFn)(void* raster, uint8_t level, int mode);
typedef void* (*RwRasterUnlockFn)(void* raster);
typedef void* (*RwTextureCreateFn)(void* raster);
typedef void* (*RwTextureSetNameFn)(void* tex, const char* name);
typedef void* (*RwTextureSetFilterFn)(void* tex, int mode);
typedef void* (*RwTextureAddRefFn)(void* tex);
typedef void* (*RwTextureReadFn)(const char* name, const char* mask);
typedef void* (*TexDbGetTextureFn)(const char* name); // 0.9.25
typedef void* (*RwTexDictGetCurrentFn)(); // UI23
typedef void* (*RwTexDictFindNamedFn)(void* dict, const char* name); // UI23

// Beta 1.0 UI6: SEMUA find callback asli unik disimpan berantai.
// Guard lama hanya simpan terakhir: callback libsamp (18:59:56 di
// log UI5 James) dibuang saat libGTASA memasang miliknya
// (18:59:59), tekstur stok SA-MP tertentu NULL -> toys putih.
static vloader_texfind::Chain g_TexFindChain;
static std::mutex g_TexFindChainMutex;
static std::atomic<int> g_TexFindChainServed{0}; // dilayani callback lama
static std::atomic<int> g_TexFindFallbackServed{0}; // UI7: lowercase/texdb
static void* HookedTexFind(const char* name); // fwd utk AddTexFindOrig
static bool AddTexFindOrig(RwTextureFindFn fn)
{
    std::lock_guard<std::mutex> lk(g_TexFindChainMutex);
    return g_TexFindChain.Add(fn, &HookedTexFind);
}
static RwTextureGetFindFn g_RwTexGetFind = nullptr;
static RwTextureSetFindFn g_RwTexSetFind = nullptr;
static RwRasterCreateFn   g_RwRasterCreate = nullptr;
static RwRasterLockFn     g_RwRasterLock = nullptr;
static RwRasterUnlockFn   g_RwRasterUnlock = nullptr;
static RwTextureCreateFn  g_RwTextureCreate = nullptr;
static RwTextureSetNameFn g_RwTextureSetName = nullptr;
static RwTextureSetFilterFn g_RwTextureSetFilter = nullptr;
static RwTextureAddRefFn  g_RwTextureAddRef = nullptr;
static RwTextureReadFn    g_OrigRwTextureRead = nullptr;
static std::atomic<bool> g_HudStockCaptureBypass{false}; // UI19: orig read harus stok, bukan cache kita
static RwTextureSetFindFn g_OrigRwTexSetFind = nullptr; // setter asli (trampoline hook)
static TexDbGetTextureFn  g_OrigTexDbGetTexture = nullptr; // 0.9.25 trampoline
static RwTexDictGetCurrentFn g_RwTexDictGetCurrent = nullptr; // UI23
static RwTexDictFindNamedFn  g_RwTexDictFindNamed = nullptr; // UI23
static std::atomic<bool> g_RwTexDictResolved{false}; // UI23
typedef void (*RadarSectionFn)(int x, int y);
static RadarSectionFn g_OrigRequestMapSection = nullptr;
static RadarSectionFn g_OrigRemoveMapSection = nullptr;
static RadarSectionFn g_OrigStreamRadarSections = nullptr;
// 0.9.27: gRadarTextures = RwTexture* [144] (simbol diekspor,
// Alyn arm64 0xc21090 size 0x480; Request/Remove/Stream semua
// mengakses array ini, idx=y*12+x, refCount di +0x64 arm64).
static void** g_RadarTextures = nullptr;
static HudEntry* g_MapTileEntries[144] = {};
static std::atomic<bool> g_MapTileEntriesReady{false};

static uint32_t Rd32(const std::string& d, size_t off)
{
    uint32_t v = 0; if (off + 4 <= d.size()) memcpy(&v, d.data() + off, 4); return v;
}
static uint16_t Rd16(const std::string& d, size_t off)
{
    uint16_t v = 0; if (off + 2 <= d.size()) memcpy(&v, d.data() + off, 2); return v;
}

// Decode blok DXT1/DXT5 level-0 ke RGBA8888.
static bool DecodeDxt(const uint8_t* src, size_t srcSize, int w, int h,
                      int alphaMode, std::vector<uint8_t>& out)
{
    int blocksX = (w + 3) / 4, blocksY = (h + 3) / 4;
    size_t blockSize = alphaMode ? 16 : 8;
    if (srcSize < static_cast<size_t>(blocksX * blocksY) * blockSize) return false;
    out.assign(static_cast<size_t>(w) * h * 4, 255);
    auto rgb565 = [](uint16_t c, uint8_t* rgba) {
        rgba[0] = static_cast<uint8_t>(((c >> 11) & 31) * 255 / 31);
        rgba[1] = static_cast<uint8_t>(((c >> 5) & 63) * 255 / 63);
        rgba[2] = static_cast<uint8_t>((c & 31) * 255 / 31);
        rgba[3] = 255;
    };
    for (int by = 0; by < blocksY; by++)
    for (int bx = 0; bx < blocksX; bx++)
    {
        const uint8_t* blk = src + (by * blocksX + bx) * blockSize;
        uint8_t alpha[16]; memset(alpha, 255, sizeof(alpha));
        const uint8_t* colorBlk = blk;
        if (alphaMode == 2) // DXT3: alpha 4-bit eksplisit
        {
            for (int i = 0; i < 16; i++)
            {
                uint8_t byte = blk[i / 2];
                int nib = (i % 2) ? (byte >> 4) : (byte & 15);
                alpha[i] = static_cast<uint8_t>(nib * 17);
            }
            colorBlk = blk + 8;
        }
        else if (alphaMode == 1)
        {
            int a0 = blk[0], a1 = blk[1];
            uint64_t bits = 0; memcpy(&bits, blk + 2, 6);
            uint8_t table[8];
            table[0] = static_cast<uint8_t>(a0); table[1] = static_cast<uint8_t>(a1);
            if (a0 > a1)
                for (int i = 0; i < 6; i++) table[2 + i] = static_cast<uint8_t>(((6 - i) * a0 + (1 + i) * a1) / 7);
            else
            {
                for (int i = 0; i < 4; i++) table[2 + i] = static_cast<uint8_t>(((4 - i) * a0 + (1 + i) * a1) / 5);
                table[6] = 0; table[7] = 255;
            }
            for (int i = 0; i < 16; i++) alpha[i] = table[(bits >> (3 * i)) & 7];
            colorBlk = blk + 8;
        }
        uint16_t c0, c1; memcpy(&c0, colorBlk, 2); memcpy(&c1, colorBlk + 2, 2);
        uint32_t idx; memcpy(&idx, colorBlk + 4, 4);
        uint8_t col[4][4]; rgb565(c0, col[0]); rgb565(c1, col[1]);
        if (c0 > c1 || alphaMode)
        {
            for (int i = 0; i < 3; i++)
            {
                col[2][i] = static_cast<uint8_t>((2 * col[0][i] + col[1][i]) / 3);
                col[3][i] = static_cast<uint8_t>((col[0][i] + 2 * col[1][i]) / 3);
            }
            col[2][3] = col[3][3] = 255;
        }
        else
        {
            for (int i = 0; i < 3; i++)
                col[2][i] = static_cast<uint8_t>((col[0][i] + col[1][i]) / 2);
            col[2][3] = 255;
            col[3][0] = col[3][1] = col[3][2] = col[3][3] = 0;
        }
        for (int i = 0; i < 16; i++)
        {
            int x = bx * 4 + (i % 4), y = by * 4 + (i / 4);
            if (x >= w || y >= h) continue;
            uint8_t* px = &out[(static_cast<size_t>(y) * w + x) * 4];
            const uint8_t* c = col[(idx >> (2 * i)) & 3];
            px[0] = c[0]; px[1] = c[1]; px[2] = c[2];
            px[3] = alphaMode ? alpha[i] : c[3];
        }
    }
    return true;
}


// Decode tekstur TXD uncompressed (8888/888/565/4444/1555) ke RGBA.
static bool DecodeRaw(const uint8_t* src, size_t srcSize, int w, int h,
                      uint32_t rasterFormat, std::vector<uint8_t>& out)
{
    uint32_t fmt = rasterFormat & 0x0F00;
    // 0.9.28: bpp dari format+kedalaman dataSize: 888 bisa 3/4 byte,
    // LUM8 1 byte. Format tak dikenal ditolak, bukan ditebak 2 byte
    // (tebakan lama = stripe garbled di tile map non-DXT).
    int bpp = (fmt == 0x0500) ? 4
            : (fmt == 0x0600) ? (srcSize >= static_cast<size_t>(w) * h * 4 ? 4 : 3)
            : (fmt == 0x0400) ? 1
            : (fmt == 0x0100 || fmt == 0x0200 || fmt == 0x0300 ||
               fmt == 0x0A00) ? 2 : 0;
    if (!bpp) return false;
    if (srcSize < static_cast<size_t>(w) * h * bpp) return false;
    out.assign(static_cast<size_t>(w) * h * 4, 255);
    for (int i = 0; i < w * h; i++)
    {
        const uint8_t* px = src + static_cast<size_t>(i) * bpp;
        uint8_t* dst = &out[static_cast<size_t>(i) * 4];
        if (fmt == 0x0500)      { dst[0]=px[2]; dst[1]=px[1]; dst[2]=px[0]; dst[3]=px[3]; }
        else if (fmt == 0x0600) { dst[0]=px[2]; dst[1]=px[1]; dst[2]=px[0]; dst[3]=255; }
        else if (fmt == 0x0400) { dst[0]=dst[1]=dst[2]=px[0]; dst[3]=255; }
        else
        {
            uint16_t c; memcpy(&c, px, 2);
            if (fmt == 0x0200)      // 565
            {
                dst[0]=static_cast<uint8_t>(((c>>11)&31)*255/31);
                dst[1]=static_cast<uint8_t>(((c>>5)&63)*255/63);
                dst[2]=static_cast<uint8_t>((c&31)*255/31); dst[3]=255;
            }
            else if (fmt == 0x0300) // 4444
            {
                dst[0]=static_cast<uint8_t>(((c>>8)&15)*17);
                dst[1]=static_cast<uint8_t>(((c>>4)&15)*17);
                dst[2]=static_cast<uint8_t>((c&15)*17);
                dst[3]=static_cast<uint8_t>(((c>>12)&15)*17);
            }
            else if (fmt == 0x0A00) // 555
            {
                dst[0]=static_cast<uint8_t>(((c>>10)&31)*255/31);
                dst[1]=static_cast<uint8_t>(((c>>5)&31)*255/31);
                dst[2]=static_cast<uint8_t>((c&31)*255/31); dst[3]=255;
            }
            else                    // 1555
            {
                dst[0]=static_cast<uint8_t>(((c>>10)&31)*255/31);
                dst[1]=static_cast<uint8_t>(((c>>5)&31)*255/31);
                dst[2]=static_cast<uint8_t>((c&31)*255/31);
                dst[3]=(c & 0x8000) ? 255 : 0;
            }
        }
    }
    return true;
}


// 0.9.28: decode TXD palette (PAL8/PAL4). Layout sesudah header:
// palette RGBA, rasterSize, index 1 byte/px (atau nibble 4-bit
// terpaket bila dataSize setengah pixel count). Warna palette
// urutan RGBA (bukan BGRA seperti raw 8888).
static bool DecodePalette(const uint8_t* src, size_t srcSize, int w, int h,
                          int paletteBytes, std::vector<uint8_t>& out)
{
    size_t px = static_cast<size_t>(w) * h;
    if (paletteBytes <= 0 || srcSize < static_cast<size_t>(paletteBytes) + 4)
        return false;
    const uint8_t* pal = src;
    const uint8_t* idx = src + paletteBytes + 4;
    size_t idxAvail = srcSize - paletteBytes - 4;
    int colors = paletteBytes / 4;
    bool packed = idxAvail < px;
    if (packed && idxAvail < (px + 1) / 2) return false;
    out.assign(px * 4, 255);
    for (size_t i = 0; i < px; i++)
    {
        int id = packed ? ((i % 2) ? (idx[i / 2] >> 4) : (idx[i / 2] & 15))
                        : idx[i];
        if (id >= colors) id = colors - 1;
        memcpy(&out[i * 4], pal + id * 4, 4);
    }
    return true;
}

// 0.9.4: cap 1024 + power-of-two bersama TXD/PNG (perilaku sama
// persis dengan cap TXD sejak 0.7.2: nearest-sample downscale).
static void CapSkinTexture(SkinTexture& tex, const std::string& label,
                           int maxSize = 0) // 0 = g_TextureMaxSize (bawaan 1024 terbukti)
{
    if (tex.w <= 0 || tex.h <= 0 ||
        tex.rgba.size() < static_cast<size_t>(tex.w) * tex.h * 4) return;
    if (maxSize <= 0) maxSize = g_TextureMaxSize.load();
    int tw = vloader_lazy::CappedDim(tex.w, maxSize);
    int th = vloader_lazy::CappedDim(tex.h, maxSize);
    if (tw == tex.w && th == tex.h) return;
    std::vector<uint8_t> small(static_cast<size_t>(tw) * th * 4, 255);
    for (int y = 0; y < th; y++)
    for (int x = 0; x < tw; x++)
    {
        int sx = (x * tex.w) / tw, sy = (y * tex.h) / th;
        memcpy(&small[(static_cast<size_t>(y) * tw + x) * 4],
               &tex.rgba[(static_cast<size_t>(sy) * tex.w + sx) * 4], 4);
    }
    VLog("%s diperkecil %dx%d -> %dx%d", label.c_str(), tex.w, tex.h, tw, th);
    tex.w = tw; tex.h = th; tex.rgba = std::move(small);
}

static std::map<std::string, std::string> g_MissingTextures; // model -> daftar nama
// UI9: tekstur ada di TXD tapi gagal decode (format tak dikenal
// mis. ETC/PVR/ATC mobile, atau data rusak). Dulu hanya log
// verbose; nama tetap dihitung "ada" jadi tidak masuk laporan
// tekstur hilang dan putihnya tanpa penjelasan di status.
static std::map<std::string, std::string> g_TexDecodeFailed;
static void ParseTxdTextures(const std::string& skinName, const std::string& txd,
                             std::map<std::string, bool>* outNames = nullptr,
                             bool forceOverwrite = false,
                             std::map<std::string, SkinTexture, std::less<>>* target = nullptr,
                             bool skipLazyMap = false,
                             bool sourceIsMapDir = false)
{
    size_t off = 0;
    while (off + 12 <= txd.size())
    {
        uint32_t type = Rd32(txd, off), size = Rd32(txd, off + 4);
        if (type == 0x16) { off += 12; continue; } // dictionary: masuk
        if (type == 0x15 && size >= 12 + 92)       // texture native
        {
            size_t st = off + 24; // lewati header chunk + header struct
            std::string name(txd.data() + st + 8, 32);
            name = name.c_str();
            uint32_t d3d = Rd32(txd, st + 76);
            int w = Rd16(txd, st + 80), h = Rd16(txd, st + 82);
            uint32_t rasterFormat = Rd32(txd, st + 72);
            int palBytesHdr = vloader_lazy::TxdPaletteBytes(rasterFormat);
            uint32_t dataSize = Rd32(txd, st + 88 + palBytesHdr);
            // 0.9.3: DXT2 (0x32) = layout DXT3, DXT4 (0x34) = layout DXT5
            // (premultiplied). Sebelumnya decode=0: taxi grille/badge/
            // vehiclelights_on/brake + ikon weapon putih polos.
            int alphaMode = (d3d == 0x35545844 || d3d == 0x34545844) ? 1
                          : (d3d == 0x33545844 || d3d == 0x32545844) ? 2 : 0;
            bool isDxt = (d3d == 0x31545844) || alphaMode != 0;
            SkinTexture tex; tex.w = w; tex.h = h;
            const uint8_t* dataPtr =
                reinterpret_cast<const uint8_t*>(txd.data()) + st + 92;
            // 0.9.24: tile map TIDAK di-decode eager (lihat lazy_map.h);
            // di-decode satu-satu saat RwTextureRead memintanya.
            bool skipLazy = skipLazyMap &&
                (sourceIsMapDir || vloader_lazy::IsMapTextureName(name.c_str()));
            if (skipLazy)
                VLogV("TXD %s tekstur map '%s' dilewati eager (lazy)", skinName.c_str(), name.c_str());
            int palBytes = palBytesHdr;
            // Palette: dataPtr menunjuk palette, rasterSize sesudahnya.
            // Non-palette: dataPtr menunjuk data (dataSize di +88).
            bool inBounds = st + 88 + palBytes + 4 +
                static_cast<size_t>(dataSize) <= txd.size();
            bool ok = !skipLazy && inBounds && w > 0 && h > 0 && (palBytes > 0
                      ? DecodePalette(dataPtr - 4, dataSize + palBytes + 4,
                                      w, h, palBytes, tex.rgba)
                      : isDxt
                      ? DecodeDxt(dataPtr, dataSize, w, h, alphaMode, tex.rgba)
                      : DecodeRaw(dataPtr, dataSize, w, h, rasterFormat, tex.rgba));
            VLogV("TXD %s tekstur '%s' %dx%d d3d=0x%X decode=%d",
                 skinName.c_str(), name.c_str(), w, h, d3d, ok ? 1 : 0);
            if (outNames) (*outNames)[ToLower(name)] = true;
            if (!skipLazy && !ok && !name.empty())
            {
                char fmtBuf[128];
                snprintf(fmtBuf, sizeof(fmtBuf),
                         "%s %dx%d d3d=0x%X raster=0x%X decode gagal "
                         "(format belum didukung/data rusak; tekstur stok "
                         "dipakai bila ada)",
                         skinName.c_str(), w, h, d3d, rasterFormat);
                if (g_TexDecodeFailed.emplace(ToLower(name), fmtBuf).second)
                    VLog("TXD %s tekstur '%s' GAGAL decode %dx%d d3d=0x%X "
                         "raster=0x%X (UI9, lihat status "
                         "[texture_decode_failed])",
                         skinName.c_str(), name.c_str(), w, h, d3d,
                         rasterFormat);
            }
            if (ok) g_TexDecodeFailed.erase(ToLower(name));
            if (ok)
            {
                // Batasi 1024 + power-of-two: TXD PC sering berisi tekstur
                // raksasa/NPOT (benson: 3264x3264, 2048, 1600, 1280, 1000,
                // 600). Di-decode semua ke RGBA bisa >100MB RAM dan raster
                // NPOT/raksasa rawan gagal/crash di GPU mobile.
                CapSkinTexture(tex, skinName + " tekstur '" + name + "'");
                std::string key = ToLower(name);
                std::map<std::string, SkinTexture, std::less<>>& dst =
                    target ? *target : g_SkinTextures;
                if (dst.count(key) && !forceOverwrite)
                    VLog("Peringatan: nama tekstur '%s' dipakai lebih dari satu skin, versi pertama dipertahankan", name.c_str());
                else
                {
                    if (forceOverwrite) g_HudTextureNames[key] = skinName;
                    dst[key] = std::move(tex);
                }
            }
        }
        if (size == 0) break;
        off += 12 + size;
    }
}


// ---------------------------------------------------------------- PNG loader (0.9.4)
// Layout utama (permintaan VoN): folder per-model,
// vloader/<kategori>/<nama-model>/<nama-tekstur>.png, contoh
// vehicle/benson/body_bak.png. Layout flat vloader/textures/
// <nama-tekstur>.png juga didukung dan menang bila nama sama. PNG didecode ke RGBA dan disajikan
// lewat callback TexFind yang sama seperti tekstur TXD, dengan
// prioritas di atas TXD untuk nama yang sama. Ini juga cara user
// melengkapi tekstur yang hilang dari TXD (mis. body_bak.png untuk
// benson) tanpa mengedit TXD. Decoder: chunk IHDR/PLTE/tRNS/IDAT,
// inflate zlib bawaan Android, unfilter PNG, color type
// gray/gray+alpha/palette/RGB/RGBA, bit depth 8/16, non-interlace.
// Interlace Adam7 dilaporkan gagal decode, tidak ditebak.
static std::map<std::string, std::string> g_PngFiles;    // nama lower -> path
static std::map<std::string, std::string> g_PngTextures; // nama lower -> "WxH"
static std::map<std::string, int> g_PngModelCounts;      // model lower -> jumlah PNG di foldernya

// 0.9.5: rekursi sampai kedalaman 3 supaya layout pack juga
// terbaca: <kategori>/<model>/<tekstur>.png dan
// <kategori>/<pack>/<model>/<tekstur>.png, untuk skin, vehicle,
// weapon, dan object. parentName = folder langsung di atas file
// (nama model pada layout per-model).
static void ScanPngDir(const std::string& dirPath, int depth,
                       const std::string& parentName, bool countModel,
                       std::map<std::string, std::string>& out)
{
    DIR* dir = opendir(dirPath.c_str());
    if (!dir) return;
    struct dirent* entry = nullptr;
    while ((entry = readdir(dir)) != nullptr)
    {
        std::string name = entry->d_name;
        if (name == "." || name == "..") continue;
        std::string full = Join(dirPath, name);
        if (depth > 0 && IsDir(full))
        { ScanPngDir(full, depth - 1, name, countModel, out); continue; }
        if (!IsFile(full)) continue;
        std::string lower = ToLower(name);
        if (lower.size() < 5 || lower.substr(lower.size() - 4) != ".png") continue;
        out[lower.substr(0, lower.size() - 4)] = full;
        if (countModel && !parentName.empty())
            g_PngModelCounts[ToLower(parentName)]++;
    }
    closedir(dir);
}

static std::map<std::string, std::string> ScanPngFiles()
{
    std::map<std::string, std::string> out;
    g_PngModelCounts.clear();
    for (const char* cat : {"skin", "skins", "vehicle", "weapon", "object", "environment", "toys"})
        ScanPngDir(Join(g_VloaderDir, cat), 3, "", true, out);
    // textures/ terakhir: menang atas folder kategori untuk nama sama.
    ScanPngDir(Join(g_VloaderDir, "textures"), 3, "", false, out);
    return out;
}

static bool DecodePng(const std::string& name, const std::string& d, SkinTexture& tex)
{
    static const uint8_t sig[8] = {137, 80, 78, 71, 13, 10, 26, 10};
    if (d.size() < 8 || memcmp(d.data(), sig, 8) != 0)
    { VLog("PNG '%s' gagal: signature bukan PNG", name.c_str()); return false; }
    auto be32 = [&](size_t off) -> uint32_t {
        const uint8_t* b = reinterpret_cast<const uint8_t*>(d.data()) + off;
        return (uint32_t(b[0]) << 24) | (uint32_t(b[1]) << 16) |
               (uint32_t(b[2]) << 8) | uint32_t(b[3]);
    };
    int w = 0, h = 0, bitDepth = 0, colorType = -1, interlace = 0;
    std::vector<uint8_t> palette, trns, idat;
    size_t off = 8;
    while (off + 12 <= d.size())
    {
        uint32_t len = be32(off);
        if (off + 12 + len > d.size()) break;
        std::string type = d.substr(off + 4, 4);
        const uint8_t* data = reinterpret_cast<const uint8_t*>(d.data()) + off + 8;
        if (type == "IHDR" && len >= 13)
        {
            w = static_cast<int>(be32(off + 8)); h = static_cast<int>(be32(off + 12));
            bitDepth = data[8]; colorType = data[9]; interlace = data[12];
        }
        else if (type == "PLTE") palette.assign(data, data + len);
        else if (type == "tRNS") trns.assign(data, data + len);
        else if (type == "IDAT") idat.insert(idat.end(), data, data + len);
        else if (type == "IEND") break;
        off += 12 + len;
    }
    int channels = (colorType == 0) ? 1 : (colorType == 2) ? 3
                 : (colorType == 3) ? 1 : (colorType == 4) ? 2
                 : (colorType == 6) ? 4 : 0;
    if (w <= 0 || h <= 0 || w > 8192 || h > 8192 || !channels ||
        (bitDepth != 8 && bitDepth != 16) || idat.empty())
    {
        VLog("PNG '%s' gagal: %dx%d colorType=%d bitDepth=%d idat=%zu",
             name.c_str(), w, h, colorType, bitDepth, idat.size());
        return false;
    }
    if (interlace != 0)
    { VLog("PNG '%s' gagal: interlace Adam7 belum didukung, simpan ulang non-interlace", name.c_str()); return false; }
    size_t rowBytes = (static_cast<size_t>(w) * channels * bitDepth + 7) / 8;
    std::vector<uint8_t> raw(static_cast<size_t>(h) * (1 + rowBytes));
    z_stream zs{}; zs.next_in = idat.data();
    zs.avail_in = static_cast<uInt>(idat.size());
    zs.next_out = raw.data(); zs.avail_out = static_cast<uInt>(raw.size());
    if (inflateInit(&zs) != Z_OK) return false;
    int zr = inflate(&zs, Z_FINISH);
    inflateEnd(&zs);
    if ((zr != Z_OK && zr != Z_STREAM_END) || zs.total_out != raw.size())
    { VLog("PNG '%s' gagal inflate zr=%d out=%lu/%zu", name.c_str(), zr,
           zs.total_out, raw.size()); return false; }
    int bpp = std::max(1, channels * bitDepth / 8);
    std::vector<uint8_t> img(static_cast<size_t>(h) * rowBytes);
    for (int y = 0; y < h; y++)
    {
        const uint8_t* src = &raw[static_cast<size_t>(y) * (1 + rowBytes) + 1];
        uint8_t* dst = &img[static_cast<size_t>(y) * rowBytes];
        const uint8_t* prev = y ? &img[static_cast<size_t>(y - 1) * rowBytes] : nullptr;
        int filter = raw[static_cast<size_t>(y) * (1 + rowBytes)];
        for (size_t i = 0; i < rowBytes; i++)
        {
            int a = (i >= static_cast<size_t>(bpp)) ? dst[i - bpp] : 0;
            int b = prev ? prev[i] : 0;
            int c = (prev && i >= static_cast<size_t>(bpp)) ? prev[i - bpp] : 0;
            int pred = 0;
            if (filter == 1) pred = a;
            else if (filter == 2) pred = b;
            else if (filter == 3) pred = (a + b) / 2;
            else if (filter == 4)
            {
                int p = a + b - c;
                int pa = abs(p - a), pb = abs(p - b), pc = abs(p - c);
                pred = (pa <= pb && pa <= pc) ? a : (pb <= pc) ? b : c;
            }
            else if (filter != 0)
            { VLog("PNG '%s' gagal: filter %d tidak dikenal", name.c_str(), filter); return false; }
            dst[i] = static_cast<uint8_t>(src[i] + pred);
        }
    }
    tex.w = w; tex.h = h;
    tex.rgba.assign(static_cast<size_t>(w) * h * 4, 255);
    int step = channels * bitDepth / 8;
    for (int i = 0; i < w * h; i++)
    {
        const uint8_t* px = &img[static_cast<size_t>(i) * step];
        uint8_t* dst = &tex.rgba[static_cast<size_t>(i) * 4];
        auto v8 = [&](int ch) -> uint8_t {
            return bitDepth == 16 ? px[ch * 2] : px[ch];
        };
        if (colorType == 0) { dst[0] = dst[1] = dst[2] = v8(0); }
        else if (colorType == 4) { dst[0] = dst[1] = dst[2] = v8(0); dst[3] = v8(1); }
        else if (colorType == 2) { dst[0] = v8(0); dst[1] = v8(1); dst[2] = v8(2); }
        else if (colorType == 6) { dst[0] = v8(0); dst[1] = v8(1); dst[2] = v8(2); dst[3] = v8(3); }
        else // palette
        {
            size_t idx = px[0];
            if (idx * 3 + 2 < palette.size())
            { dst[0] = palette[idx * 3]; dst[1] = palette[idx * 3 + 1]; dst[2] = palette[idx * 3 + 2]; }
            if (idx < trns.size()) dst[3] = trns[idx];
        }
    }
    return true;
}

// ---------------------------------------------------------------- data loader (0.9.4)
// timecyc.dat / handling.cfg / vehicles.ide / weapon.dat di
// vloader/data/ di-parse + divalidasi + dilaporkan. Penerapan ke
// game SENGAJA digerbang mati (data_apply bawaan 0, dan walau =1
// belum diterapkan): simbol CTimeCycle::Initialise dan
// cHandlingDataMgr::LoadHandlingData/HandlingFilename terverifikasi
// export di libGTASA Alyn arm64, tapi BELUM terverifikasi di Nezuko
// 32-bit dan semantik panggil-ulang/reload file-nya belum terbukti
// aman. Menebak offset/alamat di sini = risiko crash yang tidak
// perlu. Probe simbol di bawah mencatat keberadaannya di log device
// supaya iterasi berikut punya bukti, bukan tebakan.
static std::map<std::string, std::string> g_DataReport; // kunci -> ringkasan
static bool g_SymTimeCycleInit = false;
static bool g_SymHandlingLoad = false;
static bool g_SymHandlingFilename = false;
static std::atomic<int> g_TimecycValid{0}, g_TimecycApplied{0}, g_TimecycRows{0};
static std::atomic<int> g_ColorcycleValid{0}, g_ColorcycleApplied{0}, g_ColorcycleRows{0};
// 0.9.36: bukti 0.9.35 Nezuko timecyc_applied=1 tapi visual stok.
// Game membuka literal DATA\TIMECYC.DAT (riset Ghidra); salinan
// lowercase files/data/timecyc.dat mungkin kalah case/OBB, dan/atau
// Initialise sudah membaca stok sebelum salinan terlihat. Fix dua
// jalur aman: salinan uppercase persis literal game + reload
// CTimeCycle::Initialise(false) SEKALI di thread game (bool tidak
// dipakai, array statis ditimpa, preseden editor PC). Tanpa hook baru.
typedef void (*TimeCycleInitFn)(bool);
static TimeCycleInitFn g_TimeCycleInitFn = nullptr;
static std::atomic<int> g_TimecycReloadWant{0}, g_TimecycReloaded{0};
static std::atomic<int> g_TimecycUpperApplied{0};
// 0.9.37: bukti 0.9.36 Nezuko upper_applied=1 + reloaded=1 tapi
// visual stok (file golden 49 kolom, bukan Senja) -> salinan
// loose files/data tidak terlihat game sama sekali. Langkah
// berikutnya yang sudah direncanakan riset: hook
// CFileMgr::OpenFile, belokkan HANYA TIMECYC.DAT (sesudah
// SetDir DATA) / DATA\TIMECYC.DAT dan data/colorcycle.dat ke
// salinan monetloader tervalidasi. Path lain diteruskan persis,
// mode tulis tidak dibelokkan, gagal redirect = fallback stok,
// guard rekursi per-thread. Hook hanya dipasang bila gerbang
// data_apply_timecyc=1 + timecyc_redirect=1 + ada file valid.
typedef uintptr_t (*FileMgrOpenFn)(const char*, const char*);
static FileMgrOpenFn g_OrigFileMgrOpen = nullptr;
static bool g_TimecycRedirectHookInstalled = false;
static std::string g_TimecycRedirectPath;    // absolut monetloader, kosong = tidak valid/mati
static std::string g_ColorcycleRedirectPath;
static std::atomic<int> g_TimecycRedirectCalls{0}, g_TimecycRedirectServed{0};
static std::atomic<int> g_ColorcycleRedirectCalls{0}, g_ColorcycleRedirectServed{0};
static std::atomic<int> g_TimecycRedirectFallback{0};
// 0.9.39 Anim IFP loader. Bukti disassembly libGTASA arm64:
// CAnimManager::LoadAnimFiles membuka literal ANIM\PED.IFP via
// RwStreamOpen(type=2, access=1, filename) lalu LoadAnimFile
// (RwStream*,true,null); LoadAnimFile(const char*) bentuk sama
// untuk path lain. Simbol LoadAnimFile/LoadAnimFiles/
// RegisterAnimBlock terverifikasi export. Block non-ped di
// streaming IMG tidak membuka file longgar, jadi jalur kita:
// (1) salin tervalidasi ke <dataPath>/anim + ANIM (loose),
// (2) redirect CFileMgr::OpenFile sempit anim/*.ifp,
// (3) hook RwStreamOpen sempit type2/access1 anim/*.ifp.
// ped.ifp = block inti semua ped, risiko jauh lebih tinggi:
// gerbang terpisah allow_anim_ped bawaan 0.
struct AnimFileInfo {
    std::string path;      // absolut monetloader
    std::string block;
    int animations = 0;
    std::string names; // daftar animasi (partial IFP terlihat)
    long long bytes = 0;
    bool applied = false;
    std::string stockPath; // UI18: IFP stok hasil ekstrak IMG game (cache)
    bool stockSearched = false;
};
static std::map<std::string, AnimFileInfo> g_AnimFiles; // basename lower
static std::atomic<int> g_AnimScanned{0}, g_AnimValid{0}, g_AnimApplied{0};
static std::atomic<int> g_AnimPedSkipped{0};
static std::atomic<int> g_AnimMergedBlocks{0}, g_AnimStackedFiles{0};
static std::atomic<int> g_AnimRedirectCalls{0}, g_AnimRedirectServed{0};
static std::atomic<int> g_AnimRedirectFallback{0};
static std::atomic<int> g_AnimStreamCalls{0}, g_AnimStreamServed{0};
static bool g_AnimStreamHookInstalled = false;
static bool g_SymAnimLoadFiles = false, g_SymAnimLoadFile = false;
// 0.9.40: bukti James 0.9.39 anim_applied=1 (salinan loose
// dataPath/anim+ANIM) tapi visual stok, redirect/stream
// served=0; Nezuko visual berubah juga dengan served=0, jadi
// jalur yang bekerja di Nezuko = loose copy, dan VFS James
// tidak melihatnya. Fix client-agnostic: panggil langsung
// CAnimManager::LoadAnimFile(const char*) SEKALI per file
// non-ped tervalidasi di thread game sesudah streaming init
// + anim_direct_delay_sec. Path "anim/<nama>" sengaja bentuk
// yang dikenali hook RwStreamOpen kita sendiri, jadi file
// monetloader dilayani hook (counter anim_stream_served =
// bukti serving) tanpa peduli loose override client. Bila
// hook mati, game membuka salinan loose seperti sebelumnya.
// ped.ifp TIDAK direct-load (block inti sudah dimuat game
// saat startup; reload saat ped hidup risiko tinggi).
typedef void (*AnimLoadFileFn)(const char*);
static AnimLoadFileFn g_AnimLoadFileFn = nullptr;
// UI20: sesudah SATU direct-load, hitung ulang m_fTotalTime
// tiap hierarchy block (CalcTotalTime psdk). Dua pass UI19
// terbukti slowmo+berhenti di James.
typedef void* (*AnimGetBlockFn)(const char*);
typedef void* (*AnimGetAnimFn)(const char*, const void*);
typedef void (*AnimCalcTotalTimeFn)(void*);
static AnimGetBlockFn g_AnimGetBlockFn = nullptr;
static AnimGetAnimFn g_AnimGetAnimFn = nullptr;
static AnimCalcTotalTimeFn g_AnimCalcTotalTimeFn = nullptr;
static AnimCalcTotalTimeFn g_AnimCalcTotalTimeCompressedFn = nullptr;
static std::atomic<int> g_AnimDirectWant{0}, g_AnimDirectCalls{0};
static std::atomic<int> g_AnimDirectDone{0};
typedef void* (*RwStreamOpenFn)(int, int, const void*);
static RwStreamOpenFn g_OrigRwStreamOpen = nullptr;

// Traversal relatif dari root file game (files/) ke target
// monetloader: files -> <paket> -> data -> Android -> media/...
// Bentuk bare TIMECYC.DAT dibuka sesudah SetDir("DATA"), jadi
// satu "../" ekstra. Hanya dibangun bila pola Android/media
// + Android/data cocok; selain itu kosong (absolut saja).
static std::string RedirectTraversal(const std::string& target, bool bareInDataDir)
{
    const std::string mediaMark = "/Android/media/";
    size_t pos = target.find(mediaMark);
    if (pos == std::string::npos) return "";
    if (g_DataPath.find("/Android/data/") == std::string::npos) return "";
    std::string rel = bareInDataDir ? "../../../../media/" : "../../../media/";
    return rel + target.substr(pos + mediaMark.size());
}

static uintptr_t HookedFileMgrOpen(const char* filename, const char* mode)
{
    if (!g_OrigFileMgrOpen) return 0;
    static thread_local bool inside = false;
    if (inside || !filename || !mode)
        return g_OrigFileMgrOpen(filename, mode);
    auto match = vloader_timecyc::ClassifyOpenPath(filename);
    if (!vloader_timecyc::IsReadOnlyMode(mode))
        return g_OrigFileMgrOpen(filename, mode);
    if (match.kind == vloader_timecyc::OpenKind::None)
    {
        // 0.9.39: anim/*.ifp tervalidasi saja, path lain persis.
        std::string base = vloader_anim::ClassifyAnimPath(filename, false);
        auto it = base.empty() ? g_AnimFiles.end() : g_AnimFiles.find(base);
        if (it == g_AnimFiles.end() || !g_LiveAnim.load() ||
            ItemDisabled("anim:" + base) ||
            !ConfigInt("anim_redirect", 1))
            return g_OrigFileMgrOpen(filename, mode);
        g_AnimRedirectCalls.fetch_add(1);
        inside = true;
        uintptr_t r = g_OrigFileMgrOpen(it->second.path.c_str(), mode);
        const char* via = "absolut";
        if (!r)
        {
            std::string rel = RedirectTraversal(it->second.path, false);
            if (!rel.empty())
            { r = g_OrigFileMgrOpen(rel.c_str(), mode); via = "traversal"; }
        }
        inside = false;
        if (r)
        {
            g_AnimRedirectServed.fetch_add(1);
            VLog("ANIM redirect '%s' -> %s (%s) hasil=ok", filename,
                 it->second.path.c_str(), via);
            return r;
        }
        g_AnimRedirectFallback.fetch_add(1);
        VLog("ANIM redirect '%s' gagal, fallback stok", filename);
        return g_OrigFileMgrOpen(filename, mode);
    }
    bool isTc = match.kind == vloader_timecyc::OpenKind::Timecyc;
    const std::string& target = isTc ? g_TimecycRedirectPath
                                     : g_ColorcycleRedirectPath;
    // UI8: gerbang live data/timecyc (ikon reload tanpa relog).
    if (!g_LiveData.load() ||
        ItemDisabled(isTc ? "data:timecyc.dat" : "data:colorcycle.dat") ||
        target.empty())
        return g_OrigFileMgrOpen(filename, mode);
    if (isTc) g_TimecycRedirectCalls.fetch_add(1);
    else g_ColorcycleRedirectCalls.fetch_add(1);
    inside = true;
    uintptr_t r = g_OrigFileMgrOpen(target.c_str(), mode);
    const char* via = "absolut";
    if (!r)
    {
        std::string rel = RedirectTraversal(target, match.bareInDataDir);
        if (!rel.empty())
        {
            r = g_OrigFileMgrOpen(rel.c_str(), mode);
            via = "traversal";
        }
    }
    inside = false;
    if (r)
    {
        if (isTc) g_TimecycRedirectServed.fetch_add(1);
        else g_ColorcycleRedirectServed.fetch_add(1);
        VLog("DATA redirect %s '%s' -> %s (%s) hasil=ok",
             isTc ? "timecyc" : "colorcycle", filename,
             target.c_str(), via);
        return r;
    }
    g_TimecycRedirectFallback.fetch_add(1);
    VLog("DATA redirect %s '%s' gagal, fallback stok",
         isTc ? "timecyc" : "colorcycle", filename);
    return g_OrigFileMgrOpen(filename, mode);
}

static void InstallTimecycRedirectHook()
{
    if (g_TimecycRedirectHookInstalled) return;
    bool wantTc = ConfigInt("timecyc_redirect", 1) &&
                  (!g_TimecycRedirectPath.empty() ||
                   !g_ColorcycleRedirectPath.empty());
    bool wantAnim = ConfigInt("anim_redirect", 1) && !g_AnimFiles.empty();
    if (!wantTc && !wantAnim)
    { VLog("DATA/ANIM redirect OpenFile tidak dipasang (gerbang mati/tidak ada file valid)"); return; }
    void* handle = aml->GetLibHandle("libGTASA.so");
    if (!handle) { VLog("DATA redirect: handle libGTASA null"); return; }
    uintptr_t addr = aml->GetSym(handle, "_ZN8CFileMgr8OpenFileEPKcS1_");
    VLog("DATA CFileMgr::OpenFile addr=0x%llX",
         static_cast<unsigned long long>(addr));
    if (!addr) return;
    void* orig = nullptr;
    bool hooked = aml->Hook(reinterpret_cast<void*>(addr),
                            (void*)&HookedFileMgrOpen, &orig);
    g_OrigFileMgrOpen = reinterpret_cast<FileMgrOpenFn>(orig);
    g_TimecycRedirectHookInstalled = hooked && orig;
    VLog("DATA/ANIM redirect OpenFile hook terpasang=%d orig=%p timecyc=%s colorcycle=%s anim_files=%zu",
         g_TimecycRedirectHookInstalled ? 1 : 0, orig,
         g_TimecycRedirectPath.c_str(), g_ColorcycleRedirectPath.c_str(),
         g_AnimFiles.size());
}

static std::vector<std::string> SplitTokens(const std::string& line)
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
static bool IsNumericToken(const std::string& t)
{
    if (t.empty()) return false;
    char* end = nullptr;
    strtod(t.c_str(), &end);
    return end && *end == '\0';
}
static std::vector<std::string> SplitLines(const std::string& text)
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


// 0.9.39: scan vloader/anim/*.ifp, validasi ANP3 utuh, salin
// longgar ke <dataPath>/anim/<nama> + <dataPath>/ANIM/<NAMA>
// (literal game ANIM\PED.IFP uppercase; block lain lowercase
// tidak terbukti, dua-duanya disiapkan). Marker hash + backup
// paritas FXP/timecyc: gerbang mati/file hilang/tidak valid ->
// stok dipulihkan atau salinan kita dihapus. ped.ifp hanya
// bila allow_anim_ped=1 eksplisit.
static void AnimRestoreDst(const std::string& dst)
{
    std::string bak = dst + ".vloader-bak";
    std::string marker = dst + ".vloader-src";
    if (IsFile(bak))
    {
        std::string orig = ReadWholeFile(bak, 16u << 20);
        if (!orig.empty() && WriteWholeFile(dst, orig))
        { remove(bak.c_str()); remove(marker.c_str());
          VLog("ANIM stok dipulihkan dari backup: %s", dst.c_str()); }
    }
    else if (IsFile(marker) && IsFile(dst))
    {
        std::string cur = ReadWholeFile(dst, 16u << 20);
        char want[32];
        std::snprintf(want, sizeof(want), "%llx",
            (unsigned long long)vloader_effect::Fnv1a64(cur));
        if (ReadWholeFile(marker, 256).find(want) != std::string::npos)
        { remove(dst.c_str()); remove(marker.c_str());
          VLog("ANIM salinan Vloader dihapus, stok kembali: %s", dst.c_str()); }
    }
}
static bool AnimApplyDst(const std::string& dst, const std::string& content)
{
    std::string bak = dst + ".vloader-bak";
    std::string marker = dst + ".vloader-src";
    std::string cur = IsFile(dst) ? ReadWholeFile(dst, 16u << 20) : "";
    if (cur != content)
    {
        if (!cur.empty() && !IsFile(bak) && !IsFile(marker))
            WriteWholeFile(bak, cur);
        if (!WriteWholeFile(dst, content)) return false;
    }
    char hash[32];
    std::snprintf(hash, sizeof(hash), "%llx\n",
        (unsigned long long)vloader_effect::Fnv1a64(content));
    WriteWholeFile(marker, hash);
    return true;
}
static void ScanApplyAnim()
{
    std::string animDir = Join(g_VloaderDir, "anim");
    MkdirRecursive(animDir);
    // Probe simbol CAnimManager (log/status saja, tidak dipanggil).
    void* handle = aml->GetLibHandle("libGTASA.so");
    if (handle)
    {
        g_SymAnimLoadFiles =
            aml->GetSym(handle, "_ZN12CAnimManager13LoadAnimFilesEv") != 0;
        uintptr_t lfAddr =
            aml->GetSym(handle, "_ZN12CAnimManager12LoadAnimFileEPKc");
        g_SymAnimLoadFile = lfAddr != 0;
        g_AnimLoadFileFn = reinterpret_cast<AnimLoadFileFn>(lfAddr);
        g_AnimGetBlockFn = reinterpret_cast<AnimGetBlockFn>(
            aml->GetSym(handle, "_ZN12CAnimManager17GetAnimationBlockEPKc"));
        g_AnimGetAnimFn = reinterpret_cast<AnimGetAnimFn>(
            aml->GetSym(handle, "_ZN12CAnimManager12GetAnimationEPKcPK10CAnimBlock"));
        g_AnimCalcTotalTimeFn = reinterpret_cast<AnimCalcTotalTimeFn>(
            aml->GetSym(handle, "_ZN19CAnimBlendHierarchy13CalcTotalTimeEv"));
        g_AnimCalcTotalTimeCompressedFn =
            reinterpret_cast<AnimCalcTotalTimeFn>(aml->GetSym(
                handle, "_ZN19CAnimBlendHierarchy23CalcTotalTimeCompressedEv"));
        VLog("UI20 anim simbol block=%d getAnim=%d calcTotal=%d calcCompressed=%d",
             g_AnimGetBlockFn ? 1 : 0, g_AnimGetAnimFn ? 1 : 0,
             g_AnimCalcTotalTimeFn ? 1 : 0,
             g_AnimCalcTotalTimeCompressedFn ? 1 : 0);
        VLog("ANIM probe simbol: LoadAnimFiles=%d LoadAnimFile=%d",
             g_SymAnimLoadFiles, g_SymAnimLoadFile);
    }
    bool allow = ConfigInt("allow_anim", 1) != 0;
    bool allowPed = ConfigInt("allow_anim_ped", 0) != 0;
    std::map<std::string, std::string> found; // basename lower -> path
    if (DIR* dir = opendir(animDir.c_str()))
    {
        struct dirent* entry = nullptr;
        while ((entry = readdir(dir)) != nullptr)
        {
            std::string name = entry->d_name;
            std::string base = vloader_anim::ClassifyAnimPath(
                ("anim/" + name).c_str(), false);
            if (base.empty()) continue;
            std::string full = Join(animDir, name);
            if (IsFile(full)) found[base] = full;
        }
        closedir(dir);
    }
    g_AnimScanned.store((int)found.size());
    // Stacking 0.9.39: kumpulkan file valid, urut prioritas
    // (mtime naik; anim_order=config daftar basename, yang
    // belakangan menang), gabung per block sama: animasi nama
    // sama yang belakangan menang, sisanya tetap ada. Block
    // beda (dancing vs gang) file masing-masing, aktif bersama.
    struct AnimSrc {
        std::string base, path, content;
        vloader_anim::Result r;
        long long mtime = 0;
        int order = -1;
    };
    std::vector<AnimSrc> srcs;
    std::vector<std::string> orderList;
    {
        auto it = g_ConfigRaw.find("anim_order");
        if (it != g_ConfigRaw.end())
            for (const auto& tok : SplitTokens(it->second))
                orderList.push_back(ToLower(tok));
    }
    for (const auto& kv : found)
    {
        const std::string& base = kv.first;
        bool ped = vloader_anim::IsPedIfp(base);
        if (ped && !allowPed)
        {
            if (ped) g_AnimPedSkipped.fetch_add(1);
            VLog("ANIM %s dilewati (allow_anim=%d allow_anim_ped=%d%s)",
                 base.c_str(), allow ? 1 : 0, allowPed ? 1 : 0,
                 ped ? ", block inti ped" : "");
            continue;
        }
        struct stat st{};
        if (!StatPath(kv.second, st) || st.st_size > (16ll << 20))
        { VLog("ANIM %s ditolak (ukuran >16MiB/tidak terbaca)", base.c_str()); continue; }
        std::string content = ReadWholeFile(kv.second, 16u << 20);
        auto r = vloader_anim::ValidateAnp3(content);
        if (!r.valid)
        {
            VLog("ANIM %s DITOLAK validasi ANP3 (%zu byte), stok dipakai",
                 base.c_str(), content.size());
            continue;
        }
        AnimSrc src; src.base = base; src.path = kv.second;
        src.content = content; src.r = r; src.mtime = (long long)st.st_mtime;
        for (size_t oi = 0; oi < orderList.size(); oi++)
            if (orderList[oi] == base) src.order = (int)oi;
        srcs.push_back(src);
        VLog("ANIM %s valid: block=%s animasi=%d object=%d frame=%lld byte=%zu",
             base.c_str(), r.block.c_str(), r.animations, r.objects,
             r.frames, content.size());
        if (r.animations < 10)
        {
            std::string names;
            for (size_t ni = 0; ni < r.names.size(); ni++)
            { if (ni) names += ","; names += r.names[ni]; }
            VLog("ANIM %s PARTIAL: hanya %d animasi (%s); digabung "
                 "stacking bila ada file block sama, selain itu block "
                 "game bisa terganti utuh - tes terpisah",
                 base.c_str(), r.animations, names.c_str());
        }
    }
    std::sort(srcs.begin(), srcs.end(), [](const AnimSrc& a, const AnimSrc& b) {
        int ao = a.order < 0 ? -1000 : a.order;
        int bo = b.order < 0 ? -1000 : b.order;
        if (ao != bo) return ao < bo;
        if (a.mtime != b.mtime) return a.mtime < b.mtime;
        return a.base < b.base;
    });
    std::map<std::string, std::vector<size_t>> byBlock;
    for (size_t i = 0; i < srcs.size(); i++)
        byBlock[ToLower(srcs[i].r.block)].push_back(i);
    int mergedBlocks = 0, stackedFiles = 0;
    for (const auto& grp : byBlock)
    {
        std::vector<std::string> contents;
        for (size_t idx : grp.second) contents.push_back(srcs[idx].content);
        std::string merged = contents.size() > 1
            ? vloader_anim::MergeAnp3(srcs[grp.second[0]].r.block, contents)
            : contents[0];
        if (merged.empty())
        {
            VLog("ANIM stacking block=%s GAGAL gabung, file pertama dipakai",
                 grp.first.c_str());
            merged = contents[0];
        }
        auto mr = vloader_anim::ValidateAnp3(merged);
        if (contents.size() > 1)
        {
            mergedBlocks++; stackedFiles += (int)contents.size();
            VLog("ANIM stacking block=%s: %zu file digabung -> %d animasi "
                 "(belakangan menang per nama)", grp.first.c_str(),
                 contents.size(), mr.animations);
        }
        std::string servePath = srcs[grp.second.back()].path;
        if (contents.size() > 1)
        {
            std::string cacheDir = Join(animDir, ".merged");
            MkdirRecursive(cacheDir);
            std::string cache = Join(cacheDir, grp.first + ".ifp");
            if (WriteWholeFile(cache, merged)) servePath = cache;
        }
        for (size_t idx : grp.second)
        {
            const AnimSrc& src = srcs[idx];
            AnimFileInfo info;
            info.path = servePath; info.block = mr.block;
            info.animations = mr.animations;
            info.bytes = (long long)merged.size();
            for (size_t ni = 0; ni < mr.names.size() && ni < 32; ni++)
            { if (ni) info.names += ","; info.names += mr.names[ni]; }
            if (mr.names.size() > 32) info.names += ",...";
            if (!g_DataPath.empty() && allow &&
                !ItemDisabled("anim:" + src.base))
            {
                std::string upper = src.base;
                for (char& ch : upper)
                    ch = (char)std::toupper((unsigned char)ch);
                std::string loDir = Join(g_DataPath, "anim");
                std::string upDir = Join(g_DataPath, "ANIM");
                MkdirRecursive(loDir); MkdirRecursive(upDir);
                bool a = AnimApplyDst(Join(loDir, src.base), merged);
                bool b = AnimApplyDst(Join(upDir, upper), merged);
                info.applied = a || b;
            }
            g_AnimFiles[src.base] = info;
        }
    }
    g_AnimMergedBlocks.store(mergedBlocks);
    g_AnimStackedFiles.store(stackedFiles);
    g_AnimValid.store((int)g_AnimFiles.size());
    int applied = 0;
    for (const auto& kv : g_AnimFiles) if (kv.second.applied) applied++;
    g_AnimApplied.store(applied);
    // Bersihkan salinan lama yang file sumbernya hilang/digerbang.
    if (!g_DataPath.empty())
    {
        for (const char* sub : {"anim", "ANIM"})
        {
            std::string dirPath = Join(g_DataPath, sub);
            DIR* dir = opendir(dirPath.c_str());
            if (!dir) continue;
            struct dirent* entry = nullptr;
            std::vector<std::string> markers;
            while ((entry = readdir(dir)) != nullptr)
            {
                std::string name = entry->d_name;
                const std::string suf = ".vloader-src";
                if (name.size() > suf.size() &&
                    name.compare(name.size() - suf.size(), suf.size(), suf) == 0)
                    markers.push_back(name.substr(0, name.size() - suf.size()));
            }
            closedir(dir);
            for (const std::string& dstName : markers)
            {
                std::string base = ToLower(dstName);
                if (!g_AnimFiles.count(base))
                    AnimRestoreDst(Join(dirPath, dstName));
            }
        }
    }
    if (!allow && !g_DataPath.empty())
        for (const auto& kv : g_AnimFiles)
        {
            std::string upper = kv.first;
            for (char& ch : upper) ch = (char)std::toupper((unsigned char)ch);
            AnimRestoreDst(Join(Join(g_DataPath, "anim"), kv.first));
            AnimRestoreDst(Join(Join(g_DataPath, "ANIM"), upper));
        }
    // 0.9.40: jadwalkan direct LoadAnimFile (thread game).
    {
        int directFiles = 0;
        for (const auto& kv : g_AnimFiles)
            if (!vloader_anim::IsPedIfp(kv.first)) directFiles++;
        if (allow && ConfigInt("anim_direct_load", 1) &&
            g_AnimLoadFileFn && directFiles > 0)
        {
            g_AnimDirectWant.store(1);
            VLog("ANIM direct load dijadwalkan: %d file non-ped via "
                 "CAnimManager::LoadAnimFile di thread game sesudah "
                 "streaming init + %d detik (0.9.40)",
                 directFiles, ConfigInt("anim_direct_delay_sec", 5));
        }
        else if (directFiles > 0)
            VLog("ANIM direct load tidak dijadwalkan "
                 "(allow_anim=%d anim_direct_load=%d simbol=%d)",
                 allow ? 1 : 0, ConfigInt("anim_direct_load", 1),
                 g_AnimLoadFileFn ? 1 : 0);
    }
    VLog("ANIM scan: %d file, %d valid, %d applied, ped_dilewati=%d",
         g_AnimScanned.load(), g_AnimValid.load(), g_AnimApplied.load(),
         g_AnimPedSkipped.load());
    FlushLog();
}

// Hook RwStreamOpen sempit: hanya type=2 (filename) + access=1
// (read, bukti disassembly LoadAnimFiles) + path anim/*.ifp
// tervalidasi. Semua panggilan lain diteruskan persis.
// UI18: saat direct-load STOK, hook harus melayani file stok
// hasil ekstrak IMG walau gerbang anim mati (itulah gunanya).
static std::atomic<bool> g_AnimStockServing{false};
static void* HookedRwStreamOpen(int type, int access, const void* data)
{
    if (!g_OrigRwStreamOpen) return nullptr;
    if (type != 2 || access != 1 || !data)
        return g_OrigRwStreamOpen(type, access, data);
    const char* filename = reinterpret_cast<const char*>(data);
    std::string base = vloader_anim::ClassifyAnimPath(filename, true);
    auto it = base.empty() ? g_AnimFiles.end() : g_AnimFiles.find(base);
    if (it == g_AnimFiles.end())
        return g_OrigRwStreamOpen(type, access, data);
    bool stockServe = g_AnimStockServing.load() &&
                      !it->second.stockPath.empty();
    if (!stockServe &&
        (!g_LiveAnim.load() || !ConfigInt("anim_redirect", 1) ||
         ItemDisabled("anim:" + base)))
        return g_OrigRwStreamOpen(type, access, data);
    g_AnimStreamCalls.fetch_add(1);
    const std::string& servePath = stockServe ? it->second.stockPath
                                              : it->second.path;
    void* r = g_OrigRwStreamOpen(type, access, servePath.c_str());
    const char* via = "absolut";
    if (!r)
    {
        std::string rel = RedirectTraversal(servePath, false);
        if (!rel.empty())
        { r = g_OrigRwStreamOpen(type, access, rel.c_str()); via = "traversal"; }
    }
    if (r)
    {
        g_AnimStreamServed.fetch_add(1);
        VLog("ANIM RwStreamOpen '%s' -> %s (%s%s) hasil=ok", filename,
             servePath.c_str(), via, stockServe ? ", STOK UI18" : "");
        return r;
    }
    g_AnimRedirectFallback.fetch_add(1);
    VLog("ANIM RwStreamOpen '%s' gagal, fallback stok", filename);
    return g_OrigRwStreamOpen(type, access, data);
}
static void InstallAnimStreamHook()
{
    if (g_AnimStreamHookInstalled) return;
    if (!ConfigInt("anim_redirect", 1) || g_AnimFiles.empty())
    { VLog("ANIM RwStreamOpen hook tidak dipasang (gerbang mati/tidak ada file valid)"); return; }
    void* handle = aml->GetLibHandle("libGTASA.so");
    if (!handle) { VLog("ANIM RwStreamOpen: handle libGTASA null"); return; }
    uintptr_t addr = aml->GetSym(handle,
        "_Z12RwStreamOpen12RwStreamType18RwStreamAccessTypePKv");
    VLog("ANIM RwStreamOpen addr=0x%llX", (unsigned long long)addr);
    if (!addr) return;
    void* orig = nullptr;
    bool hooked = aml->Hook(reinterpret_cast<void*>(addr),
                            (void*)&HookedRwStreamOpen, &orig);
    g_OrigRwStreamOpen = reinterpret_cast<RwStreamOpenFn>(orig);
    g_AnimStreamHookInstalled = hooked && orig;
    VLog("ANIM RwStreamOpen hook terpasang=%d orig=%p anim_files=%zu",
         g_AnimStreamHookInstalled ? 1 : 0, orig, g_AnimFiles.size());
}

static void ParseDataFiles(const std::map<std::string, SkinInfo>& skins)
{
    std::string dataDir = Join(g_VloaderDir, "data");
    MkdirRecursive(dataDir);
    // Probe simbol (log saja, tidak dipanggil).
    void* handle = aml->GetLibHandle("libGTASA.so");
    if (handle)
    {
        uintptr_t tcAddr = aml->GetSym(handle, "_ZN10CTimeCycle10InitialiseEb");
        g_SymTimeCycleInit = tcAddr != 0;
        g_TimeCycleInitFn = reinterpret_cast<TimeCycleInitFn>(tcAddr);
        g_SymHandlingLoad = aml->GetSym(handle, "_ZN16cHandlingDataMgr16LoadHandlingDataEv") != 0;
        g_SymHandlingFilename = aml->GetSym(handle, "HandlingFilename") != 0;
        VLog("DATA probe simbol: CTimeCycle::Initialise=%d "
             "cHandlingDataMgr::LoadHandlingData=%d HandlingFilename=%d",
             g_SymTimeCycleInit, g_SymHandlingLoad, g_SymHandlingFilename);
    }
    int apply = ConfigInt("data_apply", 0);
    if (apply)
        VLog("DATA data_apply=1 tapi penerapan DIGERBANG: belum terverifikasi "
             "aman di client ini, file hanya di-parse/dilaporkan");

    // 0.9.35 TIMECYC LOADER: validasi ketat (184 baris, kolom
    // numerik) lalu salin ke <dataPath>/data/ sebelum loading,
    // TANPA hook/panggil Initialise ulang. Marker hash + backup
    // paritas FXP: gerbang mati/file hilang/tidak valid ->
    // stok dipulihkan (backup) atau salinan kita dihapus.
    // File pendek TIDAK PERNAH disalin (crash sscanf NULL).
    auto applyData = [&](const char* name, const std::string& content,
                         bool valid, int rows,
                         std::atomic<int>* appliedFlag) {
        if (appliedFlag) appliedFlag->store(0);
        if (g_DataPath.empty()) return;
        std::string dstDir = Join(g_DataPath, "data");
        std::string dst = Join(dstDir, name);
        std::string bak = dst + ".vloader-bak";
        std::string marker = dst + ".vloader-src";
        bool want = valid && ConfigInt("data_apply_timecyc", 0);
        if (!want)
        {
            if (IsFile(bak))
            {
                std::string orig = ReadWholeFile(bak, 4u << 20);
                if (!orig.empty() && WriteWholeFile(dst, orig))
                { remove(bak.c_str()); remove(marker.c_str());
                  VLog("DATA %s stok dipulihkan dari backup", name); }
            }
            else if (IsFile(marker) && IsFile(dst))
            {
                std::string cur = ReadWholeFile(dst, 4u << 20);
                char wantHash[32];
                std::snprintf(wantHash, sizeof(wantHash), "%llx",
                    (unsigned long long)vloader_effect::Fnv1a64(cur));
                if (ReadWholeFile(marker, 256).find(wantHash) != std::string::npos)
                { remove(dst.c_str()); remove(marker.c_str());
                  VLog("DATA %s salinan Vloader dihapus, stok kembali", name); }
            }
            if (!content.empty() && !valid)
                VLog("DATA %s DITOLAK validasi (%d baris), stok dipakai",
                     name, rows);
            return;
        }
        MkdirRecursive(dstDir);
        std::string cur = IsFile(dst) ? ReadWholeFile(dst, 4u << 20) : "";
        if (cur != content)
        {
            if (!cur.empty() && !IsFile(bak) && !IsFile(marker))
                WriteWholeFile(bak, cur);
            if (!WriteWholeFile(dst, content))
            { VLog("DATA %s GAGAL salin ke %s, stok dipakai", name, dst.c_str());
              return; }
        }
        char hash[32];
        std::snprintf(hash, sizeof(hash), "%llx\n",
            (unsigned long long)vloader_effect::Fnv1a64(content));
        WriteWholeFile(marker, hash);
        if (appliedFlag) appliedFlag->store(1);
        VLog("DATA %s diterapkan: vloader/data/%s -> %s (%zu byte, %d baris)",
             name, name, dst.c_str(), content.size(), rows);
    };
    std::string tc = ReadWholeFile(Join(dataDir, "timecyc.dat"), 4u << 20);
    {
        auto r = vloader_timecyc::ValidateTimecyc(tc);
        g_TimecycValid.store(r.valid ? 1 : 0);
        g_TimecycRows.store(r.rows);
        if (!tc.empty())
        {
            g_DataReport["timecyc"] = std::to_string(r.rows) + " baris, " +
                std::to_string(r.minCols) + "-" + std::to_string(r.maxCols) +
                " kolom, " + (r.valid ? "valid" : "TIDAK valid");
            VLog("DATA timecyc.dat: %s", g_DataReport["timecyc"].c_str());
        }
        applyData("timecyc.dat", tc, r.valid, r.rows, &g_TimecycApplied);
        // 0.9.36: literal persis yang dibuka game DATA\TIMECYC.DAT
        applyData("TIMECYC.DAT", tc, r.valid, r.rows, &g_TimecycUpperApplied);
        // 0.9.37: target redirect OpenFile = file monetloader
        // tervalidasi itu sendiri, hanya bila gerbang hidup.
        g_TimecycRedirectPath =
            r.valid ? Join(dataDir, "timecyc.dat") : ""; // UI8 gerbang live di hook
        if (g_TimecycApplied.load())
            g_DataReport["timecyc"] += ", diterapkan (restart total)";
    }
    std::string cc = ReadWholeFile(Join(dataDir, "colorcycle.dat"), 4u << 20);
    {
        auto r = vloader_timecyc::ValidateColorcycle(cc);
        g_ColorcycleValid.store(r.valid ? 1 : 0);
        g_ColorcycleRows.store(r.rows);
        if (!cc.empty())
        {
            g_DataReport["colorcycle"] = std::to_string(r.rows) + " baris, " +
                std::to_string(r.minCols) + "-" + std::to_string(r.maxCols) +
                " kolom, " + (r.valid ? "valid" : "TIDAK valid");
            VLog("DATA colorcycle.dat: %s", g_DataReport["colorcycle"].c_str());
        }
        applyData("colorcycle.dat", cc, r.valid, r.rows, &g_ColorcycleApplied);
        g_ColorcycleRedirectPath =
            r.valid ? Join(dataDir, "colorcycle.dat") : "";
        if (g_ColorcycleApplied.load())
            g_DataReport["colorcycle"] += ", diterapkan (restart total)";
    }
    if ((g_TimecycApplied.load() || g_ColorcycleApplied.load()) &&
        ConfigInt("data_apply_timecyc", 0) && ConfigInt("timecyc_reload", 1) &&
        g_TimeCycleInitFn)
    {
        g_TimecycReloadWant.store(1);
        VLog("DATA timecyc reload dijadwalkan: Initialise(false) sekali "
             "di thread game sesudah streaming init (0.9.36)");
    }
    std::string hc = ReadWholeFile(Join(dataDir, "handling.cfg"), 4u << 20);
    if (!hc.empty())
    {
        int entries = 0; std::string matched;
        for (const auto& line : SplitLines(hc))
        {
            std::string t = line;
            size_t b = t.find_first_not_of(" \t\r");
            if (b == std::string::npos || t[b] == ';' || t[b] == '$') continue;
            auto tok = SplitTokens(t);
            if (tok.size() < 30 || IsNumericToken(tok[0])) continue;
            entries++;
            std::string low = ToLower(tok[0]);
            if (skins.count(low) && skins.at(low).category == "vehicle")
            { if (!matched.empty()) matched += ","; matched += low; }
        }
        g_DataReport["handling"] = std::to_string(entries) + " entri" +
            (matched.empty() ? "" : ", cocok model Vloader: " + matched) +
            ", belum diterapkan";
        VLog("DATA handling.cfg: %s", g_DataReport["handling"].c_str());
    }
    std::string vi = ReadWholeFile(Join(dataDir, "vehicles.ide"), 4u << 20);
    if (!vi.empty())
    {
        int entries = 0;
        for (const auto& line : SplitLines(vi))
        {
            auto tok = SplitTokens(line);
            if (tok.size() >= 5 && IsNumericToken(tok[0])) entries++;
        }
        g_DataReport["vehicles_ide"] = std::to_string(entries) +
            " entri, hanya laporan (ID add-on belum didukung)";
        VLog("DATA vehicles.ide: %s", g_DataReport["vehicles_ide"].c_str());
    }
    std::string wd = ReadWholeFile(Join(dataDir, "weapon.dat"), 4u << 20);
    if (!wd.empty())
    {
        int entries = 0;
        for (const auto& line : SplitLines(wd))
        {
            size_t b = line.find_first_not_of(" \t\r");
            if (b != std::string::npos && line[b] == '$') entries++;
        }
        g_DataReport["weapon_dat"] = std::to_string(entries) +
            " entri, hanya laporan";
        VLog("DATA weapon.dat: %s", g_DataReport["weapon_dat"].c_str());
    }
    if (g_DataReport.empty())
        VLog("DATA: folder data/ kosong (timecyc.dat/handling.cfg/"
             "vehicles.ide/weapon.dat belum ada)");
}


// 0.9.20 HUD loader: scan rekursif vloader/hud/ (depth 3, jadi
// hud/hud.txd, hud/icons/hud.txd, hud/radar/radar00.txd semua kena).
static void ScanHudTxdDir(const std::string& dirPath, int depth,
                          std::map<std::string, std::string>& out)
{
    DIR* dir = opendir(dirPath.c_str());
    if (!dir) return;
    struct dirent* entry = nullptr;
    while ((entry = readdir(dir)) != nullptr)
    {
        std::string name = entry->d_name;
        if (name == "." || name == "..") continue;
        std::string full = Join(dirPath, name);
        if (depth > 0 && IsDir(full))
        { ScanHudTxdDir(full, depth - 1, out); continue; }
        if (!IsFile(full)) continue;
        std::string lower = ToLower(name);
        if (lower.size() < 5 || lower.substr(lower.size() - 4) != ".txd")
            continue;
        out[lower] = full; // nama file sama: yang terakhir (alfabet path) menang
    }
    closedir(dir);
}

static void LoadHudTextures()
{
    if (g_HudLoaded.exchange(true)) return; // thread lain sedang kerja; DIA yang publish ready
    // UI8: decode selalu di latar; serve digerbang g_LiveHudMap.
    std::string hudDir = Join(g_VloaderDir, "hud");
    std::map<std::string, std::string> txds;
    ScanHudTxdDir(hudDir, 3, txds);
    for (const auto& kv : txds)
    {
        bool srcMapDir = vloader_lazy::PathUnderHudMap(kv.second);
        // 0.9.24: TXD di hud/map/ seluruh isinya lazy per nama; jangan
        // baca file-nya eager sama sekali (pack map bisa ~180MB).
        if (g_MapLazy.load() && (srcMapDir || g_HudTxdAllMap.count(kv.second)))
        {
            g_HudTxdFiles++;
            VLog("HUD TXD map %s ter-index lazy, tidak dibaca/di-decode eager", kv.first.c_str());
            continue;
        }
        // TXD raksasa di luar hud/map/ juga jangan dibaca utuh eager:
        // tile map di dalamnya tetap lazy via fseek, nama non-map di
        // dalamnya tidak eager (taruh TXD itu di hud/map/ atau pecah).
        struct stat tst{};
        if (g_MapLazy.load() && StatPath(kv.second, tst) &&
            tst.st_size > (32ll << 20))
        {
            g_HudTxdFiles++;
            VLog("HUD TXD %s %lld byte >32MiB: tidak dibaca eager, tile map lazy saja (pindahkan ke hud/map/ bila ini pack map)",
                 kv.first.c_str(), static_cast<long long>(tst.st_size));
            continue;
        }
        std::string data = ReadWholeFile(kv.second, 64u << 20);
        if (data.size() < 12) continue;
        size_t before = g_HudTextureNames.size();
        ParseTxdTextures("hud/" + kv.first, data, nullptr, true, &g_HudSkinTextures,
                         g_MapLazy.load(), srcMapDir);
        g_HudTxdFiles++;
        g_TxdFilesLoaded++;
        VLog("HUD TXD %s dimuat ke cache: +%zu nama HUD (total HUD %zu, "
             "total tekstur %zu)", kv.first.c_str(),
             g_HudTextureNames.size() - before, g_HudTextureNames.size(),
             g_HudSkinTextures.size());
    }
    // PNG HUD menang atas TXD HUD dan PNG model/flat: nama file =
    // nama tekstur persis (fist.png, siteM16.png, radardisc.png,
    // radar_police.png, font1.png, radar00.png, map.png, ...).
    std::map<std::string, std::string> pngs;
    ScanPngDir(hudDir, 3, "", false, pngs);
    int mapPngSkipped = 0;
    for (const auto& kv : pngs)
    {
        // 0.9.24: PNG tile map tidak di-decode eager.
        if (g_MapLazy.load() &&
            (vloader_lazy::IsMapTextureName(kv.first.c_str()) ||
             vloader_lazy::PathUnderHudMap(kv.second)))
        { mapPngSkipped++; continue; }
        std::string data = ReadWholeFile(kv.second, 64u << 20);
        SkinTexture tex;
        if (data.empty() || !DecodePng(kv.first, data, tex)) continue;
        CapSkinTexture(tex, "HUD PNG '" + kv.first + "'");
        VLog("HUD PNG '%s' %dx%d dari %s (menang atas TXD/model)",
             kv.first.c_str(), tex.w, tex.h, kv.second.c_str());
        g_HudTextureNames[kv.first] = kv.second;
        g_HudSkinTextures[kv.first] = std::move(tex);
    }
    g_HudTextures = (int)g_HudTextureNames.size();
    for (auto& kv : g_HudIndex)
    {
        auto it = g_HudSkinTextures.find(kv.second.name);
        if (it != g_HudSkinTextures.end()) kv.second.tex = &it->second;
    }
    VLog("HUD loader siap: %d file TXD, %zu PNG (%d PNG map lazy dilewati eager), %d nama tekstur HUD eager, map_lazy=%d map_indexed=%d map_max_size=%d "
         "(allow_hud=1, folder hud/ + crosshair/radar/font/icons/map)",
         g_HudTxdFiles, pngs.size(), mapPngSkipped, g_HudTextures,
         g_MapLazy.load() ? 1 : 0, g_MapIndexed.load(), g_MapMaxSize.load());
    // 0.9.38 race fix: ready dipublish PEKERJA sesudah semua tulis
    // g_HudSkinTextures/HudEntry.tex selesai (release). Dulu thread
    // pembungkus publish ready walau kalah balapan exchange dan
    // thread prep masih menulis map -> TexFind/RwRead membaca map
    // yang sedang dimutasi (UB, beda device beda nasib).
    { std::lock_guard<std::mutex> lk(g_HudReadyMutex);
      g_HudReady.store(true, std::memory_order_release); }
    g_HudReadyCv.notify_all();
}

// 0.9.23: scan nama HUD saja (tanpa decode) sinkron di OnModLoad.
static void ScanHudNames()
{
    // 0.9.24: cache config map sebelum hook/thread mana pun jalan.
    g_MapLazy.store(ConfigInt("map_lazy", 1) != 0);
    // 0.9.38 perf: cache sekali, jalur panas tidak baca config.
    g_MapDecodePer100ms.store(vloader_perf::ClampMapDecodePer100ms(
        ConfigInt("map_decode_per_100ms", 4)));
    g_HudWaitMs.store(vloader_perf::ClampHudWaitMs(
        ConfigInt("hud_wait_ms", 250)));
    g_TextureMaxSize.store(vloader_perf::ClampTextureMaxSize(
        ConfigInt("texture_max_size", 1024)));
    g_DiagTexLog.store(g_VerboseLog || ConfigInt("diag_hooks", 0) >= 2);
    g_MapPredecodeEnabled.store(false); // 0.9.33 RESTORE: map_predecode config DIABAIKAN, decode tile sinkron thread game paritas 0.9.28 terbukti; config lama tidak bisa mematikan map lagi
    g_MapMaxSize.store(vloader_lazy::ClampMapMaxSize(
        ConfigInt("map_max_size", 256)));
    {
        long long mb = ConfigInt("map_max_bytes", 64 << 20);
        if (mb < (8ll << 20)) mb = 8ll << 20;
        if (mb > (192ll << 20)) mb = 192ll << 20;
        g_MapMaxBytes.store(mb);
    }
    if (!g_HudIndex.empty()) return; // UI8: scan nama selalu, serve gerbang live
    std::string hudDir = Join(g_VloaderDir, "hud");
    std::map<std::string, std::string> txds; ScanHudTxdDir(hudDir, 3, txds);
    for (const auto& kv : txds)
    {
        FILE* f = fopen(kv.second.c_str(), "rb"); if (!f) continue;
        long off = 0;
        int fileNames = 0, fileMapNames = 0;
        for (;;)
        {
            uint32_t hdr[3]; if (fseek(f, off, SEEK_SET) || fread(hdr, 4, 3, f) != 3) break;
            if (hdr[0] == 0x16) { off += 12; continue; }
            if (hdr[0] == 0x15 && hdr[1] >= 104)
            {
                char nm[33] = {0};
                if (!fseek(f, off + 32, SEEK_SET) && fread(nm, 1, 32, f) > 0 && nm[0])
                {
                    std::string low = ToLower(nm);
                    HudEntry& e = g_HudIndex[HudHash(low.c_str())];
                    e.name = low;
                    // Urutan scan = urutan eager lama (TXD terurut nama
                    // file, terakhir menang; PNG sesudahnya menang).
                    e.srcPath = kv.second;
                    e.srcIsTxd = true;
                    e.isMap = vloader_lazy::IsMapTextureName(low.c_str()) ||
                              vloader_lazy::PathUnderHudMap(kv.second);
                    fileNames++;
                    if (e.isMap) fileMapNames++;
                }
            }
            if (!hdr[1]) break;
            off += 12 + static_cast<long>(hdr[1]);
        }
        fclose(f);
        if (fileNames > 0 && fileMapNames == fileNames)
            g_HudTxdAllMap.insert(kv.second);
    }
    std::map<std::string, std::string> pngs; ScanPngDir(hudDir, 3, "", false, pngs);
    for (const auto& kv : pngs)
    {
        HudEntry& e = g_HudIndex[HudHash(kv.first.c_str())];
        e.name = kv.first;
        e.srcPath = kv.second; // PNG menang atas TXD (paritas eager)
        e.srcIsTxd = false;
        e.isMap = vloader_lazy::IsMapTextureName(kv.first.c_str()) ||
                  vloader_lazy::PathUnderHudMap(kv.second);
    }
    int indexed = 0;
    for (const auto& kv : g_HudIndex) if (kv.second.isMap) indexed++;
    g_MapIndexed.store(indexed);
    VLog("HUD nama ter-scan sinkron: %zu (decode HUD di thread latar; map_lazy=%d map_indexed=%d map_max_size=%d, tile map decode per permintaan)",
         g_HudIndex.size(), g_MapLazy.load() ? 1 : 0, indexed,
         g_MapMaxSize.load());
}
static HudEntry* FindHudEntry(const char* name)
{
    if (!name || g_HudIndex.empty()) return nullptr;
    size_t len = 0; uint64_t h = HudHash(name, &len);
    if (!len || len > 32) return nullptr;
    auto it = g_HudIndex.find(h);
    if (it == g_HudIndex.end()) return nullptr;
    // verifikasi anti-collision hanya saat hash kena (murah, jarang)
    const std::string& n = it->second.name;
    if (n.size() != len) return nullptr;
    for (size_t i = 0; i < len; i++)
        if (n[i] != static_cast<char>(std::tolower(static_cast<unsigned char>(name[i]))))
            return nullptr;
    return &it->second;
}
static bool WaitHudReady()
{
    if (g_HudReady.load(std::memory_order_acquire)) return true;
    int waitMs = g_HudWaitMs.load(); // 0.9.38: dulu 3000ms = ANR
    if (waitMs <= 0) return false;
    std::unique_lock<std::mutex> lk(g_HudReadyMutex);
    return g_HudReadyCv.wait_for(lk, std::chrono::milliseconds(waitMs),
                                 [] { return g_HudReady.load(); });
}
static void LoadSkinTextures(const std::map<std::string, SkinInfo>& skins)
{
    if (g_TexturesLoaded) return;
    g_TexturesLoaded = true;
    // 0.9.4: PNG texture loader (png_textures=0 untuk mematikan).
    g_PngFiles = ConfigInt("png_textures", 1) ? ScanPngFiles()
                 : std::map<std::string, std::string>();
    VLog("PNG loader: %zu file .png ketemu (folder per-model semua kategori: "
         "skin/fam1/, vehicle/benson/, weapon/<model>/, "
         "environment/<model>/, toys/<model>/)",
         g_PngFiles.size());
    // 0.9.7 FIX env freeze: muat SEMUA file .txd di folder kategori,
    // termasuk entri txd_only tanpa pasangan DFF bernama sama.
    // Bukti 0.9.6 Nezuko: laeroad01.dff (environment, 12 nama tekstur)
    // pasangannya laeroads2s.txd (nama beda, txd_only) yang sebelumnya
    // dilewati karena loop hanya memproses entri ber-DFF dan hanya
    // membaca <nama-model>.txd. Semua 12 nama itu ADA di laeroads2s.txd
    // (parse offline), tapi tidak pernah masuk cache TexFind, dan game
    // freeze saat mendekati area laeroad01 (log berhenti sesudah
    // RequestModel 5391 status=3). Model environment dunia memang
    // lazim berbagi TXD bersama bernama beda (IDE txd name), jadi cache
    // tekstur harus global per folder, bukan per pasangan nama.
    std::map<std::string, bool> allTxdNames;
    for (const auto& kv : skins)
    {
        if (!kv.second.txd || !SkinEnabled(kv.first)) continue;
        std::string txd = ReadSkinFile(kv.first + ".txd");
        if (txd.size() < 12) continue;
        size_t before = g_SkinTextures.size();
        std::set<std::string> beforeKeys;
        if (kv.second.category == "toys" || kv.second.category == "environment")
            for (const auto& t : g_SkinTextures) beforeKeys.insert(t.first);
        ParseTxdTextures(kv.first, txd, &allTxdNames);
        for (const auto& t : g_SkinTextures)
            if (!beforeKeys.empty() || kv.second.category == "toys" ||
                kv.second.category == "environment")
                if (!beforeKeys.count(t.first) &&
                    (kv.second.category == "toys" ||
                     kv.second.category == "environment"))
                    g_ToysEnvTexNames.insert(t.first);
        g_TxdFilesLoaded++;
        VLog("TXD file %s [%s]%s dimuat ke cache: +%zu tekstur (total %zu)",
             kv.first.c_str(), kv.second.category.c_str(),
             kv.second.dff ? "" : " (txd_only, tanpa DFF pasangan)",
             g_SkinTextures.size() - before, g_SkinTextures.size());
    }
    for (const auto& kv : skins)
    {
        if (!kv.second.dff || !SkinEnabled(kv.first)) continue; // 0.9.4: dff+png tanpa txd ikut
        // Nama yang tersedia = semua TXD folder (global), bukan hanya
        // TXD pasangan nama model ini (0.9.7, lihat di atas).
        const std::map<std::string, bool>& txdNames = allTxdNames;
        // 0.9.3: pindai referensi tekstur DFF (chunk Texture 0x06 ->
        // string nama) dan laporkan nama yang TIDAK ada di TXD model
        // ini. Itu tersangka utama bagian putih polos (benson: 11 nama
        // custom hilang dari TXD-nya sendiri). Nama generik game
        // (vehicle*/remap*/carplate/*92interior*) dikecualikan karena
        // disediakan texdb game.
        std::string dff = ReadSkinFile(kv.first + ".dff");
        std::map<std::string, bool> missing;
        std::function<void(size_t, size_t)> walk = [&](size_t off, size_t end) {
            while (off + 12 <= end && off + 12 <= dff.size())
            {
                uint32_t type = Rd32(dff, off), size = Rd32(dff, off + 4);
                if (off + 12 + size > dff.size()) break;
                if (type == 0x06)
                {
                    size_t sub = off + 12, subEnd = off + 12 + size;
                    bool firstString = true;
                    while (sub + 12 <= subEnd)
                    {
                        uint32_t st2 = Rd32(dff, sub), ss2 = Rd32(dff, sub + 4);
                        if (sub + 12 + ss2 > dff.size()) break;
                        if (st2 == 0x02 && firstString)
                        {
                            std::string nm(dff.data() + sub + 12, ss2);
                            nm = nm.c_str();
                            firstString = false;
                            std::string low = ToLower(nm);
                            if (!low.empty())
                            {
                                if (kv.second.category == "toys" ||
                                    kv.second.category == "environment")
                                {
                                    auto& vec = g_ModelTexNames[kv.first];
                                    if (std::find(vec.begin(), vec.end(), low) == vec.end())
                                        vec.push_back(low);
                                }
                                bool genericOwner =
                                    low.rfind("vehicle", 0) == 0 ||
                                    low.rfind("remap", 0) == 0 ||
                                    low == "carplate" ||
                                    low.find("92interior") != std::string::npos;
                                if (!genericOwner)
                                    g_TexOwners[low].insert(kv.first);
                            }
                            bool generic = low.rfind("vehicle", 0) == 0 ||
                                           low.rfind("remap", 0) == 0 ||
                                           low == "carplate" ||
                                           low.find("92interior") != std::string::npos;
                            if (!nm.empty() && !generic && !txdNames.count(low) && !g_PngFiles.count(low))
                                missing[nm] = true;
                        }
                        if (ss2 == 0 && st2 != 0x02) break;
                        sub += 12 + ss2;
                    }
                }
                else if (type == 0x10 || type == 0x0E || type == 0x0F ||
                         type == 0x14 || type == 0x1A || type == 0x08 ||
                         type == 0x07 || type == 0x03)
                    walk(off + 12, off + 12 + size);
                if (size == 0) break;
                off += 12 + size;
            }
        };
        if (dff.size() >= 12) walk(0, dff.size());
        if (!missing.empty())
        {
            std::string list;
            for (const auto& m : missing)
            {
                if (!list.empty()) list += ",";
                list += m.first;
            }
            g_MissingTextures[kv.first] = list + " -> taruh <nama>.png di " +
                kv.second.category + "/" + kv.first + "/";
            VLog("TEKSTUR HILANG %s: %zu nama di DFF tidak ada di TXD/PNG: %s "
                 "(taruh <nama>.png di %s/%s/)",
                 kv.first.c_str(), missing.size(), list.c_str(),
                 kv.second.category.c_str(), kv.first.c_str());
            // 0.9.7: placeholder khusus environment/toys. Bukti freeze
            // laeroad01 menunjukkan tekstur environment yang balik NULL
            // bisa menggantung load dunia, beda dengan skin/vehicle
            // yang cuma putih. Nama yang benar-benar tidak ada di
            // TXD/PNG mana pun diberi tekstur checker 64x64 supaya
            // TexFind tidak pernah NULL untuk model env/toys.
            // env_placeholder=0 mematikan. Skin/vehicle/weapon tidak
            // disentuh (perilaku terbukti aman tidak berubah).
            if ((kv.second.category == "environment" ||
                 kv.second.category == "toys") &&
                ConfigInt("env_placeholder", 1))
            {
                for (const auto& m : missing)
                {
                    std::string key = ToLower(m.first);
                    if (g_SkinTextures.count(key)) continue;
                    SkinTexture ph; ph.w = 64; ph.h = 64;
                    ph.rgba.assign(64u * 64u * 4u, 255);
                    for (int y = 0; y < 64; y++)
                    for (int x = 0; x < 64; x++)
                    {
                        bool magenta = ((x / 8) + (y / 8)) % 2 == 0;
                        uint8_t* px = &ph.rgba[(y * 64 + x) * 4];
                        px[0] = magenta ? 255 : 64;
                        px[1] = magenta ? 0 : 64;
                        px[2] = magenta ? 255 : 64;
                        px[3] = 255;
                    }
                    g_SkinTextures[key] = std::move(ph);
                    g_ToysEnvTexNames.insert(key);
                    g_EnvPlaceholders++;
                    VLog("PLACEHOLDER env '%s' untuk model %s "
                         "(checker 64x64, env_placeholder=1)",
                         m.first.c_str(), kv.first.c_str());
                }
            }
        }
    }
    // 0.9.4: decode PNG sesudah TXD, nama sama = PNG menang.
    for (const auto& kv : g_PngFiles)
    {
        std::string data = ReadWholeFile(kv.second, 64u << 20);
        SkinTexture tex;
        if (data.empty() || !DecodePng(kv.first, data, tex)) continue;
        VLogV("PNG '%s' %dx%d dari %s%s", kv.first.c_str(), tex.w, tex.h,
             kv.second.c_str(),
             g_SkinTextures.count(kv.first) ? " (menimpa TXD)" : "");
        CapSkinTexture(tex, "PNG '" + kv.first + "'");
        g_PngTextures[kv.first] = std::to_string(tex.w) + "x" +
                                  std::to_string(tex.h);
        g_SkinTextures[kv.first] = std::move(tex);
        if (kv.second.find("/toys/") != std::string::npos ||
            kv.second.find("/environment/") != std::string::npos ||
            kv.second.find("/object/") != std::string::npos)
            g_ToysEnvTexNames.insert(kv.first);
    }
    LoadHudTextures(); // 0.9.20: HUD terakhir = prioritas tertinggi
    VLog("Tekstur skin siap: %zu nama (%zu dari PNG, %d HUD)",
         g_SkinTextures.size(), g_PngTextures.size(), g_HudTextures);
}

static void* CreateRwTexture(const std::string& lowerName, const SkinTexture& tex, bool hudClamp = false, bool mapTile = false)
{
    if (!g_RwRasterCreate || !g_RwRasterLock || !g_RwTextureCreate) return nullptr;
    // 0.9.38: jangan pernah upload raster setengah jadi ke GPU
    // driver mana pun (Mali/Adreno/PowerVR): dimensi POT hasil cap
    // + RGBA utuh wajib, selain itu fallback stok.
    if (tex.w <= 0 || tex.h <= 0 ||
        tex.rgba.size() < static_cast<size_t>(tex.w) * tex.h * 4)
        return nullptr;
    // flags: rwRASTERTYPETEXTURE(4) | rwRASTERFORMAT8888(0x0500)
    void* raster = g_RwRasterCreate(tex.w, tex.h, 32, 4 | 0x0500);
    VLogV("RwRasterCreate %s %dx%d -> %p", lowerName.c_str(), tex.w, tex.h, raster);
    if (!raster) return nullptr;
    uint8_t* pixels = g_RwRasterLock(raster, 0, 1); // lock write
    VLogV("RwRasterLock %s -> %p", lowerName.c_str(), pixels);
    if (!pixels) return nullptr;
    {
        // 0.9.28 map + 0.9.38 SEMUA tekstur: salin per baris memakai
        // stride raster bila masuk akal. Layout RwRaster 32/64-bit:
        // parent,cpPixels,palette,width,height,depth,stride ->
        // stride sesudah 3 pointer+3 int. Driver GPU boleh
        // mem-padding baris raster (alignment beda Mali/Adreno/
        // PowerVR); memcpy datar mengabaikan stride = stripe
        // garbled (bukti map 0.9.27). Stride == w*4 (kasus terbukti
        // Nezuko) hasil identik persis. Nilai tak masuk akal ->
        // fallback memcpy datar (perilaku lama terbukti).
        int32_t stride = 0;
        memcpy(&stride, static_cast<char*>(raster) +
               sizeof(void*) * 3 + sizeof(int32_t) * 3, 4);
        if (mapTile)
        {
            static std::atomic<bool> loggedStride{false};
            if (!loggedStride.exchange(true))
                VLog("MAP raster stride=%d w=%d (baris=%d byte)", stride, tex.w, tex.w * 4);
        }
        if (vloader_perf::StrideSane(stride, tex.w) && stride != tex.w * 4)
        {
            for (int y = 0; y < tex.h; y++)
                memcpy(pixels + static_cast<size_t>(y) * stride,
                       tex.rgba.data() + static_cast<size_t>(y) * tex.w * 4,
                       static_cast<size_t>(tex.w) * 4);
        }
        else
            memcpy(pixels, tex.rgba.data(),
                   static_cast<size_t>(tex.w) * tex.h * 4);
    }
    if (g_RwRasterUnlock) g_RwRasterUnlock(raster);
    void* texture = g_RwTextureCreate(raster);
    VLogV("RwTextureCreate %s -> %p", lowerName.c_str(), texture);
    if (texture && g_RwTextureSetName)
    {
        // UI22: custom HUD jangan bernama nama asli (polusi
        // dictionary, capture stok fist gagal selamanya).
        std::string texName = (hudClamp && !mapTile)
            ? vloader_live::HudCustomTextureName22(lowerName)
            : lowerName;
        g_RwTextureSetName(texture, texName.c_str());
    }
    if (texture)
    {
        // RwTexture.filterAddressing sesudah raster+dict+lInDictionary+name+mask.
        // Simbol RwTextureSetFilterMode tidak diekspor game, tulis langsung:
        // filter linear (2), addressing wrap/wrap.
        size_t off = sizeof(void*) * 2 + sizeof(void*) * 2 + 64;
        uint32_t addr = hudClamp ? 3u : 1u; // HUD sprite: clamp, anti bleed fist/ikon
        uint32_t fa = 2 | (addr << 8) | (addr << 12);
        memcpy(static_cast<char*>(texture) + off, &fa, 4);
    }
    return texture;
}

static void PinRwTexture(void* texture)
{
    if (!texture) return;
    // Cache kita menyimpan pointer RwTexture. Game bisa RwTextureDestroy
    // saat model/clump dibongkar; tanpa ref tambahan pointer cache jadi
    // dangling -> crash acak / tekstur putih saat model dimuat lagi.
    // Tambah ref setiap kali diserahkan ke game: destroy game mengurangi
    // ref ini, ref dasar dari pembuatan tetap menjaga tekstur hidup.
    if (g_RwTextureAddRef) { g_RwTextureAddRef(texture); return; }
    size_t off = sizeof(void*) * 4 + 64 + 4; // filterAddressing + 4
    __atomic_fetch_add(reinterpret_cast<int32_t*>(static_cast<char*>(texture) + off),
                       1, __ATOMIC_RELAXED); // 0.9.23: pin tanpa mutex
}

// 0.9.38: sesudah RwTexture dibuat + di-cache + di-pin, salinan
// RGBA CPU adalah duplikat murni (benson PNG saja puluhan MiB).
// Cache hit tidak pernah membaca RGBA lagi, dan pointer cache
// yang dangling tidak bisa diselamatkan salinan CPU juga.
// Bebaskan supaya RAM device lemah lega; w/h dipertahankan.
static void ReleaseCpuTexture(SkinTexture& tex)
{
    if (tex.rgba.empty()) return;
    g_CpuTextureBytesFreed.fetch_add(
        static_cast<long long>(tex.rgba.size()));
    std::vector<uint8_t>().swap(tex.rgba);
}


// ---------------------------------------------------------------- 0.9.24 lazy map
// Satu tile di-decode HANYA saat diminta (RwTextureRead/TexFind),
// RGBA CPU dibebaskan sesudah RwTexture dibuat, pointer Rw di-cache
// di HudEntry.rw. Tidak menunggu hud_ready (decode HUD eager) dan
// tidak menahan startup: radar hanya meminta tile sekitar pemain,
// pause map meminta tile yang ditampilkan.
static bool DecodeOneMapPng(HudEntry* e, SkinTexture& tex, int cap)
{
    struct stat st{};
    if (!StatPath(e->srcPath, st) || st.st_size <= 0 ||
        st.st_size > (64ll << 20))
    {
        VLog("MAP lazy '%s' PNG ditolak: ukuran file %lld byte",
             e->name.c_str(), static_cast<long long>(st.st_size));
        return false;
    }
    std::string data = ReadWholeFile(e->srcPath, 64u << 20);
    int pw = 0, ph = 0;
    if (!vloader_lazy::PngDimensions(
            reinterpret_cast<const uint8_t*>(data.data()), data.size(), pw, ph) ||
        pw > 4096 || ph > 4096)
    {
        VLog("MAP lazy '%s' PNG ditolak: dimensi IHDR %dx%d", e->name.c_str(), pw, ph);
        return false;
    }
    if (!DecodePng(e->name, data, tex)) return false;
    CapSkinTexture(tex, "MAP lazy PNG '" + e->name + "'", cap);
    return tex.w > 0 && tex.h > 0 &&
           tex.rgba.size() >= static_cast<size_t>(tex.w) * tex.h * 4;
}

static bool DecodeOneMapTxd(HudEntry* e, SkinTexture& tex, int cap)
{
    FILE* f = fopen(e->srcPath.c_str(), "rb");
    if (!f)
    {
        VLog("MAP lazy '%s' TXD tidak bisa dibuka: %s", e->name.c_str(), e->srcPath.c_str());
        return false;
    }
    // Cari header saja via fseek; file pack map TIDAK dibaca utuh.
    vloader_lazy::TxdTexInfo info;
    bool found = vloader_lazy::FindTxdTexture(f, e->name.c_str(), info);
    if (!found)
    {
        VLog("MAP lazy '%s' tidak ketemu di TXD %s", e->name.c_str(), e->srcPath.c_str());
        fclose(f);
        return false;
    }
    // DXT2=layout DXT3, DXT4=layout DXT5 (sama seperti ParseTxdTextures).
    int alphaMode = (info.d3d == 0x35545844 || info.d3d == 0x34545844) ? 1
                  : (info.d3d == 0x33545844 || info.d3d == 0x32545844) ? 2
                  : (info.d3d == 0x31545844) ? 0 : -1;
    {
        // 0.9.28: catat format sumber sekali per kombinasi, supaya
        // log berikutnya membuktikan format pack user (0.9.27 tidak
        // mencatatnya sama sekali).
        static std::mutex fmtMutex;
        static std::set<uint64_t> seenFmt;
        uint64_t key = (static_cast<uint64_t>(info.d3d) << 32) |
                       info.rasterFormat;
        std::lock_guard<std::mutex> lk(fmtMutex);
        if (!seenFmt.count(key))
        {
            seenFmt.insert(key);
            VLog("MAP TXD format '%s' %dx%d platform=%u raster=0x%X d3d=0x%X depth=%d levels=%d palette=%d dataSize=%u",
                 e->name.c_str(), info.w, info.h, info.platformId,
                 info.rasterFormat, info.d3d, info.depth, info.numLevels,
                 info.paletteBytes, info.dataSize);
        }
    }
    // FourCC tak dikenal (ETC/PVR/ATC mobile) jangan ditebak raw:
    // fallback tile stok lebih baik daripada stripe garbled.
    bool knownRaw = info.paletteBytes > 0 ||
        vloader_lazy::TxdRawBpp(info.rasterFormat, info.depth) > 0;
    if (alphaMode < 0 && !knownRaw)
    {
        VLog("MAP lazy '%s' TXD format tak dikenal raster=0x%X d3d=0x%X, fallback stok",
             e->name.c_str(), info.rasterFormat, info.d3d);
        fclose(f);
        return false;
    }
    uint64_t needed = vloader_lazy::TxdNeededBytes(info, info.paletteBytes > 0 ? -1 : alphaMode);
    if (!needed)
    {
        VLog("MAP lazy '%s' TXD ditolak: %dx%d d3d=0x%X dataSize=%u",
             e->name.c_str(), info.w, info.h, info.d3d, info.dataSize);
        fclose(f);
        return false;
    }
    std::vector<uint8_t> raw(static_cast<size_t>(needed));
    bool readOk = fseek(f, static_cast<long>(info.dataOff), SEEK_SET) == 0 &&
                  fread(raw.data(), 1, raw.size(), f) == raw.size();
    fclose(f);
    if (!readOk)
    {
        VLog("MAP lazy '%s' TXD gagal baca data level-0", e->name.c_str());
        return false;
    }
    tex.w = info.w; tex.h = info.h;
    // raw = [palette] rasterSize data (lihat TxdNeededBytes).
    bool ok = info.paletteBytes > 0
        ? DecodePalette(raw.data(), raw.size(), info.w, info.h,
                        info.paletteBytes, tex.rgba)
        : alphaMode >= 0
        ? DecodeDxt(raw.data() + 4, raw.size() - 4, info.w, info.h, alphaMode, tex.rgba)
        : DecodeRaw(raw.data() + 4, raw.size() - 4, info.w, info.h, info.rasterFormat, tex.rgba);
    raw.clear(); raw.shrink_to_fit();
    if (!ok)
    {
        VLog("MAP lazy '%s' TXD gagal decode %dx%d", e->name.c_str(), info.w, info.h);
        return false;
    }
    CapSkinTexture(tex, "MAP lazy TXD '" + e->name + "'", cap);
    return tex.w > 0 && tex.h > 0 &&
           tex.rgba.size() >= static_cast<size_t>(tex.w) * tex.h * 4;
}

// Panggil dengan g_MapMutex terpegang (0.9.29: BUKAN TexFindMutex,
// supaya decode map tidak memblokir TexFind model asli).
static void* ServeLazyMapLocked(HudEntry* e)
{
    void* cached = e->rw.load(std::memory_order_relaxed);
    if (cached) return cached;
    if (e->mapFailed.load(std::memory_order_relaxed)) return nullptr;
    if (!g_RwRasterCreate || !g_RwRasterLock || !g_RwTextureCreate)
        return nullptr; // RW belum siap: jangan tandai gagal, coba lagi nanti
    // 0.9.38 anti-burst ANR: maks N decode tile/100ms global
    // (semua jalur di bawah g_MapMutex). Ditunda BUKAN gagal:
    // pemanggil fallback stok frame ini, permintaan berikutnya
    // (Request per frame / sweep pause) mengganti tile-nya.
    {
        long long nowMs = std::chrono::duration_cast<std::chrono::milliseconds>(
            std::chrono::steady_clock::now().time_since_epoch()).count();
        if (!g_MapDecodeBudget.TryAcquire(nowMs, 100,
                                          g_MapDecodePer100ms.load()))
        {
            g_MapDecodeDeferred.fetch_add(1);
            return nullptr;
        }
    }
    auto t0 = std::chrono::steady_clock::now();
    SkinTexture tex;
    // Cap efektif dari budget byte: estimasi konservatif 512x512
    // sumber; tile berikutnya turun POT bila budget hampir habis.
    int cap = vloader_lazy::EffectiveMapCap(
        g_MapMaxSize.load(), 512, 512,
        g_MapBytes.load(), g_MapMaxBytes.load());
    bool ok = e->srcIsTxd ? DecodeOneMapTxd(e, tex, cap)
                          : DecodeOneMapPng(e, tex, cap);
    if (ok)
        for (size_t i = 3; i < tex.rgba.size(); i += 4) tex.rgba[i] = 255;
    void* rw = ok ? CreateRwTexture(e->name, tex, true, true) : nullptr;
    long long bytes = ok ? static_cast<long long>(tex.w) * tex.h * 4 : 0;
    int tw = tex.w, th = tex.h;
    // RGBA CPU dibebaskan SEKARANG; yang hidup hanya raster Rw/GPU.
    tex.rgba.clear(); tex.rgba.shrink_to_fit();
    long long ms = std::chrono::duration_cast<std::chrono::milliseconds>(
        std::chrono::steady_clock::now() - t0).count();
    g_MapDecodeMs.fetch_add(ms);
    if (ms > g_MapDecodeMaxMs.load()) g_MapDecodeMaxMs.store(ms);
    if (!rw)
    {
        e->mapFailed.store(true, std::memory_order_relaxed);
        g_MapFailed.fetch_add(1);
        VLog("MAP lazy '%s' GAGAL (%lld ms), fallback tekstur game, tidak di-retry sampai restart",
             e->name.c_str(), ms);
        return nullptr;
    }
    e->rw.store(rw, std::memory_order_release);
    // 0.9.29: jangan tulis g_RwTextureCache di sini (map mutex !=
    // TexFind mutex = race); cache tile adalah e->rw sendiri.
    int decodedNow = g_MapDecoded.fetch_add(1) + 1;
    g_MapBytes.fetch_add(bytes);
    // 0.9.38: log per tile (144 baris burst + flush di thread
    // game) -> ringkasan tiap 32 tile + tile terakhir. Detail
    // per tile tetap ada di verbose_log=1.
    if (g_VerboseLog || decodedNow % 32 == 0 ||
        decodedNow >= g_MapIndexed.load())
        VLog("MAP lazy '%s' %dx%d ter-decode: %lld ms, raster %lld byte (decoded=%d/%d map_bytes=%lld deferred=%d)",
             e->name.c_str(), tw, th, ms, bytes, decodedNow,
             g_MapIndexed.load(), g_MapBytes.load(),
             g_MapDecodeDeferred.load());
    return rw;
}

static std::mutex g_TexFindMutex;
static void* ServeEffectTexture(const char* name); // 0.9.30 definisi di bawah
// Beta 1.0 UI2: layani tekstur toys/environment di jalur RwTextureRead/
// GetTexture (sebelum texdb). Hanya nama kategori toys/env yang ada di
// cache dan prep sudah selesai; nama lain nullptr -> jalur asli persis.
// Panggil TANPA g_TexFindMutex terpegang.
static bool ModelTextureAllowed(std::string_view lower)
{
    if (!g_LiveModel.load()) return false;
    if (g_DisabledCount.load(std::memory_order_relaxed) == 0)
        return true;
    auto it = g_TexOwners.find(lower);
    if (it == g_TexOwners.end() || it->second.empty()) return true;
    for (const auto& owner : it->second)
        if (!ItemDisabled("model:" + owner) && SkinEnabled(owner))
            return true;
    return false;
}
static void* ServeToysEnvTexture(const char* name, bool viaTexDb)
{
    if (!name || !g_LiveModel.load() ||
        !g_PrepDone.load(std::memory_order_acquire)) return nullptr;
    char lowerBuf[64];
    int lowerLen = vloader_perf::LowerNameToBuffer(name, lowerBuf, sizeof(lowerBuf));
    if (lowerLen <= 0) return nullptr;
    std::string_view lower(lowerBuf, static_cast<size_t>(lowerLen));
    if (!g_ToysEnvTexNames.count(lower)) return nullptr;
    if (!ModelTextureAllowed(lower)) return nullptr;
    std::lock_guard<std::mutex> texLock(g_TexFindMutex);
    auto cached = g_RwTextureCache.find(lower);
    if (cached != g_RwTextureCache.end())
    {
        if (viaTexDb) g_ToysTexDbServed++; else g_ToysTexReadServed++;
        PinRwTexture(cached->second);
        return cached->second;
    }
    auto it = g_SkinTextures.find(lower);
    if (it == g_SkinTextures.end()) return nullptr;
    void* texture = CreateRwTexture(lowerBuf, it->second, false);
    if (!texture) return nullptr;
    g_RwTextureCache[std::string(lower)] = texture;
    if (viaTexDb) g_ToysTexDbServed++; else g_ToysTexReadServed++;
    VLog("ToysEnvTex '%s' -> tekstur Vloader via %s (sebelum texdb, Beta 1.0 UI2)",
         name, viaTexDb ? "GetTexture" : "RwTextureRead");
    PinRwTexture(texture);
    ReleaseCpuTexture(it->second);
    return texture;
}

// UI19 HUD stock capture: bukti UI18 James hud_raster_swap=0
// fail=696, log stok==ours persis untuk radar_*: sesudah tekstur
// custom kita dibuat, g_OrigRwTextureRead TIDAK bisa lagi
// mengembalikan stok -- texdb/dictionary/find-callback kita
// sendiri mengembalikan cache custom. Jadi stok WAJIB ditangkap
// sebelum custom pertama dibuat, dengan bypass supaya
// HookedTexFind/GetTexture tidak melayani cache kita selama
// orig read berjalan. Raster stok disimpan terpisah, jadi swap
// tetap bisa walau sprite hanya memegang objek kita.
static bool RwTextureNameMatches19(void* tex, const std::string& lower)
{
    if (!tex) return false;
    const char* name = reinterpret_cast<const char*>(tex) +
                       sizeof(void*) * 4; // raster+dict+link(2)
    std::string got;
    for (int i = 0; i < 32 && name[i]; i++)
    {
        unsigned char c = static_cast<unsigned char>(name[i]);
        if (c < 32 || c > 126) return false;
        got += static_cast<char>(std::tolower(c));
    }
    while (!got.empty() && got.back() == ' ') got.pop_back();
    return got == lower;
}
static std::string RwTextureNameField22(void* tex)
{
    if (!tex) return "(null)";
    const char* name = reinterpret_cast<const char*>(tex) +
                       sizeof(void*) * 4;
    std::string got;
    for (int i = 0; i < 32 && name[i]; i++)
    {
        unsigned char c = static_cast<unsigned char>(name[i]);
        got += (c >= 32 && c <= 126) ? (char)c : '?';
    }
    return got.empty() ? "(kosong)" : got;
}
static bool CaptureHudStock(HudEntry* e, void* stock, bool trusted = false)
{
    if (!e || e->isMap || e->stockCaptured || !stock) return false;
    void* ours = e->rw.load(std::memory_order_acquire);
    if (stock == ours) return false; // itu custom kita, bukan stok
    // UI21: trusted UI20 dicabut -- lookup saat dictionary
    // aktif bukan hud.txd mengembalikan tekstur lain (fist
    // stok segitiga play, lampu jalan jadi ikon fist).
    // Name-field WAJIB cocok, jalur apa pun.
    (void)trusted;
    if (!RwTextureNameMatches19(stock, e->name)) return false;
    void* raster = *reinterpret_cast<void**>(stock);
    if (!vloader_live::DecideHudStockCapture21(
            stock == ours, raster != nullptr,
            RwTextureNameMatches19(stock, e->name)))
        return false;
    e->stockRw = stock;
    e->stockRaster = raster;
    e->stockCaptured = true;
    PinRwTexture(stock); // anti Destroy: raster dipakai swap nanti
    g_HudStockCaptured.fetch_add(1);
    if (e->name == "fist" || e->name == "sitem16" ||
        e->name == "radardisc")
    {
        int32_t rw = 0, rh = 0;
        memcpy(&rw, static_cast<char*>(raster) + sizeof(void*) * 3, 4);
        memcpy(&rh, static_cast<char*>(raster) + sizeof(void*) * 3 + 4, 4);
        VLog("UI21 HUD stok '%s' tertangkap nama-cocok "
             "(stok=%p raster=%p %dx%d)", e->name.c_str(), stock,
             raster, rw, rh);
    }
    return true;
}
// Tangkap stok lewat orig read + bypass. Panggil SEBELUM
// CreateRwTexture custom pertama untuk nama ini.
static void EnsureHudStockCaptured(HudEntry* e)
{
    if (!e || e->isMap || e->stockCaptured) return;
    // UI25: fist di-skip total (stok tidak terjangkau, bukti
    // UI24); jangan lookup cloud1 berulang / log spam.
    if (!vloader_live::HudItemToggleable25(e->name)) return;
    if (g_HudStockCaptureBypass.load()) return; // anti rekursi
    // UI21: retry saat game sendiri meminta nama ini (momen
    // dictionary HUD aktif), throttle 2 detik per entri.
    long long nowMs = std::chrono::duration_cast<std::chrono::milliseconds>(
        std::chrono::steady_clock::now().time_since_epoch()).count();
    long long last = e->lastCaptureTryMs.load();
    if (last && nowMs - last < 2000) return;
    e->lastCaptureTryMs.store(nowMs);
    // UI20: coba case persis permintaan game dulu (siteM16,
    // radar_CJ), lalu lowercase; jalur texdb trampoline +
    // rantai callback asli + orig read, semua dengan bypass
    // supaya cache kita tidak dilayani. Hasil untuk nama
    // persis itu dipercaya (name-field stok tidak wajib cocok).
    std::vector<std::string> cand;
    if (!e->requestedName.empty()) cand.push_back(e->requestedName);
    if (cand.empty() || cand[0] != e->name) cand.push_back(e->name);
    g_HudStockCaptureBypass.store(true);
    // UI23: dictionary RW aktif DULU, bypass texdb. Bukti UI22:
    // texdb('fist') dan RwTextureRead('fist') sama-sama
    // mengembalikan tekstur 'cloud1' (texdb dicek duluan di
    // RwTextureRead, jadi dictionary hud tidak pernah dicari).
    // Saat game sendiri meminta fist (CHud::Initialise, current
    // txd = hud), FindNamedTexture di dictionary aktif
    // mengembalikan stok fist asli. Nama-cocok tetap wajib,
    // swap tetap hanya objek kita: lampu jalan aman.
    if (!g_RwTexDictResolved.exchange(true))
    {
        void* handle = aml->GetLibHandle("libGTASA.so");
        if (handle)
        {
            g_RwTexDictGetCurrent = ResolveSym<RwTexDictGetCurrentFn>(
                handle, "_Z25RwTexDictionaryGetCurrentv");
            if (!g_RwTexDictGetCurrent)
                g_RwTexDictGetCurrent = ResolveSym<RwTexDictGetCurrentFn>(
                    handle, "RwTexDictionaryGetCurrent");
            g_RwTexDictFindNamed = ResolveSym<RwTexDictFindNamedFn>(
                handle, "_Z31RwTexDictionaryFindNamedTextureP15RwTexDictionaryPKc");
            if (!g_RwTexDictFindNamed)
                g_RwTexDictFindNamed = ResolveSym<RwTexDictFindNamedFn>(
                    handle, "RwTexDictionaryFindNamedTexture");
        }
        VLog("UI24 RwTexDictionary GetCurrent=%p FindNamed=%p",
             reinterpret_cast<void*>(g_RwTexDictGetCurrent),
             reinterpret_cast<void*>(g_RwTexDictFindNamed));
    }
    if (g_RwTexDictFindNamed)
    {
        // UI24: kumpulkan dictionary kandidat -- current RW +
        // dictionary milik stok HUD lain yang sudah tertangkap
        // (72/74 di James, mis. sitem16/radardisc dari hud.txd;
        // field dict = pointer kedua RwTexture). Jalur kedua
        // tidak butuh GetCurrent sama sekali. Nama-cocok tetap
        // wajib di CaptureHudStock, swap hanya objek kita.
        std::vector<void*> dicts;
        if (g_RwTexDictGetCurrent)
        {
            void* cur = g_RwTexDictGetCurrent();
            if (cur) dicts.push_back(cur);
        }
        for (auto& kv : g_HudIndex)
        {
            HudEntry& o = kv.second;
            if (!o.stockCaptured || !o.stockRw || &o == e) continue;
            void* d = reinterpret_cast<void**>(o.stockRw)[1];
            if (!d) continue;
            bool seen = false;
            for (void* x : dicts) if (x == d) { seen = true; break; }
            if (!seen) dicts.push_back(d);
            if (dicts.size() >= 8) break;
        }
        for (void* dict : dicts)
        {
            if (e->stockCaptured) break;
            for (const std::string& nm : cand)
            {
                void* fromDict = g_RwTexDictFindNamed(dict, nm.c_str());
                if (e->name == "fist" || e->name == "radar_toreno")
                    VLog("UI24 HUD capture '%s' via dictionary('%s') dict=%p -> %p "
                         "name-field='%s' ours=%p",
                         e->name.c_str(), nm.c_str(), dict, fromDict,
                         RwTextureNameField22(fromDict).c_str(),
                         e->rw.load(std::memory_order_acquire));
                if (CaptureHudStock(e, fromDict)) break;
            }
        }
    }
    for (const std::string& nm : cand)
    {
        if (e->stockCaptured) break;
        void* fromTexDb = g_OrigTexDbGetTexture
                              ? g_OrigTexDbGetTexture(nm.c_str())
                              : nullptr;
        if (e->name == "fist" || e->name == "radar_toreno")
            VLog("UI24 HUD capture '%s' via texdb('%s') -> %p "
                 "name-field='%s' ours=%p",
                 e->name.c_str(), nm.c_str(), fromTexDb,
                 RwTextureNameField22(fromTexDb).c_str(),
                 e->rw.load(std::memory_order_acquire));
        if (CaptureHudStock(e, fromTexDb, true)) break;
        // UI21: rantai callback TIDAK dipakai capture -- ia
        // mencari di dictionary aktif (bisa generic/lampu
        // jalan) dan fallback-nya mengembalikan tekstur lain.
        void* fromRead = g_OrigRwTextureRead
                             ? g_OrigRwTextureRead(nm.c_str(), nullptr)
                             : nullptr;
        if (e->name == "fist" || e->name == "radar_toreno")
            VLog("UI24 HUD capture '%s' via RwTextureRead('%s') "
                 "-> %p name-field='%s' ours=%p",
                 e->name.c_str(), nm.c_str(), fromRead,
                 RwTextureNameField22(fromRead).c_str(),
                 e->rw.load(std::memory_order_acquire));
        if (CaptureHudStock(e, fromRead, true)) break;
    }
    g_HudStockCaptureBypass.store(false);
    if (!e->stockCaptured &&
        (e->name == "fist" || e->name == "sitem16" ||
         e->name == "font1" || e->name == "radardisc"))
        VLog("UI20 HUD stok '%s' BELUM tertangkap (requested=%s) -- "
             "swap akan gagal, ini bukti penentunya",
             e->name.c_str(), e->requestedName.c_str());
}
static void* HookedTexFind(const char* name)
{
    // 0.9.19: streaming thread bisa memanggil TexFind bersamaan;
    // cache RwTexture + pin refcount harus satu giliran.
    // 0.9.29: unique_lock supaya panggilan TexFind ASLI di bawah
    // berjalan TANPA mutex (model asli tidak ikut stall/putih).
    std::unique_lock<std::mutex> texLock(g_TexFindMutex);
    // 0.8.1 diag: catat 50 TexFind pertama (hit maupun miss) supaya
    // urutan load tekstur saat loading kelihatan di log.
    static int diagTexFindCount = 0;
    if (name && diagTexFindCount < 50)
    {
        diagTexFindCount++;
        VLogV("DIAG TexFind #%d '%s'", diagTexFindCount, name);
    }
    char lowerBuf[64];
    int lowerLen = name ? vloader_perf::LowerNameToBuffer(
                              name, lowerBuf, sizeof(lowerBuf)) : -1;
    if (lowerLen > 0)
    {
        // 0.9.38 jalur panas tanpa alokasi: buffer stack +
        // string_view lookup (less<> transparan). Dulu std::string
        // lower + 3x tree lookup beralokasi tiap tekstur game.
        std::string_view lower(lowerBuf, static_cast<size_t>(lowerLen));
        // HUD hanya sesudah hud_ready (0.9.38 race fix: sebelum itu
        // thread latar masih menulis g_HudSkinTextures); model
        // hanya sesudah prep_done (thread latar selesai menulis).
        auto hudIt = (g_LiveHudMap.load() &&
                      !g_HudStockCaptureBypass.load() &&
                      !ItemDisabled("hud:" + std::string(lower)) &&
                      g_HudReady.load(std::memory_order_acquire))
                         ? g_HudSkinTextures.find(lower)
                         : g_HudSkinTextures.end();
        bool isHud = hudIt != g_HudSkinTextures.end();
        auto it = isHud ? hudIt
                  : ((ModelTextureAllowed(lower) &&
                      g_PrepDone.load(std::memory_order_acquire))
                         ? g_SkinTextures.find(lower)
                         : g_SkinTextures.end());
        bool found = isHud || it != g_SkinTextures.end();
        if (found)
        {
            auto cached = g_RwTextureCache.find(lower);
            if (cached != g_RwTextureCache.end())
            {
                // 0.9.8: cache hit sebelumnya diam; catat sekali per
                // nama supaya tekstur env yang terlayani kelihatan.
                static std::unordered_set<uint64_t> loggedCache;
                uint64_t lh = HudHash(lowerBuf);
                if (!loggedCache.count(lh) && loggedCache.size() < 1000)
                {
                    loggedCache.insert(lh);
                    VLog("TexFind '%s' -> tekstur Vloader (cache)", name);
                }
                if (isHud) { g_HudServed++;
                    // UI21: capture di luar mutex (orig read bisa
                    // masuk HookedTexFind lagi).
                    texLock.unlock();
                    EnsureHudStockCaptured(FindHudEntry(name));
                    texLock.lock();
                }
                PinRwTexture(cached->second);
                return cached->second;
            }
            VLog("TexFind '%s' -> tekstur Vloader", name);
            if (isHud) EnsureHudStockCaptured(FindHudEntry(name));
            void* texture = CreateRwTexture(lowerBuf, it->second, isHud);
            if (texture)
            {
                if (isHud) { g_HudServed++; VLog("TexFind HUD '%s' -> tekstur Vloader (awal, sebelum sprite game)", name); }
                g_RwTextureCache[std::string(lower)] = texture;
                if (isHud)
                {
                    // Samakan cache RwRead supaya tidak buat dua kali,
                    // lalu salinan CPU boleh dibebaskan (0.9.38).
                    if (HudEntry* e = FindHudEntry(name))
                        if (!e->isMap)
                        {
                            e->rw.store(texture, std::memory_order_release);
                            e->customRaster = *reinterpret_cast<void**>(texture);
                            e->hudShowingCustom = true;
                        }
                }
                PinRwTexture(texture);
                ReleaseCpuTexture(it->second);
                return texture;
            }
            VLog("TexFind '%s' gagal buat RwTexture, fallback game", name);
        }
    }
    // 0.9.24: tile map juga bisa diminta lewat TexFind (texdb miss).
    // 0.9.29: hanya tile yang SUDAH ter-decode latar yang dilayani
    // di sini; decode sinkron di TexFind ikut memblokir streaming.
    if (name && g_MapLazy.load() && g_LiveHudMap.load())
    {
        HudEntry* e = FindHudEntry(name);
        if (e && e->isMap)
        {
            void* tex = e->rw.load(std::memory_order_acquire);
            if (tex)
            {
                g_HudServed++; g_MapServed++;
                PinRwTexture(tex);
                return tex;
            }
        }
    }
    texLock.unlock(); // 0.9.29: asli tanpa mutex kita
    if (void* fx = ServeEffectTexture(name)) return fx; // 0.9.30
    // Beta 1.0 UI6: panggil rantai callback asli terakhir->awal.
    // Snapshot di bawah mutex rantai, panggilan tanpa mutex kita.
    vloader_texfind::Chain chain;
    {
        std::lock_guard<std::mutex> lk(g_TexFindChainMutex);
        chain = g_TexFindChain;
    }
    int servedBy = -1;
    void* orig = chain.Call(name, &servedBy);
    if (orig && servedBy >= 0 &&
        servedBy < static_cast<int>(chain.size()) - 1)
    {
        // Callback lama (mis. SA-MP) menyelamatkan nama yang
        // callback utama gagal: bukti penentu UI6, catat sekali/nama.
        g_TexFindChainServed++;
        static std::unordered_set<uint64_t> loggedChain;
        static std::mutex loggedChainMutex;
        uint64_t lh = name ? HudHash(name) : 0;
        std::lock_guard<std::mutex> lk(loggedChainMutex);
        if (name && !loggedChain.count(lh) && loggedChain.size() < 300)
        {
            loggedChain.insert(lh);
            VLog("TexFind chain '%s' -> callback lama #%d/%zu (UI6, stok SA-MP diselamatkan)",
                 name, servedBy, chain.size());
        }
    }
    if (name && !orig)
    {
        // Beta 1.0 UI7: hasil sudah NULL (material putih), baru
        // fallback boleh jalan -- nama yang sudah berwarna tidak
        // pernah menyentuh jalur ini, regresi UI6 tidak disentuh.
        // Bukti UI6 James: 'HelmetMap2' miss di kedua callback
        // asli; tekstur stoknya 'helmetmap2' lowercase di
        // MatClothes.txd. Retry: rantai lowercase, lalu texdb
        // asli exact+lowercase (trampoline, bukan hook kita).
        int fbBy = -1;
        orig = chain.CallLower(name, &fbBy);
        const char* fbHow = orig ? "rantai lowercase" : nullptr;
        if (!orig && g_OrigTexDbGetTexture)
        {
            orig = g_OrigTexDbGetTexture(name);
            if (orig) fbHow = "texdb exact";
            else
            {
                char lower[64];
                if (vloader_texfind::Chain::MakeLower(name, lower, sizeof(lower)))
                {
                    orig = g_OrigTexDbGetTexture(lower);
                    if (orig) fbHow = "texdb lowercase";
                }
            }
        }
        if (orig)
        {
            g_TexFindFallbackServed++;
            PinRwTexture(orig);
            static std::unordered_set<uint64_t> loggedFb;
            static std::mutex loggedFbMutex;
            uint64_t lh = HudHash(name);
            std::lock_guard<std::mutex> lk(loggedFbMutex);
            if (!loggedFb.count(lh) && loggedFb.size() < 300)
            {
                loggedFb.insert(lh);
                VLog("TexFind fallback '%s' -> %s (UI7, stok diselamatkan)",
                     name, fbHow);
            }
        }
    }
    if (name)
    {
        // 0.9.3: catat hasil unik per nama (vloader/game/null) supaya
        // jelas tekstur mana yang diminta game dan siapa yang melayani.
        static std::unordered_set<uint64_t> loggedReq;
        uint64_t lh = HudHash(name);
        if (g_DiagTexLog.load() &&
            !loggedReq.count(lh) && loggedReq.size() < 1000)
        {
            loggedReq.insert(lh);
            VLog("TexFind req '%s' -> %s", name, orig ? "game" : "NULL (putih)");
        }
    }
    if (name && !orig)
    {
        // Catat hanya nama yang tidak ada di TXD Vloader DAN tidak
        // ditemukan game (sekali per nama): ini daftar tersangka
        // tekstur putih polos. Kalau semua miss dicatat, cap 300 akan
        // habis oleh tekstur dunia biasa sebelum model Vloader di-spawn.
        static std::unordered_set<uint64_t> loggedMiss;
        uint64_t lh = HudHash(name);
        // Beta 1.0 UI2: miss selalu dicatat sekali per nama (cap 300)
        // supaya tersangka tekstur putih kelihatan tanpa diag_hooks.
        if (!loggedMiss.count(lh) && loggedMiss.size() < 300)
        {
            loggedMiss.insert(lh);
            VLog("TexFind miss '%s' -> game %p (tidak ada di TXD Vloader)",
                 name, orig);
        }
    }
    return orig;
}


// ---------------------------------------------------------------- 0.9.30 effect loader
// Bukti referensi libEffectLoader.so (net.shiki.effectloader
// v1.2.6, ARM32, Ghidra 2026-12-17): hook FxManager_c::
// LoadFxProject(char*) + LoadFxSystemBP(char*,uint) +
// TextureDatabaseRuntime::GetTexture(const char*). Di
// LoadFxProject: SEBELUM asli, scan rekursif "png" di
// <dataPath>models/effects -> stbi_load -> RwTexture ->
// RwTexDictionaryAddTexture(FX dict) + map nama; panggil asli;
// sesudah sukses scan "fxs": baris pertama harus
// FX_SYSTEM_DATA:, lalu LoadFxSystemBP(manager, path,
// OpenFile(path,"rb")) dan CloseFile. GetTexture: nama
// dinormalisasi (lower, '\'->'/'), map hit dilayani sebelum
// texdb. TIDAK ada effects.fxp/particle.txd/effectsPC.txd di
// referensi (string tidak ditemukan): .fxp tidak diganti.
// Adaptasi Vloader (regresi terkunci tidak disentuh):
// folder vloader/effect/ (+ alias effects/), PNG/TXD di-decode
// thread latar cap 1024, dilayani lewat GetTexture +
// RwTextureRead + TexFind (jalur terbukti HUD), FXS dimuat
// sesudah LoadFxProject asli sukses. Mutex effect sendiri;
// tidak pernah menahan mutex TexFind/map saat decode/asli.
static std::map<std::string, std::string> g_EffectPngFiles; // nama -> path
static std::map<std::string, std::string> g_EffectTxdFiles; // file -> path
static std::vector<std::string> g_EffectFxsFiles;
static std::vector<std::string> g_EffectFxpFiles;
static std::unordered_set<std::string> g_EffectNames; // nama PNG (scan sinkron)
static std::map<std::string, SkinTexture, std::less<>> g_EffectTextures;
static std::map<std::string, void*, std::less<>> g_EffectRwCache;
static std::mutex g_EffectMutex;
static std::atomic<bool> g_EffectReady{false};
static std::atomic<bool> g_EffectScanDone{false};
static std::atomic<bool> g_EffectFxsDone{false};
static std::atomic<int> g_EffectServed{0};
static std::atomic<int> g_EffectProjectCalls{0};
static std::atomic<int> g_EffectSystemCalls{0};
static std::atomic<int> g_EffectFxsLoaded{0};
static std::atomic<int> g_EffectFxsFailed{0};
static bool g_EffectHookInstalled = false;
static bool g_EffectSystemHookInstalled = false;
static std::atomic<int> g_EffectFxpApplied{0};
static std::atomic<int> g_EffectFxpValid{0};
static std::atomic<int> g_EffectFxpSystems{0};
static std::atomic<long long> g_EffectFxpBytes{0};

static void ScanEffectDir(const std::string& dirPath, int depth)
{
    DIR* dir = opendir(dirPath.c_str());
    if (!dir) return;
    struct dirent* entry = nullptr;
    while ((entry = readdir(dir)) != nullptr)
    {
        std::string name = entry->d_name;
        if (name == "." || name == "..") continue;
        std::string full = Join(dirPath, name);
        if (depth > 0 && IsDir(full)) { ScanEffectDir(full, depth - 1); continue; }
        if (!IsFile(full)) continue;
        switch (vloader_effect::ClassifyFile(name))
        {
        case vloader_effect::FileKind::kPng: {
            std::string key = vloader_effect::TextureNameFromPath(name);
            if (!key.empty()) { g_EffectPngFiles[key] = full; g_EffectNames.insert(key); }
            break; }
        case vloader_effect::FileKind::kTxd:
            g_EffectTxdFiles[ToLower(name)] = full; break;
        case vloader_effect::FileKind::kFxs:
            g_EffectFxsFiles.push_back(full); break;
        case vloader_effect::FileKind::kFxp:
            g_EffectFxpFiles.push_back(full); break;
        default: break;
        }
    }
    closedir(dir);
}

// Scan nama saja (murah, sinkron OnModLoad) supaya hook tahu
// nama effect sebelum decode latar selesai.
static void ScanEffectNames()
{
    if (g_EffectScanDone.exchange(true)) return;
    // UI8: scan selalu; serve digerbang g_LiveEffect.
    ScanEffectDir(Join(g_VloaderDir, "effect"), 3);
    ScanEffectDir(Join(g_VloaderDir, "effects"), 3);
    std::sort(g_EffectFxsFiles.begin(), g_EffectFxsFiles.end());
    g_EffectFxsFiles.erase(std::unique(g_EffectFxsFiles.begin(),
                                       g_EffectFxsFiles.end()),
                           g_EffectFxsFiles.end());
    VLog("EFFECT scan: %zu PNG, %zu TXD, %zu FXS, %zu FXP (fxp hanya dicatat, tidak diganti) di vloader/effect/",
         g_EffectPngFiles.size(), g_EffectTxdFiles.size(),
         g_EffectFxsFiles.size(), g_EffectFxpFiles.size());
    for (const auto& f : g_EffectFxsFiles) VLog("EFFECT FXS terdaftar: %s", f.c_str());
    if (g_EffectPngFiles.empty() && g_EffectTxdFiles.empty())
        g_EffectReady.store(true);
}


// 0.9.34 FXP loader TANPA hook FX. Bukti log 0.9.31: game
// memanggil LoadFxProject('models\\effects.fxp') relatif.
// Jalur teraman: salin vloader/effect/effects.fxp tervalidasi
// ke <dataPath>/models/effects.fxp pada OnModLoad (sebelum
// loading), paritas override file longgar timecyc. Tanpa hook
// LoadFxProject/LoadFxSystemBP (jalur crash 0.9.30/0.9.31),
// tanpa OpenFile path absolut monetloader (ditolak game).
// File lama di tujuan di-backup .vloader-bak sekali; marker
// hash mencatat salinan kita. effect_fxp=0 / file hilang /
// tidak valid -> backup dipulihkan atau salinan kita dihapus,
// stok (OBB) kembali dipakai. Nama selain effects.fxp diabaikan.
static void ApplyEffectFxp()
{
    if (g_DataPath.empty()) return;
    std::string dstDir = Join(g_DataPath, "models");
    std::string dst = Join(dstDir, "effects.fxp");
    std::string bak = dst + ".vloader-bak";
    std::string marker = dst + ".vloader-src";
    std::string src;
    for (const auto& f : g_EffectFxpFiles)
    {
        std::string base = ToLower(f.substr(f.find_last_of('/') + 1));
        if (base == "effects.fxp") { src = f; break; }
        VLog("EFFECT FXP diabaikan (nama harus effects.fxp): %s", f.c_str());
    }
    std::string content;
    int systems = 0;
    bool valid = false;
    if (!src.empty() && g_LiveEffect.load() &&
        !ItemDisabled("effect:effects.fxp") && ConfigInt("effect_fxp", 1))
    {
        struct stat st{};
        if (StatPath(src, st) && st.st_size > (16ll << 20))
            VLog("EFFECT FXP ditolak >16MiB: %s", src.c_str());
        else
        {
            content = ReadWholeFile(src, 16u << 20);
            valid = vloader_effect::IsFxpProject(content, &systems);
            if (!valid)
                VLog("EFFECT FXP ditolak (bukan FX_PROJECT_DATA utuh): %s", src.c_str());
        }
    }
    g_EffectFxpValid.store(valid ? 1 : 0);
    g_EffectFxpSystems.store(valid ? systems : 0);
    g_EffectFxpBytes.store(valid ? (long long)content.size() : 0);
    if (!valid)
    {
        // Kembalikan stok: backup menang; tanpa backup, hapus
        // hanya bila isi tujuan persis salinan kita (marker).
        if (IsFile(bak))
        {
            std::string orig = ReadWholeFile(bak, 16u << 20);
            if (!orig.empty() && WriteWholeFile(dst, orig))
            { remove(bak.c_str()); remove(marker.c_str());
              VLog("EFFECT FXP stok dipulihkan dari backup"); }
        }
        else if (IsFile(marker) && IsFile(dst))
        {
            std::string cur = ReadWholeFile(dst, 16u << 20);
            char want[32];
            std::snprintf(want, sizeof(want), "%llx",
                (unsigned long long)vloader_effect::Fnv1a64(cur));
            if (ReadWholeFile(marker, 256).find(want) != std::string::npos)
            { remove(dst.c_str()); remove(marker.c_str());
              VLog("EFFECT FXP salinan Vloader dihapus, stok kembali"); }
        }
        g_EffectFxpApplied.store(0);
        return;
    }
    MkdirRecursive(dstDir);
    std::string cur = IsFile(dst) ? ReadWholeFile(dst, 16u << 20) : "";
    if (cur != content)
    {
        if (!cur.empty() && !IsFile(bak) && !IsFile(marker))
            WriteWholeFile(bak, cur);
        if (!WriteWholeFile(dst, content))
        {
            VLog("EFFECT FXP GAGAL salin ke %s, stok dipakai", dst.c_str());
            g_EffectFxpApplied.store(0);
            return;
        }
    }
    char hash[32];
    std::snprintf(hash, sizeof(hash), "%llx\n",
        (unsigned long long)vloader_effect::Fnv1a64(content));
    WriteWholeFile(marker, hash);
    g_EffectFxpApplied.store(1);
    VLog("EFFECT FXP diterapkan: %s -> %s (%zu byte, %d sistem, tanpa hook FX)",
         src.c_str(), dst.c_str(), content.size(), systems);
    FlushLog();
}

// Decode latar prioritas rendah: TXD dulu, PNG menang nama sama.
static void LoadEffectTextures()
{
    // UI8: decode selalu di latar; serve digerbang g_LiveEffect.
    auto t0 = std::chrono::steady_clock::now();
    std::map<std::string, SkinTexture, std::less<>> decoded;
    for (const auto& kv : g_EffectTxdFiles)
    {
        struct stat st{};
        if (StatPath(kv.second, st) && st.st_size > (32ll << 20))
        { VLog("EFFECT TXD %s >32MiB dilewati", kv.first.c_str()); continue; }
        std::string data = ReadWholeFile(kv.second, 64u << 20);
        if (data.size() < 12) continue;
        ParseTxdTextures("effect/" + kv.first, data, nullptr, true, &decoded);
    }
    for (const auto& kv : g_EffectPngFiles)
    {
        std::string data = ReadWholeFile(kv.second, 64u << 20);
        SkinTexture tex;
        if (data.empty() || !DecodePng(kv.first, data, tex)) continue;
        CapSkinTexture(tex, "EFFECT PNG '" + kv.first + "'");
        decoded[kv.first] = std::move(tex);
    }
    {
        std::lock_guard<std::mutex> lk(g_EffectMutex);
        g_EffectTextures = std::move(decoded);
        for (const auto& kv : g_EffectTextures) g_EffectNames.insert(kv.first);
    }
    g_EffectReady.store(true, std::memory_order_release);
    VLog("EFFECT decode latar selesai: %zu tekstur dalam %lld ms",
         g_EffectTextures.size(),
         (long long)std::chrono::duration_cast<std::chrono::milliseconds>(
             std::chrono::steady_clock::now() - t0).count());
    FlushLog();
}

// Layani tekstur effect untuk nama permintaan game, atau
// nullptr (fallback asli). Pin +1 ref seperti HUD/model.
static void* ServeEffectTexture(const char* name)
{
    // 0.9.38 race+perf: gerbang ready DULU (acquire). Dulu
    // g_EffectNames.count() dibaca tanpa mutex sementara thread
    // latar insert nama (data race UB). Sesudah ready, set nama
    // tidak dimutasi lagi. Normalisasi buffer stack, lookup
    // string_view tanpa alokasi di jalur panas semua tekstur.
    if (!name || !g_LiveEffect.load() ||
        !g_EffectReady.load(std::memory_order_acquire))
        return nullptr;
    char keyBuf[40];
    int keyLen = vloader_effect::NormalizeRequestNameToBuffer(
        name, keyBuf, sizeof(keyBuf));
    if (keyLen <= 0) return nullptr;
    std::string_view key(keyBuf, static_cast<size_t>(keyLen));
    if (ItemDisabled("effect:" + std::string(key))) return nullptr;
    void* tex = nullptr;
    {
        std::lock_guard<std::mutex> lk(g_EffectMutex);
        auto cached = g_EffectRwCache.find(key);
        if (cached != g_EffectRwCache.end()) tex = cached->second;
        else
        {
            auto it = g_EffectTextures.find(key);
            if (it == g_EffectTextures.end()) return nullptr;
            tex = CreateRwTexture(keyBuf, it->second, false);
            if (!tex) return nullptr;
            g_EffectRwCache[std::string(key)] = tex;
            ReleaseCpuTexture(it->second);
            VLog("EFFECT tekstur '%s' -> RwTexture Vloader", keyBuf);
        }
    }
    g_EffectServed++;
    PinRwTexture(tex);
    return tex;
}

using FxLoadProjectFn = int (*)(void*, char*);
using FxLoadSystemFn = void (*)(void*, char*, uint32_t);
using FxOpenFileFn = uint32_t (*)(const char*, const char*);
using FxCloseFileFn = void (*)(uint32_t);
using FxReadLineFn = int (*)(uint32_t, char*, int);
static FxLoadProjectFn g_OrigLoadFxProject = nullptr;
static FxLoadSystemFn g_OrigLoadFxSystemBP = nullptr;
static FxOpenFileFn g_FxOpenFile = nullptr;
static FxCloseFileFn g_FxCloseFile = nullptr;
static FxReadLineFn g_FxReadLine = nullptr;

static void HookedLoadFxSystemBP(void* mgr, char* path, uint32_t file)
{
    // 0.9.31 guard: crash 0.9.30 PC=0 sesudah LoadFxProject;
    // jangan pernah teruskan mgr/path/file null ke asli.
    if (!mgr || !path || file == 0 || file == 0xFFFFFFFFu)
    {
        VLog("EFFECT LoadFxSystemBP DITOLAK mgr=%p path=%p file=%u (guard 0.9.31)",
             mgr, (void*)path, file);
        FlushLog();
        return;
    }
    int n = ++g_EffectSystemCalls;
    if (n <= 20)
        VLog("EFFECT LoadFxSystemBP #%d '%s' file=%u", n,
             path ? path : "(null)", file);
    if (g_OrigLoadFxSystemBP) g_OrigLoadFxSystemBP(mgr, path, file);
}

// Sesudah proyek FX asli sukses: muat tiap .fxs user sekali,
// paritas referensi (validasi header, OpenFile game, lalu
// LoadFxSystemBP asli, CloseFile). Path absolut folder
// monetloader: bila OpenFile game menolak, dicatat gagal dan
// game tetap jalan stok (tidak crash, tidak ditebak).
static void LoadEffectFxsFiles(void* mgr)
{
    if (g_EffectFxsDone.exchange(true)) return;
    if (g_EffectFxsFiles.empty()) return;
    // 0.9.31: .fxs MATI secara bawaan (effect_fxs=0). Bukti
    // 0.9.30 Nezuko: teargas.fxs merujuk tekstur memek1 yang
    // tidak ada (0 PNG), OpenFile path absolut monetloader
    // ditolak game (return 0), lalu crash PC=0/freeze loading.
    // Jalur tekstur PNG/TXD tetap jalan tanpa .fxs.
    if (!ConfigInt("effect_fxs", 0))
    {
        VLog("EFFECT FXS dilewati: effect_fxs=0 (bawaan aman 0.9.31), %zu file tidak dimuat",
             g_EffectFxsFiles.size());
        FlushLog();
        return;
    }
    if (!mgr || !g_OrigLoadFxSystemBP || !g_FxOpenFile || !g_FxCloseFile)
    {
        VLog("EFFECT FXS tidak dimuat: mgr/simbol tidak lengkap mgr=%p", mgr);
        g_EffectFxsFailed += (int)g_EffectFxsFiles.size();
        FlushLog();
        return;
    }
    for (const std::string& path : g_EffectFxsFiles)
    {
        std::string content = ReadWholeFile(path, 1u << 20);
        size_t nl = content.find('\n');
        std::string first = nl == std::string::npos ? content : content.substr(0, nl);
        if (!vloader_effect::IsFxsHeader(first))
        {
            VLog("EFFECT FXS ditolak (baris pertama bukan FX_SYSTEM_DATA:): %s", path.c_str());
            g_EffectFxsFailed++;
            continue;
        }
        // Validasi tekstur rujukan harus ada di folder effect.
        std::string missing;
        for (const std::string& tex : vloader_effect::ExtractFxsTextures(content))
            if (!g_EffectNames.count(tex))
                missing += (missing.empty() ? "" : ",") + tex;
        if (!missing.empty())
        {
            VLog("EFFECT FXS ditolak, tekstur rujukan tidak ada di vloader/effect/: %s (kurang: %s)",
                 path.c_str(), missing.c_str());
            g_EffectFxsFailed++;
            continue;
        }
        // Referensi memuat dari <dataPath>models/effects; OpenFile
        // game menolak path absolut monetloader (bukti 0.9.30).
        // Salin ke folder data game, buka relatif dari sana.
        std::string base = path.substr(path.find_last_of('/') + 1);
        std::string rel = "models\\effects\\" + base;
        std::string openPath = path;
        if (!g_DataPath.empty())
        {
            std::string dstDir = Join(Join(g_DataPath, "models"), "effects");
            MkdirRecursive(dstDir);
            std::string dst = Join(dstDir, base);
            if (WriteWholeFile(dst, content)) openPath = rel;
            else VLog("EFFECT FXS gagal salin ke %s, coba path asli", dst.c_str());
        }
        uint32_t file = g_FxOpenFile(openPath.c_str(), "rb");
        if (!file || file == 0xFFFFFFFFu)
        {
            VLog("EFFECT FXS OpenFile game gagal: %s (file=%u)", openPath.c_str(), file);
            g_EffectFxsFailed++;
            continue;
        }
        VLog("EFFECT FXS dimuat: %s via %s file=%u", path.c_str(), openPath.c_str(), file);
        FlushLog(); // bukti sebelum panggilan game berikutnya
        g_OrigLoadFxSystemBP(mgr, const_cast<char*>(openPath.c_str()), file);
        g_FxCloseFile(file);
        g_EffectFxsLoaded++;
    }
    FlushLog();
}

static int HookedLoadFxProject(void* mgr, char* path)
{
    int n = ++g_EffectProjectCalls;
    VLog("EFFECT LoadFxProject #%d '%s'", n, path ? path : "(null)");
    // Tekstur effect harus siap sebelum sistem FX dibuat.
    // Decode sudah jalan latar sejak OnModLoad; tunggu terbatas
    // (effect_wait_ms, bawaan 3000) hanya bila ada file effect.
    if (!g_EffectNames.empty() && !g_EffectReady.load())
    {
        int waitMs = ConfigInt("effect_wait_ms", 0); // 0.9.31: jangan blokir thread loading
        if (waitMs < 0) waitMs = 0;
        if (waitMs > 10000) waitMs = 10000;
        auto t0 = std::chrono::steady_clock::now();
        while (!g_EffectReady.load() &&
               std::chrono::duration_cast<std::chrono::milliseconds>(
                   std::chrono::steady_clock::now() - t0).count() < waitMs)
            std::this_thread::sleep_for(std::chrono::milliseconds(5));
        VLog("EFFECT tunggu decode: ready=%d sesudah %lld ms",
             g_EffectReady.load() ? 1 : 0,
             (long long)std::chrono::duration_cast<std::chrono::milliseconds>(
                 std::chrono::steady_clock::now() - t0).count());
    }
    int rc = g_OrigLoadFxProject ? g_OrigLoadFxProject(mgr, path) : 0;
    VLog("EFFECT LoadFxProject asli rc=%d", rc);
    if (rc != 0) LoadEffectFxsFiles(mgr);
    FlushLog();
    return rc;
}

// 0.9.22: AKAR HUD tidak berubah, bukti disassembly RwTextureRead
// libGTASA (Alyn arm64 0x2742c8, simbol sama di Nezuko):
//   RwTextureRead(name,mask):
//     tex = TextureDatabaseRuntime::GetTexture(name)  // texdb DULU
//     if (tex) { tex->refCount++; return tex; }       // callback TIDAK jalan
//     tex = findCallBack(name)                        // hanya bila texdb miss
//     ...
// fist/siteM16/radardisc/radar_*/font ADA di texdb game, jadi
// find callback kita tidak pernah dipanggil untuk nama HUD
// (0.9.21: callback terpasang di CFont::Initialise, hud_served=0,
// TexFind hanya nama SAMP mylogo/afk/speaker/chat/voice).
// Sprite HUD (CSprite2d::SetTexture -> RwTextureRead) harus
// dicegat DI RwTextureRead, sebelum texdb. Hook dipasang di
// OnModLoad (InstallHudEarlyHooks) — hanya memasang hook, tidak
// memanggil fungsi RW apa pun, jadi aman sebelum RW init
// (aturan lama: RwTextureGetFindCallBack crash 0x18 sebelum init).
static void* HookedRwTextureRead(const char* name, const char* mask)
{
    // 0.9.23 jalur panas: hash lookup tanpa alokasi; non-HUD langsung
    // ke fungsi asli. Cache hit tanpa mutex/log. Mutex hanya saat
    // pertama membuat RwTexture nama itu.
    HudEntry* e = FindHudEntry(name);
    if (e && e->requestedName.empty() && name) e->requestedName = name;
    if (e && (!g_LiveHudMap.load() ||
              ItemDisabled(std::string(e->isMap ? "map:" : "hud:") + e->name)))
    {
        void* stock = g_OrigRwTextureRead
                          ? g_OrigRwTextureRead(name, mask) : nullptr;
        // UI19: sprite pegang stok; tangkap buat swap hidup lagi.
        if (!e->isMap && CaptureHudStock(e, stock))
            e->hudShowingCustom = false;
        return stock;
    }
    if (!e)
    {
        if (void* fx = ServeEffectTexture(name)) return fx; // 0.9.30
        if (void* tx = ServeToysEnvTexture(name, false)) return tx; // Beta 1.0 UI2
        return g_OrigRwTextureRead ? g_OrigRwTextureRead(name, mask) : nullptr;
    }
    // 0.9.24 lazy map: TIDAK menunggu hud_ready/decode HUD eager.
    // Cache hit tanpa mutex; decode satu tile hanya permintaan pertama.
    if (e->isMap && g_MapLazy.load())
    {
        void* tex = e->rw.load(std::memory_order_acquire);
        if (!tex)
        {
            std::lock_guard<std::mutex> mapLock(g_MapMutex);
            tex = ServeLazyMapLocked(e);
        }
        if (!tex)
            return g_OrigRwTextureRead ? g_OrigRwTextureRead(name, mask) : nullptr;
        g_HudServed++; g_HudReadServed++; g_MapServed++;
        PinRwTexture(tex);
        return tex;
    }
    if (!WaitHudReady() || !e->tex)
        return g_OrigRwTextureRead ? g_OrigRwTextureRead(name, mask) : nullptr;
    void* tex = e->rw.load(std::memory_order_acquire);
    if (!tex)
    {
        EnsureHudStockCaptured(e); // UI19: SEBELUM custom dibuat
        std::lock_guard<std::mutex> texLock(g_TexFindMutex);
        tex = e->rw.load(std::memory_order_relaxed);
        if (!tex)
        {
            tex = CreateRwTexture(e->name, *e->tex, true);
            if (tex)
            {
                e->rw.store(tex, std::memory_order_release);
                e->customRaster = *reinterpret_cast<void**>(tex);
                e->hudShowingCustom = true;
                g_RwTextureCache[e->name] = tex;
                ReleaseCpuTexture(const_cast<SkinTexture&>(*e->tex));
                if (!e->logged.exchange(true))
                    VLog("RwTextureRead HUD '%s' -> tekstur Vloader (sebelum texdb)", name);
            }
        }
    }
    if (!tex) return g_OrigRwTextureRead ? g_OrigRwTextureRead(name, mask) : nullptr;
    if (!e->stockCaptured) EnsureHudStockCaptured(e); // UI21 retry nama-cocok
    g_HudServed++; g_HudReadServed++;
    if (e->name == "fist") g_HudFistServed++;
    PinRwTexture(tex);
    return tex;
}


// 0.9.25: AKAR map_served=0 (bukti disassembly Alyn arm64 +
// report Nezuko 0.9.24 map_indexed=144 served=0 HUD72 fist ok):
// CRadar::RequestMapSection(x,y) TIDAK lewat RwTextureRead.
//   GetDatabase("gta3"); Register(db);
//   snprintf(buf,"radar%02d", y*12+x);
//   tex = TextureDatabaseRuntime::GetTexture(buf); // LANGSUNG texdb
//   tile[y*12+x]=tex; tex->refCount++
// RemoveMapSection: RwTextureDestroy(tile); tile=nullptr.
// Jadi tile radar/pause-map harus dicegat di GetTexture, sebelum
// texdb. Hanya nama map ter-index yang dicegat; nama lain (semua
// tekstur game/model) diteruskan ke fungsi asli persis. Pin ref
// kita + refCount++ game membuat Destroy di RemoveMapSection
// hanya mengurangi ref game, cache kita tetap hidup.
static void* HookedTexDbGetTexture(const char* name)
{
    // UI19: selama capture stok HUD, jangan layani cache kita.
    if (g_HudStockCaptureBypass.load())
        return g_OrigTexDbGetTexture ? g_OrigTexDbGetTexture(name) : nullptr;
    int callNo = ++g_MapGetTexCalls;
    if (callNo <= 20) VLog("DIAG GetTexture #%d '%s'", callNo, name ? name : "(null)");
    if (name && g_MapLazy.load() && g_LiveHudMap.load() &&
        !ItemDisabled("map:" + ToLower(name)) &&
        vloader_lazy::IsMapTextureName(name))
    {
        HudEntry* e = FindHudEntry(name);
        if (e && e->isMap)
        {
            void* tex = e->rw.load(std::memory_order_acquire);
            if (!tex)
            {
                std::lock_guard<std::mutex> texLock(g_MapMutex);
                tex = ServeLazyMapLocked(e);
            }
            if (tex)
            {
                g_HudServed++; g_MapServed++; g_MapGetTexServed++;
                if (!e->logged.exchange(true))
                    VLog("GetTexture MAP '%s' -> tekstur Vloader (sebelum texdb, jalur CRadar)", name);
                PinRwTexture(tex);
                return tex;
            }
        }
    }
    if (void* fx = ServeEffectTexture(name)) return fx; // 0.9.30
    if (void* tx = ServeToysEnvTexture(name, true)) return tx; // Beta 1.0 UI2
    return g_OrigTexDbGetTexture ? g_OrigTexDbGetTexture(name) : nullptr;
}

// 0.9.27: BUKTI Nezuko 0.9.26 map_req_calls=17882 tapi
// map_gettex_calls=0 served=0 indexed=144 HUD72 fist ok.
// RequestMapSection JALAN (dipanggil DrawRadarMap per tile per
// frame), tapi GetTexture hook tidak pernah kena: jalur Nezuko
// 32-bit beda dari Alyn arm64 (GetTexture ter-inline/internal,
// bukan lewat entry yang kita hook). Hook fungsi perantara
// gugur semua (RwTextureRead 0.9.24, GetTexture 0.9.25/26).
// Solusi langsung: tulis pointer RwTexture lazy kita ke array
// tile game gRadarTextures[y*12+x] di hook Request. Layout
// terbukti Alyn disassembly: Request/Remove/StreamRadarSections
// semua baca/tulis array ini; Request asli early-return bila
// tile non-null lalu refCount++; Remove Destroy+null. Jadi:
// tile kita sudah terpasang -> selesai; tile stok -> Remove
// asli dulu (Destroy stok) lalu tulis kita + Pin (+1 ref game,
// seimbang dengan Destroy Remove nanti; ref dasar cache kita
// menjaga tekstur hidup). Decode gagal/tidak ada entry/array
// tidak ketemu -> Request asli (fallback stok, tidak crash).
// Force-Remove tiap Request (0.9.26) DIBUANG: itu reload stok
// tiap frame, boros dan tetap stok.
static HudEntry* MapTileEntry(int idx)
{
    if (!g_MapTileEntriesReady.load(std::memory_order_acquire))
    {
        std::lock_guard<std::mutex> texLock(g_TexFindMutex);
        if (!g_MapTileEntriesReady.load(std::memory_order_relaxed))
        {
            for (int i = 0; i < 144; i++)
            {
                char buf[16]; snprintf(buf, sizeof(buf), "radar%02d", i);
                HudEntry* e = FindHudEntry(buf);
                g_MapTileEntries[i] = (e && e->isMap) ? e : nullptr;
            }
            g_MapTileEntriesReady.store(true, std::memory_order_release);
        }
    }
    return g_MapTileEntries[idx];
}

// Tulis tile kita ke gRadarTextures[idx]. true bila terpasang
// (atau sudah terpasang). Panggil TANPA g_TexFindMutex.
static bool WriteMapTile(int x, int y, int* decodeBudget = nullptr)
{
    int idx = vloader_lazy::TileIndex(x, y);
    if (idx < 0 || !g_RadarTextures || !g_MapLazy.load() ||
        !g_LiveHudMap.load()) return false;
    HudEntry* e = MapTileEntry(idx);
    if (e && ItemDisabled("map:" + e->name)) return false;
    void* ours = e ? e->rw.load(std::memory_order_acquire) : nullptr;
    auto action = vloader_lazy::DecideTileAction(
        g_RadarTextures[idx], ours, e != nullptr);
    if (action == vloader_lazy::TileAction::kOriginal) return false;
    if (action == vloader_lazy::TileAction::kAlreadyOurs) return true;
    // 0.9.33 RESTORE paritas 0.9.28 TERBUKTI (map served=272
    // decoded=144 Nezuko): decode tile sinkron di thread game
    // saat diminta, tulis langsung gRadarTextures. Jalur latar
    // 0.9.29-0.9.32 DIBUANG: config map_predecode=0 di mesin
    // 0.9.31 mematikan map total (served=0 decoded=0 bukti
    // Vloader-fb78e1e7) dan predecode latar tersangka race.
    // Satu-satunya beda dari 0.9.28: mutex map terpisah
    // (g_MapMutex, bukan TexFindMutex) supaya tekstur model
    // asli tidak stall, + budget decode khusus sweep pause.
    if (!ours)
    {
        if (decodeBudget)
        {
            if (*decodeBudget <= 0) return false;
            (*decodeBudget)--;
        }
        std::lock_guard<std::mutex> mapLock(g_MapMutex);
        ours = ServeLazyMapLocked(e);
        if (!ours) return false; // decode gagal: fallback stok
    }
    if (g_RadarTextures[idx] && g_RadarTextures[idx] != ours &&
        g_OrigRemoveMapSection)
        g_OrigRemoveMapSection(x, y); // Destroy stok + null
    if (g_RadarTextures[idx] == ours) return true;
    g_RadarTextures[idx] = ours;
    PinRwTexture(ours); // +1 ref milik game (paritas Request asli)
    g_HudServed++; g_MapServed++; g_MapTileServed++;
    if (!e->logged.exchange(true))
        VLog("MAP tile '%s' -> gRadarTextures[%d] tekstur Vloader (tulis langsung)",
             e->name.c_str(), idx);
    return true;
}

static void HookedRequestMapSection(int x, int y)
{
    int callNo = ++g_MapReqCalls;
    if (callNo <= 20) VLog("DIAG RequestMapSection #%d x=%d y=%d", callNo, x, y);
    if (WriteMapTile(x, y)) return;
    if (g_OrigRequestMapSection) g_OrigRequestMapSection(x, y);
}

// 0.9.27: StreamRadarSections(x,y) meng-inline logika
// Request/Remove (Alyn disassembly) dan bisa memuat tile stok
// tanpa lewat hook Request (mis. pause map). Sesudah fungsi
// asli, ganti tile stok yang benar-benar termuat dengan tile
// kita; tile kosong dibiarkan (lazy tetap: hanya yang diminta
// game yang di-decode). Sweep 144 cek pointer per panggilan.
static void HookedStreamRadarSections(int x, int y)
{
    ++g_MapStreamCalls;
    if (g_OrigStreamRadarSections) g_OrigStreamRadarSections(x, y);
    if (!g_RadarTextures || !g_MapLazy.load()) return;
    // 0.9.33: sweep pause di-throttle 100ms + budget decode
    // 12 tile/sweep supaya tombol pause responsif (freeze
    // 0.9.28); tile radar via Request tetap decode langsung
    // paritas 0.9.28 tanpa budget.
    static std::atomic<long long> lastSweepMs{0};
    long long nowMs = std::chrono::duration_cast<std::chrono::milliseconds>(
        std::chrono::steady_clock::now().time_since_epoch()).count();
    long long prev = lastSweepMs.load(std::memory_order_relaxed);
    if (nowMs - prev < 100) return;
    if (!lastSweepMs.compare_exchange_strong(prev, nowMs)) return;
    int decodeBudget = 12;
    for (int i = 0; i < 144; i++)
        if (g_RadarTextures[i]) WriteMapTile(i % 12, i / 12, &decodeBudget);
}

// 0.9.22: jaga find callback dari ditimpa game/SAMP sesudah kita
// pasang. Siapa pun memanggil RwTextureSetFindCallBack(fn) sesudah
// hook ini: fn disimpan sebagai callback asli (tujuan fallback
// HookedTexFind), yang benar-benar dipasang tetap HookedTexFind.
static int HookedRwTexSetFind(RwTextureFindFn fn)
{
    if (fn && fn != &HookedTexFind)
    {
        // Beta 1.0 UI6: jangan timpa callback lama, tambahkan ke
        // rantai. Callback SA-MP tetap dipanggil sebagai fallback.
        if (AddTexFindOrig(fn))
        {
            size_t n;
            { std::lock_guard<std::mutex> lk(g_TexFindChainMutex);
              n = g_TexFindChain.size(); }
            VLog("RwTextureSetFindCallBack pihak lain (%p) -> rantai Vloader #%zu (UI6)",
                 reinterpret_cast<void*>(fn), n);
        }
        g_TexCallbackInstalled = true;
        if (g_HudCallbackAt == "belum") g_HudCallbackAt = "SetFindCallBack-guard";
        return g_OrigRwTexSetFind ? g_OrigRwTexSetFind(&HookedTexFind) : 1;
    }
    return g_OrigRwTexSetFind ? g_OrigRwTexSetFind(fn) : 1;
}

static void InstallTextureCallback(const char* where = "delayed",
                                   bool earlyHud = false)
{
    if (g_TexCallbackInstalled) return;
    // 0.9.21: jalur awal (hook CHud/CFont/CRadar::Initialise) tidak
    // digerbang prep_done/streaming: RW sudah init saat fungsi itu
    // jalan, dan TexFind awal hanya melayani map HUD read-only.
    // Jalur lama tetap digerbang persis seperti 0.9.17-0.9.20.
    if (!earlyHud)
    {
        if (!g_PrepDone.load()) return;
        if (g_SkinTextures.empty() && g_HudSkinTextures.empty()) return;
        // RwTextureGetFindCallBack crash (fault 0x18) kalau RW engine
        // belum init: di 0.4.0 callback dipasang di OnAllModsLoaded
        // dan game stuck hitam.
        if (!StreamingInitialised())
        {
            VLog("Callback tekstur ditunda: streaming/RW belum init");
            return;
        }
    }
    if (!g_RwTexGetFind)
    {
        void* handle = aml->GetLibHandle("libGTASA.so");
        if (!handle) return;
        g_RwTexGetFind = ResolveSym<RwTextureGetFindFn>(handle, "_Z24RwTextureGetFindCallBackv");
        g_RwTexSetFind = ResolveSym<RwTextureSetFindFn>(handle, "_Z24RwTextureSetFindCallBackPFP9RwTexturePKcE");
        g_RwRasterCreate = ResolveSym<RwRasterCreateFn>(handle, "_Z14RwRasterCreateiiii");
        g_RwRasterLock = ResolveSym<RwRasterLockFn>(handle, "_Z12RwRasterLockP8RwRasterhi");
        g_RwRasterUnlock = ResolveSym<RwRasterUnlockFn>(handle, "_Z14RwRasterUnlockP8RwRaster");
        g_RwTextureCreate = ResolveSym<RwTextureCreateFn>(handle, "_Z15RwTextureCreateP8RwRaster");
        g_RwTextureSetName = ResolveSym<RwTextureSetNameFn>(handle, "_Z16RwTextureSetNameP9RwTexturePKc");
        g_RwTextureSetFilter = ResolveSym<RwTextureSetFilterFn>(handle, "_Z22RwTextureSetFilterModeP9RwTexture16RwTextureFilterMode");
        g_RwTextureAddRef = ResolveSym<RwTextureAddRefFn>(handle, "_Z15RwTextureAddRefP9RwTexture");
        VLog("RwTextureAddRef -> %p", reinterpret_cast<void*>(g_RwTextureAddRef));
    }
    if (!g_RwTexGetFind || !g_RwTexSetFind) { VLog("Simbol RwTexture find callback tidak ketemu"); return; }
    VLog("Memanggil RwTextureGetFindCallBack...");
    RwTextureFindFn current = g_RwTexGetFind();
    VLog("RwTextureGetFindCallBack -> %p", reinterpret_cast<void*>(current));
    if (current == &HookedTexFind) { g_TexCallbackInstalled = true; return; }
    AddTexFindOrig(current); // UI6: callback awal masuk rantai
    // 0.9.22: bila RwTextureSetFindCallBack di-hook, panggil setter
    // ASLI (trampoline), bukan alamat simbol (itu masuk hook kita).
    (g_OrigRwTexSetFind ? g_OrigRwTexSetFind : g_RwTexSetFind)(&HookedTexFind);
    g_TexCallbackInstalled = true;
    g_HudCallbackAt = where;
    VLog("RwTexture find callback dipasang di %s (asli=%p, hud=%zu nama)",
         where, reinterpret_cast<void*>(current), g_HudSkinTextures.size());
}

// 0.9.21: hook init HUD/font/radar. Callback TexFind dipasang di
// ENTRY fungsi-fungsi ini, sebelum sprite fist/siteM16/radardisc/
// radar_*/font dimuat game. Di 0.9.20 callback baru terpasang di
// CGame::Process pertama (21:39:13), sesudah semua itu termuat,
// jadi HUD tidak pernah meminta nama kita. Simbol diekspor
// libGTASA (cek nm Alyn arm64: CHud::Initialise/ReInitialise,
// CFont::Initialise, RwTextureRead/Get/SetFindCallBack).
typedef void (*VoidFn)();
static VoidFn g_OrigHudInit = nullptr;
static VoidFn g_OrigHudReInit = nullptr;
static VoidFn g_OrigFontInit = nullptr;
static VoidFn g_OrigRadarInit = nullptr;
static void HookedHudInit()
{ InstallTextureCallback("CHud::Initialise", true);
  if (g_OrigHudInit) g_OrigHudInit(); }
static void HookedHudReInit()
{ InstallTextureCallback("CHud::ReInitialise", true);
  if (g_OrigHudReInit) g_OrigHudReInit(); }
static void HookedFontInit()
{ InstallTextureCallback("CFont::Initialise", true);
  if (g_OrigFontInit) g_OrigFontInit(); }
static void HookedRadarInit()
{ InstallTextureCallback("CRadar::Initialise", true);
  if (g_OrigRadarInit) g_OrigRadarInit(); }
static void InstallHudEarlyHooks()
{
    if (g_HudEarlyHookInstalled) return;
    void* handle = aml->GetLibHandle("libGTASA.so");
    if (!handle) { VLog("HUD early: handle libGTASA null"); return; }
    struct { const char* sym; void* hook; VoidFn* orig; const char* label; } t[] = {
        {"_ZN4CHud10InitialiseEv", (void*)&HookedHudInit, &g_OrigHudInit, "CHud::Initialise"},
        {"_ZN4CHud12ReInitialiseEv", (void*)&HookedHudReInit, &g_OrigHudReInit, "CHud::ReInitialise"},
        {"_ZN5CFont10InitialiseEv", (void*)&HookedFontInit, &g_OrigFontInit, "CFont::Initialise"},
        {"_ZN6CRadar10InitialiseEv", (void*)&HookedRadarInit, &g_OrigRadarInit, "CRadar::Initialise"},
    };
    int ok = 0;
    for (auto& e : t)
    {
        uintptr_t addr = aml->GetSym(handle, e.sym);
        VLog("HUD early hook %s addr=0x%llX", e.label,
             static_cast<unsigned long long>(addr));
        if (!addr) continue;
        void* orig = nullptr;
        bool hooked = aml->Hook(reinterpret_cast<void*>(addr), e.hook, &orig);
        *e.orig = reinterpret_cast<VoidFn>(orig);
        if (hooked && orig) ok++;
        VLog("HUD early hook %s terpasang=%d orig=%p", e.label,
             hooked ? 1 : 0, orig);
    }
    g_HudEarlyHookInstalled = ok > 0;
    // 0.9.22: hook RwTextureRead (cegat HUD sebelum texdb) +
    // RwTextureSetFindCallBack (callback tidak bisa ditimpa).
    // Dipasang SEKARANG di OnModLoad; hanya resolve simbol +
    // pasang hook, tidak memanggil fungsi RW (aman pra-init).
    if (!g_RwRasterCreate)
    {
        g_RwRasterCreate = ResolveSym<RwRasterCreateFn>(handle, "_Z14RwRasterCreateiiii");
        g_RwRasterLock = ResolveSym<RwRasterLockFn>(handle, "_Z12RwRasterLockP8RwRasterhi");
        g_RwRasterUnlock = ResolveSym<RwRasterUnlockFn>(handle, "_Z14RwRasterUnlockP8RwRaster");
        g_RwTextureCreate = ResolveSym<RwTextureCreateFn>(handle, "_Z15RwTextureCreateP8RwRaster");
        g_RwTextureSetName = ResolveSym<RwTextureSetNameFn>(handle, "_Z16RwTextureSetNameP9RwTexturePKc");
        g_RwTextureAddRef = ResolveSym<RwTextureAddRefFn>(handle, "_Z15RwTextureAddRefP9RwTexture");
    }
    if (!g_HudReadHookInstalled)
    {
        uintptr_t readAddr = aml->GetSym(handle, "_Z13RwTextureReadPKcS0_");
        VLog("HUD RwTextureRead addr=0x%llX", static_cast<unsigned long long>(readAddr));
        if (readAddr)
        {
            void* orig = nullptr;
            bool hooked = aml->Hook(reinterpret_cast<void*>(readAddr),
                                    (void*)&HookedRwTextureRead, &orig);
            g_OrigRwTextureRead = reinterpret_cast<RwTextureReadFn>(orig);
            g_HudReadHookInstalled = hooked && orig;
            VLog("HUD RwTextureRead hook terpasang=%d orig=%p", hooked ? 1 : 0, orig);
        }
        uintptr_t setAddr = aml->GetSym(handle, "_Z24RwTextureSetFindCallBackPFP9RwTexturePKcE");
        VLog("HUD RwTextureSetFindCallBack addr=0x%llX", static_cast<unsigned long long>(setAddr));
        if (setAddr)
        {
            void* orig = nullptr;
            bool hooked = aml->Hook(reinterpret_cast<void*>(setAddr),
                                    (void*)&HookedRwTexSetFind, &orig);
            g_OrigRwTexSetFind = reinterpret_cast<RwTextureSetFindFn>(orig);
            VLog("HUD SetFindCallBack guard terpasang=%d orig=%p", hooked ? 1 : 0, orig);
        }
    }
    // 0.9.25: hook TextureDatabaseRuntime::GetTexture (jalur tile
    // radar CRadar::RequestMapSection, bypass RwTextureRead).
    if (!g_MapGetTexHookInstalled)
    {
        uintptr_t gtAddr = aml->GetSym(handle, "_ZN22TextureDatabaseRuntime10GetTextureEPKc");
        VLog("MAP GetTexture addr=0x%llX", static_cast<unsigned long long>(gtAddr));
        if (gtAddr)
        {
            void* orig = nullptr;
            bool hooked = aml->Hook(reinterpret_cast<void*>(gtAddr),
                                    (void*)&HookedTexDbGetTexture, &orig);
            g_OrigTexDbGetTexture = reinterpret_cast<TexDbGetTextureFn>(orig);
            g_MapGetTexHookInstalled = hooked && orig;
            VLog("MAP GetTexture hook terpasang=%d orig=%p", hooked ? 1 : 0, orig);
        }
    }
    if (!g_MapReqHookInstalled)
    {
        uintptr_t rmAddr = aml->GetSym(handle, "_ZN6CRadar16RemoveMapSectionEii");
        // Remove tidak di-hook; GetSym = alamat fungsi asli.
        g_OrigRemoveMapSection = reinterpret_cast<RadarSectionFn>(rmAddr);
        uintptr_t rqAddr = aml->GetSym(handle, "_ZN6CRadar17RequestMapSectionEii");
        VLog("MAP RequestMapSection addr=0x%llX Remove addr=0x%llX",
             static_cast<unsigned long long>(rqAddr),
             static_cast<unsigned long long>(rmAddr));
        if (rqAddr)
        {
            void* orig = nullptr;
            bool hooked = aml->Hook(reinterpret_cast<void*>(rqAddr),
                                    (void*)&HookedRequestMapSection, &orig);
            g_OrigRequestMapSection = reinterpret_cast<RadarSectionFn>(orig);
            g_MapReqHookInstalled = hooked && orig;
            VLog("MAP RequestMapSection hook terpasang=%d orig=%p", hooked ? 1 : 0, orig);
        }
    }
    // 0.9.27: array tile + hook StreamRadarSections(ii).
    if (!g_RadarTextures)
    {
        uintptr_t arrAddr = aml->GetSym(handle, "gRadarTextures");
        g_RadarTextures = reinterpret_cast<void**>(arrAddr);
        VLog("MAP gRadarTextures addr=0x%llX", static_cast<unsigned long long>(arrAddr));
    }
    if (!g_MapStreamHookInstalled)
    {
        uintptr_t stAddr = aml->GetSym(handle, "_ZN6CRadar19StreamRadarSectionsEii");
        VLog("MAP StreamRadarSections addr=0x%llX", static_cast<unsigned long long>(stAddr));
        if (stAddr)
        {
            void* orig = nullptr;
            bool hooked = aml->Hook(reinterpret_cast<void*>(stAddr),
                                    (void*)&HookedStreamRadarSections, &orig);
            g_OrigStreamRadarSections = reinterpret_cast<RadarSectionFn>(orig);
            g_MapStreamHookInstalled = hooked && orig;
            VLog("MAP StreamRadarSections hook terpasang=%d orig=%p", hooked ? 1 : 0, orig);
        }
    }
    // 0.9.30 effect loader: hook FxManager + resolve OpenFile
    // game. Hanya pasang hook/resolve, tidak memanggil fungsi
    // FX/RW (aman pra-init, paritas HUD early).
    // 0.9.31: pasang hook FX hanya bila ada kerja nyata:
    // tekstur effect, atau .fxs yang eksplisit diaktifkan.
    // Kasus crash VoN (0 tekstur + 1 .fxs + effect_fxs=0) =
    // tidak ada hook FX sama sekali, startup paritas 0.9.29.
    // 0.9.32 ISOLASI: hook FX MATI total secara bawaan
    // (effect_hook=0). Bukti 0.9.31: memek1.png ada -> hook
    // LoadFxProject tetap terpasang walau effect_fxs=0, project
    // terpanggil rc=1, served=0, lalu crash/freeze startup.
    // Tekstur effect tetap dilayani jalur terbukti RwTextureRead/
    // GetTexture/TexFind tanpa hook FX. Nyalakan effect_hook=1
    // hanya untuk isolasi .fxs sesudah startup bersih terbukti.
    // 0.9.33 RESTORE: hook FX TIDAK PERNAH dipasang, apa pun
    // isi config lama (effect_hook/effect_fxs diabaikan).
    // Effect = tekstur saja via RwTextureRead/GetTexture/
    // TexFind terbukti; .fxs tidak dimuat. Jalur FX 0.9.30/
    // 0.9.31 terbukti crash/freeze startup Nezuko.
    bool effectWork = false;
    if (!g_EffectHookInstalled && effectWork)
    {
        g_FxOpenFile = ResolveSym<FxOpenFileFn>(handle, "_Z8OpenFilePKcS0_");
        g_FxCloseFile = ResolveSym<FxCloseFileFn>(handle, "_Z9CloseFilej");
        g_FxReadLine = ResolveSym<FxReadLineFn>(handle, "_Z8ReadLinejPci");
        VLog("EFFECT simbol OpenFile=%p CloseFile=%p ReadLine=%p",
             (void*)g_FxOpenFile, (void*)g_FxCloseFile, (void*)g_FxReadLine);
        uintptr_t projAddr = aml->GetSym(handle, "_ZN11FxManager_c13LoadFxProjectEPc");
        VLog("EFFECT LoadFxProject addr=0x%llX", (unsigned long long)projAddr);
        if (projAddr)
        {
            void* orig = nullptr;
            bool hooked = aml->Hook(reinterpret_cast<void*>(projAddr),
                                    (void*)&HookedLoadFxProject, &orig);
            g_OrigLoadFxProject = reinterpret_cast<FxLoadProjectFn>(orig);
            g_EffectHookInstalled = hooked && orig;
            VLog("EFFECT LoadFxProject hook terpasang=%d orig=%p", hooked ? 1 : 0, orig);
        }
        uintptr_t sysAddr = ConfigInt("effect_fxs", 0)
            ? aml->GetSym(handle, "_ZN11FxManager_c14LoadFxSystemBPEPcj") : 0;
        if (!ConfigInt("effect_fxs", 0))
            VLog("EFFECT LoadFxSystemBP hook TIDAK dipasang (effect_fxs=0, 0.9.31)");
        VLog("EFFECT LoadFxSystemBP addr=0x%llX", (unsigned long long)sysAddr);
        if (sysAddr)
        {
            void* orig = nullptr;
            bool hooked = aml->Hook(reinterpret_cast<void*>(sysAddr),
                                    (void*)&HookedLoadFxSystemBP, &orig);
            g_OrigLoadFxSystemBP = reinterpret_cast<FxLoadSystemFn>(orig);
            g_EffectSystemHookInstalled = hooked && orig;
            VLog("EFFECT LoadFxSystemBP hook terpasang=%d orig=%p", hooked ? 1 : 0, orig);
        }
        if (ConfigInt("effect_fxs", 0) && !g_OrigLoadFxSystemBP)
            g_OrigLoadFxSystemBP = ResolveSym<FxLoadSystemFn>(
                handle, "_ZN11FxManager_c14LoadFxSystemBPEPcj");
    }
    else if (ConfigInt("allow_effect", 1))
        VLog("EFFECT hook FX tidak dipasang: FXP via salinan file, .fxs tidak dimuat (config effect_hook/effect_fxs diabaikan)");
}

// Terapkan redirect MANUAL: tulis langsung m_image/m_cdPosn/m_cdSize di
// StreamingInfo target. Kita TIDAK memanggil CStreaming::LoadCdDirectory
// lagi: di 0.3.1 panggilan itu crash di Nezuko/Alyn (log berhenti tepat
// sebelum panggilan), kemungkinan karena dipanggil dari thread kita saat
// streaming game sudah jalan / entri TXD diproses kode mobile.
// Nama arsip tetap relatif pendek "Vloader\\vloader.img" supaya muat di
// m_name[40] dan bisa dibuka CdStream.
static bool EnsureImageSlot()
{
    if (g_ImageIndex >= 0) return true;
    static const char* kImgRelName = "Vloader\\vloader.img";
    LogImageList("sebelum AddImageToList");
    int idx = g_AddImageToList(kImgRelName, true);
    VLog("AddImageToList(%s) -> index %d", kImgRelName, idx);
    LogImageList("sesudah AddImageToList");

    StreamingFileLayout* files = g_GtasaBase
        ? *reinterpret_cast<StreamingFileLayout**>(g_GtasaBase + kAddrFiles)
        : nullptr;
    if (idx >= 0 && files)
    {
        std::string slotName(files[idx].m_name, 40);
        if (ToLower(slotName).find("vloader") != std::string::npos)
        {
            g_ImageIndex = idx;
            VLog("Slot arsip %d milik Vloader, lsn=%d", idx, files[idx].m_lsn);
            return true;
        }
        VLog("Slot %d nama=%.40s bukan milik kita", idx, files[idx].m_name);
    }

    // Slot arsip penuh (James: 8 arsip, AddImageToList gagal).
    // Rename manual slot PLAYER tidak cukup: CdStream tidak pernah membuka
    // file kita (di 0.4.2 redirect ok tapi model gagal load, TexFind tidak
    // pernah terpanggil). Jadi kosongkan dulu nama PLAYER supaya slotnya
    // bebas, lalu AddImageToList lagi agar game sendiri yang mendaftarkan
    // dan membuka vloader.img. Kalau tetap gagal, nama PLAYER dipulihkan.
    if (files)
    {
        for (int i = 0; i < 16; i++)
        {
            std::string name(files[i].m_name, 40);
            if (ToLower(name).find("player.img") != std::string::npos)
            {
                char savedName[40]; memcpy(savedName, files[i].m_name, 40);
                int savedLsn = files[i].m_lsn;
                bool savedReg = files[i].m_bRegister;
                VLog("Kosongkan slot PLAYER.IMG index=%d, coba AddImageToList lagi", i);
                memset(files[i].m_name, 0, sizeof(files[i].m_name));
                int idx2 = g_AddImageToList(kImgRelName, true);
                VLog("AddImageToList kedua -> index %d", idx2);
                LogImageList("sesudah AddImageToList kedua");
                if (idx2 >= 0)
                {
                    std::string slotName(files[idx2].m_name, 40);
                    if (ToLower(slotName).find("vloader") != std::string::npos)
                    {
                        g_ImageIndex = idx2;
                        VLog("Slot arsip %d milik Vloader (jalur James), lsn=%d",
                             idx2, files[idx2].m_lsn);
                        return true;
                    }
                }
                memcpy(files[i].m_name, savedName, 40);
                files[i].m_lsn = savedLsn;
                files[i].m_bRegister = savedReg;
                VLog("AddImageToList kedua gagal, slot PLAYER dipulihkan");
                break;
            }
        }
    }
    VLog("Tidak ada slot arsip yang bisa dipakai");
    return false;
}

// 0.8.4: JANGAN RemoveModel model yang sudah loaded.
// Bukti Ghidra 0.8.3: crash CAutomobile::ProcessControl
// +0x6745E8 ldr x22,[x0,#0x30] dengan x0=0 sesudah
// CEntity::GetColModel(). RemoveModel -> DeleteRwObject ->
// CClumpModelInfo::DeleteRwObject -> DeleteCollisionModel
// men-null-kan modelInfo+0x30 (col model), padahal entitas
// traffic taxi yang hidup masih ProcessControl frame berikut.
// Redirect diterapkan sedini mungkin (frame game pertama
// sesudah streaming init) dan entri yang modelnya sudah
// loaded DITUNDA sampai unload alami, dicoba lagi berkala
// di thread game. Satu variabel: timing redirect.
// scope: 0=semua, 1=weapon, 2=vehicle, 3=toys, 4=environment
static void ApplyRedirectLocked(const char* fromWhere, bool retry = false,
                                int scope = 0)
{
    // Pemanggil WAJIB memegang g_Mutex dan berada di thread game.
    if (g_ExpectedPosn.empty())
    {
        VLog("ApplyRedirect (%s): tidak ada skin di IMG, lewati", fromWhere);
        return;
    }
    if (!ResolveGameSymbols())
    {
        VLog("ApplyRedirect (%s): simbol CStreaming tidak ketemu", fromWhere);
        for (auto& kv : g_SkinState)
            if (kv.second == "menunggu_streaming") kv.second = "simbol_tidak_ketemu";
        return;
    }
    if (!EnsureImageSlot())
    {
        for (auto& kv : g_SkinState)
            if (kv.second == "menunggu_streaming") kv.second = "img_gagal_daftar";
        return;
    }

    int okCount = 0;
    int newlyApplied = 0;
    std::set<std::string> deferredFiles;
    std::set<std::string> unknownFiles; // UI9: nama tak dikenal game
    static std::set<std::string> loggedDeferred;
    int total = 0;
    for (const auto& kv : g_ExpectedPosn)
    {
        const std::string& fileName = kv.first;
        std::string baseName0 = fileName.substr(0, fileName.rfind('.'));
        auto catIt0 = g_LastSkins.find(baseName0);
        std::string cat0 = catIt0 != g_LastSkins.end()
                               ? catIt0->second.category : "";
        if (scope == 1 && cat0 != "weapon") continue;
        if (scope == 2 && cat0 != "vehicle") continue;
        if (scope == 3 && cat0 != "toys") continue;
        if (scope == 4 && cat0 != "environment") continue;
        if (!g_LiveModel.load() || ItemDisabled("model:" + baseName0) ||
            !SkinEnabled(baseName0))
            continue; // UI8: baris/item mati, redirect tidak dipasang
        total++;
        int id = -1; StreamingInfoLayout* si = nullptr;
        bool already = EntryRedirected(fileName, &id, &si);
        if (!si)
        {
            // UI9: bedakan model tak dikenal game (add-on/IDE baru,
            // nama salah) dari redirect gagal biasa di status.
            unknownFiles.insert(fileName);
            VLog("Redirect manual %s: model tidak dikenal game (id=%d); "
                 "loader hanya replace model bernama sama yang sudah "
                 "ada di game, add-on ID/IDE baru belum didukung",
                 fileName.c_str(), id);
            continue;
        }
        if (already) { okCount++; continue; }
        if (si->m_status != 0)
        {
            // 0.8.9: RemoveModel weapon yang dipegang TERBUKTI
            // crash (0.8.8: redirect 9/11, weapon reload status=1
            // image=7, lalu null deref fault 0x3D0 Last Object
            // Model 356 m4 - entitas weapon pemain masih menunjuk
            // clump/atomic yang dibuang). Semua kategori sekarang
            // ditunda tanpa RemoveModel; weapon dicegah loaded
            // duluan lewat fase redirect awal.
            // Model sudah loaded/dipakai entitas hidup: jangan
            // RemoveModel (col model jadi null, crash
            // ProcessControl). Tunda sampai unload alami.
            deferredFiles.insert(fileName);
            if (loggedDeferred.insert(fileName).second)
                VLog("Redirect manual %s id=%d: status=%u sudah loaded, "
                     "DITUNDA sampai unload alami (tanpa RemoveModel)",
                     fileName.c_str(), id, si->m_status);
            continue;
        }
        if (!g_OrigStream.count(fileName))
            g_OrigStream[fileName] = OrigStreamInfo{id, si->m_image,
                                                    si->m_cdPosn, si->m_cdSize};
        VLog("Redirect manual %s id=%d: image %u->%d cdPosn %u->%u cdSize %u->%u",
             fileName.c_str(), id, si->m_image, g_ImageIndex,
             si->m_cdPosn, kv.second, si->m_cdSize, g_ExpectedSize[fileName]);
        si->m_image = static_cast<uint8_t>(g_ImageIndex);
        si->m_cdPosn = kv.second;
        si->m_cdSize = g_ExpectedSize[fileName];
        if (EntryRedirected(fileName, nullptr, nullptr)) { okCount++; newlyApplied++; }
    }
    if (!retry || newlyApplied > 0 || okCount == total)
        VLog("Redirect manual selesai (%s): %d/%d entri ok, %zu ditunda",
             fromWhere, okCount, total, deferredFiles.size());
    if (retry && newlyApplied == 0 && okCount != total)
        return; // belum ada perubahan, jangan spam status/log
    DiagRefreshVloaderIds();
    VLog("DIAG: sesudah redirect, %zu id Vloader dipantau", g_DiagVloaderIds.size());
    {
        int globalOk = 0, globalWant = 0;
        for (const auto& kv : g_ExpectedPosn)
        {
            std::string b = kv.first.substr(0, kv.first.rfind('.'));
            if (!g_LiveModel.load() || ItemDisabled("model:" + b) ||
                !SkinEnabled(b)) continue;
            globalWant++;
            if (EntryRedirected(kv.first, nullptr, nullptr)) globalOk++;
        }
        g_Applied = (globalOk == globalWant);
        g_AnyApplied = globalOk > 0;
    }

    for (const auto& kv : g_LastSkins)
    {
        const std::string& name = kv.first;
        if (!kv.second.dff) continue;
        if (scope == 1 && kv.second.category != "weapon") continue;
        if (scope == 2 && kv.second.category != "vehicle") continue;
        if (scope == 3 && kv.second.category != "toys") continue;
        if (scope == 4 && kv.second.category != "environment") continue;
        if (!g_LiveModel.load() || ItemDisabled("model:" + name) ||
            !SkinEnabled(name))
        {
            g_SkinState[name] = "dinonaktifkan_live";
            VLog("Hasil %s: kategori_dinonaktifkan", name.c_str());
            continue;
        }
        LogModelInfo("sesudah redirect manual", name);
        bool dffOk = EntryRedirected(name + ".dff", nullptr, nullptr);
        if (!dffOk && unknownFiles.count(name + ".dff"))
        {
            g_SkinState[name] = "model_tidak_dikenal_game";
            VLog("Hasil %s: model_tidak_dikenal_game", name.c_str());
            continue;
        }
        if (!dffOk && deferredFiles.count(name + ".dff"))
        {
            g_SkinState[name] = "menunggu_unload";
            VLog("Hasil %s: menunggu_unload", name.c_str());
            continue;
        }
        // TXD tidak lagi di IMG (0.7.10); tekstur via callback dari
        // file .txd langsung, jadi status cukup dari keberadaan file.
        bool hasTxd = kv.second.txd;
        g_SkinState[name] = dffOk ? (hasTxd ? "dff+txd_ok" : "dff_ok")
                                  : "redirect_gagal";
        VLog("Hasil %s: %s", name.c_str(), g_SkinState[name].c_str());
    }
}

// Minta redirect; TIDAK menyentuh streaming dari thread pemanggil.
// Dieksekusi hook CGame::Process di thread game. Kalau hook game
// tidak terpasang, redirect sengaja TIDAK diterapkan dari thread
// delayed (lebih aman model tidak terganti daripada heap corrupt).
static void RequestRedirect(const char* fromWhere)
{
    if (!g_GameHookInstalled.load())
    {
        // 0.9.2 nezuko32: simbol CGame::Process belum terverifikasi
        // export di libGTASA 32-bit Nezuko/James. Tanpa fallback,
        // redirect tidak akan pernah jalan di sana. Fallback aman:
        // fase delayed-15/30/45s menerapkan redirect dari thread
        // delayed HANYA untuk entri status=0 (deferral tanpa
        // RemoveModel tetap berlaku, beda dari 0.8.1 yang crash
        // karena RemoveModel model loaded dari thread delayed;
        // 0.7.2 membuktikan redirect delayed-thread jalan di
        // Nezuko/James). Pending tetap dipasang di sini.
        g_RedirectSource.store(3);
        bool wasFb = g_RedirectPending.exchange(true);
        VLog("ApplyRedirect (%s): hook CGame::Process tidak terpasang, "
             "fallback delayed-thread dijadwalkan%s", fromWhere,
             wasFb ? " (sudah pending)" : "");
        return;
    }
    g_RedirectSource.store(std::string(fromWhere).find("LoadCd") != std::string::npos ? 2 : 1);
    bool was = g_RedirectPending.exchange(true);
    VLog("ApplyRedirect (%s): dijadwalkan ke thread game%s", fromWhere,
         was ? " (sudah pending)" : "");
}

static void HookedLoadCdDirectory()
{
    g_LoadCdCalls++;
    VLog("CStreaming::LoadCdDirectory() terpanggil ke-%d", g_LoadCdCalls);
    if (g_OrigLoadCdDirectory) g_OrigLoadCdDirectory();
    RequestRedirect("hook LoadCdDirectory");
}

// Menu pilihan kendaraan server (mis. /v UIF, kategori Industrial
// berisi benson) spawn mobil beneran lewat script, bukan cuma gambar
// textdraw. Crashlog menunjukkan jalur CreateCarForScript ->
// CAutomobile ctor -> SetupSuspensionLines null. Dugaan: model custom
// besar (benson DFF 5,2 MB) belum selesai streaming saat mobil dibuat,
// jadi node roda belum ada. Hook ini memastikan model kendaraan
// Vloader dimuat penuh dulu, di thread game, sebelum mobil dibuat.
static void* HookedCreateCarForScript(int modelId, CVectorLayout pos,
                                      unsigned char mission)
{
    bool isVloaderVehicle = false;
    std::string vehicleName;
    if (g_GetModelInfo)
    {
        for (const auto& kv : g_LastSkins)
        {
            if (kv.second.category != "vehicle" || !kv.second.dff) continue;
            int id = -1;
            if (g_GetModelInfo(kv.first.c_str(), &id) && id == modelId)
            {
                isVloaderVehicle = true;
                vehicleName = kv.first;
                break;
            }
        }
    }
    if (isVloaderVehicle)
    {
        StreamingInfoLayout* si = InfoForModel(modelId);
        int status = si ? si->m_status : -1;
        VLog("CreateCarForScript model=%d (%s) status streaming=%d",
             modelId, vehicleName.c_str(), status);
        if (status != 1 && (g_OrigRequestModel || g_RequestModel) && g_LoadAllRequestedModels)
        {
            // STREAMING_GAME_REQUIRED = 0x04; pakai trampoline asli
            // supaya tidak rekursi lewat hook diagnostik 0.8.1.
            (g_OrigRequestModel ? g_OrigRequestModel : g_RequestModel)(modelId, 0x04);
            g_LoadAllRequestedModels(false);
            si = InfoForModel(modelId);
            VLog("CreateCarForScript preload %s selesai, status=%d",
                 vehicleName.c_str(), si ? si->m_status : -1);
        }
    }
    void* car = g_OrigCreateCarForScript
        ? g_OrigCreateCarForScript(modelId, pos, mission) : nullptr;
    if (isVloaderVehicle && car)
    {
        std::lock_guard<std::mutex> lk(g_TrackedCarsMutex);
        g_TrackedCars[car] = modelId;
        VLog("CreateCarForScript %s selesai car=%p", vehicleName.c_str(), car);
    }
    return car;
}

// ------------------------------------------------- 0.8.1 diagnostik load
// Crash 0.8.0 offline: redirect 11/11 terapan di delayed-15s, lalu
// crash saat game loading, sebelum autotest spawn (queue=0,
// spawned=0, tanpa TexFind/CreateCar). Jadi tersangka adalah model
// yang diminta/dimuat game sendiri saat loading sesudah redirect.
// Hook ini HANYA logging, tanpa perubahan perilaku: RequestModel
// dan RemoveModel dicatat untuk id model Vloader (selalu) dan 300
// request pertama model lain, lengkap status/image/cdSize sebelum
// panggilan asli. Baris terakhir sebelum crash = model tersangka.
// Simbol terverifikasi export di libGTASA.so Alyn (nm):
// _ZN10CStreaming12RequestModelEii, _ZN10CStreaming11RemoveModelEi.
static void DiagRefreshVloaderIds()
{
    if (!g_GetModelInfo) return;
    for (const auto& kv : g_LastSkins)
    {
        if (!kv.second.dff) continue;
        int id = -1;
        void* info = g_GetModelInfo(kv.first.c_str(), &id);
        if (info && id >= 0)
        {
            g_DiagVloaderIds[id] = kv.first;
            g_DiagVloaderCats[id] = kv.second.category;
            g_DiagModelInfoPtrs[id] = info;
        }
    }
}


// 0.9.16: redam spam log Request/Remove berulang identik
// (para_pack loop 33 ribu baris di report 0.9.15). Baris pertama
// dicatat, pengulangan identik dihitung, ringkasan dicatat saat
// tanda tangan berubah.
static bool DiagSpamAllow(const std::string& sig)
{
    static std::string lastSig;
    static int suppressed = 0;
    if (sig == lastSig) { suppressed++; return false; }
    if (suppressed > 0)
        VLog("DIAG (spam diredam: %d baris identik dilewati)",
             suppressed);
    suppressed = 0;
    lastSig = sig;
    return true;
}

static void HookedRequestModel(int index, int flags)
{
    static int diagOtherCount = 0;
    auto it = g_DiagVloaderIds.find(index);
    bool isVloader = it != g_DiagVloaderIds.end();
    auto catIt = g_DiagVloaderCats.find(index);
    bool isToys = catIt != g_DiagVloaderCats.end() && catIt->second == "toys";
    int diagHooks = ConfigInt("diag_hooks", 1);
    // 0.9.18: diag_hooks=1 hanya ringkasan RequestModel toys +
    // bracket Convert toys. Tanpa LogModelInfoFields/hot-path log
    // kategori lain, supaya ANR fix 0.9.17 tidak mundur.
    if (diagHooks == 1 && !isToys)
    {
        if (g_OrigRequestModel) g_OrigRequestModel(index, flags);
        return;
    }
    StreamingInfoLayout* siBefore = InfoForModel(index);
    int statusBefore = siBefore ? siBefore->m_status : -1;
    if (g_OrigRequestModel) g_OrigRequestModel(index, flags);
    StreamingInfoLayout* siAfter = InfoForModel(index);
    int statusAfter = siAfter ? siAfter->m_status : -1;
    if (isToys)
    {
        static std::map<int,int> toysReqCount;
        static std::map<int,int> toysLastStatus;
        int count = ++toysReqCount[index];
        bool changed = toysLastStatus[index] != statusAfter;
        toysLastStatus[index] = statusAfter;
        if (count == 1 || changed || count % 100 == 0)
            VLog("DIAG RequestModel toys id=%d %s flags=0x%X status %d->%d image=%u cdPosn=%u cdSize=%u (request ke-%d)",
                 index, it->second.c_str(), flags, statusBefore, statusAfter,
                 siAfter ? siAfter->m_image : 0,
                 siAfter ? siAfter->m_cdPosn : 0,
                 siAfter ? siAfter->m_cdSize : 0, count);
        return;
    }
    bool spamOk = !isVloader || DiagSpamAllow(
        "req" + std::to_string(index) + ":" + std::to_string(flags));
    if (spamOk && (isVloader || diagOtherCount < 50))
    {
        if (!isVloader) diagOtherCount++;
        VLog("DIAG RequestModel id=%d%s%s flags=0x%X status=%d image=%u cdPosn=%u cdSize=%u",
             index, isVloader ? " VLOADER " : "",
             isVloader ? it->second.c_str() : "", flags, statusBefore,
             siBefore ? siBefore->m_image : 0,
             siBefore ? siBefore->m_cdPosn : 0,
             siBefore ? siBefore->m_cdSize : 0);
    }
    if (spamOk && catIt != g_DiagVloaderCats.end() &&
        catIt->second == "environment")
        LogModelInfoFields("RequestModel", it->second, index,
                           g_DiagModelInfoPtrs[index]);
    if (spamOk && catIt != g_DiagVloaderCats.end() &&
        catIt->second == "environment")
        VLog("DIAG RequestModel sesudah id=%d %s [%s] status=%d",
             index, it->second.c_str(), catIt->second.c_str(), statusAfter);
}

// 0.9.8 diag env freeze: bracket LoadAllRequestedModels bila ada
// model environment/toys yang sedang loading (status=3). Log
// "masuk" tanpa "keluar" = freeze di dalam convert/load streaming;
// "keluar" + status=1 = load beres, freeze sesudahnya (render).
static void HookedLoadAllRequestedModels(bool bOnlyPriorityRequests)
{
    std::string pending;
    for (const auto& kv : g_DiagVloaderCats)
    {
        if (kv.second != "environment" && kv.second != "toys") continue;
        StreamingInfoLayout* si = InfoForModel(kv.first);
        if (si && si->m_status == 3)
            pending += " " + g_DiagVloaderIds[kv.first] + "(" +
                       std::to_string(kv.first) + ")";
    }
    if (!pending.empty())
        VLog("DIAG LoadAll masuk, env/toys loading:%s", pending.c_str());
    if (g_OrigLoadAllRequestedModels)
        g_OrigLoadAllRequestedModels(bOnlyPriorityRequests);
    if (!pending.empty())
    {
        std::string after;
        for (const auto& kv : g_DiagVloaderCats)
        {
            if (kv.second != "environment" && kv.second != "toys") continue;
            StreamingInfoLayout* si = InfoForModel(kv.first);
            after += " " + g_DiagVloaderIds[kv.first] + "=" +
                     std::to_string(si ? si->m_status : -1);
        }
        VLog("DIAG LoadAll keluar, status env/toys:%s", after.c_str());
    }
}

static void HookedRemoveModel(int index)
{
    auto it = g_DiagVloaderIds.find(index);
    if (it != g_DiagVloaderIds.end() &&
        DiagSpamAllow("rem" + std::to_string(index)))
    {
        StreamingInfoLayout* si = InfoForModel(index);
        VLog("DIAG RemoveModel id=%d VLOADER %s status=%d image=%u cdSize=%u",
             index, it->second.c_str(), si ? si->m_status : -1,
             si ? si->m_image : 0, si ? si->m_cdSize : 0);
    }
    if (g_OrigRemoveModel) g_OrigRemoveModel(index);
}


// Beta 1.0 UI4: bukti James 2026-12-18 18:38 (UI3) —
// version=1.0-beta-ui3, toys_tex_read_served=16, neckgold_neckgold
// TERLAYANI via RwTextureRead di dalam Convert para_pack, tapi
// ToysMat matList offset standar 80 tidak valid (num=0 mats=0) dan
// toys_mat_seen/null/patched=0/0/0. Jadi layout RpGeometry mobile
// James beda dari RW 3.7 standar; UI3 tidak pernah patch apa pun.
// UI4 mencari triple matList {materials,num,space} di 256 byte
// pertama geometry, HANYA menerima kandidat yang seluruh pointer
// array/material/teksturnya berada di mapping readable
// /proc/self/maps dan nama tekstur material cocok nama DFF model
// ini (atau null). Kandidat ambigu = tidak patch, hanya log.
// Ini membuktikan offset asli + pointer tekstur material di sesi
// berikutnya, bukan tebakan offset baru.
struct ReadableRange { uintptr_t lo, hi; };
static std::vector<ReadableRange> ReadableRanges()
{
    std::vector<ReadableRange> out;
    std::string maps = ReadWholeFile("/proc/self/maps", 1 << 20);
    size_t pos = 0;
    while (pos < maps.size())
    {
        size_t eol = maps.find('\n', pos);
        if (eol == std::string::npos) eol = maps.size();
        std::string line = maps.substr(pos, eol - pos);
        pos = eol + 1;
        unsigned long long lo = 0, hi = 0; char perms[8] = {0};
        if (sscanf(line.c_str(), "%llx-%llx %7s", &lo, &hi, perms) == 3 &&
            perms[0] == 'r')
            out.push_back({(uintptr_t)lo, (uintptr_t)hi});
    }
    return out;
}
static bool RangeReadable(const std::vector<ReadableRange>& ranges,
                          const void* ptr, size_t bytes)
{
    uintptr_t a = reinterpret_cast<uintptr_t>(ptr);
    if (!a || (a & (sizeof(void*) - 1))) return false;
    for (const auto& r : ranges)
        if (a >= r.lo && a + bytes >= a && a + bytes <= r.hi) return true;
    return false;
}
static std::string RwTextureNameAt(const void* tex, size_t off,
                                   const std::vector<ReadableRange>& ranges)
{
    if (!RangeReadable(ranges, static_cast<const char*>(tex) + off, 32))
        return "";
    char buf[33] = {0};
    memcpy(buf, static_cast<const char*>(tex) + off, 32);
    if (!buf[0]) return "";
    for (int i = 0; buf[i]; i++)
        if (buf[i] < 32 || buf[i] > 126) return "";
    return ToLower(buf);
}
static void PatchToysEnvMaterials(void* geom, const std::string& model)
{
    if (!geom || !g_PrepDone.load(std::memory_order_acquire)) return;
    auto namesIt = g_ModelTexNames.find(model);
    if (namesIt == g_ModelTexNames.end() || namesIt->second.empty()) return;
    std::set<std::string> want(namesIt->second.begin(), namesIt->second.end());
    auto ranges = ReadableRanges();
    if (!RangeReadable(ranges, geom, 256))
    {
        VLog("ToysMat %s: geometry %p tidak readable 256B, lewati (UI4)",
             model.c_str(), geom);
        return;
    }
    struct Cand { size_t off; void** mats; int num; int score; };
    std::vector<Cand> cands;
    char* g = static_cast<char*>(geom);
    for (size_t off = 0; off + sizeof(void*) + 8 <= 256; off += 4)
    {
        void** mats = nullptr; int num = 0, space = 0;
        memcpy(&mats, g + off, sizeof(mats));
        memcpy(&num, g + off + sizeof(void*), 4);
        memcpy(&space, g + off + sizeof(void*) + 4, 4);
        if (num <= 0 || num > 512 || space < num || space > 4096) continue;
        if (!RangeReadable(ranges, mats, (size_t)num * sizeof(void*))) continue;
        int score = 0; bool ok = true;
        for (int i = 0; i < num; i++)
        {
            void* mat = mats[i];
            if (!RangeReadable(ranges, mat, 64)) { ok = false; break; }
            void* tex = nullptr; memcpy(&tex, mat, sizeof(tex));
            if (!tex) { score += 1; continue; }
            if (!RangeReadable(ranges, tex, 96)) { ok = false; break; }
            // RwTexture.name: coba layout standar (20/40) + asumsi UI3 (16/32)
            std::string n1 = RwTextureNameAt(tex, sizeof(void*) == 4 ? 20 : 40, ranges);
            std::string n2 = RwTextureNameAt(tex, sizeof(void*) == 4 ? 16 : 32, ranges);
            if (want.count(n1) || want.count(n2)) score += 4;
            else if (!n1.empty() || !n2.empty()) score += 1;
            else { ok = false; break; }
        }
        if (ok && score > 0) cands.push_back({off, mats, num, score});
    }
    if (cands.empty())
    {
        VLog("ToysMat %s geom=%p: tidak ada kandidat matList valid 0..256 (UI4)",
             model.c_str(), geom);
        return;
    }
    std::sort(cands.begin(), cands.end(),
              [](const Cand& a, const Cand& b) { return a.score > b.score; });
    if (cands.size() > 1 && cands[0].score == cands[1].score)
    {
        VLog("ToysMat %s: kandidat ambigu off=%zu/%zu score=%d, tidak patch (UI4)",
             model.c_str(), cands[0].off, cands[1].off, cands[0].score);
        return;
    }
    Cand c = cands[0];
    g_ToysMatOffset.store((int)c.off);
    int nullCount = 0, patched = 0; size_t nameIdx = 0;
    for (int i = 0; i < c.num; i++)
    {
        void* mat = c.mats[i];
        void* tex = nullptr; memcpy(&tex, mat, sizeof(tex));
        if (tex)
        {
            std::string n1 = RwTextureNameAt(tex, sizeof(void*) == 4 ? 20 : 40, ranges);
            std::string n2 = RwTextureNameAt(tex, sizeof(void*) == 4 ? 16 : 32, ranges);
            std::string nm = want.count(n1) ? n1 : n2;
            VLog("ToysMat %s mat%d tex=%p nama='%s'/'%s' (UI4)",
                 model.c_str(), i, tex, n1.c_str(), n2.c_str());
            if (want.count(nm))
            {
                if (void* ours = ServeToysEnvTexture(nm.c_str(), false))
                {
                    VLog("ToysMat %s mat%d ours=%p sama=%d (UI4)",
                         model.c_str(), i, ours, ours == tex ? 1 : 0);
                    if (ours != tex) { memcpy(mat, &ours, sizeof(ours)); patched++; }
                }
            }
            continue;
        }
        nullCount++;
        while (nameIdx < namesIt->second.size())
        {
            const std::string& nm = namesIt->second[nameIdx++];
            if (!g_ToysEnvTexNames.count(nm)) continue;
            if (void* ours = ServeToysEnvTexture(nm.c_str(), false))
            {
                memcpy(mat, &ours, sizeof(ours)); patched++; break;
            }
        }
    }
    g_ToysMatSeen += c.num;
    g_ToysMatNull += nullCount;
    g_ToysMatPatched += patched;
    VLog("ToysMat %s geom=%p off=%zu mats=%d null=%d patched=%d score=%d (Beta 1.0 UI4)",
         model.c_str(), geom, c.off, c.num, nullCount, patched, c.score);
}

// 0.9.10: log masuk/keluar ConvertBufferToObject khusus
// environment/toys. Masuk tanpa keluar = freeze di convert
// (streaming thread); keluar = load beres, freeze sesudahnya.
static int HookedConvertBufferToObject(char* buffer, int modelId, int a3)
{
    auto cat = g_DiagVloaderCats.find(modelId);
    int diagHooks = ConfigInt("diag_hooks", 1);
    bool env = cat != g_DiagVloaderCats.end() &&
               (cat->second == "toys" || cat->second == "environment");
    bool diagLog = env && (cat->second == "toys" || diagHooks >= 2);
    if (env) g_DiagEnvConvertId = modelId; // UI3: patch material
    if (diagLog)
    {
        uint32_t chunk = 0;
        if (buffer) memcpy(&chunk, buffer, 4);
        VLog("DIAG Convert masuk id=%d %s [%s] chunk=0x%X a3=%d",
             modelId, g_DiagVloaderIds[modelId].c_str(),
             cat->second.c_str(), chunk, a3);
        if (diagHooks >= 2)
            LogModelInfoFields("ConvertMasuk", g_DiagVloaderIds[modelId],
                               modelId, g_DiagModelInfoPtrs[modelId]);
    }
    int r = g_OrigConvertBufferToObject
        ? g_OrigConvertBufferToObject(buffer, modelId, a3) : 0;
    if (diagLog)
    {
        StreamingInfoLayout* si = InfoForModel(modelId);
        VLog("DIAG Convert keluar id=%d hasil=%d status=%d",
             modelId, r, si ? si->m_status : -1);
        if (diagHooks >= 2)
            LogModelInfoFields("ConvertKeluar", g_DiagVloaderIds[modelId],
                               modelId, g_DiagModelInfoPtrs[modelId]);
    }
    if (env) { g_DiagEnvConvertId = -1; FlushLog(); } // UI5 bukti Convert
    return r;
}

static int HookedLoadAtomicFile(void* stream, unsigned int modelId)
{
    auto cat = g_DiagVloaderCats.find((int)modelId);
    bool env = cat != g_DiagVloaderCats.end() &&
               (cat->second == "environment" || cat->second == "toys");
    if (env)
        VLog("DIAG LoadAtomicFile masuk id=%u %s", modelId,
             g_DiagVloaderIds[(int)modelId].c_str());
    int r = g_OrigLoadAtomicFile
        ? g_OrigLoadAtomicFile(stream, modelId) : 0;
    if (env)
        VLog("DIAG LoadAtomicFile keluar id=%u hasil=%d", modelId, r);
    return r;
}

static void* HookedRpGeometryStreamRead(void* stream)
{
    int envId = g_DiagEnvConvertId.load();
    if (envId >= 0)
        VLog("DIAG RpGeometryStreamRead masuk (convert id=%d)", envId);
    void* r = g_OrigRpGeometryStreamRead
        ? g_OrigRpGeometryStreamRead(stream) : nullptr;
    if (envId >= 0 && r)
    {
        auto it = g_DiagVloaderIds.find(envId);
        if (it != g_DiagVloaderIds.end())
            PatchToysEnvMaterials(r, it->second); // Beta 1.0 UI3
        VLog("DIAG RpGeometryStreamRead keluar (convert id=%d) geom=%p",
             envId, r);
    }
    return r;
}

static void InstallDiagHooks()
{
    if (g_DiagHookInstalled) return;
    // 0.9.18: diag_hooks bawaan 1, tetapi HANYA ringkasan
    // RequestModel toys + bracket Convert toys (ringan, tanpa
    // Remove/LoadAll/modelInfo dump) supaya ANR fix 0.9.17 utuh.
    // diag_hooks=0 mati total, 2 = diagnostik penuh lama.
    int diagHooksEarly = ConfigInt("diag_hooks", 1);
    // Beta 1.0 UI3: Convert+RpGeometryStreamRead SELALU dipasang
    // (patch material toys/env), diag_hooks hanya mengatur log +
    // hook diagnostik lain. Config siap pakai diag_hooks=0.
    if (diagHooksEarly <= 0)
        VLog("DIAG: hook diagnostik MATI, Convert+Geometry tetap (UI3)");
    void* handle = aml->GetLibHandle("libGTASA.so");
    if (!handle) { VLog("DIAG: handle libGTASA null"); return; }
    DiagRefreshVloaderIds();
    VLog("DIAG: %zu id model Vloader dipantau", g_DiagVloaderIds.size());
    for (auto& kv : g_DiagVloaderIds)
        VLog("DIAG: pantau id=%d %s", kv.first, kv.second.c_str());
    uintptr_t addr = diagHooksEarly > 0
        ? aml->GetSym(handle, "_ZN10CStreaming12RequestModelEii") : 0;
    VLog("DIAG: hook RequestModel addr=0x%llX",
         static_cast<unsigned long long>(addr));
    if (addr)
    {
        void* orig = nullptr;
        bool ok = aml->Hook(reinterpret_cast<void*>(addr),
                            reinterpret_cast<void*>(&HookedRequestModel),
                            &orig);
        g_OrigRequestModel = reinterpret_cast<RequestModelFn>(orig);
        VLog("DIAG: hook RequestModel terpasang=%d orig=%p",
             ok && g_OrigRequestModel != nullptr,
             reinterpret_cast<void*>(g_OrigRequestModel));
    }
    if (diagHooksEarly >= 2)
    {
    addr = aml->GetSym(handle, "_ZN10CStreaming11RemoveModelEi");
    VLog("DIAG: hook RemoveModel addr=0x%llX",
         static_cast<unsigned long long>(addr));
    if (addr)
    {
        void* orig = nullptr;
        bool ok = aml->Hook(reinterpret_cast<void*>(addr),
                            reinterpret_cast<void*>(&HookedRemoveModel),
                            &orig);
        g_OrigRemoveModel = reinterpret_cast<RemoveModelFn>(orig);
        VLog("DIAG: hook RemoveModel terpasang=%d orig=%p",
             ok && g_OrigRemoveModel != nullptr,
             reinterpret_cast<void*>(g_OrigRemoveModel));
    }
    addr = aml->GetSym(handle, "_ZN10CStreaming22LoadAllRequestedModelsEb");
    VLog("DIAG: hook LoadAllRequestedModels addr=0x%llX",
         static_cast<unsigned long long>(addr));
    if (addr)
    {
        void* orig = nullptr;
        bool ok = aml->Hook(reinterpret_cast<void*>(addr),
                            reinterpret_cast<void*>(&HookedLoadAllRequestedModels),
                            &orig);
        g_OrigLoadAllRequestedModels =
            reinterpret_cast<LoadAllRequestedModelsFn>(orig);
        VLog("DIAG: hook LoadAllRequestedModels terpasang=%d orig=%p",
             ok && g_OrigLoadAllRequestedModels != nullptr,
             reinterpret_cast<void*>(g_OrigLoadAllRequestedModels));
    }
    }
    // 0.9.18: bracket Convert toys bawaan aktif (diag_hooks=1).
    // di 0.9.13 (Convert masuk/keluar status=1 laeroad01), jadi
    // tidak perlu hook hot-path di pemakaian normal.
    // diag_hooks=1 = bracket Convert saja, 2 = tambah
    // LoadAtomicFile+RpGeometryStreamRead, khusus diagnostik.
    int diagHooks = diagHooksEarly;
    VLog("DIAG: bracket hooks AKTIF diag_hooks=%d (%s)", diagHooks,
         diagHooks >= 2 ? "Convert+LoadAtomicFile+RpGeometryStreamRead"
                        : "Request ringkasan + Convert toys saja");
    addr = aml->GetSym(handle, "_ZN10CStreaming21ConvertBufferToObjectEPcii");
    VLog("DIAG: hook ConvertBufferToObject addr=0x%llX",
         static_cast<unsigned long long>(addr));
    if (addr)
    {
        void* orig = nullptr;
        bool ok = aml->Hook(reinterpret_cast<void*>(addr),
                            reinterpret_cast<void*>(&HookedConvertBufferToObject),
                            &orig);
        g_OrigConvertBufferToObject =
            reinterpret_cast<ConvertBufferToObjectFn>(orig);
        VLog("DIAG: hook ConvertBufferToObject terpasang=%d orig=%p",
             ok && g_OrigConvertBufferToObject != nullptr,
             reinterpret_cast<void*>(g_OrigConvertBufferToObject));
    }
    if (diagHooks >= 2)
    {
    addr = aml->GetSym(handle, "_ZN11CFileLoader14LoadAtomicFileEP8RwStreamj");
    VLog("DIAG: hook LoadAtomicFile addr=0x%llX",
         static_cast<unsigned long long>(addr));
    if (addr)
    {
        void* orig = nullptr;
        bool ok = aml->Hook(reinterpret_cast<void*>(addr),
                            reinterpret_cast<void*>(&HookedLoadAtomicFile),
                            &orig);
        g_OrigLoadAtomicFile = reinterpret_cast<LoadAtomicFileFn>(orig);
        VLog("DIAG: hook LoadAtomicFile terpasang=%d orig=%p",
             ok && g_OrigLoadAtomicFile != nullptr,
             reinterpret_cast<void*>(g_OrigLoadAtomicFile));
    }
    }
    addr = aml->GetSym(handle, "_Z20RpGeometryStreamReadP8RwStream");
    VLog("DIAG: hook RpGeometryStreamRead addr=0x%llX",
         static_cast<unsigned long long>(addr));
    if (addr)
    {
        void* orig = nullptr;
        bool ok = aml->Hook(reinterpret_cast<void*>(addr),
                            reinterpret_cast<void*>(&HookedRpGeometryStreamRead),
                            &orig);
        g_OrigRpGeometryStreamRead =
            reinterpret_cast<RpGeometryStreamReadFn>(orig);
        VLog("DIAG: hook RpGeometryStreamRead terpasang=%d orig=%p",
             ok && g_OrigRpGeometryStreamRead != nullptr,
             reinterpret_cast<void*>(g_OrigRpGeometryStreamRead));
    }
    g_DiagHookInstalled = g_OrigConvertBufferToObject != nullptr &&
                         g_OrigRpGeometryStreamRead != nullptr;
    VLog("ToysMat hook Convert=%d Geometry=%d (Beta 1.0 UI3)",
         g_OrigConvertBufferToObject != nullptr,
         g_OrigRpGeometryStreamRead != nullptr);
}

static void InstallCarHook()
{
    if (g_CarHookInstalled) return;
    void* handle = aml->GetLibHandle("libGTASA.so");
    if (!handle) { VLog("Hook mobil: handle libGTASA null"); return; }
    uintptr_t addr = aml->GetSym(handle, "_ZN8CCarCtrl18CreateCarForScriptEi7CVectorh");
    VLog("Hook CreateCarForScript addr=0x%llX",
         static_cast<unsigned long long>(addr));
    if (!addr) return;
    void* orig = nullptr;
    bool ok = aml->Hook(reinterpret_cast<void*>(addr),
                        reinterpret_cast<void*>(&HookedCreateCarForScript),
                        &orig);
    g_OrigCreateCarForScript = reinterpret_cast<CreateCarForScriptFn>(orig);
    g_CarHookInstalled = ok && g_OrigCreateCarForScript != nullptr;
    VLog("Hook CreateCarForScript terpasang=%d orig=%p",
         g_CarHookInstalled,
         reinterpret_cast<void*>(g_OrigCreateCarForScript));
}

static void InstallStreamingHook()
{
    if (g_HookInstalled) return;
    void* handle = aml->GetLibHandle("libGTASA.so");
    if (!handle) { VLog("Hook: handle libGTASA null"); return; }
    uintptr_t addr = aml->GetSym(handle, "_ZN10CStreaming15LoadCdDirectoryEv");
    VLog("Hook LoadCdDirectory addr=0x%llX", static_cast<unsigned long long>(addr));
    if (!addr) return;
    void* orig = nullptr;
    bool ok = aml->Hook(reinterpret_cast<void*>(addr),
                        reinterpret_cast<void*>(&HookedLoadCdDirectory), &orig);
    g_OrigLoadCdDirectory = reinterpret_cast<LoadCdDirectoryFn>(orig);
    g_HookInstalled = ok && g_OrigLoadCdDirectory != nullptr;
    VLog("Hook LoadCdDirectory terpasang=%d orig=%p", g_HookInstalled,
         reinterpret_cast<void*>(g_OrigLoadCdDirectory));
}


// ------------------------------------------------------- offline autotest
// 0.8.0-aml-offline: tes OFFLINE full AML, tanpa MonetLoader Lua.
// UI sederhana = ShowToast (AML 1.0.2, aman di bawah floor 1.2.1)
// + config.ini + status.ini/vloader.log. Auto-spawn kendaraan aktif
// satu per satu di thread game lewat hook CGame::Process, supaya
// spawn tidak dilakukan dari thread engine. Simbol terverifikasi
// export di libGTASA.so Alyn: FindPlayerCoors, CreateCarForScript,
// CGame::Process.
static bool g_OfflineDone = false;
static bool g_OfflineStarted = false;
static size_t g_OfflineIndex = 0;
struct OfflineItem { std::string name; int id; std::string category; };
static std::vector<OfflineItem> g_OfflineQueue;
static std::chrono::steady_clock::time_point g_OfflineNext;
static std::chrono::steady_clock::time_point g_OfflineStartAt;

static void OfflineToast(bool longer, const std::string& msg)
{
    VLog("OFFLINE-UI: %s", msg.c_str());
    if (aml) aml->ShowToast(longer, "%s", msg.c_str());
}

static void OfflineBuildQueue()
{
    g_OfflineQueue.clear();
    std::string only = ToLower(ConfigStr("offline_only", ""));
    int maxCount = ConfigInt("offline_max", 0);
    // 0.8.7: antrian semua kategori. Kendaraan di-spawn beneran;
    // skin/weapon/object hanya RequestModel+LoadAllRequestedModels
    // lalu statusnya dicatat (spawn ped tidak aman dibuktikan di
    // sini). Urutan kendaraan dulu, lalu skin, weapon, object.
    const char* order[] = {"vehicle", "skin", "weapon", "environment", "toys"};
    for (const char* cat : order)
    for (const auto& kv : g_LastSkins)
    {
        if (kv.second.category != cat || !kv.second.dff) continue;
        if (!SkinEnabled(kv.first)) continue;
        if (!EntryRedirected(kv.first + ".dff", nullptr, nullptr)) continue; // 0.8.8: lewati menunggu_unload
        if (!only.empty() && kv.first != only) continue;
        int id = -1;
        if (g_GetModelInfo) g_GetModelInfo(kv.first.c_str(), &id);
        g_OfflineQueue.push_back({kv.first, id, kv.second.category});
        if (maxCount > 0 && (int)g_OfflineQueue.size() >= maxCount) break;
    }
    VLog("OFFLINE: antrian %zu model semua kategori", g_OfflineQueue.size());
    for (auto& q : g_OfflineQueue)
        VLog("OFFLINE: antri %s id=%d kategori=%s", q.name.c_str(), q.id,
             q.category.c_str());
}

static void OfflineStep()
{
    if (!g_PrepDone.load()) return; // 0.9.17
    if (g_OfflineDone) return;
    if (ConfigInt("offline_autotest", 0) == 0) { g_OfflineDone = true; return; }
    if (!g_LateRedirectDone || !g_AnyApplied || !StreamingInitialised())
    {
        static int lastState = -1;
        int state = (g_LateRedirectDone ? 4 : 0) +
                    (g_AnyApplied ? 2 : 0) + (StreamingInitialised() ? 1 : 0);
        if (state != lastState)
        {
            lastState = state;
            VLog("DIAG autotest menunggu: lateDone=%d applied=%d streamingInit=%d",
                 g_LateRedirectDone ? 1 : 0, g_AnyApplied ? 1 : 0,
                 StreamingInitialised() ? 1 : 0);
        }
        return;
    }
    auto now = std::chrono::steady_clock::now();
    if (!g_OfflineStarted)
    {
        g_OfflineStarted = true;
        int delay = ConfigInt("offline_delay_sec", 20);
        if (delay < 0) delay = 0;
        g_OfflineStartAt = now + std::chrono::seconds(delay);
        g_OfflineNext = g_OfflineStartAt;
        OfflineBuildQueue();
        OfflineToast(true, "Vloader Beta 1.0 restore: autotest mulai " +
                     std::to_string(delay) + " detik lagi, " +
                     std::to_string(g_OfflineQueue.size()) + " model");
        RefreshStatusFile("offline-menunggu");
        return;
    }
    if (now < g_OfflineNext) return;
    if (g_OfflineIndex >= g_OfflineQueue.size())
    {
        g_OfflineDone = true;
        OfflineToast(true, "Vloader offline: autotest SELESAI, semua model dicek");
        VLog("OFFLINE: autotest selesai %zu model", g_OfflineQueue.size());
        RefreshStatusFile("offline-selesai");
        return;
    }
    OfflineItem item = g_OfflineQueue[g_OfflineIndex];
    int interval = ConfigInt("offline_interval_sec", 8);
    if (interval < 2) interval = 2;
    g_OfflineNext = now + std::chrono::seconds(interval);
    g_OfflineIndex++;
    if (item.category != "vehicle")
    {
        // Skin/weapon/object: buktikan model bisa di-load streaming
        // tanpa spawn entitas. Status 1 = loaded.
        StreamingInfoLayout* si2 = item.id >= 0 ? InfoForModel(item.id) : nullptr;
        int before = si2 ? si2->m_status : -1;
        VLog("OFFLINE: cek %zu/%zu %s id=%d kategori=%s status=%d",
             g_OfflineIndex, g_OfflineQueue.size(), item.name.c_str(),
             item.id, item.category.c_str(), before);
        OfflineToast(false, "Vloader offline: cek " + item.name + " (" +
                     std::to_string(g_OfflineIndex) + "/" +
                     std::to_string(g_OfflineQueue.size()) + ")");
        if (item.id >= 0 && before != 1 &&
            (g_OrigRequestModel || g_RequestModel) && g_LoadAllRequestedModels)
        {
            (g_OrigRequestModel ? g_OrigRequestModel : g_RequestModel)(item.id, 0x04);
            g_LoadAllRequestedModels(false);
        }
        si2 = item.id >= 0 ? InfoForModel(item.id) : nullptr;
        VLog("OFFLINE: hasil cek %s id=%d kategori=%s status=%d",
             item.name.c_str(), item.id, item.category.c_str(),
             si2 ? si2->m_status : -1);
        RefreshStatusFile("offline-cek-model");
        return;
    }
    if (item.id < 0 || !g_CreateCarForScript)
    {
        VLog("OFFLINE: lewati %s id=%d createCar=%p", item.name.c_str(),
             item.id, (void*)g_CreateCarForScript);
        OfflineToast(false, "Vloader offline: lewati " + item.name);
        return;
    }
    StreamingInfoLayout* si = InfoForModel(item.id);
    int statusBefore = si ? si->m_status : -1;
    VLog("OFFLINE: spawn %zu/%zu %s id=%d status=%d",
         g_OfflineIndex, g_OfflineQueue.size(), item.name.c_str(),
         item.id, statusBefore);
    OfflineToast(false, "Vloader offline: spawn " + item.name + " (" +
                 std::to_string(g_OfflineIndex) + "/" +
                 std::to_string(g_OfflineQueue.size()) + ")");
    if (statusBefore != 1 && (g_OrigRequestModel || g_RequestModel) && g_LoadAllRequestedModels)
    {
        (g_OrigRequestModel ? g_OrigRequestModel : g_RequestModel)(item.id, 0x04);
        g_LoadAllRequestedModels(false);
        si = InfoForModel(item.id);
        VLog("OFFLINE: preload %s status=%d", item.name.c_str(),
             si ? si->m_status : -1);
    }
    CVectorLayout pos{2488.0f, -1666.0f, 13.5f}; // Grove Street fallback
    if (g_FindPlayerCoors)
    {
        CVectorLayout p = g_FindPlayerCoors(0);
        if (p.x != 0.0f || p.y != 0.0f) pos = p;
    }
    pos.x += 6.0f + (float)(g_OfflineIndex - 1) * 7.0f;
    pos.y += 3.0f;
    pos.z += 1.0f;
    VLog("OFFLINE: CreateCarForScript %s id=%d pos=%.1f,%.1f,%.1f",
         item.name.c_str(), item.id, pos.x, pos.y, pos.z);
    void* car = g_CreateCarForScript(item.id, pos, 0);
    si = InfoForModel(item.id);
    VLog("OFFLINE: hasil spawn %s car=%p status=%d", item.name.c_str(),
         car, si ? si->m_status : -1);
    RefreshStatusFile("offline-spawn");
}


// Beta 1.0 UI8: eksekusi reload live SATU baris di thread game.
// Jujur per kategori:
// - Data/Timecyc: penuh live. Gerbang redirect dibalik lalu
//   CTimeCycle::Initialise(false) membaca ulang (custom bila
//   aktif, stok bila mati) -- grafik kembali normal tanpa relog.
// - HUD & Map: tile map kita dicabut (Remove asli + Request stok)
//   atau dipasang lagi; sprite HUD dibuat ulang via
//   CHud::ReInitialise asli dengan gerbang baru.
// - Model: UI10 skin pemain force dua arah. UI11 model loaded
//   weapon/vehicle/environment/toys/skin non-pemain di-rebuild
//   sinkron: entitas pool di-DeleteRwObject, senjata dipegang
//   di-RemoveWeaponModel, base model di-swap+dimuat status=1,
//   lalu SetModelIndex/AddWeaponModel ulang. Simbol/scan pool
//   tidak lengkap = defer jujur, bukan RemoveModel membabi buta
//   (bukti crash 0.8.3/0.8.8).
// - Animasi: file aktif di-direct-load ulang; file mati loose
//   copy dipulihkan + direct-load jalur stok (gerbang mati).
// - Effect: tekstur + file effects.fxp live; sistem FX yang
//   SUDAH termuat di memori game tidak bisa di-unload aman
//   (hook LoadFxProject = jalur crash 0.9.30/0.9.31, tidak
//   dihidupkan lagi) -- berlaku penuh saat game memuat ulang
//   project FX / restart. Dicatat di log, tidak diklaim live.
// UI10: hook CPed::SetModelIndex HANYA melacak skin pemain.
// Alamat wajib di dalam libGTASA + mapping executable (pelajaran
// UiTest 0.10/0.15: GetSym bisa mengembalikan alamat bogus).
static bool AddrExecutableInLib(uintptr_t addr)
{
    uintptr_t base = aml->GetLib("libGTASA.so");
    uintptr_t len = base ? aml->GetLibLength("libGTASA.so") : 0;
    if (!base || !len || addr < base || addr >= base + len) return false;
    std::string maps = ReadWholeFile("/proc/self/maps", 1 << 20);
    size_t pos = 0;
    while (pos < maps.size())
    {
        size_t eol = maps.find('\n', pos);
        if (eol == std::string::npos) eol = maps.size();
        std::string line = maps.substr(pos, eol - pos);
        pos = eol + 1;
        unsigned long long lo = 0, hi = 0; char perms[8] = {0};
        if (sscanf(line.c_str(), "%llx-%llx %7s", &lo, &hi, perms) == 3 &&
            addr >= lo && addr < hi)
            return perms[2] == 'x';
    }
    return false;
}
static void HookedPedSetModelIndex(void* ped, unsigned int modelId)
{
    if (g_OrigPedSetModelIndex) g_OrigPedSetModelIndex(ped, modelId);
    void* player = g_FindPlayerPed ? g_FindPlayerPed(0) : nullptr;
    if (ped && (ped == player || ped == g_PlayerPedPtr.load()))
    {
        g_PlayerPedPtr.store(ped);
        g_PlayerModelId.store((int)modelId);
        VLog("UI10 skin pemain sekarang id=%u (CPed::SetModelIndex)",
             modelId);
    }
}
static void InstallPedSkinHook()
{
    if (g_PedHookInstalled) return;
    void* handle = aml->GetLibHandle("libGTASA.so");
    if (!handle) { VLog("UI10 hook CPed: handle libGTASA null"); return; }
    uintptr_t addr = aml->GetSym(handle, "_ZN4CPed13SetModelIndexEj");
    bool valid = addr && AddrExecutableInLib(addr);
    VLog("UI10 hook CPed::SetModelIndex addr=0x%llX valid=%d "
         "FindPlayerPed=%p DeleteRwObject=%p",
         (unsigned long long)addr, valid ? 1 : 0,
         (void*)g_FindPlayerPed, (void*)g_PedDeleteRwObject);
    if (!valid) return; // tanpa hook, force skin tidak jalan (defer)
    void* orig = nullptr;
    bool ok = aml->Hook(reinterpret_cast<void*>(addr),
                        reinterpret_cast<void*>(&HookedPedSetModelIndex),
                        &orig);
    g_OrigPedSetModelIndex = reinterpret_cast<PedSetModelIndexFn>(orig);
    g_PedHookInstalled = ok && g_OrigPedSetModelIndex != nullptr;
    VLog("UI10 hook CPed::SetModelIndex terpasang=%d orig=%p",
         g_PedHookInstalled ? 1 : 0, orig);
}
// UI10: force live skin PEMAIN saja, dua arah (custom->stok dan
// stok->custom), sinkron penuh di thread game:
//   1. entri streaming diarahkan ke target (stok/custom)
//   2. RemoveModel + RequestModel + LoadAllRequestedModels
//      (model target termuat penuh, status=1 wajib)
//   3. DeleteRwObject pemain (clone clump lama dibuang game)
//   4. CPed::SetModelIndex asli (NoCreate+CreateRwObject+anim,
//      jalur ganti skin game sendiri; disassembly Alyn arm64)
// Clone clump pemain terpisah dari base modelInfo, jadi langkah 2
// tidak membuang clump yang sedang dirender; bila load target
// gagal, langkah 3-4 TIDAK jalan dan tampilan tidak berubah.
// Kategori selain skin tidak disentuh jalur ini.
static void ForcePlayerSkinLiveLocked()
{
    bool symbolsOk = g_PedHookInstalled && g_FindPlayerPed &&
                     g_OrigPedSetModelIndex && g_PedDeleteRwObject &&
                     g_RemoveModel && g_RequestModel &&
                     g_LoadAllRequestedModels;
    void* player = g_FindPlayerPed ? g_FindPlayerPed(0) : nullptr;
    int playerModel = g_PlayerModelId.load();
    if (player && player != g_PlayerPedPtr.load())
    {
        // Pointer pemain berubah tanpa hook menangkapnya: id lama
        // tidak bisa dipercaya, jangan force model yang salah.
        VLog("UI10 force skin dilewati: pointer pemain berubah "
             "(%p -> %p), menunggu SetModelIndex berikutnya",
             g_PlayerPedPtr.load(), player);
        g_PlayerPedPtr.store(player);
        g_PlayerModelId.store(-1);
        return;
    }
    for (const auto& kv : g_ExpectedPosn)
    {
        std::string base = kv.first.substr(0, kv.first.rfind('.'));
        auto catIt = g_LastSkins.find(base);
        std::string cat = catIt != g_LastSkins.end()
                              ? catIt->second.category : "";
        int id = -1; StreamingInfoLayout* si = nullptr;
        bool redirected = EntryRedirected(kv.first, &id, &si);
        if (!si) continue;
        bool wantOn = g_LiveModel.load() &&
                      !ItemDisabled("model:" + base) && SkinEnabled(base);
        auto act = vloader_live::DecidePlayerSkinForce(
            cat == "skin", playerModel, id, redirected, wantOn,
            g_PendingModelRestore.count(kv.first) != 0,
            si->m_status, symbolsOk && player != nullptr);
        if (act == vloader_live::PlayerSkinForce::kNoNeed) continue;
        if (act == vloader_live::PlayerSkinForce::kDefer)
        {
            VLog("UI10 skin pemain %s id=%d belum bisa force live "
                 "(simbol=%d status=%u), restore ditunda",
                 base.c_str(), id, symbolsOk ? 1 : 0, si->m_status);
            if (!wantOn) g_PendingModelRestore.insert(kv.first);
            continue;
        }
        // Target entri streaming.
        if (wantOn)
        {
            if (!g_OrigStream.count(kv.first))
                g_OrigStream[kv.first] = OrigStreamInfo{
                    id, si->m_image, si->m_cdPosn, si->m_cdSize};
            si->m_image = static_cast<uint8_t>(g_ImageIndex);
            si->m_cdPosn = kv.second;
            si->m_cdSize = g_ExpectedSize[kv.first];
        }
        else
        {
            auto orig = g_OrigStream.find(kv.first);
            if (orig == g_OrigStream.end())
            {
                VLog("UI10 skin pemain %s: entri stok asli tidak "
                     "tercatat, force dibatalkan", base.c_str());
                continue;
            }
            si->m_image = orig->second.image;
            si->m_cdPosn = orig->second.cdPosn;
            si->m_cdSize = orig->second.cdSize;
        }
        VLog("UI10 force skin pemain %s id=%d -> %s: RemoveModel + "
             "Request + LoadAll (thread game)",
             base.c_str(), id, wantOn ? "CUSTOM" : "STOK/ORIGINAL");
        FlushLog();
        g_RemoveModel(id);
        g_RequestModel(id, 0x04);
        g_LoadAllRequestedModels(false);
        si = InfoForModel(id);
        if (!si || si->m_status != 1)
        {
            // Coba sekali lagi; bila tetap gagal JANGAN sentuh
            // RwObject pemain (tampilan lama tetap utuh).
            g_RequestModel(id, 0x04);
            g_LoadAllRequestedModels(false);
            si = InfoForModel(id);
        }
        if (!si || si->m_status != 1)
        {
            g_PlayerSkinForceLast.store(-1);
            if (!wantOn) g_PendingModelRestore.insert(kv.first);
            VLog("UI10 force skin %s GAGAL: model target status=%d, "
                 "RwObject pemain tidak disentuh",
                 base.c_str(), si ? (int)si->m_status : -1);
            FlushLog();
            continue;
        }
        VLog("UI10 model target %s termuat status=1, DeleteRwObject "
             "+ CPed::SetModelIndex pemain", base.c_str());
        FlushLog();
        g_PedDeleteRwObject(player);
        g_OrigPedSetModelIndex(player, (unsigned int)id);
        g_PlayerModelId.store(id);
        g_PlayerPedPtr.store(player);
        g_PendingModelRestore.erase(kv.first);
        g_SkinState[base] = wantOn ? "dff+txd_ok" : "dinonaktifkan_live";
        g_PlayerSkinForceCount.fetch_add(1);
        g_PlayerSkinForceLast.store(wantOn ? 2 : 1);
        VLog("UI10 force skin pemain %s SELESAI -> %s tanpa relog "
             "(force ke-%d)", base.c_str(),
             wantOn ? "CUSTOM" : "STOK/ORIGINAL",
             g_PlayerSkinForceCount.load());
        FlushLog();
    }
}
// UI13: heavy live rebuild model loaded (weapon/vehicle/
// environment/toys/skin non-pemain). Prinsip anti-crash 0.8.3/
// 0.8.8: JANGAN RemoveModel selagi entitas hidup masih menunjuk
// clump/col lama. Urutan sinkron thread game:
//   1. temukan entitas hidup model target di pool game
//   2. DeleteRwObject tiap entitas (virtual slot 9) dan
//      CPed::RemoveWeaponModel untuk senjata yang dipegang
//   3. arahkan streaming entry ke target, RemoveModel +
//      RequestModel + LoadAllRequestedModels, wajib status=1
//   4. SetModelIndex tiap entitas (virtual slot 6; override
//      vehicle/ped ikut jalan) + AddWeaponModel lagi
// Slot vtable dibuktikan dari relokasi vtable Alyn arm64:
// 0 D2,1 D0,2 Add,3 AddRect,4 Remove,5 SetIsStatic,
// 6 SetModelIndex,7 SetModelIndexNoCreate,8 CreateRwObject,
// 9 DeleteRwObject. Runtime wajib slot7 == alamat simbol
// CEntity::SetModelIndexNoCreate; kalau tidak cocok, defer.
static bool AddrInLibFast(uintptr_t addr)
{
    static uintptr_t base = 0, len = 0;
    if (!base)
    {
        base = aml->GetLib("libGTASA.so");
        len = base ? aml->GetLibLength("libGTASA.so") : 0;
    }
    return base && len && addr >= base && addr < base + len;
}
static int EntityModelIdAt(void* entity, int offset)
{
    if (!entity || offset <= 0) return -1;
    int16_t v;
    memcpy(&v, reinterpret_cast<char*>(entity) + offset, sizeof(v));
    return v;
}
static int EntityModelId(void* entity)
{
    int offset = g_HeavyModelIdOffset.load();
    if (offset <= 0)
#if defined(__aarch64__)
        offset = 0x32;
#else
        offset = 0x26;
#endif
    return EntityModelIdAt(entity, offset);
}
// UI12: offset m_nModelIndex arm32 tidak ditebak. Kalibrasi dari
// ped pemain yang model id-nya diketahui pasti (hook UI10):
// kandidat yang nilainya persis id pemain menang; seri/ragu =
// tetap default dan log mencatat kandidatnya sebagai bukti.
static void CalibrateEntityModelIdOffset()
{
    if (g_HeavyModelIdOffset.load() > 0) return;
#if defined(__aarch64__)
    const int carCandidates[] = {0x32, 0x2E, 0x36, 0x2A};
#else
    const int carCandidates[] = {0x26, 0x22, 0x2A, 0x1E};
#endif
    // UI17: kalibrasi dari kendaraan terlacak (model diketahui
    // pasti dari CreateCarForScript). Ped pemain id=0 ambigu:
    // dua field nol cocok (bukti UI15), tidak membuktikan apa pun.
    {
        std::lock_guard<std::mutex> lk(g_TrackedCarsMutex);
        int match = 0, matches = 0;
        for (int cand : carCandidates)
        {
            bool all = !g_TrackedCars.empty();
            for (const auto& kv : g_TrackedCars)
                if (EntityModelIdAt(kv.first, cand) != kv.second)
                    all = false;
            if (all) { match = cand; matches++; }
        }
        if (matches == 1)
        {
            g_HeavyModelIdOffset.store(match);
            VLog("UI17 heavy offset modelId terkalibrasi=0x%X "
                 "(kendaraan terlacak=%zu)", match,
                 g_TrackedCars.size());
            return;
        }
        if (!g_TrackedCars.empty())
            VLog("UI17 heavy offset dari kendaraan terlacak belum "
                 "pasti: kandidat cocok %d dari %zu kendaraan",
                 matches, g_TrackedCars.size());
    }
    void* player = g_PlayerPedPtr.load();
    if (!player && g_FindPlayerPed) player = g_FindPlayerPed(0);
    int playerModel = g_PlayerModelId.load();
    if (!player || playerModel <= 0) return;
#if defined(__aarch64__)
    const int candidates[] = {0x32, 0x2E, 0x36, 0x2A};
#else
    const int candidates[] = {0x26, 0x22, 0x2A, 0x1E};
#endif
    int match = 0, matches = 0;
    for (int cand : candidates)
        if (EntityModelIdAt(player, cand) == playerModel)
        { match = cand; matches++; }
    if (matches == 1)
    {
        g_HeavyModelIdOffset.store(match);
        VLog("UI17 heavy offset modelId terkalibrasi=0x%X "
             "(ped pemain id=%d)", match, playerModel);
    }
    else
        VLog("UI17 heavy offset modelId belum pasti: kandidat cocok "
             "%d untuk id pemain %d, pakai default", matches,
             playerModel);
}
// UI14: segmen PT_LOAD ELF libGTASA dibaca dari header ELF di
// base (magic+class+phoff divalidasi, phnum dibatasi). Ini
// otoritas rentang virtual lib termasuk .bss (p_memsz), bukan
// panjang file dan bukan tebakan mapping maps.
static const std::vector<vloader_live::ElfSegment>& GtasaSegments()
{
    static std::vector<vloader_live::ElfSegment> segs;
    static bool tried = false;
    if (tried) return segs;
    tried = true;
    uintptr_t base = aml->GetLib("libGTASA.so");
    if (!base) return segs;
    const uint8_t* e = reinterpret_cast<const uint8_t*>(base);
    if (e[0] != 0x7F || e[1] != 'E' || e[2] != 'L' || e[3] != 'F')
        return segs;
    bool is64 = e[4] == 2;
    if (!is64 && e[4] != 1) return segs;
    auto rd16 = [&](size_t off) {
        uint16_t v; memcpy(&v, e + off, 2); return v;
    };
    auto rd32 = [&](size_t off) {
        uint32_t v; memcpy(&v, e + off, 4); return v;
    };
    auto rd64 = [&](size_t off) {
        uint64_t v; memcpy(&v, e + off, 8); return v;
    };
    uint64_t phoff = is64 ? rd64(32) : rd32(28);
    uint16_t phentsize = rd16(is64 ? 54 : 42);
    uint16_t phnum = rd16(is64 ? 56 : 44);
    if (!phoff || phoff > (1u << 20) || phnum == 0 || phnum > 64 ||
        phentsize < (is64 ? 56 : 32))
        return segs;
    for (int i = 0; i < phnum; i++)
    {
        size_t off = (size_t)phoff + (size_t)i * phentsize;
        vloader_live::ElfSegment seg;
        if (is64)
        {
            seg.type = rd32(off);
            seg.flags = rd32(off + 4);
            seg.vaddr = rd64(off + 16);
            seg.memsz = rd64(off + 40);
        }
        else
        {
            seg.type = rd32(off);
            seg.vaddr = rd32(off + 8);
            seg.memsz = rd32(off + 20);
            seg.flags = rd32(off + 24);
        }
        if (seg.type == 1 && seg.memsz > 0 && seg.memsz < (256ULL << 20))
            segs.push_back(seg);
    }
    g_HeavyElfSegments.store((int)segs.size());
    for (const auto& seg : segs)
        VLog("UI17 heavy ELF PT_LOAD vaddr=0x%llX memsz=0x%llX "
             "flags=%u", (unsigned long long)seg.vaddr,
             (unsigned long long)seg.memsz, seg.flags);
    return segs;
}
static uintptr_t GtasaBaseCached()
{
    static std::atomic<uintptr_t> cached{0};
    uintptr_t base = cached.load();
    if (!base) { base = aml->GetLib("libGTASA.so"); if (base) cached.store(base); }
    return base;
}
static bool AddrInGtasaSegment(uintptr_t addr, bool writable,
                               bool executable)
{
    // UI17: GetLib TIDAK boleh dipanggil di hot path validasi
    // (UI14: ~82 ribu panggilan saat scan stride = freeze 20 dtk).
    uintptr_t base = GtasaBaseCached();
    uintptr_t a = executable ? (addr & ~(uintptr_t)1) : addr;
    return vloader_live::AddrInElfLoadSegment(
        a, base, GtasaSegments(), writable, executable);
}
// UI17: cache mapping proses SEKALI per scan (bukan per entitas,
// pelajaran freeze UI14). Entitas vehicle/object SA-MP James:
// pool terisi tetapi valid=0 semua di UI16 karena vtable
// subclass SA-MP hidup di libsamp, bukan segmen libGTASA.
// Validasi yang benar: vptr di mapping readable, slot 6/7/9
// executable di library game (GTASA/SA-MP) atau library yang
// sama dengan vtable-nya.
struct EntityMapRange {
    uintptr_t lo = 0, hi = 0;
    bool r = false, w = false, x = false;
    std::string path;
};
static std::vector<EntityMapRange> g_EntityMaps;
static void RefreshEntityMaps()
{
    g_EntityMaps.clear();
    std::string maps = ReadWholeFile("/proc/self/maps", 4 << 20);
    size_t pos = 0;
    while (pos < maps.size())
    {
        size_t eol = maps.find('\n', pos);
        if (eol == std::string::npos) eol = maps.size();
        std::string line = maps.substr(pos, eol - pos);
        pos = eol + 1;
        unsigned long long lo = 0, hi = 0; char perms[8] = {0};
        int consumed = 0;
        if (sscanf(line.c_str(), "%llx-%llx %7s %*x %*x:%*x %*u%n",
                   &lo, &hi, perms, &consumed) != 3)
            continue;
        EntityMapRange range;
        range.lo = (uintptr_t)lo; range.hi = (uintptr_t)hi;
        range.r = perms[0] == 'r'; range.w = perms[1] == 'w';
        range.x = perms[2] == 'x';
        size_t pathPos = line.find('/', (size_t)consumed);
        if (pathPos != std::string::npos) range.path = line.substr(pathPos);
        g_EntityMaps.push_back(std::move(range));
    }
    std::sort(g_EntityMaps.begin(), g_EntityMaps.end(),
              [](const EntityMapRange& a, const EntityMapRange& b) {
                  return a.lo < b.lo;
              });
}
static const EntityMapRange* EntityMapFor(uintptr_t addr)
{
    if (g_EntityMaps.empty()) RefreshEntityMaps();
    size_t lo = 0, hi = g_EntityMaps.size();
    while (lo < hi)
    {
        size_t mid = lo + (hi - lo) / 2;
        if (addr < g_EntityMaps[mid].lo) hi = mid;
        else if (addr >= g_EntityMaps[mid].hi) lo = mid + 1;
        else return &g_EntityMaps[mid];
    }
    return nullptr;
}
static bool EntityAddrReadable(uintptr_t addr)
{
    const EntityMapRange* range = EntityMapFor(addr);
    return range && range->r;
}
static uintptr_t EntityVtableSlot(void* entity, int slot)
{
    if (!entity || slot < 0 || slot > 16) return 0;
    if (!EntityAddrReadable(reinterpret_cast<uintptr_t>(entity)))
        return 0;
    uintptr_t vptr = *reinterpret_cast<uintptr_t*>(entity);
    if (!EntityAddrReadable(vptr) ||
        !EntityAddrReadable(vptr + 9 * sizeof(uintptr_t)))
        return 0;
    return reinterpret_cast<uintptr_t*>(vptr)[slot];
}
static bool EntityVtableValid(void* entity)
{
    if (!entity || !g_EntitySetNoCreateAddr) return false;
    uintptr_t vptr = *reinterpret_cast<uintptr_t*>(entity);
    const EntityMapRange* vtableRange = EntityMapFor(vptr);
    uintptr_t setFn = EntityVtableSlot(entity, 6);
    uintptr_t noCreateFn = EntityVtableSlot(entity, 7);
    uintptr_t deleteFn = EntityVtableSlot(entity, 9);
    if (!vtableRange || !setFn || !noCreateFn || !deleteFn)
        return false;
    auto slotOk = [&](uintptr_t fn) {
        uintptr_t a = fn & ~(uintptr_t)1; // bit Thumb arm32
        const EntityMapRange* range = EntityMapFor(a);
        if (!range) return false;
        bool gtasa = range->path.find("libGTASA") != std::string::npos;
        bool samp = range->path.find("samp") != std::string::npos ||
                    range->path.find("SAMP") != std::string::npos;
        bool sameLib = !range->path.empty() &&
                       range->path == vtableRange->path;
        return vloader_live::EntityVtableSlotAcceptable(
            range->x, gtasa, samp, sameLib);
    };
    bool ok = slotOk(setFn) && slotOk(noCreateFn) && slotOk(deleteFn);
    if (ok)
    {
        if (noCreateFn == g_EntitySetNoCreateAddr)
            g_HeavyVtableExact.fetch_add(1);
        else
        {
            g_HeavyVtableRelaxed.fetch_add(1);
            const EntityMapRange* range =
                EntityMapFor(noCreateFn & ~(uintptr_t)1);
            if (range && (range->path.find("samp") != std::string::npos ||
                          range->path.find("SAMP") != std::string::npos))
                g_HeavyVtableSamp.fetch_add(1);
        }
    }
    return ok;
}
// UI12/UI13: simbol DATA libGTASA (variabel pool) hidup di
// .bss di luar GetLibLength; validasi maps dua kali gagal di
// James (mask 32736 UI11+UI13). UI14 pakai PT_LOAD ELF.
static bool AddrInLibData(uintptr_t addr)
{
    // UI14: PT_LOAD ELF (p_memsz mencakup .bss). Fallback maps
    // lama hanya bila header ELF tidak terbaca sama sekali.
    if (!GtasaSegments().empty())
        return AddrInGtasaSegment(addr, true, false);
    uintptr_t base = aml->GetLib("libGTASA.so");
    uintptr_t len = base ? aml->GetLibLength("libGTASA.so") : 0;
    if (!base || !len || addr < base) return false;
    if (AddrInLibFast(addr)) return true;
    std::string maps = ReadWholeFile("/proc/self/maps", 4 << 20);
    size_t pos = 0;
    while (pos < maps.size())
    {
        size_t eol = maps.find('\n', pos);
        if (eol == std::string::npos) eol = maps.size();
        std::string line = maps.substr(pos, eol - pos);
        pos = eol + 1;
        unsigned long long lo = 0, hi = 0; char perms[8] = {0};
        if (sscanf(line.c_str(), "%llx-%llx %7s", &lo, &hi, perms) == 3 &&
            vloader_live::DataAddrInLibBss(
                addr, base, len, lo, hi, perms[0] == 'r',
                perms[1] == 'w',
                line.find("libGTASA.so") != std::string::npos,
                line.find('/') == std::string::npos))
            return true;
    }
    return false;
}
// Diagnostik sekali: baris maps yang memuat alamat pool var,
// supaya bukti berikutnya tidak menebak bentuk mapping .bss.
static void LogMapsLineFor(uintptr_t addr, const char* what)
{
    std::string maps = ReadWholeFile("/proc/self/maps", 4 << 20);
    size_t pos = 0;
    while (pos < maps.size())
    {
        size_t eol = maps.find('\n', pos);
        if (eol == std::string::npos) eol = maps.size();
        std::string line = maps.substr(pos, eol - pos);
        pos = eol + 1;
        unsigned long long lo = 0, hi = 0;
        if (sscanf(line.c_str(), "%llx-%llx", &lo, &hi) == 2 &&
            addr >= lo && addr < hi)
        {
            VLog("UI17 heavy maps %s 0x%llX: %s", what,
                 (unsigned long long)addr, line.c_str());
            return;
        }
    }
    VLog("UI17 heavy maps %s 0x%llX: TIDAK ADA mapping", what,
         (unsigned long long)addr);
}
static PoolLayout* PoolFromVar(void** var, int minSize, int maxSize)
{
    // var sudah divalidasi AddrInLibData saat install; di sini
    // cukup alignment + kewarasan isi pool (maps tidak dibaca
    // ulang tiap reload).
    if (!var || (reinterpret_cast<uintptr_t>(var) &
                 (sizeof(void*) - 1)))
        return nullptr;
    PoolLayout* pool = reinterpret_cast<PoolLayout*>(*var);
    if (!pool || !pool->objects || !pool->flags) return nullptr;
    if ((reinterpret_cast<uintptr_t>(pool) & (sizeof(void*) - 1)) ||
        (reinterpret_cast<uintptr_t>(pool->objects) &
         (sizeof(void*) - 1)) ||
        AddrInLibFast(reinterpret_cast<uintptr_t>(pool)) ||
        AddrInLibFast(reinterpret_cast<uintptr_t>(pool->objects)) ||
        AddrInLibFast(reinterpret_cast<uintptr_t>(pool->flags)))
        return nullptr;
    if (pool->size < minSize || pool->size > maxSize) return nullptr;
    if (pool->firstFree < -1 || pool->firstFree > pool->size)
        return nullptr;
    return pool;
}
static void HookedAddWeaponModel(void* ped, int modelId)
{
    g_WeaponHookAddCalls.fetch_add(1);
    if (g_OrigAddWeaponModel) g_OrigAddWeaponModel(ped, modelId);
    if (ped && modelId >= 0)
    {
        std::lock_guard<std::mutex> lk(g_WeaponTrackMutex);
        g_WeaponModelByPed[ped] = modelId;
    }
}
static void HookedRemoveWeaponModel(void* ped, int modelId)
{
    g_WeaponHookRemoveCalls.fetch_add(1);
    if (g_OrigRemoveWeaponModel) g_OrigRemoveWeaponModel(ped, modelId);
    if (ped)
    {
        std::lock_guard<std::mutex> lk(g_WeaponTrackMutex);
        auto it = g_WeaponModelByPed.find(ped);
        if (it != g_WeaponModelByPed.end() &&
            (modelId < 0 || it->second == modelId))
            g_WeaponModelByPed.erase(it);
    }
}
static void InstallHeavyReloadHooks()
{
    // UI14: boleh re-resolve simbol data bila pool var masih
    // null (install awal sebelum lib siap); hook senjata tidak
    // dipasang dua kali.
    if (g_HeavyHookInstalled && g_PedPoolVar && g_VehiclePoolVar &&
        g_ObjectPoolVar && g_BuildingPoolVar && g_DummyPoolVar)
        return;
    void* handle = aml->GetLibHandle("libGTASA.so");
    if (!handle) { VLog("UI17 heavy: handle libGTASA null"); return; }
    uintptr_t gtasaBase = aml->GetLib("libGTASA.so");
    VLog("UI17 heavy base=0x%llX filelen=%llu elf_segments=%zu",
         (unsigned long long)gtasaBase,
         (unsigned long long)(gtasaBase
             ? aml->GetLibLength("libGTASA.so") : 0),
         GtasaSegments().size());
    auto dataSym = [&](const char* name) -> void** {
        uintptr_t addr = aml->GetSym(handle, name);
        bool ok = addr && AddrInLibData(addr);
        VLog("UI17 heavy data %s addr=0x%llX offset=0x%llX valid=%d",
             name, (unsigned long long)addr,
             (unsigned long long)(addr && gtasaBase
                 ? addr - gtasaBase : 0), ok ? 1 : 0);
        return ok ? reinterpret_cast<void**>(addr) : nullptr;
    };
    auto funcSym = [&](const char* name) -> uintptr_t {
        uintptr_t addr = aml->GetSym(handle, name);
        bool ok = addr && AddrExecutableInLib(addr);
        VLog("UI17 heavy func %s addr=0x%llX valid=%d", name,
             (unsigned long long)addr, ok ? 1 : 0);
        return ok ? addr : 0;
    };
    g_PedPoolVar = dataSym("_ZN6CPools11ms_pPedPoolE");
    g_VehiclePoolVar = dataSym("_ZN6CPools15ms_pVehiclePoolE");
    g_ObjectPoolVar = dataSym("_ZN6CPools14ms_pObjectPoolE");
    g_BuildingPoolVar = dataSym("_ZN6CPools16ms_pBuildingPoolE");
    g_DummyPoolVar = dataSym("_ZN6CPools13ms_pDummyPoolE");
    g_GetPed = reinterpret_cast<PoolGetFn>(funcSym("_ZN6CPools6GetPedEi"));
    g_GetVehicle = reinterpret_cast<PoolGetFn>(funcSym("_ZN6CPools10GetVehicleEi"));
    g_GetObject = reinterpret_cast<PoolGetFn>(funcSym("_ZN6CPools9GetObjectEi"));
    g_GetBuilding = reinterpret_cast<PoolGetFn>(funcSym("_ZN6CPools11GetBuildingEi"));
    g_GetDummy = reinterpret_cast<PoolGetFn>(funcSym("_ZN6CPools8GetDummyEi"));
    uintptr_t addWeapon = funcSym("_ZN4CPed14AddWeaponModelEi");
    uintptr_t removeWeapon = funcSym("_ZN4CPed17RemoveWeaponModelEi");
    g_EntitySetModelIndexAddr = funcSym("_ZN7CEntity13SetModelIndexEj");
    g_EntitySetNoCreateAddr = funcSym("_ZN7CEntity21SetModelIndexNoCreateEj");
    g_EntityCreateRwObjectAddr = funcSym("_ZN7CEntity14CreateRwObjectEv");
    g_EntityDeleteRwObjectAddr = funcSym("_ZN7CEntity14DeleteRwObjectEv");
    int mask = 0;
    if (g_PedPoolVar) mask |= 1;
    if (g_VehiclePoolVar) mask |= 2;
    if (g_ObjectPoolVar) mask |= 4;
    if (g_BuildingPoolVar) mask |= 8;
    if (g_DummyPoolVar) mask |= 16;
    if (g_GetPed) mask |= 32;
    if (g_GetVehicle) mask |= 64;
    if (g_GetObject) mask |= 128;
    if (g_GetBuilding) mask |= 32768;
    if (g_GetDummy) mask |= 65536;
    if (addWeapon) mask |= 256;
    if (removeWeapon) mask |= 512;
    if (g_EntitySetModelIndexAddr) mask |= 1024;
    if (g_EntitySetNoCreateAddr) mask |= 2048;
    if (g_EntityCreateRwObjectAddr) mask |= 4096;
    if (g_EntityDeleteRwObjectAddr) mask |= 8192;
    if (addWeapon && removeWeapon && !g_HeavyHookInstalled)
    {
        void* origAdd = nullptr;
        void* origRemove = nullptr;
        bool okAdd = aml->Hook(reinterpret_cast<void*>(addWeapon),
                               reinterpret_cast<void*>(&HookedAddWeaponModel),
                               &origAdd);
        bool okRemove = aml->Hook(reinterpret_cast<void*>(removeWeapon),
                                  reinterpret_cast<void*>(&HookedRemoveWeaponModel),
                                  &origRemove);
        g_OrigAddWeaponModel = reinterpret_cast<WeaponModelFn>(origAdd);
        g_OrigRemoveWeaponModel = reinterpret_cast<WeaponModelFn>(origRemove);
        g_HeavyHookInstalled = okAdd && okRemove &&
                               g_OrigAddWeaponModel &&
                               g_OrigRemoveWeaponModel;
        if (g_HeavyHookInstalled) mask |= 16384;
    }
    else if (g_HeavyHookInstalled) mask |= 16384;
    g_HeavySymbolsMask.store(mask);
    auto poolSize = [](void** var, int lo, int hi) {
        PoolLayout* p = PoolFromVar(var, lo, hi);
        return p ? p->size : -1;
    };
    VLog("UI17 heavy symbols_mask=%d weapon_hook=%d pool_size "
         "ped=%d vehicle=%d object=%d building=%d dummy=%d",
         mask, g_HeavyHookInstalled ? 1 : 0,
         poolSize(g_PedPoolVar, 10, 5000),
         poolSize(g_VehiclePoolVar, 10, 10000),
         poolSize(g_ObjectPoolVar, 10, 40000),
         poolSize(g_BuildingPoolVar, 100, 100000),
         poolSize(g_DummyPoolVar, 10, 100000));
    if (g_PedPoolVar)
        LogMapsLineFor(reinterpret_cast<uintptr_t>(g_PedPoolVar),
                       "ms_pPedPool");
    FlushLog();
}
struct HeavyScan {
    std::map<int, std::vector<void*>> entities;
    std::map<int, std::vector<void*>> weaponPeds;
    std::set<void*> pedPtrs;
    bool pedOk = false, vehicleOk = false, objectOk = false;
    bool buildingOk = false, dummyOk = false;
    int pedOccupied = 0, vehicleOccupied = 0, objectOccupied = 0;
    int buildingOccupied = 0, dummyOccupied = 0;
    int pedValid = 0, vehicleValid = 0, objectValid = 0;
    int buildingValid = 0, dummyValid = 0;
    bool holderScanDone = false;
    int holderFound = 0;
};
static void CollectHeavyEntities(const std::set<int>& needed,
                                 const std::set<int>& weaponNeeded,
                                 const std::set<std::string>& cats,
                                 HeavyScan& scan)
{
    std::map<int, std::set<void*>> seen;
    auto addEntity = [&](void* entity) {
        if (!entity) return;
        int modelId = EntityModelId(entity);
        if (!needed.count(modelId)) return;
        if (!EntityVtableValid(entity)) return;
        if (seen[modelId].insert(entity).second)
            scan.entities[modelId].push_back(entity);
    };
    RefreshEntityMaps(); // UI17: sekali per scan, anti-freeze
    CalibrateEntityModelIdOffset();
    auto scanGetterPool = [&](void** var, PoolGetFn getter, int lo,
                              int hi, bool& ok, int& occupied,
                              int& valid, bool collectPeds) {
        PoolLayout* pool = PoolFromVar(var, lo, hi);
        ok = pool && getter;
        if (!ok)
        {
            PoolLayout* raw = var ? reinterpret_cast<PoolLayout*>(*var) : nullptr;
            VLog("UI17 heavy pool ditolak var=%p pool=%p objects=%p "
                 "flags=%p size=%d firstFree=%d getter=%p",
                 (void*)var, (void*)raw,
                 raw ? raw->objects : nullptr,
                 raw ? (void*)raw->flags : nullptr,
                 raw ? raw->size : -1, raw ? raw->firstFree : -1,
                 (void*)getter);
            return;
        }
        for (int i = 0; i < pool->size; i++)
        {
            uint8_t flag = pool->flags[i];
            if (flag & 0x80) continue; // slot bebas
            occupied++;
            int handle = (i << 8) | flag;
            void* entity = getter(handle);
            if (!entity) continue;
            if (EntityVtableValid(entity)) valid++;
            else if (occupied <= 3)
            {
                uintptr_t vptr = EntityAddrReadable(
                    reinterpret_cast<uintptr_t>(entity))
                    ? *reinterpret_cast<uintptr_t*>(entity) : 0;
                const EntityMapRange* vr = EntityMapFor(vptr);
                VLog("UI17 heavy entitas tidak valid pool slot=%d "
                     "entity=%p model=%d vptr=0x%llX vtable_path=%s "
                     "slot6=0x%llX slot7=0x%llX slot9=0x%llX",
                     i, entity, EntityModelId(entity),
                     (unsigned long long)vptr,
                     vr ? vr->path.c_str() : "-",
                     (unsigned long long)EntityVtableSlot(entity, 6),
                     (unsigned long long)EntityVtableSlot(entity, 7),
                     (unsigned long long)EntityVtableSlot(entity, 9));
            }
            if (collectPeds) scan.pedPtrs.insert(entity);
            addEntity(entity);
        }
    };
    // UI17: scan HANYA pool kategori yang direload. UI14
    // menscan semua pool (termasuk stride building 1020 sampel
    // x 9 kandidat) untuk reload benson saja = freeze 20 detik
    // di thread game (16:37:51 -> 16:38:11 report James).
    bool needPed = cats.count("skin") || cats.count("weapon");
    bool needVehicle = cats.count("vehicle");
    bool needObject = cats.count("weapon") || cats.count("toys") ||
                      cats.count("environment");
    if (needPed)
        scanGetterPool(g_PedPoolVar, g_GetPed, 10, 5000,
                       scan.pedOk, scan.pedOccupied, scan.pedValid, true);
    if (needVehicle)
    {
        scanGetterPool(g_VehiclePoolVar, g_GetVehicle, 10, 10000,
                       scan.vehicleOk, scan.vehicleOccupied,
                       scan.vehicleValid, false);
        std::lock_guard<std::mutex> lk(g_TrackedCarsMutex);
        for (const auto& kv : g_TrackedCars)
            if (needed.count(kv.second) &&
                EntityModelId(kv.first) == kv.second &&
                EntityVtableValid(kv.first))
            {
                addEntity(kv.first);
                VLog("UI17 heavy kendaraan terlacak model=%d car=%p",
                     kv.second, kv.first);
            }
    }
    if (needObject)
        scanGetterPool(g_ObjectPoolVar, g_GetObject, 10, 40000,
                       scan.objectOk, scan.objectOccupied,
                       scan.objectValid, false);
    auto scanStridePool = [&](void** var, int lo, int hi,
                              std::atomic<int>& cachedStride,
                              const char* name, bool& ok,
                              int& occupied, int& valid) {
        PoolLayout* pool = PoolFromVar(var, lo, hi);
        ok = pool != nullptr;
        if (!ok) return;
        int stride = cachedStride.load();
        if (stride <= 0)
        {
#if defined(__aarch64__)
            const int candidates[] = {vloader_live::HeavyEnvStride(true)};
#else
            // UI20: ukuran pasti psdk CBuilding/CDummy=0x3C.
            const int candidates[] = {vloader_live::HeavyEnvStride(false)};
#endif
            // UI17: sampel maks 96 tersebar, bukan 1024 pertama.
            std::vector<int> sample;
            int step = std::max(1, pool->size / 96);
            for (int i = 0; i < pool->size && (int)sample.size() < 96; i += step)
                if (!(pool->flags[i] & 0x80)) sample.push_back(i);
            int bestStride = 0, bestScore = -1, secondScore = -1;
            for (int cand : candidates)
            {
                int score = 0;
                for (int i : sample)
                {
                    void* entity = reinterpret_cast<char*>(pool->objects) +
                                   (size_t)i * (size_t)cand;
                    int modelId = EntityModelId(entity);
                    if (modelId >= 0 && modelId < 20000 &&
                        EntityVtableValid(entity))
                        score++;
                }
                if (score > bestScore)
                {
                    secondScore = bestScore;
                    bestScore = score;
                    bestStride = cand;
                }
                else if (score > secondScore) secondScore = score;
            }
            bool proven = sample.size() >= 8 &&
                          bestScore >= (int)sample.size() * 3 / 4 &&
                          bestScore > secondScore + (int)sample.size() / 10;
            VLog("UI17 heavy stride %s sample=%zu best=%d score=%d "
                 "second=%d proven=%d", name, sample.size(), bestStride,
                 bestScore, secondScore, proven ? 1 : 0);
            if (!proven) { ok = false; return; }
            stride = bestStride;
            cachedStride.store(stride);
        }
        for (int i = 0; i < pool->size; i++)
        {
            if (pool->flags[i] & 0x80) continue;
            occupied++;
            void* entity = reinterpret_cast<char*>(pool->objects) +
                           (size_t)i * (size_t)stride;
            if (EntityVtableValid(entity)) valid++;
            addEntity(entity);
        }
    };
    if (cats.count("environment"))
    {
        // UI18: getter resmi CPools::GetBuilding/GetDummy dulu
        // (handle index<<8|flag, sama ped/vehicle/object yang
        // terbukti UI17). Stride tebakan hanya fallback bila
        // simbol getter tidak ada di client ini.
        if (g_GetBuilding)
            scanGetterPool(g_BuildingPoolVar, g_GetBuilding, 100,
                           100000, scan.buildingOk,
                           scan.buildingOccupied, scan.buildingValid,
                           false);
        else
            scanStridePool(g_BuildingPoolVar, 100, 100000,
                           g_HeavyBuildingStride, "building",
                           scan.buildingOk, scan.buildingOccupied,
                           scan.buildingValid);
        if (g_GetDummy)
            scanGetterPool(g_DummyPoolVar, g_GetDummy, 10, 100000,
                           scan.dummyOk, scan.dummyOccupied,
                           scan.dummyValid, false);
        else
            scanStridePool(g_DummyPoolVar, 10, 100000,
                           g_HeavyDummyStride, "dummy",
                           scan.dummyOk, scan.dummyOccupied,
                           scan.dummyValid);
        VLog("UI18 heavy environment getter building=%p dummy=%p "
             "occupied building=%d dummy=%d valid building=%d dummy=%d",
             (void*)g_GetBuilding, (void*)g_GetDummy,
             scan.buildingOccupied, scan.dummyOccupied,
             scan.buildingValid, scan.dummyValid);
    }
    // UI14: pemegang senjata dari field ped. Tracking hook
    // terbukti bocor (UI13 Add=4 Remove=511 tracked=0), jadi
    // cari pointer di dalam objek ped yang menunjuk entitas
    // valid bermodel senjata target. Stride ped diturunkan
    // dari jarak antar entitas pool (sizeof CPed), kandidat
    // wajib di mapping readable + vtable valid + model cocok.
    if (!weaponNeeded.empty() && scan.pedOk && !scan.pedPtrs.empty())
    {
        // UI17: pakai cache mapping scan ini (bukan parse maps
        // kedua). Stride ped tunggal tidak diketahui: scan field
        // sampai 0x800 (sizeof CPed mobile di bawah itu; kandidat
        // tetap wajib model cocok + vtable valid).
        std::vector<uintptr_t> pedAddrs;
        for (void* ped : scan.pedPtrs)
            pedAddrs.push_back(reinterpret_cast<uintptr_t>(ped));
        std::sort(pedAddrs.begin(), pedAddrs.end());
        size_t pedStride = 0x800;
        for (size_t i = 1; i < pedAddrs.size(); i++)
        {
            size_t d = (size_t)(pedAddrs[i] - pedAddrs[i - 1]);
            if (d >= 0x100 && d <= 0x2000 && d < pedStride)
                pedStride = d;
        }
        std::set<void*> holderSeen;
        for (void* ped : scan.pedPtrs)
        {
            for (size_t off = sizeof(void*); off + sizeof(void*) <= pedStride;
                 off += sizeof(void*))
            {
                uintptr_t cand = 0;
                memcpy(&cand, reinterpret_cast<char*>(ped) + off,
                       sizeof(cand));
                if (!cand || cand == reinterpret_cast<uintptr_t>(ped) ||
                    (cand & (sizeof(void*) - 1)) || cand < 0x10000 ||
                    !EntityAddrReadable(cand) ||
                    !EntityAddrReadable(cand + 0x40))
                    continue;
                void* entity = reinterpret_cast<void*>(cand);
                if (scan.pedPtrs.count(entity)) continue;
                int modelId = EntityModelId(entity);
                if (!weaponNeeded.count(modelId)) continue;
                if (!EntityVtableValid(entity)) continue;
                if (holderSeen.insert(ped).second)
                {
                    scan.weaponPeds[modelId].push_back(ped);
                    scan.holderFound++;
                    VLog("UI17 heavy pemegang senjata model=%d ped=%p "
                         "field_off=0x%zX entitas=%p", modelId, ped,
                         off, entity);
                }
            }
        }
        scan.holderScanDone = !g_EntityMaps.empty();
        g_WeaponHolderScanDone.store(scan.holderScanDone ? 1 : 0);
        g_WeaponHolderFound.store(scan.holderFound);
    }
    {
        std::lock_guard<std::mutex> lk(g_WeaponTrackMutex);
        void* playerPed = g_FindPlayerPed ? g_FindPlayerPed(0) : nullptr;
        for (const auto& kv : g_WeaponModelByPed)
            if (needed.count(kv.second) &&
                (scan.pedPtrs.count(kv.first) || kv.first == playerPed))
            {
                auto& vec = scan.weaponPeds[kv.second];
                if (std::find(vec.begin(), vec.end(), kv.first) == vec.end())
                    vec.push_back(kv.first);
            }
    }
    VLog("UI17 heavy scan ok ped=%d vehicle=%d object=%d building=%d "
         "dummy=%d occupied ped=%d vehicle=%d object=%d building=%d "
         "dummy=%d valid ped=%d vehicle=%d object=%d building=%d "
         "dummy=%d stride building=%d dummy=%d offset=0x%X",
         scan.pedOk, scan.vehicleOk, scan.objectOk, scan.buildingOk,
         scan.dummyOk, scan.pedOccupied, scan.vehicleOccupied,
         scan.objectOccupied, scan.buildingOccupied, scan.dummyOccupied,
         scan.pedValid, scan.vehicleValid, scan.objectValid,
         scan.buildingValid, scan.dummyValid,
         g_HeavyBuildingStride.load(), g_HeavyDummyStride.load(),
         g_HeavyModelIdOffset.load());
    VLog("UI17 heavy holder_scan_done=%d holder_found=%d "
         "vtable_exact=%d vtable_relaxed=%d vtable_samp=%d "
         "elf_segments=%d maps=%zu",
         scan.holderScanDone ? 1 : 0, scan.holderFound,
         g_HeavyVtableExact.load(), g_HeavyVtableRelaxed.load(),
         g_HeavyVtableSamp.load(), g_HeavyElfSegments.load(),
         g_EntityMaps.size());
}
static bool HeavyScanComplete(const std::string& cat,
                              const HeavyScan& scan)
{
    using vloader_live::HeavyPoolUsable;
    bool ped = scan.pedOk &&
               HeavyPoolUsable(scan.pedOccupied, scan.pedValid);
    bool veh = scan.vehicleOk &&
               HeavyPoolUsable(scan.vehicleOccupied, scan.vehicleValid);
    bool obj = scan.objectOk &&
               HeavyPoolUsable(scan.objectOccupied, scan.objectValid);
    bool bld = scan.buildingOk &&
               HeavyPoolUsable(scan.buildingOccupied, scan.buildingValid);
    bool dum = scan.dummyOk &&
               HeavyPoolUsable(scan.dummyOccupied, scan.dummyValid);
    if (cat == "skin") return ped;
    if (cat == "weapon") return ped && obj && g_HeavyHookInstalled;
    if (cat == "vehicle") return veh;
    if (cat == "environment") return vloader_live::HeavyEnvScanComplete21(bld, obj); // UI21 dummy opsional
    (void)dum;
    if (cat == "toys") return obj;
    return false;
}
static bool HeavySymbolsOk(const std::string& cat)
{
    bool base = g_RemoveModel && g_RequestModel &&
                g_LoadAllRequestedModels &&
                g_EntitySetModelIndexAddr && g_EntitySetNoCreateAddr &&
                g_EntityDeleteRwObjectAddr;
    if (!base) return false;
    if (cat == "skin") return g_PedPoolVar && g_GetPed;
    if (cat == "weapon") return g_PedPoolVar && g_GetPed &&
                                 g_ObjectPoolVar && g_GetObject &&
                                 g_HeavyHookInstalled &&
                                 g_OrigAddWeaponModel &&
                                 g_OrigRemoveWeaponModel;
    if (cat == "vehicle") return g_VehiclePoolVar && g_GetVehicle;
    if (cat == "environment") return g_BuildingPoolVar &&
                                      g_ObjectPoolVar && g_GetObject; // UI21 dummy opsional
    if (cat == "toys") return g_ObjectPoolVar && g_GetObject;
    return false;
}
static void ForceHeavyModelRedirectsLocked()
{
    struct Target {
        std::string file, base, cat;
        int id = -1;
        bool redirected = false, wantOn = false, pendingApply = false;
    };
    std::vector<Target> targets;
    std::set<int> needed;
    for (const auto& kv : g_ExpectedPosn)
    {
        std::string base = kv.first.substr(0, kv.first.rfind('.'));
        auto catIt = g_LastSkins.find(base);
        std::string cat = catIt != g_LastSkins.end()
                              ? catIt->second.category : "";
        if (!vloader_live::HeavyCategorySupported(cat)) continue;
        int id = -1; StreamingInfoLayout* si = nullptr;
        bool redirected = EntryRedirected(kv.first, &id, &si);
        if (!si || id < 0) continue;
        bool wantOn = g_LiveModel.load() &&
                      !ItemDisabled("model:" + base) && SkinEnabled(base);
        bool pendingApply = g_SkinState[base] == "menunggu_unload";
        auto act = vloader_live::DecideHeavyForce(
            true, id, redirected, wantOn, pendingApply, si->m_status,
            HeavySymbolsOk(cat), true);
        if (act == vloader_live::HeavyForce::kNoNeed) continue;
        targets.push_back(Target{kv.first, base, cat, id, redirected,
                                 wantOn, pendingApply});
        needed.insert(id);
    }
    if (targets.empty()) return;
    // UI14: simbol pool bisa belum ter-resolve saat install awal.
    if (!g_PedPoolVar || !g_VehiclePoolVar || !g_ObjectPoolVar)
        InstallHeavyReloadHooks();
    std::set<int> weaponNeeded;
    for (const Target& t : targets)
        if (t.cat == "weapon") weaponNeeded.insert(t.id);
    std::set<std::string> cats;
    for (const Target& t : targets) cats.insert(t.cat);
    HeavyScan scan;
    auto scanT0 = std::chrono::steady_clock::now();
    CollectHeavyEntities(needed, weaponNeeded, cats, scan);
    int scanMs = (int)std::chrono::duration_cast<std::chrono::milliseconds>(
        std::chrono::steady_clock::now() - scanT0).count();
    g_HeavyScanMs.store(scanMs);
    VLog("UI17 heavy scan selesai %d ms (kategori=%zu)", scanMs, cats.size());
    void* player = g_FindPlayerPed ? g_FindPlayerPed(0) : nullptr;
    int playerModel = g_PlayerModelId.load();
    for (const Target& t : targets)
    {
        StreamingInfoLayout* si = InfoForModel(t.id);
        if (!si) continue;
        bool scanComplete = HeavyScanComplete(t.cat, scan);
        const char* deferReason = "simbol/scan pool tidak lengkap";
        if (t.cat == "skin" && t.id == playerModel)
        {
            // Clone pemain ditangani jalur UI10; base model tidak
            // boleh di-swap di bawahnya oleh jalur generik.
            scanComplete = false;
            deferReason = "skin pemain ditangani jalur UI10";
        }
        auto act = vloader_live::DecideHeavyForce(
            true, t.id, t.redirected, t.wantOn, t.pendingApply,
            si->m_status, HeavySymbolsOk(t.cat), scanComplete);
        if (act == vloader_live::HeavyForce::kForce &&
            t.cat == "weapon")
        {
            int entCount = 0, wpCount = 0;
            auto ei = scan.entities.find(t.id);
            if (ei != scan.entities.end()) entCount = (int)ei->second.size();
            auto wi = scan.weaponPeds.find(t.id);
            if (wi != scan.weaponPeds.end()) wpCount = (int)wi->second.size();
            if (vloader_live::DecideWeaponClone(
                    wpCount, entCount, scan.holderScanDone) ==
                vloader_live::WeaponClone::kDeferNoCloneProof)
            {
                act = vloader_live::HeavyForce::kDefer;
                deferReason = "clone senjata dipegang belum terbukti "
                              "ditemukan (pegang senjata, reload lagi)";
            }
        }
        g_HeavyLastModel.store(t.id);
        if (act == vloader_live::HeavyForce::kNoNeed) continue;
        if (act == vloader_live::HeavyForce::kDefer)
        {
            g_HeavyForceDefer.fetch_add(1);
            g_HeavyLastResult.store(-2);
            if (!t.wantOn) g_PendingModelRestore.insert(t.file);
            else g_SkinState[t.base] = "menunggu_unload";
            VLog("UI17 heavy %s [%s] id=%d -> %s DITUNDA: %s "
                 "(status=%u symbols_mask=%d)", t.base.c_str(),
                 t.cat.c_str(), t.id, t.wantOn ? "CUSTOM" : "STOK",
                 deferReason, si->m_status, g_HeavySymbolsMask.load());
            FlushLog();
            continue;
        }
        OrigStreamInfo oldEntry{t.id, si->m_image, si->m_cdPosn,
                                si->m_cdSize};
        OrigStreamInfo targetEntry = oldEntry;
        if (t.wantOn)
        {
            if (!g_OrigStream.count(t.file))
                g_OrigStream[t.file] = oldEntry;
            targetEntry.image = static_cast<uint8_t>(g_ImageIndex);
            targetEntry.cdPosn = g_ExpectedPosn[t.file];
            targetEntry.cdSize = g_ExpectedSize[t.file];
        }
        else
        {
            auto orig = g_OrigStream.find(t.file);
            if (orig == g_OrigStream.end())
            {
                g_HeavyForceDefer.fetch_add(1);
                g_HeavyLastResult.store(-2);
                g_PendingModelRestore.insert(t.file);
                VLog("UI17 heavy %s: entri stok asli tidak tercatat, "
                     "force dibatalkan", t.base.c_str());
                continue;
            }
            targetEntry = orig->second;
        }
        std::vector<void*> entities;
        auto eit = scan.entities.find(t.id);
        if (eit != scan.entities.end())
            for (void* e : eit->second)
                if (e != player) entities.push_back(e);
        std::vector<void*> weaponPeds;
        auto wit = scan.weaponPeds.find(t.id);
        if (wit != scan.weaponPeds.end()) weaponPeds = wit->second;
        g_HeavyLastEntities.store((int)entities.size() +
                                  (int)weaponPeds.size());
        VLog("UI17 heavy %s [%s] id=%d -> %s: rebuild %zu entitas + "
             "%zu senjata dipegang (thread game)", t.base.c_str(),
             t.cat.c_str(), t.id, t.wantOn ? "CUSTOM" : "STOK",
             entities.size(), weaponPeds.size());
        FlushLog();
        for (auto it = entities.rbegin(); it != entities.rend(); ++it)
        {
            auto deleteFn = reinterpret_cast<EntityDeleteRwObjectFn>(
                EntityVtableSlot(*it, 9));
            if (deleteFn) deleteFn(*it);
        }
        for (void* ped : weaponPeds)
        {
            g_OrigRemoveWeaponModel(ped, t.id);
            std::lock_guard<std::mutex> lk(g_WeaponTrackMutex);
            g_WeaponModelByPed.erase(ped);
        }
        auto loadEntry = [&](const OrigStreamInfo& entry) {
            StreamingInfoLayout* cur = InfoForModel(t.id);
            if (!cur) return -1;
            cur->m_image = entry.image;
            cur->m_cdPosn = entry.cdPosn;
            cur->m_cdSize = entry.cdSize;
            g_RemoveModel(t.id);
            g_RequestModel(t.id, 0x04);
            g_LoadAllRequestedModels(false);
            cur = InfoForModel(t.id);
            if (!cur || cur->m_status != 1)
            {
                g_RequestModel(t.id, 0x04);
                g_LoadAllRequestedModels(false);
                cur = InfoForModel(t.id);
            }
            return cur ? (int)cur->m_status : -1;
        };
        auto rebuildEntities = [&]() {
            for (void* e : entities)
            {
                auto setFn = reinterpret_cast<EntitySetModelIndexFn>(
                    EntityVtableSlot(e, 6));
                if (setFn) setFn(e, (unsigned int)t.id);
            }
            for (void* ped : weaponPeds)
            {
                g_OrigAddWeaponModel(ped, t.id);
                std::lock_guard<std::mutex> lk(g_WeaponTrackMutex);
                g_WeaponModelByPed[ped] = t.id;
            }
        };
        int targetStatus = loadEntry(targetEntry);
        if (targetStatus != 1)
        {
            g_HeavyForceFail.fetch_add(1);
            g_HeavyLastResult.store(-1);
            VLog("UI17 heavy %s GAGAL: model target status=%d, "
                 "rollback entri lama", t.base.c_str(), targetStatus);
            FlushLog();
            int rollbackStatus = loadEntry(oldEntry);
            if (rollbackStatus == 1)
            {
                rebuildEntities();
                VLog("UI17 heavy %s rollback SELESAI status=1, "
                     "entitas dibangun ulang dari model lama",
                     t.base.c_str());
            }
            else
                VLog("UI17 heavy %s rollback status=%d: RwObject "
                     "entitas dibiarkan kosong (aman) sampai game "
                     "memuat model lagi", t.base.c_str(),
                     rollbackStatus);
            if (!t.wantOn) g_PendingModelRestore.insert(t.file);
            else g_SkinState[t.base] = "menunggu_unload";
            FlushLog();
            continue;
        }
        rebuildEntities();
        g_PendingModelRestore.erase(t.file);
        auto skinIt = g_LastSkins.find(t.base);
        bool hasTxd = skinIt != g_LastSkins.end() && skinIt->second.txd;
        g_SkinState[t.base] = t.wantOn
            ? (hasTxd ? "dff+txd_ok" : "dff_ok")
            : "dinonaktifkan_live";
        g_HeavyForceCount.fetch_add(1);
        g_HeavyEntitiesRebuilt.fetch_add((int)entities.size());
        g_HeavyWeaponRebuilt.fetch_add((int)weaponPeds.size());
        g_HeavyLastResult.store(t.wantOn ? 2 : 1);
        VLog("UI17 heavy %s [%s] SELESAI -> %s tanpa relog "
             "(entitas=%zu senjata=%zu force ke-%d)",
             t.base.c_str(), t.cat.c_str(),
             t.wantOn ? "CUSTOM" : "STOK/ORIGINAL", entities.size(),
             weaponPeds.size(), g_HeavyForceCount.load());
        FlushLog();
    }
}
static void RestoreModelRedirectsLocked()
{
    for (const auto& kv : g_ExpectedPosn)
    {
        std::string base = kv.first.substr(0, kv.first.rfind('.'));
        if (g_LiveModel.load() && !ItemDisabled("model:" + base)) continue;
        int id = -1; StreamingInfoLayout* si = nullptr;
        bool redirected = EntryRedirected(kv.first, &id, &si);
        auto orig = g_OrigStream.find(kv.first);
        if (!redirected || !si || orig == g_OrigStream.end()) continue;
        auto act = vloader_live::DecideModelRestore(true, si->m_status);
        if (act == vloader_live::ModelRestore::kRestoreNow)
        {
            si->m_image = orig->second.image;
            si->m_cdPosn = orig->second.cdPosn;
            si->m_cdSize = orig->second.cdSize;
            g_PendingModelRestore.erase(kv.first);
            g_SkinState[base] = "dinonaktifkan_live";
            VLog("UI8 model %s redirect dicabut, stok kembali (status=0)",
                 base.c_str());
        }
        else if (g_PendingModelRestore.insert(kv.first).second)
            VLog("UI8 model %s sedang loaded (status=%u): restore DITUNDA "
                 "sampai unload alami, tanpa RemoveModel",
                 base.c_str(), si->m_status);
    }
}
// UI18 HUD raster swap: sprite fist/siteM16/radar_*/radardisc/
// font sudah memegang RwTexture sejak Initialise; ReInitialise
// TIDAK membaca ulang (bukti UI17: 10x reload HUD, hud_read_
// served tetap 72, fist/ikon tidak berubah; map bisa karena
// tile ditulis langsung ke gRadarTextures). Jalur yang benar
// sama seperti map: tulis langsung. Di sini yang ditulis
// pointer raster (offset 0 RwTexture) pada objek kita DAN
// objek stok texdb, jadi pemegang mana pun (sprite yang
// memegang objek kita sejak boot custom, atau objek stok
// bila boot HUD mati) menampilkan raster yang diminta.
// Kedua objek di-pin ekstra supaya Destroy game tidak
// membuang raster yang sedang dipakai bersama.
// UI20: satu direct-load + CalcTotalTime tiap hierarchy.
// Dua pass UI19 slowmo+berhenti (totalTime menumpuk).
static void FixAnimTotalTime(const AnimFileInfo& info)
{
    if (!vloader_live::AnimFixTotalTimeAfterLoad(
            g_AnimCalcTotalTimeFn != nullptr,
            g_AnimGetBlockFn != nullptr) || !g_AnimGetAnimFn)
    {
        VLog("UI20 anim total-time TIDAK difix: simbol calc/block/getAnim "
             "tidak lengkap (calc=%d block=%d get=%d)",
             g_AnimCalcTotalTimeFn ? 1 : 0, g_AnimGetBlockFn ? 1 : 0,
             g_AnimGetAnimFn ? 1 : 0);
        return;
    }
    void* block = g_AnimGetBlockFn(info.block.c_str());
    if (!block)
    {
        VLog("UI20 anim block '%s' tidak ketemu, total-time tidak difix",
             info.block.c_str());
        return;
    }
    // names = daftar dipisah koma dari parse IFP.
    int fixed = 0;
    size_t pos = 0;
    while (pos <= info.names.size())
    {
        size_t comma = info.names.find(',', pos);
        std::string nm = info.names.substr(
            pos, comma == std::string::npos ? std::string::npos
                                            : comma - pos);
        if (!nm.empty())
        {
            void* hier = g_AnimGetAnimFn(nm.c_str(), block);
            if (hier)
            {
                // m_bCompressed offset: 32-bit 10, 64-bit 18;
                // m_fTotalTime: 32-bit 16, 64-bit 24 (psdk).
#if defined(__aarch64__)
                const size_t compOff = 18, totalOff = 24;
#else
                const size_t compOff = 10, totalOff = 16;
#endif
                float before = 0;
                memcpy(&before, reinterpret_cast<char*>(hier) + totalOff, 4);
                bool compressed =
                    reinterpret_cast<unsigned char*>(hier)[compOff] != 0;
                if (compressed && g_AnimCalcTotalTimeCompressedFn)
                    g_AnimCalcTotalTimeCompressedFn(hier);
                else
                    g_AnimCalcTotalTimeFn(hier);
                float after = 0;
                memcpy(&after, reinterpret_cast<char*>(hier) + totalOff, 4);
                if (fixed < 3)
                    VLog("UI20 anim '%s' totalTime %.3f -> %.3f compressed=%d",
                         nm.c_str(), before, after, compressed ? 1 : 0);
                fixed++;
            }
        }
        if (comma == std::string::npos) break;
        pos = comma + 1;
    }
    g_AnimTotalTimeFixed.fetch_add(fixed);
    VLog("UI20 anim block=%s hierarchy total-time difix=%d",
         info.block.c_str(), fixed);
}
static int ApplyHudRasterLive(bool rowOn)
{
    if (!g_OrigRwTextureRead) return 0;
    int swapped = 0, failed = 0, skipped = 0;
    for (auto& kv : g_HudIndex)
    {
        HudEntry& e = kv.second;
        if (e.isMap || e.name.empty()) continue; // tile map jalur sendiri
        // UI25: fist label saja, selalu custom, tidak di-swap
        // dan tidak dihitung gagal (stok tidak terjangkau).
        if (!vloader_live::HudItemToggleable25(e.name))
        { skipped++; continue; }
        bool wantOn = rowOn && !ItemDisabled("hud:" + e.name);
        void* ours = e.rw.load(std::memory_order_acquire);
        // UI19: stok ditangkap sebelum custom dibuat (capture di
        // RwTextureRead/TexFind). Di sini hanya kesempatan terakhir
        // bila custom belum pernah dibuat; bila custom sudah ada
        // dan stok belum tertangkap, orig read mengembalikan
        // custom kita sendiri (bukti UI18 stok==ours) -- jujur gagal.
        if (!e.stockCaptured) EnsureHudStockCaptured(&e); // UI20 retry texdb/chain
        if (!ours && wantOn && e.tex && WaitHudReady())
        {
            std::lock_guard<std::mutex> texLock(g_TexFindMutex);
            ours = e.rw.load(std::memory_order_relaxed);
            if (!ours)
            {
                ours = CreateRwTexture(e.name, *e.tex, true);
                if (ours)
                {
                    e.rw.store(ours, std::memory_order_release);
                    e.customRaster = *reinterpret_cast<void**>(ours);
                    g_RwTextureCache[e.name] = ours;
                    ReleaseCpuTexture(const_cast<SkinTexture&>(*e.tex));
                }
            }
        }
        if (ours && !e.customRaster)
            e.customRaster = *reinterpret_cast<void**>(ours);
        if (!e.hudRasterInit)
        {
            if (!ours && !wantOn)
            { skipped++; continue; } // sprite pegang stok, gerbang cukup
            if (!ours || !e.stockCaptured || !e.customRaster ||
                !e.stockRaster || e.customRaster == e.stockRaster)
            {
                failed++;
                if (failed <= 5)
                    VLog("UI20 HUD raster '%s': ours=%p stokTertangkap=%d "
                         "customRaster=%p stockRaster=%p, dilewati "
                         "(stok wajib tertangkap sebelum custom)",
                         e.name.c_str(), ours, e.stockCaptured ? 1 : 0,
                         e.customRaster, e.stockRaster);
                continue;
            }
            PinRwTexture(ours); // anti Destroy saat raster dipakai bersama
            e.hudRasterInit = true;
            // hudShowingCustom sudah dicatat capture/serve; bila
            // custom baru dibuat di sini sprite belum memegangnya,
            // swap di bawah memasang raster yang diminta.
        }
        if (e.hudShowingCustom == wantOn && ours &&
            *reinterpret_cast<void**>(ours) ==
                (wantOn ? e.customRaster : e.stockRaster))
        { skipped++; continue; }
        void* desired = wantOn ? e.customRaster : e.stockRaster;
        // UI21 PRIORITAS 1: hanya objek kita yang ditulis.
        // Menulis objek stok hasil capture salah membuat
        // tekstur lampu jalan jadi ikon fist (James UI20).
        if (ours) *reinterpret_cast<void**>(ours) = desired;
        e.hudShowingCustom = wantOn;
        swapped++;
        if (e.name == "fist" || e.name == "sitem16" ||
            e.name == "radardisc" || swapped <= 3)
            VLog("UI20 HUD raster '%s' -> %s (swap langsung, "
                 "stok tertangkap UI19)", e.name.c_str(),
                 wantOn ? "CUSTOM" : "STOK/ORIGINAL");
    }
    g_HudRasterSwap.fetch_add(swapped);
    g_HudRasterSwapFail.fetch_add(failed);
    VLog("UI20 HUD raster swap %s: ter-swap=%d gagal=%d dilewati=%d "
         "stokTertangkap=%d (fist/crosshair/ikon radar/font)",
         rowOn ? "AKTIF" : "MATI", swapped, failed, skipped,
         g_HudStockCaptured.load());
    return swapped;
}
// UI18 Anim unload: stok dancing.ifp dkk ada di IMG streaming
// game (gta3.img/anim.img), bukan file loose -- direct-load
// path loose = stream NULL crash (UI16). Solusi: ekstrak entri
// IFP stok dari IMG game sendiri (direktori VER2 dibaca saja,
// file game tidak diubah), validasi ANP3 + nama block sama,
// cache di vloader/stock-anim/, lalu direct LoadAnimFile
// dilayani hook RwStreamOpen dari cache stok itu. Tidak
// ketemu/tidak valid = jujur belum unload, tanpa panggilan
// game yang bisa NULL.
static bool ExtractIfpFromImg(const std::string& imgPath,
                              const std::string& base,
                              const std::string& wantBlock,
                              std::string& outContent)
{
    FILE* f = fopen(imgPath.c_str(), "rb");
    if (!f) return false;
    char magic[4] = {0};
    uint32_t count = 0;
    bool ok = fread(magic, 1, 4, f) == 4 &&
              memcmp(magic, "VER2", 4) == 0 &&
              fread(&count, 4, 1, f) == 1 && count > 0 &&
              count <= 200000;
    bool found = false;
    for (uint32_t i = 0; ok && i < count; i++)
    {
        uint32_t offSectors = 0, sizeSectors = 0;
        char name[24] = {0};
        if (fread(&offSectors, 4, 1, f) != 1 ||
            fread(&sizeSectors, 4, 1, f) != 1 ||
            fread(name, 1, 24, f) != 24)
            break;
        std::string entry = ToLower(std::string(name, strnlen(name, 24)));
        if (entry != base) continue;
        uint64_t bytes = static_cast<uint64_t>(sizeSectors) * 2048ULL;
        if (bytes < 36 || bytes > (16ULL << 20)) break;
        if (fseek(f, static_cast<long>(offSectors) * 2048L, SEEK_SET) != 0)
            break;
        std::string content(static_cast<size_t>(bytes), '\0');
        if (fread(&content[0], 1, content.size(), f) != content.size())
            break;
        // Panjang asli dari header ANP3 (ukuran-8), sisanya padding sektor.
        if (content.compare(0, 4, "ANP3") != 0) break;
        uint32_t declared = 0;
        memcpy(&declared, content.data() + 4, 4);
        uint64_t realBytes = static_cast<uint64_t>(declared) + 8ULL;
        if (realBytes < 36 || realBytes > content.size()) break;
        content.resize(static_cast<size_t>(realBytes));
        auto v = vloader_anim::ValidateAnp3(content);
        if (!v.valid) break;
        if (!wantBlock.empty() &&
            ToLower(v.block) != ToLower(wantBlock))
            break;
        outContent = std::move(content);
        found = true;
        break;
    }
    fclose(f);
    return found;
}
static void FindStockAnimImgs(const std::string& dir, int depth,
                              std::vector<std::string>& out)
{
    if (depth < 0 || out.size() >= 32) return;
    DIR* d = opendir(dir.c_str());
    if (!d) return;
    struct dirent* entry = nullptr;
    while ((entry = readdir(d)) != nullptr)
    {
        std::string name = entry->d_name;
        if (name == "." || name == "..") continue;
        std::string full = Join(dir, name);
        if (IsDir(full)) { FindStockAnimImgs(full, depth - 1, out); continue; }
        std::string lower = ToLower(name);
        if (lower.size() > 4 &&
            lower.compare(lower.size() - 4, 4, ".img") == 0 &&
            lower != "vloader.img")
            out.push_back(full);
    }
    closedir(d);
}
static bool EnsureStockAnimExtracted(const std::string& base,
                                     AnimFileInfo& info)
{
    if (!info.stockPath.empty() && IsFile(info.stockPath)) return true;
    if (info.stockSearched) return false;
    info.stockSearched = true;
    std::string cacheDir = Join(g_VloaderDir, "stock-anim");
    MkdirRecursive(cacheDir);
    std::string cachePath = Join(cacheDir, base);
    if (IsFile(cachePath))
    {
        std::string cached = ReadWholeFile(cachePath, 16u << 20);
        auto v = vloader_anim::ValidateAnp3(cached);
        if (v.valid && ToLower(v.block) == ToLower(info.block))
        {
            info.stockPath = cachePath;
            VLog("UI18 anim stok %s dari cache %s (block=%s)",
                 base.c_str(), cachePath.c_str(), v.block.c_str());
            return true;
        }
    }
    std::vector<std::string> imgs;
    if (!g_DataPath.empty())
    {
        FindStockAnimImgs(g_DataPath, 5, imgs);
        std::string parent = g_DataPath;
        size_t slash = parent.rfind('/');
        if (slash != std::string::npos)
            FindStockAnimImgs(parent.substr(0, slash), 3, imgs);
    }
    VLog("UI18 anim stok %s: cari di %zu file IMG game (dataPath=%s)",
         base.c_str(), imgs.size(), g_DataPath.c_str());
    for (const std::string& img : imgs)
    {
        std::string content;
        if (!ExtractIfpFromImg(img, base, info.block, content)) continue;
        if (!WriteWholeFile(cachePath, content)) continue;
        info.stockPath = cachePath;
        g_AnimStockExtracted.fetch_add(1);
        VLog("UI18 anim stok %s ter-ekstrak dari %s (%zu byte, "
             "block=%s) -> %s", base.c_str(), img.c_str(),
             content.size(), info.block.c_str(), cachePath.c_str());
        return true;
    }
    VLog("UI18 anim stok %s TIDAK ketemu di IMG game; unload "
         "belum bisa (custom tetap sampai game muat ulang block)",
         base.c_str());
    return false;
}
static void ExecuteLiveReload(int row)
{
    if (!vloader_live::ValidRow(row)) return;
    std::unique_lock<std::recursive_mutex> lock(g_Mutex, std::try_to_lock);
    if (!lock.owns_lock())
    {
        g_LiveReloadPending.fetch_or(1 << row); // coba frame berikut
        return;
    }
    bool on = LiveRowEnabled(row);
    VLog("UI8 reload live baris %s -> %s (thread game, tanpa relog)",
         vloader_live::RowName(row), on ? "AKTIF" : "MATI");
    FlushLog();
    if (row == 0)
    {
        if (on) ApplyRedirectLocked("reload-live-model (thread game)");
        RestoreModelRedirectsLocked();
        VLog("UI22 environment live-rebuild DI-SKIP (keputusan "
             "VoN): env berubah saat unload alami/menjauh atau "
             "restart, tanpa rebuild entitas building hidup");
        ForcePlayerSkinLiveLocked(); // UI10 skin pemain dua arah
        ForceHeavyModelRedirectsLocked(); // UI17 heavy, env skip UI22
    }
    else if (row == 1)
    {
        int cleared = 0;
        // UI10: per-item juga -- tile item yang dinonaktifkan
        // dicabut walau baris HUD&Map tetap aktif (dulu hanya
        // baris mati yang mencabut, item mati tile-nya nempel).
        if (g_RadarTextures && g_OrigRemoveMapSection)
        {
            for (int i = 0; i < 144; i++)
            {
                HudEntry* e = MapTileEntry(i);
                bool itemOff = !on || (e && ItemDisabled("map:" + e->name));
                if (!itemOff) continue;
                void* ours = e ? e->rw.load(std::memory_order_acquire)
                               : nullptr;
                if (vloader_live::DecideMapTileOff(
                        ours && g_RadarTextures[i] == ours) ==
                    vloader_live::MapTileOff::kRemoveOursThenStock)
                {
                    g_OrigRemoveMapSection(i % 12, i / 12);
                    if (g_OrigRequestMapSection)
                        g_OrigRequestMapSection(i % 12, i / 12);
                    cleared++;
                }
            }
        }
        if (on && g_RadarTextures)
            for (int i = 0; i < 144; i++)
                if (g_RadarTextures[i]) WriteMapTile(i % 12, i / 12);
        VLog("UI8 HUD&Map %s: tile map kita dicabut=%d, sprite HUD dibuat ulang",
             on ? "aktif" : "mati", cleared);
        FlushLog();
        // UI18: ReInitialise saja terbukti tidak mengubah fist/
        // ikon/crosshair (sprite tidak dibaca ulang). Swap raster
        // langsung dulu, ReInitialise sesudahnya untuk sprite
        // yang memang dibuat ulang game.
        ApplyHudRasterLive(on);
        if (g_OrigHudReInit) g_OrigHudReInit();
        VLog("UI8 CHud::ReInitialise selesai (gerbang HUD=%d)", on ? 1 : 0);
    }
    else if (row == 2)
    {
        ApplyEffectFxp(); // salin/pulihkan effects.fxp sesuai gerbang
        VLog("UI8 Effect %s: tekstur+file live; sistem FX yang sudah "
             "termuat di memori tidak di-unload (tanpa hook FX, "
             "jalur crash lama tidak dihidupkan)", on ? "aktif" : "mati");
    }
    else if (row == 3)
    {
        for (const auto& kv : g_AnimFiles)
        {
            if (vloader_anim::IsPedIfp(kv.first)) continue;
            bool itemOn = on && !ItemDisabled("anim:" + kv.first);
            std::string upper = kv.first;
            for (char& ch : upper)
                ch = (char)std::toupper((unsigned char)ch);
            if (!g_DataPath.empty())
            {
                if (itemOn)
                {
                    std::string content = ReadWholeFile(kv.second.path, 16u << 20);
                    if (!content.empty())
                    {
                        AnimApplyDst(Join(Join(g_DataPath, "anim"), kv.first), content);
                        AnimApplyDst(Join(Join(g_DataPath, "ANIM"), upper), content);
                    }
                }
                else
                {
                    AnimRestoreDst(Join(Join(g_DataPath, "anim"), kv.first));
                    AnimRestoreDst(Join(Join(g_DataPath, "ANIM"), upper));
                }
            }
            // UI17 crash fix: anim MATI tidak direct-load stok.
            // Bukti UI16: loose copy dihapus, lalu LoadAnimFile
            // ('anim/dancing.ifp') gerbang=0 -> RwStreamOpen stok
            // NULL (stok di IMG streaming) -> RwStreamRead fault
            // 0x0. Matikan = gerbang + hapus loose saja; block
            // yang sudah termuat berlaku sampai game memuat ulang
            // block/restart, dicatat jujur di log.
            if (vloader_live::DecideAnimDirectLoad(
                    itemOn, g_AnimLoadFileFn != nullptr))
            {
                std::string rel = "anim/" + kv.first;
                // UI19: bukti UI18 unload stok berhasil, load
                // custom lagi berubah/kepotong. LoadAnimFile
                // menimpa hierarchy in-place; metadata (durasi/
                // sequence) file sebelumnya (stok pendek) ikut
                // terbawa pada pass pertama. Pass kedua menimpa
                // dari keadaan custom, jadi hasil = custom utuh
                // seperti boot. Sama untuk unload stok di bawah.
                VLog("UI20 anim %s aktif: direct LoadAnimFile('%s') x1 "
                     "+ CalcTotalTime (anti slowmo UI19)",
                     kv.first.c_str(), rel.c_str());
                FlushLog();
                g_AnimLoadFileFn(rel.c_str());
                FixAnimTotalTime(kv.second);
                g_AnimReloadLoads.fetch_add(1);
            }
            else if (!itemOn && g_AnimLoadFileFn &&
                     EnsureStockAnimExtracted(
                         kv.first,
                         const_cast<AnimFileInfo&>(kv.second)))
            {
                // UI18: unload beneran -- muat ulang IFP STOK hasil
                // ekstrak IMG game lewat hook RwStreamOpen kita.
                // Bukan path loose stok (stream NULL crash UI16).
                std::string rel = "anim/" + kv.first;
                int servedBefore = g_AnimStreamServed.load();
                VLog("UI18 anim %s mati: direct LoadAnimFile STOK "
                     "('%s' dari %s)", kv.first.c_str(), rel.c_str(),
                     kv.second.stockPath.c_str());
                FlushLog();
                g_AnimStockServing.store(true);
                g_AnimLoadFileFn(rel.c_str());
                g_AnimStockServing.store(false);
                FixAnimTotalTime(kv.second);
                g_AnimReloadLoads.fetch_add(1);
                if (g_AnimStreamServed.load() > servedBefore)
                {
                    g_AnimStockLoaded.fetch_add(1);
                    VLog("UI18 anim %s STOK termuat ulang tanpa relog "
                         "(stream_served=%d)", kv.first.c_str(),
                         g_AnimStreamServed.load());
                }
                else
                    VLog("UI18 anim %s stok TIDAK terlayani hook; "
                         "custom mungkin masih berlaku", kv.first.c_str());
            }
            else if (!itemOn)
                VLog("UI17 anim %s mati: gerbang+loose dibersihkan, "
                     "stok tidak ketemu di IMG, TANPA direct "
                     "LoadAnimFile loose (anti crash stream NULL)",
                     kv.first.c_str());
        }
    }
    else if (row == 4)
    {
        // Salinan loose diselaraskan, lalu Initialise membaca ulang
        // lewat gerbang redirect: aktif=custom, mati=stok.
        if (g_TimeCycleInitFn)
        {
            VLog("UI8 data/timecyc %s: CTimeCycle::Initialise(false) ulang",
                 on ? "aktif" : "mati");
            FlushLog();
            g_TimeCycleInitFn(false);
            g_TimecycReloaded.store(1);
            VLog("UI8 data/timecyc reload selesai (redirect served=%d)",
                 g_TimecycRedirectServed.load());
        }
        else
            VLog("UI8 data/timecyc: simbol Initialise tidak ada, "
                 "gerbang berlaku pada baca berikutnya");
    }
    g_LiveReloadCount[row].fetch_add(1);
    RefreshStatusFile("reload-live");
    FlushLog();
}

static void HookedGameProcess()
{
    // UI8: reload live dari ikon UI dieksekusi di thread game.
    {
        int pending = g_LiveReloadPending.exchange(0);
        for (int r = 0; r < 5; r++)
            if (pending & (1 << r)) ExecuteLiveReload(r);
        static std::chrono::steady_clock::time_point lastRestoreTry{};
        auto nowR = std::chrono::steady_clock::now();
        if (!g_PendingModelRestore.empty() &&
            nowR - lastRestoreTry >= std::chrono::seconds(1))
        {
            lastRestoreTry = nowR;
            std::unique_lock<std::recursive_mutex> lk(g_Mutex, std::try_to_lock);
            if (lk.owns_lock()) RestoreModelRedirectsLocked();
        }
    }
    // 0.9.36 timecyc reload: sekali, thread game, sesudah streaming
    // init (core data pasti sudah dibaca stok). Guard atomic exchange
    // anti rekursi/ulang. File tujuan sudah tervalidasi 184 baris.
    if (g_TimecycReloadWant.load() && g_TimeCycleInitFn &&
        StreamingInitialised() &&
        g_TimecycReloadWant.exchange(0))
    {
        VLog("DATA timecyc reload: CTimeCycle::Initialise(false) mulai");
        g_TimeCycleInitFn(false);
        g_TimecycReloaded.store(1);
        VLog("DATA timecyc reload selesai (0.9.36)");
        RefreshStatusFile("timecyc-reload");
    }
    // 0.9.40 anim direct load: sekali, thread game, streaming
    // init + delay (block terdaftar game, sebelum user memicu
    // /anim). Guard atomic exchange anti ulang. Flush log
    // sebelum tiap panggilan game = bukti titik crash bila ada.
    if (g_AnimDirectWant.load() && g_AnimLoadFileFn &&
        StreamingInitialised())
    {
        static std::chrono::steady_clock::time_point directStartAt{};
        static bool directTimerStarted = false;
        if (!directTimerStarted)
        {
            directTimerStarted = true;
            directStartAt = std::chrono::steady_clock::now();
        }
        int delaySec = ConfigInt("anim_direct_delay_sec", 5);
        if (delaySec < 0) delaySec = 0;
        if (delaySec > 60) delaySec = 60;
        if (std::chrono::steady_clock::now() - directStartAt >=
                std::chrono::seconds(delaySec) &&
            g_AnimDirectWant.exchange(0))
        {
            for (const auto& kv : g_AnimFiles)
            {
                if (vloader_anim::IsPedIfp(kv.first)) continue;
                if (!g_LiveAnim.load() || ItemDisabled("anim:" + kv.first))
                    continue; // UI8 gerbang live/item
                std::string rel = "anim/" + kv.first;
                VLog("ANIM direct LoadAnimFile('%s') block=%s mulai "
                     "(stream_served sebelum=%d)",
                     rel.c_str(), kv.second.block.c_str(),
                     g_AnimStreamServed.load());
                FlushLog();
                g_AnimDirectCalls.fetch_add(1);
                g_AnimLoadFileFn(rel.c_str());
                VLog("ANIM direct LoadAnimFile('%s') selesai "
                     "(stream_calls=%d stream_served=%d)",
                     rel.c_str(), g_AnimStreamCalls.load(),
                     g_AnimStreamServed.load());
            }
            g_AnimDirectDone.store(1);
            RefreshStatusFile("anim-direct");
        }
    }
    // Retry berkala untuk entri yang ditunda (model loaded):
    // coba lagi tiap 1 detik di thread game sampai semua terapan.
    static std::chrono::steady_clock::time_point lastRetry{};
    if (!g_Applied && g_LateRedirectDone && g_ImgBuilt && g_PrepDone.load() &&
        StreamingInitialised() && !g_RedirectPending.load())
    {
        auto now = std::chrono::steady_clock::now();
        if (now - lastRetry >= std::chrono::seconds(1))
        {
            lastRetry = now;
            std::unique_lock<std::recursive_mutex> lock(g_Mutex, std::try_to_lock);
            if (lock.owns_lock())
            {
                ApplyRedirectLocked("retry-menunggu-unload (thread game)", true);
                if (g_Applied) RefreshStatusFile("redirect-thread-game");
            }
        }
    }
    if (g_PrepDone.load() && StreamingInitialised() && !g_TexCallbackInstalled)
    {
        std::unique_lock<std::recursive_mutex> lock(g_Mutex, std::try_to_lock);
        if (lock.owns_lock()) InstallTextureCallback();
    }
    if (g_RedirectPending.load() && g_PrepDone.load() && StreamingInitialised())
    {
        // 0.9.1 fase awal vehicle, satu variabel dari 0.9.0:
        // - Fase vehicle: streaming init + vehicle_delay_sec
        //   (bawaan 3). AddImageToList (sekali, EnsureImageSlot)
        //   + redirect HANYA entri vehicle, sebelum server spawn
        //   kendaraan pemain (0.9.0: benson spawn +14s, redirect
        //   telat +15s kalah balapan, menunggu_unload selamanya).
        //   Beda dari 0.8.4 yang crash: di sana SEMUA kategori
        //   di-redirect frame pertama tengah loading massal; di
        //   sini +3s, hanya vehicle, tanpa RemoveModel, tanpa
        //   autotest/toast. AddImageToList awal saat loading
        //   online tetap tersangka yang diuji fase ini.
        // - Fase weapon: weapon_delay_sec bawaan = telat (online
        //   aman); config bisa mengecilkan untuk offline.
        // - Fase telat: streaming init + late_delay_sec (bawaan
        //   15, timing 0.8.6 terbukti) redirect semua sisa entri.
        // Vehicle yang telanjur loaded di fase awal ditunda tanpa
        // RemoveModel dan dicoba lagi fase telat/retry; log status
        // per vehicle menunjukkan delay perlu digeser via config.
        static std::chrono::steady_clock::time_point redirectStartAt{};
        static bool redirectTimerStarted = false;
        int lateSec = ConfigInt("late_delay_sec",
                                ConfigInt("redirect_delay_sec", 15));
        if (lateSec < 0) lateSec = 0;
        int weaponSec = ConfigInt("weapon_delay_sec", 3); // 0.9.15: weapon awal +3s (desert_eagle loaded sebelum +15s di Nezuko 0.9.14); tanpa RemoveModel
        if (weaponSec < 0) weaponSec = 0;
        if (weaponSec > lateSec) weaponSec = lateSec;
        int vehicleSec = ConfigInt("vehicle_delay_sec", 3); // 0.9.19: vehicle awal +3s; benson 0.9.18 loaded original sebelum redirect +15s, tekstur sisi putih
        if (vehicleSec < 0) vehicleSec = 0;
        if (vehicleSec > lateSec) vehicleSec = lateSec;
        int toysSec = ConfigInt("toys_delay_sec", 3); // 0.9.18: toys awal seperti weapon; para_pack 0.9.17 baru redirect +15s dan tidak ada RequestModel sesudahnya di log
        if (toysSec < 0) toysSec = 0;
        if (toysSec > lateSec) toysSec = lateSec;
        int envSec = ConfigInt("env_delay_sec", 3); // UI13: environment awal +3s; laeroad01 redirect +15s kalah dari stok yang loaded duluan dekat spawn
        if (envSec < 0) envSec = 0;
        if (envSec > lateSec) envSec = lateSec;
        if (!redirectTimerStarted)
        {
            redirectTimerStarted = true;
            redirectStartAt = std::chrono::steady_clock::now();
            VLog("ApplyRedirect: streaming init, fase vehicle +%d detik, "
                 "fase weapon +%d detik, fase toys +%d detik, fase environment +%d detik, fase telat +%d detik "
                 "(UI13 env-awal)",
                 vehicleSec, weaponSec, toysSec, envSec, lateSec);
        }
        auto now = std::chrono::steady_clock::now();
        if (!g_VehicleEarlyDone && g_TexCallbackInstalled &&
            now >= redirectStartAt + std::chrono::seconds(vehicleSec))
        {
            std::unique_lock<std::recursive_mutex> lock(g_Mutex,
                                                        std::try_to_lock);
            if (lock.owns_lock())
            {
                g_VehicleEarlyDone = true;
                VLog("ApplyRedirect fase vehicle dieksekusi di thread game "
                     "(+%d detik)", vehicleSec);
                ApplyRedirectLocked("vehicle-awal (thread game)", false, 2);
                RefreshStatusFile("redirect-vehicle-awal");
            }
        }
        if (!g_WeaponEarlyDone &&
            now >= redirectStartAt + std::chrono::seconds(weaponSec))
        {
            std::unique_lock<std::recursive_mutex> lock(g_Mutex,
                                                        std::try_to_lock);
            if (lock.owns_lock())
            {
                g_WeaponEarlyDone = true;
                VLog("ApplyRedirect fase weapon dieksekusi di thread game "
                     "(+%d detik)", weaponSec);
                ApplyRedirectLocked("weapon-awal (thread game)", false, 1);
                RefreshStatusFile("redirect-weapon-awal");
            }
        }
        if (!g_ToysEarlyDone &&
            now >= redirectStartAt + std::chrono::seconds(toysSec))
        {
            std::unique_lock<std::recursive_mutex> lock(g_Mutex,
                                                        std::try_to_lock);
            if (lock.owns_lock())
            {
                g_ToysEarlyDone = true;
                VLog("ApplyRedirect fase toys dieksekusi di thread game "
                     "(+%d detik)", toysSec);
                ApplyRedirectLocked("toys-awal (thread game)", false, 3);
                RefreshStatusFile("redirect-toys-awal");
            }
        }
        if (!g_EnvEarlyDone &&
            now >= redirectStartAt + std::chrono::seconds(envSec))
        {
            std::unique_lock<std::recursive_mutex> lock(g_Mutex,
                                                        std::try_to_lock);
            if (lock.owns_lock())
            {
                g_EnvEarlyDone = true;
                VLog("ApplyRedirect fase environment dieksekusi di thread game "
                     "(+%d detik)", envSec);
                ApplyRedirectLocked("environment-awal (thread game)", false, 4);
                RefreshStatusFile("redirect-environment-awal");
            }
        }
        if (now < redirectStartAt + std::chrono::seconds(lateSec))
        {
            if (g_OrigGameProcess) g_OrigGameProcess();
            OfflineStep();
            return;
        }
        std::unique_lock<std::recursive_mutex> lock(g_Mutex, std::try_to_lock);
        if (lock.owns_lock() && g_RedirectPending.exchange(false))
        {
            const char* src = g_RedirectSource.load() == 2
                ? "hook LoadCdDirectory (thread game)"
                : "manual (thread game)";
            VLog("ApplyRedirect fase telat dieksekusi di thread game (%s)",
                 src);
            ApplyRedirectLocked(src);
            g_LateRedirectDone = true;
            RefreshStatusFile("redirect-thread-game");
        }
    }
    if (g_OrigGameProcess) g_OrigGameProcess();
    OfflineStep();
}

static void InstallOfflineHook()
{
    if (g_OfflineHookInstalled) return;
    // 0.8.2: hook ini wajib selalu terpasang, bukan hanya autotest,
    // karena ApplyRedirect dimarshal ke thread game lewat sini.
    void* handle = aml->GetLibHandle("libGTASA.so");
    if (!handle) { VLog("OFFLINE: handle libGTASA null"); return; }
    uintptr_t addr = aml->GetSym(handle, "_ZN5CGame7ProcessEv");
    VLog("OFFLINE: hook CGame::Process addr=0x%llX",
         static_cast<unsigned long long>(addr));
    if (!addr) return;
    void* orig = nullptr;
    bool ok = aml->Hook(reinterpret_cast<void*>(addr),
                        reinterpret_cast<void*>(&HookedGameProcess), &orig);
    g_OrigGameProcess = reinterpret_cast<GameProcessFn>(orig);
    g_OfflineHookInstalled = ok && g_OrigGameProcess != nullptr;
    g_GameHookInstalled.store(g_OfflineHookInstalled);
    VLog("OFFLINE: hook terpasang=%d orig=%p", g_OfflineHookInstalled,
         reinterpret_cast<void*>(g_OrigGameProcess));
}

// ---------------------------------------------------------------- status

static void WriteStatus(const char* phase,
                        const LibInfo& gtasa, const LibInfo& samp,
                        const std::map<std::string, SkinInfo>& skins,
                        int dffCount, int txdCount, int pngCount,
                        bool monetWritable, bool writeTestOk)
{
    std::string s;
    s += "; Vloader status - ditulis mesin .so (engine-only, tanpa UI/Lua)\n";
    s += "[engine]\n";
    s += std::string("version=") + kVersion + "\n";
    s += "ui_required=0\n";
    s += "engine_only=1\n";
    s += "toys_tex_names=" + std::to_string(g_ToysEnvTexNames.size()) + "\n";
    s += "toys_tex_read_served=" + std::to_string(g_ToysTexReadServed.load()) + "\n";
    s += "toys_texdb_served=" + std::to_string(g_ToysTexDbServed.load()) + "\n";
    s += "toys_mat_seen=" + std::to_string(g_ToysMatSeen.load()) + "\n";
    s += "toys_mat_null=" + std::to_string(g_ToysMatNull.load()) + "\n";
    s += "toys_mat_patched=" + std::to_string(g_ToysMatPatched.load()) + "\n";
    s += "toys_mat_offset=" + std::to_string(g_ToysMatOffset.load()) + "\n";
    {
        std::lock_guard<std::mutex> lk(g_TexFindChainMutex);
        s += "texfind_chain=" + std::to_string(g_TexFindChain.size()) + "\n";
    }
    s += "texfind_chain_served=" + std::to_string(g_TexFindChainServed.load()) + "\n";
    s += "texfind_fallback_served=" + std::to_string(g_TexFindFallbackServed.load()) + "\n";
    s += "live_model=" + std::to_string(g_LiveModel.load() ? 1 : 0) + "\n";
    s += "live_hud_map=" + std::to_string(g_LiveHudMap.load() ? 1 : 0) + "\n";
    s += "live_effect=" + std::to_string(g_LiveEffect.load() ? 1 : 0) + "\n";
    s += "live_anim=" + std::to_string(g_LiveAnim.load() ? 1 : 0) + "\n";
    s += "live_data=" + std::to_string(g_LiveData.load() ? 1 : 0) + "\n";
    for (int r = 0; r < 5; r++)
        s += "live_reload_count_" + std::to_string(r) + "=" +
             std::to_string(g_LiveReloadCount[r].load()) + "\n";
    s += "live_reload_pending=" + std::to_string(g_LiveReloadPending.load()) + "\n";
    s += "pending_model_restore=" + std::to_string(g_PendingModelRestore.size()) + "\n";
    {
        int pendingApply = 0;
        for (const auto& kv : g_SkinState)
            if (kv.second == "menunggu_unload") pendingApply++;
        s += "pending_model_apply=" + std::to_string(pendingApply) + "\n";
    }
    s += "player_model_id=" + std::to_string(g_PlayerModelId.load()) + "\n";
    s += "player_skin_hook=" + std::to_string(g_PedHookInstalled ? 1 : 0) + "\n";
    s += "player_skin_force_count=" + std::to_string(g_PlayerSkinForceCount.load()) + "\n";
    s += "player_skin_force_last=" + std::to_string(g_PlayerSkinForceLast.load()) + "\n";
    s += "heavy_reload_hook=" + std::to_string(g_HeavyHookInstalled ? 1 : 0) + "\n";
    s += "heavy_symbols_mask=" + std::to_string(g_HeavySymbolsMask.load()) + "\n";
    s += "heavy_force_count=" + std::to_string(g_HeavyForceCount.load()) + "\n";
    s += "heavy_force_fail=" + std::to_string(g_HeavyForceFail.load()) + "\n";
    s += "heavy_force_defer=" + std::to_string(g_HeavyForceDefer.load()) + "\n";
    s += "heavy_entities_rebuilt=" + std::to_string(g_HeavyEntitiesRebuilt.load()) + "\n";
    s += "heavy_weapon_rebuilt=" + std::to_string(g_HeavyWeaponRebuilt.load()) + "\n";
    s += "heavy_building_stride=" + std::to_string(g_HeavyBuildingStride.load()) + "\n";
    s += "heavy_dummy_stride=" + std::to_string(g_HeavyDummyStride.load()) + "\n";
    s += "heavy_last_model=" + std::to_string(g_HeavyLastModel.load()) + "\n";
    s += "heavy_last_entities=" + std::to_string(g_HeavyLastEntities.load()) + "\n";
    s += "heavy_last_result=" + std::to_string(g_HeavyLastResult.load()) + "\n";
    s += "heavy_elf_segments=" + std::to_string(g_HeavyElfSegments.load()) + "\n";
    s += "heavy_scan_ms=" + std::to_string(g_HeavyScanMs.load()) + "\n";
    s += "heavy_vtable_exact=" + std::to_string(g_HeavyVtableExact.load()) + "\n";
    s += "heavy_vtable_samp=" + std::to_string(g_HeavyVtableSamp.load()) + "\nheavy_vtable_relaxed=" + std::to_string(g_HeavyVtableRelaxed.load()) + "\n";
    s += "weapon_holder_scan_done=" + std::to_string(g_WeaponHolderScanDone.load()) + "\n";
    s += "weapon_holder_found=" + std::to_string(g_WeaponHolderFound.load()) + "\n";
    {
        int playerWeapon = -1;
        void* player = g_PlayerPedPtr.load();
        std::lock_guard<std::mutex> lk(g_WeaponTrackMutex);
        auto wit = g_WeaponModelByPed.find(player);
        if (wit != g_WeaponModelByPed.end()) playerWeapon = wit->second;
        s += "player_weapon_model=" + std::to_string(playerWeapon) + "\n";
        s += "weapon_tracked_peds=" + std::to_string(g_WeaponModelByPed.size()) + "\n";
        s += "weapon_hook_add_calls=" + std::to_string(g_WeaponHookAddCalls.load()) + "\n";
        s += "weapon_hook_remove_calls=" + std::to_string(g_WeaponHookRemoveCalls.load()) + "\n";
        s += "heavy_model_id_offset=" + std::to_string(g_HeavyModelIdOffset.load()) + "\n";
    }
    {
        std::lock_guard<std::mutex> lk(g_DisabledMutex);
        std::vector<std::string> ids(g_DisabledItems.begin(),
                                     g_DisabledItems.end());
        s += "disabled_items=" + vloader_live::FormatDisabled(ids) + "\n";
    }
    s += std::string("phase=") + phase + "\n";
#if defined(__aarch64__)
    s += "abi=arm64-v8a\nbits=64\n";
#elif defined(__arm__)
    s += "abi=armeabi-v7a\nbits=32\n";
#else
    s += "abi=unknown\nbits=" + std::to_string(sizeof(void*) * 8) + "\n";
#endif
    s += "preload=" + std::to_string(g_PreLoad ? 1 : 0) + "\n";
    s += "all_mods_loaded=" + std::to_string(g_AllModsLoaded ? 1 : 0) + "\n";
    s += "updated=" + NowString() + "\n";
    s += "updated_unix=" + std::to_string(static_cast<long long>(std::time(nullptr))) + "\n";
    s += "android_release=" + GetProp("ro.build.version.release") + "\n";
    s += "android_sdk=" + GetProp("ro.build.version.sdk") + "\n";
    s += "device=" + GetProp("ro.product.manufacturer") + " " + GetProp("ro.product.model") + "\n";
    s += "process=" + g_ProcessCmdline + "\n";
    s += "package_derived=" + g_PackageDerived + "\n";
    s += "data_path=" + g_DataPath + "\n";
    s += "storage_root=" + g_StorageRoot + "\n";
    s += "monetloader_path=" + g_ChosenMonetloader + "\n";
    s += "vloader_path=" + g_VloaderDir + "\n";
    s += "skins_path=" + g_SkinsDir + "\n";
    s += "monetloader_writable=" + std::to_string(monetWritable ? 1 : 0) + "\n";
    s += "write_test=" + std::to_string(writeTestOk ? 1 : 0) + "\n";
    char hex[32];
    snprintf(hex, sizeof(hex), "0x%llX", static_cast<unsigned long long>(gtasa.base));
    s += std::string("libGTASA=") + (gtasa.base ? "1" : "0") + "\nlibGTASA_base=" + hex + "\n";
    s += "libGTASA_length=" + std::to_string(static_cast<unsigned long long>(gtasa.length)) + "\n";
    snprintf(hex, sizeof(hex), "0x%llX", static_cast<unsigned long long>(samp.base));
    s += std::string("libsamp=") + (samp.base ? "1" : "0") + "\nlibsamp_base=" + hex + "\n";
    s += "libsamp_length=" + std::to_string(static_cast<unsigned long long>(samp.length)) + "\n";
    s += "skin_dff_count=" + std::to_string(dffCount) + "\n";
    s += "skin_txd_count=" + std::to_string(txdCount) + "\n";
    s += "skin_png_count=" + std::to_string(pngCount) + "\n";
    s += "img_path=" + g_ImgPath + "\n";
    s += "img_entries=" + std::to_string(g_ExpectedPosn.size()) + "\n";
    s += "img_file_bytes=" + std::to_string(g_ImgFileBytes) + "\n";
    s += "img_pad_bytes=" + std::to_string(g_ImgPadBytes) + "\n";
    s += "prep_done=" + std::to_string(g_PrepDone.load() ? 1 : 0) + "\n";
    s += "prep_ms=" + std::to_string(g_PrepMs.load()) + "\n";
    s += "img_cache_hit=" + std::to_string(g_ImgCacheHit.load()) + "\n";
    s += "image_index=" + std::to_string(g_ImageIndex) + "\n";
    s += "hook_installed=" + std::to_string(g_HookInstalled ? 1 : 0) + "\n";
    s += "loadcd_calls=" + std::to_string(g_LoadCdCalls) + "\n";
    s += "applied=" + std::to_string(g_Applied ? 1 : 0) + "\n";
    s += "offline_autotest=" + std::to_string(ConfigInt("offline_autotest", 0)) + "\n";
    s += "offline_hook=" + std::to_string(g_OfflineHookInstalled ? 1 : 0) + "\n";
    s += "offline_queue=" + std::to_string(g_OfflineQueue.size()) + "\n";
    s += "offline_spawned=" + std::to_string(g_OfflineIndex) + "\n";
    s += "offline_done=" + std::to_string(g_OfflineDone ? 1 : 0) + "\n";
    s += "allow_weapon=" + std::to_string(ConfigInt("allow_weapon", 1)) + "\n";
    s += "allow_object=" + std::to_string(ConfigInt("allow_object", 1)) + "\n";
    s += "allow_environment=" + std::to_string(ConfigInt("allow_environment", ConfigInt("allow_object", 1))) + "\n";
    s += "allow_toys=" + std::to_string(ConfigInt("allow_toys", 1)) + "\n";
    s += "allow_hud=" + std::to_string(ConfigInt("allow_hud", 1)) + "\n";
    s += "hud_txd_files=" + std::to_string(g_HudTxdFiles) + "\n";
    s += "hud_texture_count=" + std::to_string(g_HudTextures) + "\n";
    s += "hud_callback_at=" + g_HudCallbackAt + "\n";
    s += "hud_early_hook=" + std::to_string(g_HudEarlyHookInstalled ? 1 : 0) + "\n";
    s += "hud_served=" + std::to_string(g_HudServed.load()) + "\n";
    s += "hud_read_hook=" + std::to_string(g_HudReadHookInstalled ? 1 : 0) + "\n";
    s += "hud_read_served=" + std::to_string(g_HudReadServed.load()) + "\n";
    s += "hud_ready=" + std::to_string(g_HudReady.load() ? 1 : 0) + "\n";
    s += "hud_decode_ms=" + std::to_string(g_HudDecodeMs.load()) + "\n";
    s += "hud_fist_served=" + std::to_string(g_HudFistServed.load()) + "\n";
    s += "hud_raster_swap=" + std::to_string(g_HudRasterSwap.load()) + "\n";
    s += "hud_raster_swap_fail=" + std::to_string(g_HudRasterSwapFail.load()) + "\n";
    s += "hud_stock_captured=" + std::to_string(g_HudStockCaptured.load()) + "\n";
    s += "anim_reload_loads=" + std::to_string(g_AnimReloadLoads.load()) + "\n";
    s += "anim_total_time_fixed=" + std::to_string(g_AnimTotalTimeFixed.load()) + "\n";
    s += "anim_stock_extracted=" + std::to_string(g_AnimStockExtracted.load()) + "\n";
    s += "anim_stock_loaded=" + std::to_string(g_AnimStockLoaded.load()) + "\n";
    s += "map_lazy=" + std::to_string(g_MapLazy.load() ? 1 : 0) + "\n";
    s += "map_max_size=" + std::to_string(g_MapMaxSize.load()) + "\n";
    s += "map_indexed=" + std::to_string(g_MapIndexed.load()) + "\n";
    s += "map_served=" + std::to_string(g_MapServed.load()) + "\n";
    s += "map_decoded=" + std::to_string(g_MapDecoded.load()) + "\n";
    s += "map_failed=" + std::to_string(g_MapFailed.load()) + "\n";
    s += "map_decode_ms=" + std::to_string(g_MapDecodeMs.load()) + "\n";
    s += "map_decode_max_ms=" + std::to_string(g_MapDecodeMaxMs.load()) + "\n";
    s += "map_bytes=" + std::to_string(g_MapBytes.load()) + "\n";
    s += "map_max_bytes=" + std::to_string(g_MapMaxBytes.load()) + "\n";
    s += "map_gettex_hook=" + std::to_string(g_MapGetTexHookInstalled ? 1 : 0) + "\n";
    s += "map_gettex_served=" + std::to_string(g_MapGetTexServed.load()) + "\n";
    s += "map_gettex_calls=" + std::to_string(g_MapGetTexCalls.load()) + "\n";
    s += "map_req_hook=" + std::to_string(g_MapReqHookInstalled ? 1 : 0) + "\n";
    s += "map_req_calls=" + std::to_string(g_MapReqCalls.load()) + "\n";
    s += "map_tile_array=" + std::to_string(g_RadarTextures ? 1 : 0) + "\n";
    s += "map_tile_served=" + std::to_string(g_MapTileServed.load()) + "\n";
    s += "map_stream_hook=" + std::to_string(g_MapStreamHookInstalled ? 1 : 0) + "\n";
    s += "map_stream_calls=" + std::to_string(g_MapStreamCalls.load()) + "\n";
    s += "map_predecode=" + std::to_string(g_MapPredecodeEnabled.load() ? 1 : 0) + "\n";
    s += "map_predecode_done=" + std::to_string(g_MapPredecodeDone.load() ? 1 : 0) + "\n";
    s += "map_predecoded=" + std::to_string(g_MapPredecoded.load()) + "\n";
    s += "perf_map_decode_per_100ms=" + std::to_string(g_MapDecodePer100ms.load()) + "\n";
    s += "perf_map_decode_deferred=" + std::to_string(g_MapDecodeDeferred.load()) + "\n";
    s += "perf_hud_wait_ms=" + std::to_string(g_HudWaitMs.load()) + "\n";
    s += "perf_texture_max_size=" + std::to_string(g_TextureMaxSize.load()) + "\n";
    s += "perf_cpu_texture_bytes_freed=" + std::to_string(g_CpuTextureBytesFreed.load()) + "\n";
    s += "allow_effect=" + std::to_string(ConfigInt("allow_effect", 1)) + "\n";
    s += "effect_png=" + std::to_string(g_EffectPngFiles.size()) + "\n";
    s += "effect_txd=" + std::to_string(g_EffectTxdFiles.size()) + "\n";
    s += "effect_textures=" + std::to_string(g_EffectTextures.size()) + "\n";
    s += "effect_fxs=" + std::to_string(g_EffectFxsFiles.size()) + "\n";
    s += "effect_fxp=" + std::to_string(g_EffectFxpFiles.size()) + "\n";
    s += "effect_ready=" + std::to_string(g_EffectReady.load() ? 1 : 0) + "\n";
    s += "effect_hook=" + std::to_string(g_EffectHookInstalled ? 1 : 0) + "\n";
    s += "effect_system_hook=" + std::to_string(g_EffectSystemHookInstalled ? 1 : 0) + "\n";
    s += "effect_project_calls=" + std::to_string(g_EffectProjectCalls.load()) + "\n";
    s += "effect_system_calls=" + std::to_string(g_EffectSystemCalls.load()) + "\n";
    s += "effect_fxs_enabled=0\n"; // 0.9.33 .fxs tidak pernah dimuat
    s += "effect_hook_enabled=0\n"; // 0.9.33 hook FX tidak pernah dipasang
    s += "effect_fxs_loaded=" + std::to_string(g_EffectFxsLoaded.load()) + "\n";
    s += "effect_fxs_failed=" + std::to_string(g_EffectFxsFailed.load()) + "\n";
    s += "effect_served=" + std::to_string(g_EffectServed.load()) + "\n";
    s += "effect_fxp_enabled=" + std::to_string(ConfigInt("effect_fxp", 1)) + "\n";
    s += "effect_fxp_valid=" + std::to_string(g_EffectFxpValid.load()) + "\n";
    s += "effect_fxp_applied=" + std::to_string(g_EffectFxpApplied.load()) + "\n";
    s += "effect_fxp_systems=" + std::to_string(g_EffectFxpSystems.load()) + "\n";
    s += "effect_fxp_bytes=" + std::to_string(g_EffectFxpBytes.load()) + "\n";
    s += "vehicle_delay_sec=" + std::to_string(ConfigInt("vehicle_delay_sec", 3)) + "\n";
    s += "weapon_delay_sec=" + std::to_string(ConfigInt("weapon_delay_sec", 3)) + "\n";
    s += "toys_delay_sec=" + std::to_string(ConfigInt("toys_delay_sec", 3)) + "\n";
    s += "late_delay_sec=" + std::to_string(ConfigInt("late_delay_sec", ConfigInt("redirect_delay_sec", 15))) + "\n";
    s += "vehicle_early_done=" + std::to_string(g_VehicleEarlyDone ? 1 : 0) + "\n";
    s += "env_early_done=" + std::to_string(g_EnvEarlyDone ? 1 : 0) + "\n";
    s += "weapon_early_done=" + std::to_string(g_WeaponEarlyDone ? 1 : 0) + "\n";
    s += "toys_early_done=" + std::to_string(g_ToysEarlyDone ? 1 : 0) + "\n";
    s += "game_hook=" + std::to_string(g_GameHookInstalled.load() ? 1 : 0) + "\n";
    s += "redirect_fallback=" + std::to_string(g_RedirectFallbackUsed.load() ? 1 : 0) + "\n";
    s += "late_redirect_done=" + std::to_string(g_LateRedirectDone ? 1 : 0) + "\n";
    s += "png_texture_count=" + std::to_string(g_PngTextures.size()) + "\n";
    s += "data_apply=" + std::to_string(ConfigInt("data_apply", 0)) + "\n";
    s += "data_apply_timecyc=" + std::to_string(ConfigInt("data_apply_timecyc", 0)) + "\n";
    { std::string cfgNow = ReadWholeFile(Join(g_VloaderDir, "config.ini"), 8192); int cfgTc = (cfgNow.find("data_apply_timecyc=1") != std::string::npos) ? 1 : 0; s += "data_apply_timecyc_config=" + std::to_string(cfgTc) + "\n"; if (cfgTc != ConfigInt("data_apply_timecyc", 0)) s += "data_apply_timecyc_note=berubah_di_UI_restart_game_total_untuk_menerapkan\n"; }
    s += "timecyc_valid=" + std::to_string(g_TimecycValid.load()) + "\n";
    s += "timecyc_applied=" + std::to_string(g_TimecycApplied.load()) + "\n";
    s += "timecyc_rows=" + std::to_string(g_TimecycRows.load()) + "\n";
    s += "colorcycle_valid=" + std::to_string(g_ColorcycleValid.load()) + "\n";
    s += "colorcycle_applied=" + std::to_string(g_ColorcycleApplied.load()) + "\n";
    s += "colorcycle_rows=" + std::to_string(g_ColorcycleRows.load()) + "\n";
    s += "timecyc_upper_applied=" + std::to_string(g_TimecycUpperApplied.load()) + "\n";
    s += "timecyc_reload=" + std::to_string(ConfigInt("timecyc_reload", 1)) + "\n";
    s += "timecyc_reloaded=" + std::to_string(g_TimecycReloaded.load()) + "\n";
    s += "timecyc_redirect=" + std::to_string(ConfigInt("timecyc_redirect", 1)) + "\n";
    s += "timecyc_redirect_hook=" + std::to_string(g_TimecycRedirectHookInstalled ? 1 : 0) + "\n";
    s += "timecyc_redirect_calls=" + std::to_string(g_TimecycRedirectCalls.load()) + "\n";
    s += "timecyc_redirect_served=" + std::to_string(g_TimecycRedirectServed.load()) + "\n";
    s += "colorcycle_redirect_calls=" + std::to_string(g_ColorcycleRedirectCalls.load()) + "\n";
    s += "colorcycle_redirect_served=" + std::to_string(g_ColorcycleRedirectServed.load()) + "\n";
    s += "timecyc_redirect_fallback=" + std::to_string(g_TimecycRedirectFallback.load()) + "\n";
    s += "allow_anim=" + std::to_string(ConfigInt("allow_anim", 1)) + "\n";
    s += "allow_anim_ped=" + std::to_string(ConfigInt("allow_anim_ped", 0)) + "\n";
    s += "anim_redirect=" + std::to_string(ConfigInt("anim_redirect", 1)) + "\n";
    s += "anim_scanned=" + std::to_string(g_AnimScanned.load()) + "\n";
    s += "anim_valid=" + std::to_string(g_AnimValid.load()) + "\n";
    s += "anim_applied=" + std::to_string(g_AnimApplied.load()) + "\n";
    s += "anim_ped_skipped=" + std::to_string(g_AnimPedSkipped.load()) + "\n";
    s += "anim_merged_blocks=" + std::to_string(g_AnimMergedBlocks.load()) + "\n";
    s += "anim_stacked_files=" + std::to_string(g_AnimStackedFiles.load()) + "\n";
    s += "anim_redirect_hook=" + std::to_string(g_TimecycRedirectHookInstalled ? 1 : 0) + "\n";
    s += "anim_redirect_calls=" + std::to_string(g_AnimRedirectCalls.load()) + "\n";
    s += "anim_redirect_served=" + std::to_string(g_AnimRedirectServed.load()) + "\n";
    s += "anim_redirect_fallback=" + std::to_string(g_AnimRedirectFallback.load()) + "\n";
    s += "anim_stream_hook=" + std::to_string(g_AnimStreamHookInstalled ? 1 : 0) + "\n";
    s += "anim_stream_calls=" + std::to_string(g_AnimStreamCalls.load()) + "\n";
    s += "anim_stream_served=" + std::to_string(g_AnimStreamServed.load()) + "\n";
    s += "anim_direct_load=" + std::to_string(ConfigInt("anim_direct_load", 1)) + "\n";
    s += "anim_direct_delay_sec=" + std::to_string(ConfigInt("anim_direct_delay_sec", 5)) + "\n";
    s += "anim_direct_calls=" + std::to_string(g_AnimDirectCalls.load()) + "\n";
    s += "anim_direct_done=" + std::to_string(g_AnimDirectDone.load()) + "\n";
    s += "sym_anim_load_files=" + std::to_string(g_SymAnimLoadFiles ? 1 : 0) + "\n";
    s += "sym_anim_load_file=" + std::to_string(g_SymAnimLoadFile ? 1 : 0) + "\n";
    for (const auto& kv : g_AnimFiles)
        s += "anim_file_" + kv.first + "=" + kv.second.block + "," +
             std::to_string(kv.second.animations) + " animasi," +
             std::to_string(kv.second.bytes) + " byte,applied=" +
             std::to_string(kv.second.applied ? 1 : 0) + ",nama=" +
             kv.second.names + "\n";
    s += "env_placeholder=" + std::to_string(ConfigInt("env_placeholder", 1)) + "\n";
    s += "txd_files_loaded=" + std::to_string(g_TxdFilesLoaded) + "\n";
    s += "env_placeholders=" + std::to_string(g_EnvPlaceholders) + "\n";
    s += "env_compact=" + std::to_string(ConfigInt("env_compact", 1)) + "\n";
    s += "env_variant=" + std::to_string(ConfigInt("env_variant", 0)) + "\n";
    s += "diag_hooks=" + std::to_string(ConfigInt("diag_hooks", 1)) + "\n";
    s += "toys_variant=" + std::to_string(ConfigInt("toys_variant", 3)) + "\n";
    s += "toys_normalized=" + std::to_string(g_ToysNormalized) + "\n";
    s += "env_compact_models=" + std::to_string(g_EnvCompactModels) + "\n";
    s += "env_compact_verts=" + std::to_string(g_EnvCompactVertsOld) + "->" +
         std::to_string(g_EnvCompactVertsNew) + "\n";
    s += "sym_timecycle_init=" + std::to_string(g_SymTimeCycleInit ? 1 : 0) + "\n";
    s += "sym_handling_load=" + std::to_string(g_SymHandlingLoad ? 1 : 0) + "\n";
    s += "sym_handling_filename=" + std::to_string(g_SymHandlingFilename ? 1 : 0) + "\n";
    s += "\n[skins]\n";
    if (skins.empty()) s += "; kosong\n";
    for (const auto& kv : skins)
    {
        const SkinInfo& info = kv.second;
        bool folderPng = g_PngModelCounts.count(kv.first) > 0;
        const char* state = (info.dff && info.txd && folderPng) ? "dff+txd+png"
                          : (info.dff && info.txd) ? "dff+txd"
                          : (info.dff && (info.png || folderPng)) ? "dff+png"
                          : info.dff ? "dff_only"
                          : info.txd ? "txd_only" : "png_only";
        s += kv.first + "=" + state + "\n";
    }

    s += "\n[missing_textures]\n";
    if (g_MissingTextures.empty()) s += "; tidak ada\n";
    for (const auto& kv : g_MissingTextures) s += kv.first + "=" + kv.second + "\n";
    s += "\n[texture_decode_failed]\n";
    if (g_TexDecodeFailed.empty()) s += "; tidak ada\n";
    for (const auto& kv : g_TexDecodeFailed) s += kv.first + "=" + kv.second + "\n";
    s += "\n[ignored_files]\n";
    if (g_IgnoredFiles.empty()) s += "; tidak ada\n";
    for (const auto& kv : g_IgnoredFiles) s += kv.first + "=" + kv.second + "\n";
    s += "\n[png_textures]\n";
    if (g_PngTextures.empty()) s += "; tidak ada\n";
    for (const auto& kv : g_PngTextures) s += kv.first + "=" + kv.second + "\n";
    s += "\n[hud_textures]\n";
    if (g_HudTextureNames.empty() && g_MapIndexed.load() == 0)
        s += "; kosong (taruh PNG/TXD di hud/)\n";
    for (const auto& kv : g_HudTextureNames) s += kv.first + "=" + kv.second + "\n";
    // 0.9.24: tile map ter-index lazy (belum tentu sudah ter-decode).
    {
        std::vector<std::string> lazyNames;
        for (const auto& kv : g_HudIndex)
            if (kv.second.isMap && !g_HudTextureNames.count(kv.second.name))
                lazyNames.push_back(kv.second.name);
        std::sort(lazyNames.begin(), lazyNames.end());
        for (const std::string& n : lazyNames)
        {
            auto it = g_HudIndex.find(HudHash(n.c_str()));
            if (it != g_HudIndex.end())
                s += n + "=" + it->second.srcPath + " (lazy map)\n";
        }
    }
    s += "\n[data]\n";
    if (g_DataReport.empty()) s += "; folder data kosong\n";
    for (const auto& kv : g_DataReport) s += kv.first + "=" + kv.second + "\n";
    s += "\n[applied]\n";
    if (g_SkinState.empty()) s += "; belum ada\n";
    for (const auto& kv : g_SkinState) s += kv.first + "=" + kv.second + "\n";

    bool okMain = WriteWholeFile(Join(g_VloaderDir, "status.ini"), s);
    bool okFallback = okMain ? false
                      : (g_FallbackDir.empty() ? false
                         : WriteWholeFile(Join(g_FallbackDir, "status.ini"), s));
    VLogV("status.ini ditulis: monetloader=%d fallback=%d", okMain, okFallback);
    FlushLog(); // milestone: log tidak hilang bila ANR/crash sesudah ini
}


// 0.9.2: eksekusi fallback redirect dari fase delayed bila hook
// CGame::Process tidak terpasang (simbol mungkin absen di 32-bit).
// Hanya entri status=0 yang disentuh; model loaded ditunda.
static void FallbackRedirectIfNeeded(const char* phase)
{
    if (g_GameHookInstalled.load()) return;
    if (!g_RedirectPending.load() && g_LateRedirectDone && g_Applied) return;
    if (!g_PrepDone.load() || g_ExpectedPosn.empty() || !StreamingInitialised()) return;
    std::lock_guard<std::recursive_mutex> lock(g_Mutex);
    VLog("ApplyRedirect FALLBACK delayed-thread (%s): hook game absen, "
         "terapkan entri status=0 saja tanpa RemoveModel", phase);
    ApplyRedirectLocked("fallback-delayed (tanpa hook game)");
    g_VehicleEarlyDone = true;
    g_WeaponEarlyDone = true;
    g_ToysEarlyDone = true;
    g_LateRedirectDone = true;
    g_RedirectFallbackUsed.store(true);
    if (g_Applied) g_RedirectPending.store(false);
    RefreshStatusFile("redirect-fallback-delayed");
}

// ---------------------------------------------------------------- main diag

static void RunDiagnostic(const char* phase)
{
    std::lock_guard<std::recursive_mutex> lock(g_Mutex);
    logger->SetTag("Vloader");
    // 0.9.17 ANR: fase delayed/OnAllModsLoaded TIDAK lagi scan
    // ulang semua folder + maps dump + status penuh (dulu tiap
    // 15/30/45s dan langsung sesudah OnModLoad). Cukup callback
    // tekstur, fallback redirect, status.
    if (g_PathsReady && g_PrepStarted.load() &&
        (std::string(phase).find("delayed") != std::string::npos ||
         std::string(phase) == "OnAllModsLoaded"))
    {
        VLog("--- Fase ringan %s (prep_done=%d) ---", phase,
             g_PrepDone.load() ? 1 : 0);
        if (g_PrepDone.load())
        {
            InstallTextureCallback();
            if (std::string(phase).find("delayed") != std::string::npos)
                FallbackRedirectIfNeeded(phase);
            RefreshStatusFile(phase);
        }
        FlushLog();
        return;
    }

    if (!g_PathsReady)
    {
        ParseDataPath();
        g_FallbackDir = g_DataPath.empty() ? "" : Join(g_DataPath, "Vloader");
        if (!g_FallbackDir.empty()) MkdirRecursive(g_FallbackDir);

        // Log fallback dulu supaya laporan kandidat tidak hilang
        // kalau folder MonetLoader ternyata tidak bisa ditulis.
        if (!g_FallbackDir.empty())
            g_LogPaths.push_back(Join(g_FallbackDir, "vloader.log"));
        FlushEarlyLog();

        VLog("=== Vloader %s diagnostik (%s) ===", kVersion, phase);
        VLog("Folder kategori: skin/ vehicle/ weapon/ environment/ toys/ hud/ (+skins/object lama).");
        VLog("dataPath=%s", g_DataPath.c_str());
        VLog("storageRoot=%s packageDerived=%s", g_StorageRoot.c_str(), g_PackageDerived.c_str());
        VLog("process cmdline=%s", g_ProcessCmdline.c_str());
        const char* game = aml->GetCurrentGame();
        VLog("AML GetCurrentGame=%s", game ? game : "(null)");
        const char* cfg = aml->GetConfigPath();
        VLog("AML GetConfigPath=%s", cfg ? cfg : "(null)");
        // PENTING: jangan panggil method IAML yang lebih baru dari AML 1.2.1
        // tanpa cek versi. Client James memakai AML Core 1.2.1, sedangkan
        // GetInternalModsPath baru ada di AML 1.2.3 -> crash SIGSEGV.
        // HasModOfVersion/HasModOfBiggerVersion adalah API AML 1.0.0.0/1.0.2.1, aman.
        VLog("AML core: HasMod=%d ver>=1.2.1:%d ver>1.2.1:%d ver>1.2.3:%d ver>1.3.0:%d ver>1.4.0:%d",
             aml->HasMod("net.rusjj.aml"),
             aml->HasModOfBiggerVersion("net.rusjj.aml", "1.2.0"),
             aml->HasModOfBiggerVersion("net.rusjj.aml", "1.2.1"),
             aml->HasModOfBiggerVersion("net.rusjj.aml", "1.2.3"),
             aml->HasModOfBiggerVersion("net.rusjj.aml", "1.3.0"),
             aml->HasModOfBiggerVersion("net.rusjj.aml", "1.4.0"));
        VLog("Android %s (SDK %s), device %s %s",
             GetProp("ro.build.version.release").c_str(),
             GetProp("ro.build.version.sdk").c_str(),
             GetProp("ro.product.manufacturer").c_str(),
             GetProp("ro.product.model").c_str());

        ProbeCandidates();
        g_ChosenMonetloader = ChooseMonetloader();
        g_VloaderDir = Join(g_ChosenMonetloader, "vloader");
        g_SkinsDir = Join(g_VloaderDir, "skins");
        VLog("Direktori Vloader restore: %s (tanpa Lua/UI)", g_VloaderDir.c_str());

        bool madeVloader = MkdirRecursive(g_VloaderDir);
        bool madeSkins = MkdirRecursive(g_SkinsDir);
        for (const char* cat : {"skin", "vehicle", "weapon", "environment", "toys", "textures", "data", "hud", "hud/crosshair", "hud/radar", "hud/font", "hud/icons", "hud/map", "effect", "anim"})
            MkdirRecursive(Join(g_VloaderDir, cat));
        VLog("Buat folder vloader=%d skins=%d (%s)", madeVloader, madeSkins,
             madeSkins ? "ok" : strerror(errno));

        // Log utama di folder MonetLoader (gampang diambil user)
        if (madeVloader)
        {
            std::string mainLog = Join(g_VloaderDir, "vloader.log");
            if (std::find(g_LogPaths.begin(), g_LogPaths.end(), mainLog) == g_LogPaths.end())
            {
                // Salin log fallback yang sudah terkumpul ke log utama
                std::string soFar = g_FallbackDir.empty() ? ""
                    : ReadWholeFile(Join(g_FallbackDir, "vloader.log"), 1 << 20);
                FlushLogLocked();
                soFar = g_FallbackDir.empty() ? ""
                    : ReadWholeFile(Join(g_FallbackDir, "vloader.log"), 1 << 20);
                if (!soFar.empty()) WriteWholeFile(mainLog, soFar);
                g_LogPaths.clear(); // 0.9.17: satu path log utama saja
                g_LogPaths.push_back(mainLog);
            }
        }
        g_PathsReady = true;
    }
    else
    {
        VLog("--- Diagnostik ulang (%s) ---", phase);
    }

    bool monetWritable = CanAccess(g_ChosenMonetloader, W_OK | X_OK);
    bool writeTestOk = false;
    {
        std::string testPath = Join(g_VloaderDir, ".write_test");
        writeTestOk = WriteWholeFile(testPath, "ok\n");
        if (writeTestOk) remove(testPath.c_str());
        VLogV("MonetLoader writable=%d writeTest=%d", monetWritable, writeTestOk);
    }
    EnsureDefaultConfig();
    ParseConfig();
    g_VerboseLog = ConfigInt("verbose_log", 0) != 0;
    VLog("config.ini: verbose_log=%d diag_hooks=%d vehicle_delay_sec=%d weapon_delay_sec=%d toys_delay_sec=%d env_variant=%d toys_normalize=%d toys_variant=%d allow_hud=%d map_lazy=%d map_max_size=%d allow_effect=%d",
         g_VerboseLog ? 1 : 0, ConfigInt("diag_hooks", 1),
         ConfigInt("vehicle_delay_sec", 3),
         ConfigInt("weapon_delay_sec", 3), ConfigInt("toys_delay_sec", 3),
         ConfigInt("env_variant", 0), ConfigInt("toys_normalize", 1),
         ConfigInt("toys_variant", 3), ConfigInt("allow_hud", 1),
         ConfigInt("map_lazy", 1),
         vloader_lazy::ClampMapMaxSize(ConfigInt("map_max_size", 256)),
         ConfigInt("allow_effect", 1));

    int dffCount, txdCount, pngCount;
    auto skins = ScanSkins(dffCount, txdCount, pngCount);
    VLog("Scan skins selesai: %d DFF, %d TXD, %d PNG, %zu nama unik",
         dffCount, txdCount, pngCount, skins.size());
    g_LastSkins = skins; g_LastDff = dffCount; g_LastTxd = txdCount; g_LastPng = pngCount;
    g_LastWritable = monetWritable; g_LastWriteTest = writeTestOk;

    LibInfo gtasa = ProbeLib("libGTASA.so");
    LibInfo samp = ProbeLib("libsamp.so");
    if (!samp.base) samp = ProbeLib("libSAMP.so");
    if (!samp.base) samp = ProbeLib("libsamp64.so");
    g_LastGtasa = gtasa; g_LastSamp = samp;
    LogMapsMatches(); // hanya verbose_log=1

    if (!g_PrepStarted.exchange(true))
    {
        // Timecyc/data copy tetap sinkron (kecil, harus sebelum game
        // membaca data); decode tekstur + build IMG ke thread latar.
        ParseDataFiles(skins);
        ScanApplyAnim(); // 0.9.39: validasi ANP3 + salin longgar
        InstallTimecycRedirectHook(); // 0.9.37+0.9.39: OpenFile sempit
        InstallAnimStreamHook(); // 0.9.39: RwStreamOpen sempit ANIM/*.IFP
        // 0.9.21: HUD decode sinkron kecil (<1MB contoh VoN, bukan
        // prep berat model/IMG) + hook init awal, SEBELUM thread
        // latar dan sebelum game memuat sprite HUD.
        ScanHudNames(); // 0.9.23: nama saja sinkron, decode latar
        ScanEffectNames(); // 0.9.30: nama effect sinkron, decode latar
        ApplyEffectFxp(); // 0.9.34: salin effects.fxp sebelum loading, tanpa hook FX
        ResolveGameSymbols();
        InstallHudEarlyHooks();
        std::thread([]() {
            LowerThreadPriority();
            auto t0 = std::chrono::steady_clock::now();
            LoadHudTextures(); // publish ready sendiri (0.9.38)
            { std::unique_lock<std::mutex> lk(g_HudReadyMutex);
              g_HudReadyCv.wait_for(lk, std::chrono::seconds(30),
                  [] { return g_HudReady.load(); }); }
            g_HudDecodeMs.store(std::chrono::duration_cast<std::chrono::milliseconds>(
                std::chrono::steady_clock::now() - t0).count());
            VLog("HUD decode latar selesai: %d nama dalam %lld ms", g_HudTextures,
                 g_HudDecodeMs.load());
            FlushLog();
        }).detach();
        std::thread([]() { // 0.9.30 effect decode latar sendiri
            LowerThreadPriority();
            LoadEffectTextures();
        }).detach();
        InstallPedSkinHook();    // UI10 lacak skin pemain
        InstallHeavyReloadHooks(); // UI14 pool + weapon tracking
        InstallDiagHooks();      // bawaan 1=ringan toys saja; 0=mati total
        InstallStreamingHook();
        InstallCarHook();
        InstallOfflineHook();
        RequestRedirect("awal"); // pending, digerbang prep_done
        auto prepSkins = skins;
        std::thread([prepSkins]() {
            LowerThreadPriority(); // 0.9.23: prep tidak rebut CPU game
            auto t0 = std::chrono::steady_clock::now();
            LoadSkinTextures(prepSkins);
            int entries = BuildImg(prepSkins);
            g_ImgBuilt = true;
            long long ms = std::chrono::duration_cast<std::chrono::milliseconds>(
                std::chrono::steady_clock::now() - t0).count();
            g_PrepMs.store(ms);
            g_PrepDone.store(true);
            VLog("Prep latar selesai: %d entri IMG, cache_hit=%d, %lld ms (thread latar, bukan thread utama)",
                 entries, g_ImgCacheHit.load(), ms);
            std::lock_guard<std::recursive_mutex> lk(g_Mutex);
            RefreshStatusFile("prep-selesai");
            FlushLog();
        }).detach();
        VLog("Prep berat (decode tekstur + IMG) jalan di thread latar; OnModLoad kembali sekarang (0.9.17 ANR fix)");
    }
    WriteStatus("preparing", gtasa, samp, skins, dffCount, txdCount, pngCount,
                monetWritable, writeTestOk);
    VLog("=== Diagnostik %s selesai (prep di latar) ===", phase);
    FlushLog();

}


ON_MOD_PRELOAD()
{
    g_PreLoad = true;
    logger->SetTag("Vloader");
    VLog("OnModPreLoad terpanggil");
}

ON_MOD_LOAD()
{
    if (!aml) { logger->Error("Vloader: interface AML tidak ditemukan, berhenti."); return; }
    RunDiagnostic("OnModLoad");
    if (!g_DelayedStarted)
    {
        g_DelayedStarted = true;
        std::thread([]() {
            std::this_thread::sleep_for(std::chrono::seconds(15));
            RunDiagnostic("delayed-15s");
            std::this_thread::sleep_for(std::chrono::seconds(15));
            RunDiagnostic("delayed-30s");
            std::this_thread::sleep_for(std::chrono::seconds(15));
            RunDiagnostic("delayed-45s");
            // Beta 1.0 UI5: bukti UI4 Nezuko 2026-12-18 berhenti di
            // delayed-45s sebelum para_pack Convert, jadi counter
            // ToysMat sesudah itu tidak pernah masuk status/log.
            // Refresh status+log berkala (tanpa RunDiagnostic/rescan)
            // supaya laporan sesudah memakai toys tetap penentu.
            for (int i = 0; i < 40; i++)
            {
                std::this_thread::sleep_for(std::chrono::seconds(15));
                std::lock_guard<std::recursive_mutex> lk(g_Mutex);
                RefreshStatusFile("delayed-live");
                FlushLog();
            }
        }).detach();
    }
}

ON_ALL_MODS_LOAD()
{
    if (!aml) return;
    g_AllModsLoaded = true;
    RunDiagnostic("OnAllModsLoaded");
}
