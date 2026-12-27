#!/usr/bin/env python3
"""Pack the Stardust-UEFI ARM64 firmware (QEMU_EFI.fd) as an Android boot.img (header v2).

Layout = same geometric layout as the phone's current baseline boot.img:
  [page 2048 header v2] [gzip(FD) padded] [ramdisk padded] [dtb padded]
Header fields (addresses, cmdline, os_version, ...) are copied from the baseline;
update kernel_size, the v2 image ID and ramdisk_size (for --minimal).
No AVB footer is appended (the baseline's footer is bound to the old bytes anyway).

usage:
  python3 make_bootimg.py                 -> out/boot-ares-uefi.img      (kernel + baseline ramdisk + dtb)
  python3 make_bootimg.py --minimal       -> out/boot-ares-uefi-min.img  (kernel + dtb, ramdisk_size=0)
"""
import argparse
import gzip
import hashlib
import struct
import sys
from pathlib import Path

PAGE = 2048
HDR_SIZE = 2048

# boot_img_hdr_v2 field offsets (packed)
O_KERNEL_SIZE = 8
O_KERNEL_ADDR = 12
O_RAMDISK_SIZE = 16
O_RAMDISK_ADDR = 20
O_SECOND_SIZE = 24
O_TAGS_ADDR = 32
O_PAGE_SIZE = 36
O_HEADER_VERSION = 40
O_ID = 576
O_RECOVERY_DTBO_SIZE = 1632
O_HEADER_SIZE = 1644
O_DTB_SIZE = 1648
O_DTB_ADDR = 1652


def align(n, p=PAGE):
    return (n + p - 1) // p * p


def image_id(kernel, ramdisk, dtb):
    # mkbootimg v2 counts the empty second and recovery_dtbo sections too.
    # This is an image identifier, NOT an AVB signature.
    digest = hashlib.sha1(usedforsecurity=False)
    for segment in (kernel, ramdisk, b'', b'', dtb):
        digest.update(segment)
        digest.update(struct.pack('<I', len(segment)))
    return digest.digest().ljust(32, b'\0')


def main():
    root = Path(__file__).resolve().parent
    ap = argparse.ArgumentParser()
    ap.add_argument("--baseline", default=str(root / "BootShim/baseline/boot.img"))
    ap.add_argument("--fd", default=str(root / "out/QEMU_EFI.fd"))
    ap.add_argument("--out", default=None)
    ap.add_argument("--minimal", action="store_true",
                    help="drop the Android ramdisk (ramdisk_size=0); kernel+dtb only")
    a = ap.parse_args()

    out_path = Path(a.out) if a.out else root / "out" / (
        "boot-ares-uefi-min.img" if a.minimal else "boot-ares-uefi.img")
    if out_path.exists():
        sys.exit('Output already exists; select a new --out to preserve it')

    base = Path(a.baseline).read_bytes()
    fd = Path(a.fd).read_bytes()
    if len(base) < HDR_SIZE or base[:8] != b"ANDROID!":
        sys.exit("baseline: bad ANDROID! magic")
    if (len(fd) != 0x300000 or fd[56:60] != b'ARMd' or
            struct.unpack_from('<QQ', fd, 8) != (0x80000, len(fd))):
        sys.exit("not the expected 3 MiB ARM64 FD")

    hdr = bytearray(base[:HDR_SIZE])
    u32 = lambda off: struct.unpack_from("<I", hdr, off)[0]
    u64 = lambda off: struct.unpack_from("<Q", hdr, off)[0]

    ks_old, rs_old = u32(O_KERNEL_SIZE), u32(O_RAMDISK_SIZE)
    page, hv = u32(O_PAGE_SIZE), u32(O_HEADER_VERSION)
    dtb_size = u32(O_DTB_SIZE)
    if page != PAGE or hv != 2:
        sys.exit("baseline is not a page-2048 header-v2 boot image (page=%d hv=%d)" % (page, hv))
    if (u32(O_HEADER_SIZE) != 1660 or u32(O_SECOND_SIZE) or u32(O_RECOVERY_DTBO_SIZE)
            or u32(O_KERNEL_ADDR) != 0x40080000 or u64(O_DTB_ADDR) != 0x41f78000):
        sys.exit('unsupported baseline geometry (ares v2 only)')

    k_off = PAGE
    r_off = k_off + align(ks_old)
    d_off = r_off + align(rs_old)
    dtb = base[d_off:d_off + dtb_size]
    if len(dtb) != dtb_size or dtb[:4] != b'\xd0\x0d\xfe\xed':
        sys.exit("invalid or truncated baseline dtb")
    ramdisk = b"" if a.minimal else base[r_off:r_off + rs_old]
    if not a.minimal and len(ramdisk) != rs_old:
        sys.exit("baseline ramdisk out of range")

    kernel = gzip.compress(fd, compresslevel=9, mtime=0)
    assert kernel[:2] == b"\x1f\x8b"

    if image_id(base[k_off:k_off + ks_old], base[r_off:r_off + rs_old], dtb) != hdr[O_ID:O_ID+32]:
        sys.exit('baseline image ID mismatch')
    # Patch only the affected lengths and ID.
    struct.pack_into("<I", hdr, O_KERNEL_SIZE, len(kernel))
    struct.pack_into("<I", hdr, O_RAMDISK_SIZE, len(ramdisk))
    hdr[O_ID:O_ID+32] = image_id(kernel, ramdisk, dtb)

    out = bytearray()
    out += hdr
    out += kernel.ljust(align(len(kernel)), b"\x00")
    out += ramdisk.ljust(align(len(ramdisk)), b"\x00")
    out += dtb.ljust(align(len(dtb)), b"\x00")
    out_path.parent.mkdir(parents=True, exist_ok=True)
    with out_path.open('xb') as stream:
        stream.write(out)

    print("wrote %s (%d bytes = 0x%x)" % (out_path, len(out), len(out)))
    print("  kernel  gzip(FD): %d bytes (FD %d -> ratio %.1f%%) sha256 %s"
          % (len(kernel), len(fd), 100.0 * len(kernel) / len(fd), hashlib.sha256(kernel).hexdigest()[:16]))
    print("  ramdisk : %d bytes" % len(ramdisk))
    print("  dtb     : %d bytes" % len(dtb))
    print("  image sha256: %s" % hashlib.sha256(out).hexdigest())


if __name__ == "__main__":
    main()
