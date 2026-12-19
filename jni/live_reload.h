#pragma once
// Beta 1.0 UI18: logika reload live per baris (host-testable).
// Baris UI: 0 Model, 1 HUD & Map, 2 Effect, 3 Animasi, 4 Data/Timecyc.
#include <string>
#include <vector>
namespace vloader_live {
inline const char* RowName(int row) {
    switch (row) {
        case 0: return "Model Loader";
        case 1: return "HUD & Map";
        case 2: return "Effect";
        case 3: return "Animasi";
        case 4: return "Data / Timecyc";
        default: return "?";
    }
}
inline bool ValidRow(int row) { return row >= 0 && row < 5; }
// disabled_items=config: id dipisah koma, mis.
// model:benson,hud:fist,map:radar00,effect:effects.fxp,
// anim:dancing.ifp,data:timecyc.dat
inline std::vector<std::string> ParseDisabled(const std::string& raw) {
    std::vector<std::string> out;
    size_t pos = 0;
    while (pos <= raw.size()) {
        size_t comma = raw.find(',', pos);
        std::string tok = raw.substr(
            pos, comma == std::string::npos ? std::string::npos : comma - pos);
        size_t b = tok.find_first_not_of(" \t\r\n");
        size_t e = tok.find_last_not_of(" \t\r\n");
        if (b != std::string::npos) out.push_back(tok.substr(b, e - b + 1));
        if (comma == std::string::npos) break;
        pos = comma + 1;
    }
    return out;
}
inline std::string FormatDisabled(const std::vector<std::string>& ids) {
    std::string out;
    for (size_t i = 0; i < ids.size(); ++i) {
        if (i) out += ",";
        out += ids[i];
    }
    return out;
}
// Model yang sudah loaded TIDAK boleh di-RemoveModel (bukti crash
// 0.8.3/0.8.8: entitas hidup menunjuk clump/col yang dibuang).
// Restore redirect hanya saat status streaming 0; selain itu
// ditunda sampai unload alami lalu dicoba lagi berkala.
enum class ModelRestore { kRestoreNow, kDeferLoaded, kNotRedirected };
inline ModelRestore DecideModelRestore(bool redirected, int streamStatus) {
    if (!redirected) return ModelRestore::kNotRedirected;
    return streamStatus == 0 ? ModelRestore::kRestoreNow
                             : ModelRestore::kDeferLoaded;
}
// UI10: skin yang SEDANG dipakai pemain di-force live lewat jalur
// ganti-skin game sendiri (CPed::SetModelIndex) sesudah model target
// termuat penuh. UI11 memperluas prinsip yang sama ke model loaded
// lain HANYA bila entitas hidupnya berhasil ditemukan dan akan
// di-DeleteRwObject + SetModelIndex ulang secara sinkron di thread
// game (weapon lewat Remove/AddWeaponModel). Tanpa simbol/scan
// lengkap = defer, bukan tebakan (crash 0.8.3/0.8.8).
enum class PlayerSkinForce { kForce, kDefer, kNoNeed };
inline PlayerSkinForce DecidePlayerSkinForce(
        bool isSkinCategory, int playerModelId, int modelId,
        bool redirected, bool wantOn, bool pendingRestore,
        int streamStatus, bool symbolsOk) {
    if (!isSkinCategory || modelId < 0 || playerModelId != modelId)
        return PlayerSkinForce::kNoNeed;
    if (redirected == wantOn && !pendingRestore)
        return PlayerSkinForce::kNoNeed;
    if (!symbolsOk || streamStatus != 1)
        return PlayerSkinForce::kDefer;
    return PlayerSkinForce::kForce;
}
enum class HeavyForce { kForce, kDefer, kNoNeed };
inline bool HeavyCategorySupported(const std::string& category) {
    // UI22: environment live-rebuild DI-SKIP (keputusan VoN
    // 2026-12-19, "kalo terlalu sulit kita skip"). Bukti UI21
    // James 07ef2ce1: Model OFF me-rebuild 7 entitas building
    // + taxi, lalu crash CAutomobile::PreRender; dekat tidak
    // berubah, jauh unload crash. Env kembali ke jalur aman
    // lama: redirect dicabut saat unload alami (pending
    // restore berkala), tanpa DeleteRwObject/SetModelIndex
    // pada entitas building hidup. Skin/weapon/vehicle/toys
    // yang terbukti tidak berubah.
    return category == "skin" || category == "weapon" ||
           category == "vehicle" || category == "toys";
}
inline bool HeavyEnvLiveRebuild22() { return false; }
// UI22 HUD: RwTextureCreate memasukkan tekstur custom kita ke
// dictionary RenderWare aktif dengan nama yang kita set.
// Bila capture stok fist gagal pada request pertama (texdb
// belum siap), custom bernama "fist" mempolusi dictionary:
// capture retry sesudahnya selalu menemukan custom kita
// sendiri (stok==ours ditolak), fist tidak pernah swap
// (bukti UI21: captured 72/74, hanya fist+radar_toreno
// gagal, swap fist dilewati tiap reload). Nama custom HUD
// diberi prefix vl_ supaya lookup nama asli mengembalikan
// stok texdb dan capture retry bisa berhasil. Sprite
// memegang pointer langsung, nama tidak dipakai tampilan.
inline std::string HudCustomTextureName22(const std::string& lower) {
    std::string n = "vl_" + lower;
    if (n.size() > 31) n.resize(31);
    return n;
}
inline HeavyForce DecideHeavyForce(
        bool supportedCategory, int modelId, bool redirected,
        bool wantOn, bool pendingApply, int streamStatus,
        bool symbolsOk, bool scanComplete) {
    if (!supportedCategory || modelId < 0)
        return HeavyForce::kNoNeed;
    if (redirected == wantOn && !pendingApply)
        return HeavyForce::kNoNeed;
    // Status 0 ditangani redirect/restore biasa; status selain 1
    // (loading/error) tidak boleh disentuh paksa.
    if (streamStatus != 1)
        return streamStatus == 0 ? HeavyForce::kNoNeed
                                 : HeavyForce::kDefer;
    if (!symbolsOk || !scanComplete)
        return HeavyForce::kDefer;
    return HeavyForce::kForce;
}
// UI12: simbol data game (variabel pool CPools) ada di .bss,
// DI LUAR panjang file lib (GetLibLength = ukuran file). Bukti
// James UI11: base 0x605C0000 len 7024640 (akhir 0x60C72C80),
// ms_pPedPool 0x60F1AC44 -> valid=0 semua pool, mask 32736,
// scan occupied 0, heavy defer 24x. Validasi data yang benar:
// alamat >= base DAN di dalam mapping readable ber-path
// libGTASA.so (mapping .bss tetap membawa path file-nya).
inline bool DataAddrInLib(unsigned long long addr,
                          unsigned long long base,
                          unsigned long long mapLo,
                          unsigned long long mapHi,
                          bool readable, bool libPath) {
    return addr >= base && readable && libPath &&
           addr >= mapLo && addr < mapHi;
}
// UI13: mapping .bss Android umumnya ANONIM (rw- 00:00 0, tanpa
// path file), jadi syarat libPath UI12 tetap menolak pool var.
// Terima mapping rw anonim/lib yang mulai tidak jauh sesudah
// akhir file lib (segmen data/bss berurutan) dan alamat dalam
// rentang base..base+fileLen+16MiB.
inline bool DataAddrInLibBss(unsigned long long addr,
                             unsigned long long base,
                             unsigned long long fileLen,
                             unsigned long long mapLo,
                             unsigned long long mapHi,
                             bool readable, bool writable,
                             bool libPath, bool anonymous) {
    if (!readable || !writable || !(libPath || anonymous)) return false;
    if (addr < base || addr >= base + fileLen + (16ULL << 20)) return false;
    if (addr < mapLo || addr >= mapHi) return false;
    return libPath || mapLo <= base + fileLen + 0x10000ULL;
}
// UI15: validasi simbol DATA lewat PT_LOAD ELF di memori, bukan
// tebakan mapping /proc/self/maps. Bukti James UI13: base
// 0x62FC0000, ms_pPedPool 0x6391AC44 (offset 0x95AC44), akhir
// FILE 0x63672C80. Segmen data/bss ELF memsz jauh melewati
// panjang file dan mapping anonimnya mulai jauh sesudah akhir
// file, jadi syarat UI13 (mapLo <= akhir file+64KiB) tetap
// menolak pool var -> mask 32736, scan kosong, defer 16x.
// Yang otoritatif: offset simbol di dalam PT_LOAD (p_vaddr..
// p_vaddr+p_memsz) dengan flag PF_R|PF_W untuk data,
// PF_R|PF_X untuk fungsi/vtable slot.
struct ElfSegment {
    unsigned long long vaddr = 0;
    unsigned long long memsz = 0;
    unsigned flags = 0;
    unsigned type = 0;
};
inline bool AddrInElfLoadSegment(
        unsigned long long addr, unsigned long long base,
        const std::vector<ElfSegment>& segments,
        bool needWritable, bool needExecutable) {
    if (!base || addr < base) return false;
    unsigned long long off = addr - base;
    for (const ElfSegment& seg : segments) {
        if (seg.type != 1 /*PT_LOAD*/ || seg.memsz == 0) continue;
        if (off < seg.vaddr || off >= seg.vaddr + seg.memsz) continue;
        if (!(seg.flags & 4u /*PF_R*/)) return false;
        if (needWritable && !(seg.flags & 2u /*PF_W*/)) return false;
        if (needExecutable && !(seg.flags & 1u /*PF_X*/)) return false;
        return true;
    }
    return false;
}
// Senjata dipegang: clone di tangan bisa tidak ada di object
// pool (bukti UI13 tracking Add=4 Remove=511 tracked=0).
// Force hanya bila pemegang ditemukan (tracking/field ped)
// atau scan field semua ped selesai dan tidak ada pemegang
// (model loaded tapi tidak dipegang/dijatuhkan = aman swap).
enum class WeaponClone { kForce, kDeferNoCloneProof };
inline WeaponClone DecideWeaponClone(int weaponPeds, int entities,
                                     bool holderScanDone) {
    if (weaponPeds > 0) return WeaponClone::kForce;
    if (holderScanDone) return WeaponClone::kForce;
    (void)entities;
    return WeaponClone::kDeferNoCloneProof;
}
// Scan pool hanya boleh dipercaya bila entitas terisi benar-benar
// terbaca (vtable valid). Pool kosong = tidak ada entitas hidup,
// aman. Pool terisi tapi 0 valid = layout/offset salah, defer
// (jangan RemoveModel di bawah entitas yang tidak terlihat).
// UI15: pool yang discan hanya kategori target (freeze UI14:
// scan semua pool + GetLib per validasi = 20 dtk thread game).
inline bool HeavyScanPoolFor(const std::string& cat, const char* pool) {
    std::string p = pool;
    if (p == "ped") return cat == "skin" || cat == "weapon";
    if (p == "vehicle") return cat == "vehicle";
    if (p == "object") return cat == "weapon" || cat == "toys" || cat == "environment";
    if (p == "building" || p == "dummy") return cat == "environment";
    return false;
}
// UI16: ukuran pool SA-MP James terbukti vehicle=2000,
// object=10000 (report UI15); batas lama 1000/5000 menolak
// pool sehat sebelum scan. Batas atas tetap ada anti sampah.
inline bool HeavyPoolSizeOk(const char* pool, int size) {
    std::string p = pool;
    if (p == "ped") return size >= 10 && size <= 5000;
    if (p == "vehicle") return size >= 10 && size <= 10000;
    if (p == "object") return size >= 10 && size <= 40000;
    if (p == "building") return size >= 100 && size <= 100000;
    if (p == "dummy") return size >= 10 && size <= 100000;
    return false;
}
inline bool HeavyPoolUsable(int occupied, int valid) {
    return occupied == 0 || valid > 0;
}
// Tile map kita di gRadarTextures: matikan = Remove asli (Destroy
// ref game) lalu Request asli memuat stok. Tile stok/kosong jangan
// disentuh.
enum class MapTileOff { kRemoveOursThenStock, kLeave };
inline MapTileOff DecideMapTileOff(bool slotIsOurs) {
    return slotIsOurs ? MapTileOff::kRemoveOursThenStock
                      : MapTileOff::kLeave;
}
// UI17: entitas vehicle/object SA-MP James terisi di pool tetapi
// valid=0 semua (report UI16: vehicle occupied=1 valid=0, object
// occupied=108..889 valid=0, ped valid). Vtable subclass SA-MP
// hidup di libsamp, bukan libGTASA, jadi syarat slot executable
// di segmen GTASA menolak entitas sehat dan rebuild tidak pernah
// jalan. Terima slot executable di library game mana pun
// (GTASA/SA-MP) atau library yang sama dengan vtable-nya; heap
// garbage yang menunjuk libc/anonim tetap ditolak.
inline bool EntityVtableSlotAcceptable(bool executable, bool gtasaLib,
                                       bool sampLib, bool sameLibAsVtable) {
    return executable && (gtasaLib || sampLib || sameLibAsVtable);
}
// UI17 crash: reload Animasi MATI memanggil direct
// LoadAnimFile('anim/dancing.ifp') dengan gerbang mati sesudah
// loose copy dihapus. RwStreamOpen stok mengembalikan NULL di
// James (stok ada di IMG streaming, bukan file loose) dan
// LoadAnimFile/RwStreamRead men-deref stream NULL (crashlog
// UI16: RwStreamRead fault 0x0, stack memuat anim/dancing.ifp,
// log berhenti persis sesudah baris direct LoadAnimFile gerbang=0).
// Direct-load hanya untuk menghidupkan custom; mematikan cukup
// gerbang + hapus loose, tanpa panggilan game yang bisa NULL.
inline bool DecideAnimDirectLoad(bool itemOn, bool hasLoadFn) {
    return itemOn && hasLoadFn;
}
// UI18 HUD: ReInitialise tidak membaca ulang sprite fist/ikon/
// crosshair (UI17 hud_read_served tetap 72 sesudah 10x reload),
// jadi tampilan hanya berubah bila raster RwTexture yang sudah
// dipegang sprite di-swap langsung. Swap hanya bila objek
// custom DAN stok dua-duanya terbukti (nama cocok), selain itu
// tampilan dibiarkan (tidak menebak pointer).
enum class HudRasterSwap { kSwap, kSkipNoCustom, kSkipNoStock, kNoNeed };
inline HudRasterSwap DecideHudRasterSwap(bool wantOn, bool showingCustom,
                                         bool hasCustom, bool hasStock) {
    if (wantOn == showingCustom) return HudRasterSwap::kNoNeed;
    if (!hasCustom) return HudRasterSwap::kSkipNoCustom;
    if (!hasStock) return HudRasterSwap::kSkipNoStock;
    return HudRasterSwap::kSwap;
}
// UI18 Anim unload: direct-load STOK hanya dari IFP hasil
// ekstrak IMG game yang tervalidasi ANP3; path loose stok
// tetap dilarang (stream NULL crash UI16).
inline bool DecideAnimStockLoad(bool itemOn, bool hasStockExtracted,
                                bool hasLoadFn) {
    return !itemOn && hasStockExtracted && hasLoadFn;
}
// UI18 Environment: getter resmi CPools::GetBuilding/GetDummy
// didahulukan; stride tebakan hanya fallback tanpa getter.
inline bool HeavyEnvUseGetter(bool hasGetter) { return hasGetter; }
// UI19 HUD: stok hanya bisa ditangkap SEBELUM custom dibuat;
// sesudahnya orig read mengembalikan custom kita (UI18
// stok==ours, swap=0 fail=696).
inline bool DecideHudStockCapture(bool hasCustom, bool captured) {
    return !hasCustom && !captured;
}
// UI19 Anim dua pass TERBUKTI SALAH di James UI19: bentuk
// kembali utuh tapi gerakan slowmo lalu berhenti. LoadAnimFile
// menimpa hierarchy in-place; pass kedua mengakumulasi
// m_fTotalTime/sequence metadata sehingga durasi memanjang.
// UI20: SATU pass + CalcTotalTime hierarchy sesudah load
// (simbol CAnimBlendHierarchy::CalcTotalTime, layout psdk
// m_fTotalTime offset 16 di 32-bit / 24 di 64-bit).
inline int AnimReloadPasses() { return 1; }
inline bool AnimFixTotalTimeAfterLoad(bool hasCalcFn, bool hasBlock) {
    return hasCalcFn && hasBlock;
}
// UI20 HUD: capture stok UI19 hanya 35/74 tertangkap, swap
// 33, fist/siteM16/39 ikon gagal. Orig read dengan nama
// lowercase gagal untuk nama texdb mixed-case (radar_CJ,
// siteM16) dan name-field stok tidak selalu cocok. Capture
// dipercaya bila hasil orig/texdb/chain untuk nama yang
// diminta persis (requested case) dan bukan objek kita.
inline bool DecideHudStockCaptureTrusted(bool isOurs, bool hasRaster) {
    return !isOurs && hasRaster;
}
// UI20 Environment: GetBuilding/GetDummy tidak ada di James
// (mask UI19 32767, getter null), stride tebakan belum pernah
// terbukti karena env belum dites. Ukuran pasti dari psdk:
// CBuilding/CDummy 0x3C (32-bit) / 0x60 (64-bit).
inline int HeavyEnvStride(bool is64) { return is64 ? 96 : 60; }
// UI21 HUD: capture trusted UI20 TERBUKTI SALAH di James
// (report 2f544b90): lookup texdb/chain saat reload, ketika
// dictionary aktif bukan hud.txd, mengembalikan tekstur LAIN
// (fist stok = segitiga play; objek stok hasil capture salah
// ikut ditulis raster custom -> tekstur lampu jalan jadi
// ikon fist mod). Capture hanya sah bila name-field tekstur
// cocok persis (case-insensitive) dengan nama yang diminta.
// Swap raster HANYA pada objek kita sendiri, tidak pernah
// menulis objek stok/texdb.
inline bool DecideHudStockCapture21(bool isOurs, bool hasRaster,
                                    bool nameMatches) {
    return !isOurs && hasRaster && nameMatches;
}
inline bool HudSwapWritesStockObject() { return false; }
// UI23: texdb('fist') terbukti mengembalikan 'cloud1' di James
// (UI22), RwTextureRead ikut salah karena texdb dicek duluan.
// Capture stok harus mencoba dictionary RW aktif lebih dulu;
// hasil jalur mana pun tetap wajib nama-cocok (UI21).
inline bool HudCaptureDictFirst23() { return true; }
// UI21 Environment: dummy pool James occupied=0 (stride
// belum terbukti) membuat env selalu DITUNDA walau building
// occupied=valid=10676 stride 60 terbukti. Env cukup
// building+object; dummy opsional (entitas dummy ikut
// di-rebuild bila pool-nya terbaca).
inline bool HeavyEnvScanComplete21(bool building, bool object) {
    return building && object;
}
// UI25: fist live-unload DI-SKIP, label teks saja tanpa
// checkbox (seperti environment UI22). Bukti definitif James
// UI24 (9592b6ca): GetCurrent+FindNamed ADA, dictionary
// kandidat (current + dict 72 stok HUD tertangkap) TIDAK
// memuat 'fist' (FindNamed -> null), texdb/RwTextureRead
// mengembalikan 'cloud1'. Stok fist tidak terjangkau lewat
// jalur aman mana pun; menerima tekstur salah = korupsi
// UI20 (lampu jalan). Custom fist tetap load saat boot
// (hud_fist_served=1 terbukti), hanya tidak bisa di-unload
// live. disabled_items hud:fist lama diabaikan.
inline bool HudItemToggleable25(const std::string& name) {
    return name != "fist";
}
inline bool DisabledIdAllowed25(const std::string& id) {
    return id != "hud:fist";
}
} // namespace vloader_live
