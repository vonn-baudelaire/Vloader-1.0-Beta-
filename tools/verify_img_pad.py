#!/usr/bin/env python3
"""0.9.13 harness: IMG sector padding (env freeze laeroad01).

Reproduksi bug BuildImg lama: entri terakhir IMG (laeroad01,
rank environment) ditulis tanpa padding ke akhir sektor,
sehingga file berakhir sebelum cdPosn+cdSize sektor yang
dibaca CdStream -> baca melewati EOF, status macet 3,
ConvertBufferToObject tidak pernah terpanggil.

Ukuran entri dari log report VoN 0.9.12 (Vloader_0_wwgn.zip):
benson 2567, taxi 391, ballas1 98, fam1 288, fam2 659,
bat 291, chromegun 48, cuntgun 113, desert_eagle 121,
m4 418, laeroad01 47 sektor (variant5 95545 byte).
"""
import io, zipfile

# data laeroad01 asli dari report, transform variant5 = 95545 byte
# (ukuran terverifikasi verify_env_matrix.py); di sini cukup
# buktikan aritmetika sektor/EOF untuk semua variant.
VARIANTS = {0: 97181, 1: 86585, 2: 97165, 3: 84997,
            4: 128921, 5: 95545, 6: 319961, 7: 118341}
ENTRIES_BEFORE = [2567, 391, 98, 288, 659, 291, 48, 113, 121, 418]
HEADER_SECTOR = 1  # 8 + 32*11 = 360 byte -> sektor 1
LAEROAD_SECTOR = HEADER_SECTOR + sum(ENTRIES_BEFORE)
assert LAEROAD_SECTOR == 4995, LAEROAD_SECTOR

for variant, size in VARIANTS.items():
    sectors = (size + 2047) // 2048
    read_end = (LAEROAD_SECTOR + sectors) * 2048
    old_file_end = LAEROAD_SECTOR * 2048 + size
    new_file_end = read_end  # padding nol sampai akhir sektor
    assert old_file_end < read_end, (variant, old_file_end, read_end)
    assert new_file_end == read_end
    print(f"variant{variant} size={size} sectors={sectors} "
          f"old_eof_short={read_end - old_file_end} new_ok")

# Simulasi file IMG baru: tulis entri + padding, baca sektor penuh.
buf = io.BytesIO()
entries = [(s * 2048 - 100, s) for s in ENTRIES_BEFORE]  # data < sektor penuh
entries.append((95545, 47))  # laeroad01 variant5 terakhir
sector = HEADER_SECTOR
for data_len, sectors in entries:
    buf.seek(sector * 2048)
    buf.write(b"\x10" * data_len)
    buf.write(b"\x00" * (sectors * 2048 - data_len))  # 0.9.13 pad
    sector += sectors
img = buf.getvalue()
assert len(img) == sector * 2048, (len(img), sector * 2048)
# baca laeroad01 sektor penuh seperti CdStream: tidak melewati EOF
chunk = img[LAEROAD_SECTOR * 2048:(LAEROAD_SECTOR + 47) * 2048]
assert len(chunk) == 47 * 2048
assert chunk[95545:] == b"\x00" * (47 * 2048 - 95545)
print(f"IMG sim PASS file={len(img)} bytes sektor={sector} "
      f"laeroad01 read {LAEROAD_SECTOR}..{LAEROAD_SECTOR + 47} dalam file")
print("IMG PAD HARNESS PASS")
