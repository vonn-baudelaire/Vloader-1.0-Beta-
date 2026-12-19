# Build

Prasyarat: Android NDK r27c (versi yang dipakai untuk rilis beta),
C++17, target `android-21`, ABI `armeabi-v7a` + `arm64-v8a`.

```sh
# dari root repo
$NDK/ndk-build -B
# hasil: libs/armeabi-v7a/libVloader.so, libs/arm64-v8a/libVloader64.so
```

Host test (tanpa device, ASan/UBSan):

```sh
for t in tools/test_*.cpp; do
  g++ -std=c++17 -O1 -fsanitize=address,undefined -I jni "$t" -o /tmp/t && /tmp/t
done
python3 tools/verify_img_pad.py   # harness padding IMG (sintetis)
```

Catatan: engine tidak me-link OpenGL/EGL (tanpa UI), hanya
`-llog -lz`. Jangan panggil metode IAML lebih baru dari AML 1.2.1
tanpa cek versi — client lama masih beredar.
