#!/usr/bin/env python3
"""Ares read-only diagnostic summarizer. Python 3.9+, standard library.

    python ares_diag.py --collect         # only with existing authorized ADB + su
    python ares_diag.py expdb.bin pl_lk.bin console-ramoops

No flashing, no mode changes, no BROM protocol and no system memory access.
The default report does not include device identifiers, bootargs or raw logs.
"""
import argparse
import json
from pathlib import Path
import re
import struct
import subprocess
import sys
import zlib

BASE = 0x40080000
RING = 2 * 1024 * 1024
MAX_INPUT = 256 * 1024 * 1024
STAGES = ('unset', 'entry', 'relocating', 'checking-dt', 'dt-copied', 'board',
          'hob', 'log-store', 'wdt', 'pulsing', 'stopped', 'virt')
REASONS = ('none', 'pointer', 'relocation', 'header', 'length', 'structure',
           'compatible', 'memory', 'hob', 'guard', 'wdt-dt', 'wdt-mode', 'timer', 'vector')
LOG = ('untouched', 'no-match', 'layout', 'save-not-requested', 'occupied',
       'descriptor-attempted', 'descriptor-readback')
SCREEN = ('unset', 'dt-rejected', 'ready', 'probe-rejected', 'drawing', 'surface-changed',
          'bad-clock', 'waiting-te', 'te-timeout', 'bad-status', 'triggered',
          'frame-timeout', 'fifo-underrun', 'frame-done',
          'no-power', 'bad-pipe', 'bad-layer', 'dsi-busy', 'mutex-path')
DISPLAY_SECONDS = {b'DSP4': {1: 6, 3: 18, 5: 18, 8: 26, 9: 34, 11: 34, 12: 34, 13: 42},
                   b'DSP5': {1: 10, 14: 20, 15: 30, 16: 40, 5: 40, 8: 50, 9: 60, 11: 60, 12: 60, 13: 70},
                   b'DSP6': {1: 10, 14: 20, 17: 30, 15: 40, 16: 50, 5: 50, 8: 60, 18: 70,
                             9: 80, 11: 80, 12: 80, 13: 90}}
PHASE = ('unknown', 'PL', 'LK', 'kernel', 'Android', 'PL-cold', 'suspend',
         'resume', 'pre-suspend', 'exit-resume')
TYPES = ('unknown', 'PL+LK', 'PL', 'kernel', 'ATF', 'GZ', 'last-kernel')
TOKENS = (b'HWWDT', b'HW_WDT', b'SWWDT', b'SW_WDT', b'WDT_STATUS', b'WDT_STA',
          b'MRDUMP11', b'DDR_RESERVE', b'DDR RESERVE', b'KEDUMP', b'BOOTREASON',
          b'JUMP TO KERNEL', b'BOOTING LINUX', b'REBOOT REASON', b'RAM_CONSOLE')
BOOT_EVENTS = tuple((name, re.compile(pattern, re.I)) for name, pattern in (
    ('lk-boot-header-assert', rb'boot_info\.c\s*:\s*616|g_boot_info\.hdr_loaded'),
    ('boot-decode-error', rb'boot image decapsulate fail|(?:gunzip|decompress(?:ion)?)[^\r\n\x00]{0,72}(?:fail|error)'),
    ('lk-crash-reason', rb'\blk_crash\b'),
    ('lk-load-boot-image', rb'\bload boot image takes\b'),
    ('linux-handoff-message', rb'\b(?:jump(?:ing)? to kernel|booting linux)\b'),
    ('gz-init-message', rb'\[GZINIT\]|\[Kernel-server\][^\r\n\x00]{0,72}start kernel service main'),
    ('watchdog-status-message', rb'\bWDT_(?:STATUS|STA)\b'),
))
SLOT_HINT = re.compile(rb'\bandroidboot\.slot_suffix=(_[ab])\b|\bCurrent boot:\s*Preloader_([ab])\b', re.I)
PART_HINT = re.compile(rb'\bboot_([ab])\b', re.I)


def trace_at(data, pos):
    if data.startswith(b'AARESP00', pos):
        if len(data) - pos < 56 or data[pos+48:pos+56] != b'IPHOBOK!':
            return None
        el, dt, size, count, hob = struct.unpack_from('<5Q', data, pos+8)
        if (el not in (1,2) or not dt or dt % 8 or not 40 <= size <= 0x5ffc0
                or count > size//16 or hob != BASE + 0x61000):
            return None
        return dict(version='P0', el=el, fdt=hex(dt), total=size, reserved_reg16=count,
                    legacy_hob_marker=True)
    if len(data) - pos < 256 or not data.startswith(b'ARESDBG1', pos):
        return None
    w = struct.unpack_from('<32Q', data, pos)
    screen = None
    timing = False
    if len(data) - pos >= 0x218:
        armed, tag, step, status, fb = struct.unpack_from('<Q4s3I', data, pos+0x200)
        if (tag in (b'DSP3', b'DSP4', b'DSP5', b'DSP6') and w[5] >= 5 and armed <= 2 and
                0 < step < {b'DSP5': 17, b'DSP6': 19}.get(tag, 14) and
                (fb == 0 or (0x77620000 <= fb < 0x79e00000 and not fb % 4))):
            screen = dict(state=SCREEN[step], intsta=hex(status), framebuffer=hex(fb) if fb else None)
            timing = tag in DISPLAY_SECONDS
            if tag in (b'DSP5', b'DSP6') and len(data) - pos >= 0x224:
                screen['lk'] = dict(zip(('mutex_mod', 'vact_nl', 'size_con'),
                                        map(hex, struct.unpack_from('<3I', data, pos+0x218))))
    if (w[1:3] != (256, BASE) or w[4] not in (1,2) or not 1 <= w[5] <= 10 or
            w[6] >= len(REASONS) or w[8] > 0x5ffc0 or w[8] > w[7] or w[9] > w[8]//16 or
            w[10] not in (0, BASE+0x61000) or w[11] not in (0, 0x214b4f424f484950) or
            w[12] > 15 or w[13] >= len(LOG) or w[14] > 0xffffffff or w[16] > (max(DISPLAY_SECONDS[tag].values()) + 1 if timing else 13) or
            w[21] > 15 or w[28] not in (0, 0x2150415254535241) or any(w[29:])):
        return None
    hob = w[11] != 0
    seconds = DISPLAY_SECONDS[tag].get(step, 0) if timing else 12
    # The shell build stops at four reloads and lets DXE continue. The shortest
    # DSP6 outcome is 10 s, so this cannot be a finished retry-build record.
    shell = timing and tag == b'DSP6' and w[5] == 10 and w[16] == 4 and seconds >= 10
    if shell:
        seconds = 3
    deadline = seconds * w[15] if seconds else 1
    if ((hob and (not w[10] or w[5] < 6)) or (w[5] >= 7 and not hob) or
            (w[16] and w[5] < 9) or (w[5] == 10 and (w[6] or w[16] != seconds + 1 or
             not 1000000 <= w[15] <= 1000000000 or not deadline <= w[17] <= deadline + w[15]//2))):
        return None
    item = dict(version='P0.1', el=w[4], fdt=hex(w[3]), total=w[7], copied=w[8],
                reserved_reg16=w[9], stage=STAGES[w[5]], reason=REASONS[w[6]],
                hob_checked=hob, dump_dt_flags=w[12], log=LOG[w[13]],
                wdt_mode=hex(w[14]) if w[5] >= 8 else None, counter_hz=w[15],
                kicks=w[16], elapsed_ticks=w[17])
    if w[28]:
        item['trap'] = dict(vector=w[21], esr=hex(w[22]), ec=hex((w[22] >> 26) & 63),
                            elr=hex(w[23]), far=hex(w[24]), spsr=hex(w[25]),
                            handler_sp=hex(w[26]), lr=hex(w[27]))
    if screen is not None:
        item['version'] = {b'DSP4': 'P0.4-timing', b'DSP5': 'P0.5-relaxed', b'DSP6': 'P0.6-retry'}[tag] if timing else 'P0.3'
        item['display'] = screen
        if shell:
            item['version'] = 'P1-shell'
        elif timing and w[5] == 10 and not w[28]:
            item['display']['timing_seconds'] = seconds if seconds else None
    return item


def log_header(data):
    """Recognize a MediaTek kernel log-store tail, not a full MRDUMP decoder."""
    if len(data) < RING:
        return None
    for block in (512, 4096, 1024, 2048, 8192, 16384, 32768, 65536):
        pos = len(data) - block
        h = struct.unpack_from('<13I', data, pos)
        if h[0] != 0x785690ef or h[1] >= RING or h[3] >= 16:
            continue
        def phase(n):
            return PHASE[n] if n < len(PHASE) else 'other'
        entries = []
        for slot in range(16):
            kind, start, end = struct.unpack_from('<3I', data, pos+52+12*slot)
            if 1 <= kind < len(TYPES) and start < RING and end <= RING and start != end:
                entries.append(dict(slot=slot, type=TYPES[kind], start=start, end=end))
        return dict(candidate=True, block=block, cursor=h[1], next_slot=h[3],
                    phase=phase(h[6] & 15), previous_phase=phase(h[6] >> 4 & 15), entries=entries)
    return None


def mrdump_at(data, pos):
    """Read metadata only for the 4.14 AArch64 layout; no message/register contents."""
    if pos + 384 > len(data) or data[pos:pos+8] != b'MRDUMP11':
        return None
    cpu_count, = struct.unpack_from('<I', data, pos+8)
    checksum, cookie = struct.unpack_from('<II', data, pos+232)
    # Kernel crc32(0, ...) has neither the initial nor the final complement.
    calculated = zlib.crc32(data[pos+8:pos+232], 0xffffffff) ^ 0xffffffff
    if not 1 <= cpu_count <= 12 or checksum != calculated:
        return None
    mode, = struct.unpack_from('<I', data, pos+248)
    fault_cpu, = struct.unpack_from('<I', data, pos+380)
    return dict(layout='4.14-arm64', machdesc_crc_valid=True, cpus=cpu_count,
                enabled_cookie=cookie == 0x590d2ba3, reboot_mode=mode,
                cpu_field=fault_cpu if fault_cpu < cpu_count else None)


def chunks(data, output_limit=16 * 1024 * 1024):
    yield 'raw', data
    # Examine bounded, CRC-checked gzip members. No extraction to disk.
    remaining = output_limit
    work = 32 * 1024 * 1024
    for idx, match in enumerate(re.finditer(b'\x1f\x8b\x08', data)):
        if idx >= 64 or remaining < 256 or work <= 0:
            break
        start = match.start()
        buf = data[start:start+min(work, 4 * 1024 * 1024)]
        work -= len(buf)
        unpack = zlib.decompressobj(31)
        try:
            raw = unpack.decompress(buf, remaining)
        except zlib.error:
            continue
        remaining -= len(raw)
        if unpack.eof:
            yield f'gzip@{start:#x}', raw


def boot_timeline(data):
    """Bound each search to a checked recent index entry, never infer boot identity."""
    if len(data) != RING:
        return dict(status='not-an-exact-expdb-tail', newest_first=[])
    header = log_header(data)
    if not header:
        return dict(status='no-index', newest_first=[])
    limit = RING - header['block']
    out = dict(status='cursor-outside-data', newest_first=[], cursor=header['cursor'],
               next_slot=header['next_slot'], block=header['block'])
    if header['cursor'] > limit:
        return out
    by_slot = {e['slot']: e for e in header['entries']}
    cursor, covered, count = header['cursor'] % limit, 0, 0
    out['status'] = 'no-contiguous-index-suffix'
    for n in range(16):
        e = by_slot.get((header['next_slot'] - 1 - n) % 16)
        if not e:
            break
        start, end = e['start'], e['end']
        size = (end - start) % limit
        if start >= limit or end > limit or end % limit != cursor or not size or size > limit-covered:
            break
        covered += size
        cursor = start
        fragment = (data[start:end] if start < end else data[start:limit] + data[:end])
        row = dict(e, events=[], slot_markers=[], boot_partition_mentions=[], firmware_records=[])
        for source, raw in chunks(fragment, 2 * 1024 * 1024):
            for name, pattern in BOOT_EVENTS:
                hit = pattern.search(raw)
                if hit:
                    row['events'].append(dict(name=name, source=source, offset=hex(hit.start())))
            for field, pattern in (('slot_markers', SLOT_HINT), ('boot_partition_mentions', PART_HINT)):
                for match in pattern.finditer(raw):
                    value = next(v for v in match.groups() if v).decode('ascii').lower()[-1]
                    item = ('_' if field == 'slot_markers' else 'boot_') + value
                    if item not in row[field]:
                        row[field].append(item)
            for match in re.finditer(b'ARESDBG1|AARESP00', raw):
                if count >= 32:
                    break
                record = trace_at(raw, match.start())
                if record:
                    row['firmware_records'].append(dict(source=source, offset=hex(match.start()), **record))
                    count += 1
        out['newest_first'].append(row)
    if out['newest_first']:
        out['status'] = 'contiguous-index-suffix-not-boot-attribution'
    return out


def summarize(data):
    if len(data) > MAX_INPUT:
        raise ValueError('Input exceeds diagnostic limit (256 MiB)')
    result = {'bytes': len(data), 'records': []}
    header = log_header(data)
    if header:
        result['log_store_tail'] = header
    keywords = {}
    for source, raw in chunks(data):
        for index, match in enumerate(re.finditer(b'MRDUMP11', raw)):
            if index == 64:
                break
            candidate = mrdump_at(raw, match.start())
            if candidate:
                result.setdefault('mrdump_candidates', []).append(
                    dict(source=source, offset=hex(match.start()), **candidate))
        for match in re.finditer(b'ARESDBG1|AARESP00', raw):
            if len(result['records']) >= 32:
                result['additional_candidates'] = True
                break
            rec = trace_at(raw, match.start())
            if rec:
                result['records'].append(dict(source=source, offset=hex(match.start()), **rec))
        # Offsets are clues only. A string may belong to another boot or a code image.
        for start in range(0, len(raw), 1048576):
            part = raw[start:start+1048576+48].upper()
            for key in TOKENS:
                for token in (key, key.decode('ascii').encode('utf-16le')):
                    hit = part.find(token)
                    if hit >= 0:
                        keywords.setdefault(key.decode('ascii'), f'{source}+{start+hit:#x}')
    result['keyword_hints_only'] = keywords
    return result


def adb(*args):
    p = subprocess.run(['adb', *args], capture_output=True, timeout=40)
    if p.returncode:
        raise RuntimeError('ADB failed. Check the existing authorized connection.')
    return p.stdout


def collect(timeline=False):
    """Only on explicit --collect. Never echo the serial, su output or original logs."""
    devices = [s.split() for s in adb('devices').splitlines()[1:] if s.strip()]
    if len(devices) != 1 or len(devices[0]) < 2 or devices[0][1] != b'device':
        raise RuntimeError('Exactly one authorized ares must be connected.')
    serial = devices[0][0].decode('ascii')
    if not re.fullmatch(r'[a-zA-Z0-9._:-]+', serial):
        raise RuntimeError('Unexpected device identifier.')

    def get(prop):
        return adb('-s', serial, 'exec-out', 'getprop', prop).strip()

    def read(command):
        return adb('-s', serial, 'exec-out', "su -c '" + command + "'")

    if get('ro.product.device') != b'ares':
        raise RuntimeError('Device is not ares. No diagnostic reads attempted.')
    if read('id -u').strip() != b'0':
        raise RuntimeError('Existing authorized su access required; stopping.')
    slot = get('ro.boot.slot_suffix')
    slot = slot.decode('ascii') if slot in (b'_a', b'_b') else 'unknown'
    report = {'android_slot_now': slot}
    # Only the fixed log_store tail, not the rest of the expdb partition.
    length = read('blockdev --getsize64 /dev/block/by-name/expdb 2>/dev/null').strip()
    if length.isdigit() and len(length) <= 12 and RING <= int(length) <= 2**32 and int(length) % 4096 == 0:
        skip = (int(length) - RING) // 4096
        data = read(f'dd if=/dev/block/by-name/expdb bs=4096 skip={skip} count=512 2>/dev/null')
        if timeline:
            report['expdb_timeline'] = boot_timeline(data)
        else:
            report['expdb_tail'] = summarize(data) if len(data) == RING else 'incomplete-read'
    else:
        report['expdb_timeline' if timeline else 'expdb_tail'] = 'size-unknown-or-unavailable'
    if timeline:
        return report  # avoid mixing current PL/LK or separate pstore reads with this ring
    for path in ('/proc/pl_lk', '/sys/fs/pstore/console-ramoops',
                 '/sys/fs/pstore/console-ramoops-0', '/sys/fs/pstore/dmesg-ramoops-0'):
        data = read(f'dd if={path} bs=4096 count=256 2>/dev/null')
        report[path] = summarize(data) if data else 'empty-or-unavailable'
    return report


def main():
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument('--collect', action='store_true', help='read existing authorized ares ADB/su logs')
    ap.add_argument('--timeline', action='store_true', help='inspect only checked expdb index entries')
    ap.add_argument('logs', nargs='*', type=Path, help='local diagnostic file(s) only')
    args = ap.parse_args()
    if args.collect == bool(args.logs):
        ap.error('use either --collect OR local log files')
    try:
        if args.collect:
            report = collect(timeline=args.timeline)
        else:
            report = []
            for path in args.logs:
                if not path.is_file() or path.stat().st_size > MAX_INPUT:
                    raise ValueError('Use a local diagnostic file no larger than 256 MiB.')
                if args.timeline and path.stat().st_size != RING:
                    raise ValueError('--timeline expects the exact 2 MiB expdb tail.')
                report.append((boot_timeline if args.timeline else summarize)(path.read_bytes()))
        print(json.dumps(report, indent=2, ensure_ascii=True))
    except (OSError, RuntimeError, ValueError, subprocess.TimeoutExpired) as exc:
        if isinstance(exc, subprocess.TimeoutExpired):
            sys.exit('ADB read timed out; no further actions.')
        sys.exit(str(exc))


if __name__ == '__main__':
    main()
