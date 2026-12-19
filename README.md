# Vloader (engine)

A model loader for GTA SA / SA-MP mobile, based on
[Android Mod Loader (AML)](https://github.com/RusJJ/AndroidModLoader).
This repository contains the **engine only, without a UI**: no panel,
ImGui, or Lua. Settings live in `config.ini`; status and logs are
written as files.

> Status: **Beta**. Proven on 32-bit clients only.
> The 64-bit build compiles but is not yet fully proven on device.
> Not affiliated with Rockstar Games or SA-MP. This repository
> contains no game assets or sample mods; bring your own mod files.

## Features
- Replace models by name: skin, vehicle, weapon, environment/object, toys
- TXD textures (DXT1/3/5, raw, palette) and per-model PNG / `textures/` folder
- HUD (crosshair/radar/font/icons), lazy per-tile radar map
- `effects.fxp` effect, timecyc/colorcycle redirect, IFP (ANP3) animation
- Generated IMG: DFF only, every entry padded to a 2048-byte sector

## Honest limits
- Replaces existing game models by original name only.
  No add-on ID/IDE/IPL, `.col`, ASI/CLEO, audio, `.fxs`, handling,
  CJ `player.img`, ETC/PVR/ATC textures, or `.rar/.zip` archives.
- The game streaming pool is about 25.6 MB: large or many mods remain risky.
- `ped.ifp` is disabled by default (`allow_anim_ped=0`).

## Usage
1. Put `libVloader.so` (32-bit) / `libVloader64.so` (64-bit)
   in your AML client mods folder.
2. Copy the `vloader/` folder to
   `Android/media/<client-package>/monetloader/vloader/`.
3. Put mods per category, for example `vloader/vehicle/benson.dff` +
   `benson.txd` (or a `vehicle/benson/` folder containing PNG files).
4. Fully restart the game. Check `vloader/status.ini` and the log on failure.

## Advanced config keys
- `effect_fxs=0`: keep `.fxs` loading disabled (safe default; not proven).
- `redirect_delay_sec=15`: legacy fallback for `late_delay_sec` when that key is absent.
- `offline_delay_sec=20`: delay before the offline autotest starts.
- `offline_interval_sec=8`: interval between offline autotest spawns.
- `offline_max=0`: maximum offline autotest models (`0` means no explicit cap).
- `offline_only=`: optional comma-separated model-name filter for the offline autotest.

## Build
See [BUILD.md](BUILD.md). In short: NDK r27c, `ndk-build` at the
repository root produces `libs/armeabi-v7a/libVloader.so` and
`libs/arm64-v8a/libVloader64.so`.

## License
Vloader code: [MIT](LICENSE).
The AML headers (`jni/mod/`) and stb_sprintf keep their respective
upstream licenses; see [THIRD_PARTY_LICENSES.md](THIRD_PARTY_LICENSES.md).
