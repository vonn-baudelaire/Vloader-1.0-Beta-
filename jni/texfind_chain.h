// Beta 1.0 UI7: + fallback lowercase saat rantai NULL (host-testable).
// Bukti UI6 James: semua toys putih kemarin sembuh (chain served
// 4796), tersisa Motorcycle Helmet 4 putih. Log: TexFind miss
// 'HelmetMap2' -> game 0x0, satu-satunya nama helm yang miss;
// kedua callback asli (libsamp + libGTASA) NULL. Model stok
// 18978 MotorcycleHelmet4 memang varian PUTIH by design, tekstur
// materialnya HelmetMap2 ada di MatClothes.txd stok sebagai
// 'helmetmap2' (lowercase). Putih polos tanpa shading = tekstur
// tidak ketemu, bukan desainnya. Fallback UI7 hanya jalan saat
// hasil sudah NULL (sudah putih), jadi tidak bisa merusak nama
// yang sudah berwarna: retry rantai dengan nama lowercase, lalu
// texdb asli (exact + lowercase) di main.cpp.
// Beta 1.0 UI6: rantai callback RwTexture find asli (host-testable).
// Bukti UI5 James: dua pihak memasang find callback sendiri —
// libsamp (0x6987e1b5, 18:59:56) lalu libGTASA (0x6a3d6de9,
// 18:59:59). Guard lama hanya menyimpan yang TERAKHIR, jadi
// callback SA-MP tidak pernah dipanggil lagi sesudah game memasang
// miliknya: tekstur stok yang hanya ada di dictionary SA-MP
// (sebagian toys/hats) kembali NULL -> putih, mayoritas lain aman
// lewat texdb. Fix: simpan SEMUA callback asli unik, panggil dari
// yang terakhir dipasang (semantik stok: setter terakhir utama),
// fallback ke yang lebih awal hanya bila hasilnya NULL.
#pragma once
#include <cstddef>
#include <vector>

namespace vloader_texfind {

using FindFn = void* (*)(const char*);

struct Chain {
    std::vector<FindFn> fns; // urutan pemasangan

    // true bila fn baru ditambahkan. self = HookedTexFind kita,
    // tidak boleh masuk rantai (rekursi).
    bool Add(FindFn fn, FindFn self)
    {
        if (!fn || fn == self) return false;
        for (FindFn f : fns)
            if (f == fn) return false;
        fns.push_back(fn);
        return true;
    }

    size_t size() const { return fns.size(); }

    // Panggil terakhir->awal; hasil non-null pertama menang.
    // servedBy (opsional) = indeks rantai yang melayani, -1 bila
    // semua NULL. Indeks < size-1 berarti callback lama (mis.
    // SA-MP) yang menyelamatkan nama yang callback utama gagal.
    void* Call(const char* name, int* servedBy = nullptr) const
    {
        if (servedBy) *servedBy = -1;
        for (size_t i = fns.size(); i-- > 0;)
        {
            if (void* tex = fns[i](name))
            {
                if (servedBy) *servedBy = static_cast<int>(i);
                return tex;
            }
        }
        return nullptr;
    }

    // UI7: salin name ke buf dalam lowercase. true hanya bila ada
    // huruf besar yang berubah dan nama muat di buf (nama tekstur
    // RW maks 32 char; buf pemanggil 64). Nama yang sudah
    // lowercase tidak di-retry: hasilnya pasti sama.
    static bool MakeLower(const char* name, char* buf, size_t bufSize)
    {
        if (!name || !buf || bufSize < 2) return false;
        bool changed = false;
        size_t i = 0;
        for (; name[i]; i++)
        {
            if (i + 1 >= bufSize) return false; // tidak muat: jangan tebak
            char ch = name[i];
            if (ch >= 'A' && ch <= 'Z')
            {
                ch = static_cast<char>(ch - 'A' + 'a');
                changed = true;
            }
            buf[i] = ch;
        }
        buf[i] = '\0';
        return changed;
    }

    // UI7: retry rantai dengan nama lowercase. Hanya dipanggil
    // pemanggil sesudah Call() NULL, jadi nama yang sudah
    // terlayani tidak pernah menyentuh jalur ini.
    void* CallLower(const char* name, int* servedBy = nullptr) const
    {
        char lower[64];
        if (!MakeLower(name, lower, sizeof(lower)))
        {
            if (servedBy) *servedBy = -1;
            return nullptr;
        }
        return Call(lower, servedBy);
    }
};

} // namespace vloader_texfind
