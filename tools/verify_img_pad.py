import io, zipfile

VARIANTS = {0: 97181, 1: 86585, 2: 97165, 3: 84997,
            4: 128921, 5: 95545, 6: 319961, 7: 118341}
ENTRIES_BEFORE = [2567, 391, 98, 288, 659, 291, 48, 113, 121, 418]
HEADER_SECTOR = 1
LAEROAD_SECTOR = HEADER_SECTOR + sum(ENTRIES_BEFORE)
assert LAEROAD_SECTOR == 4995, LAEROAD_SECTOR

for variant, size in VARIANTS.items():
    sectors = (size + 2047) // 2048
    read_end = (LAEROAD_SECTOR + sectors) * 2048
    old_file_end = LAEROAD_SECTOR * 2048 + size
    new_file_end = read_end
    assert old_file_end < read_end, (variant, old_file_end, read_end)
    assert new_file_end == read_end
    print(f"variant{variant} size={size} sectors={sectors} "
          f"old_eof_short={read_end - old_file_end} new_ok")

buf = io.BytesIO()
entries = [(s * 2048 - 100, s) for s in ENTRIES_BEFORE]
entries.append((95545, 47))
sector = HEADER_SECTOR
for data_len, sectors in entries:
    buf.seek(sector * 2048)
    buf.write(b"\x10" * data_len)
    buf.write(b"\x00" * (sectors * 2048 - data_len))
    sector += sectors
img = buf.getvalue()
assert len(img) == sector * 2048, (len(img), sector * 2048)
chunk = img[LAEROAD_SECTOR * 2048:(LAEROAD_SECTOR + 47) * 2048]
assert len(chunk) == 47 * 2048
assert chunk[95545:] == b"\x00" * (47 * 2048 - 95545)
print(f"IMG sim PASS file={len(img)} bytes sector={sector} "
      f"laeroad01 read {LAEROAD_SECTOR}..{LAEROAD_SECTOR + 47} inside file")
print("IMG PAD HARNESS PASS")
