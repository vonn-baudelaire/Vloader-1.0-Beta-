# Build

Requirements: Android NDK r27c (the version used for the beta release),
C++17, target `android-21`, ABIs `armeabi-v7a` and `arm64-v8a`.

```sh
$NDK/ndk-build -B
```

Output: `libs/armeabi-v7a/libVloader.so` and
`libs/arm64-v8a/libVloader64.so`.

Host tests (no device, ASan/UBSan):

```sh
for t in tools/test_*.cpp; do
  g++ -std=c++17 -O1 -fsanitize=address,undefined -I jni "$t" -o /tmp/t && /tmp/t
done
python3 tools/verify_img_pad.py
```

Note: the engine does not link OpenGL/EGL (no UI), only `-llog -lz`.
Do not call IAML methods newer than AML 1.2.1 without a version check;
older clients are still in circulation.
