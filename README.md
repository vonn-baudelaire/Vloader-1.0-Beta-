# Vloader (engine)

Loader model untuk GTA SA / SA-MP mobile berbasis
[Android Mod Loader (AML)](https://github.com/RusJJ/AndroidModLoader).
Repo ini **engine saja, tanpa UI**: tidak ada panel/ImGui/Lua.
Pengaturan lewat `config.ini`, status dan log ditulis sebagai file.

> Status: **Beta**. Terbukti di Nezuko & James (32-bit).
> Alyn (64-bit) ter-compile tapi belum terbukti penuh di device.
> Bukan afiliasi Rockstar Games / SA-MP. Tidak ada aset game
> atau sample mod di repo ini — bawa file mod kamu sendiri.

## Fitur
- Ganti model by-name: skin, vehicle, weapon, environment/object, toys
- Tekstur TXD (DXT1/3/5, raw, palet) + PNG per model / folder `textures/`
- HUD (crosshair/radar/font/icons), radar map tiles lazy per-tile
- Effect `effects.fxp`, timecyc/colorcycle redirect, anim IFP (ANP3)
- IMG hasil generate: DFF saja, tiap entri di-pad ke sektor 2048

## Batas jujur
- Hanya mengganti model game yang sudah ada (by original name).
  Bukan add-on ID/IDE/IPL, `.col`, ASI/CLEO, audio, `.fxs`, handling,
  CJ `player.img`, tekstur ETC/PVR/ATC, atau arsip `.rar/.zip`.
- Streaming pool game ~25,6MB: mod besar/banyak tetap berisiko.
- `ped.ifp` mati secara default (`allow_anim_ped=0`).

## Pakai
1. Taruh `libVloader.so` (32-bit) / `libVloader64.so` (64-bit)
   di folder mods AML client kamu.
2. Salin folder `vloader/` ke
   `Android/media/<package-client>/monetloader/vloader/`.
3. Taruh mod per kategori, mis. `vloader/vehicle/benson.dff` +
   `benson.txd` (atau folder `vehicle/benson/` berisi PNG).
4. Restart game total. Cek `vloader/status.txt` + log bila gagal.

## Build
Lihat [BUILD.md](BUILD.md). Singkat: NDK r27c, `ndk-build` di root
repo menghasilkan `libs/armeabi-v7a/libVloader.so` dan
`libs/arm64-v8a/libVloader64.so`.

## Lisensi
Kode Vloader: [MIT](LICENSE).
Header AML (`jni/mod/`) dan stb_sprintf mempertahankan lisensi
upstream masing-masing — lihat [THIRD_PARTY_LICENSES.md](THIRD_PARTY_LICENSES.md).
