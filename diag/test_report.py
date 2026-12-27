"""No USB: check both parser and read command selection with a fake transport."""
import gzip
import json
import struct
import unittest
from unittest.mock import patch

import ares_diag as diag


def sample():
    w = [0] * 32
    w[1:18] = [256, 0x40080000, 0x47c80000, 2, 10, 0, 299096, 299096, 31, 0x400e1000,
               0x214b4f424f484950, 15, 6, 1, 13000000, 13, 156000000]
    return b'ARESDBG1' + struct.pack('<31Q', *w[1:])


def ring(entries, *, cursor, next_slot):
    data = bytearray(diag.RING)
    body = diag.RING - 4096
    struct.pack_into('<13I', data, body, 0x785690ef, cursor, 0, next_slot, *([0]*9))
    for slot, kind, start, text in entries:
        end = start + len(text)
        first = min(len(text), body - start)
        data[start:start+first] = text[:first]
        if first != len(text):
            end -= body
            data[:end] = text[first:]
        struct.pack_into('<3I', data, body+52+slot*12, kind, start, end)
    return data


class Offline(unittest.TestCase):
    def test_log_store(self):
        data = bytearray(diag.RING)
        data[345:601] = sample()
        struct.pack_into('<13I', data, len(data)-4096, 0x785690ef, 777, 0, 2, 0, 0, 0x24, *([0]*6))
        struct.pack_into('<3I', data, len(data)-4096+52, 3, 340, 605)
        report = diag.summarize(bytes(data))
        self.assertEqual(len(report['records']), 1)
        self.assertEqual(report['records'][0]['kicks'], 13)
        self.assertEqual(report['log_store_tail']['previous_phase'], 'LK')
        self.assertEqual(report['log_store_tail']['entries'][0]['type'], 'kernel')

    def test_no_magic_only(self):
        for data in [b'ARESDBG1', b'PIHOBOK!', b'ARESDBG1' + bytes(4096), sample()[:255],
                     b'AARESP00' + bytes(40) + b'IPHOBOK!', sample()[:128] + bytes(128),
                     b'\x1f\x8b\x08bad gzip']:
            self.assertFalse(diag.summarize(data)['records'])

    def test_mrdump_fields(self):
        data = bytearray(384)
        data[:8] = b'MRDUMP11'
        struct.pack_into('<I', data, 8, 8)
        crc = 0
        for val in data[8:232]:
            crc ^= val
            for _ in range(8):
                crc = (crc >> 1) ^ (0xedb88320 if crc & 1 else 0)
        struct.pack_into('<II', data, 232, crc, 0x590d2ba3)
        data[252:264] = b'PRIVATE_DATA'
        report = diag.summarize(bytes(data))
        self.assertTrue(report['mrdump_candidates'][0]['enabled_cookie'])
        self.assertNotIn('PRIVATE_DATA', json.dumps(report))
        data[231] ^= 1
        self.assertNotIn('mrdump_candidates', diag.summarize(bytes(data)))

    def test_legacy(self):
        record = b'AARESP00'+struct.pack('<5Q', 1, 0x47c80000, 299096, 31, 0x400e1000)+b'IPHOBOK!'
        self.assertTrue(diag.summarize(record)['records'][0]['legacy_hob_marker'])

    def test_trap(self):
        rec = bytearray(sample())
        struct.pack_into('<3Q', rec, 0xa8, 4, 0xf20000a3, 0x401090dc)
        rec[0xe0:0xe8] = b'ARSTRAP!'
        self.assertEqual(diag.trace_at(bytes(rec), 0)['trap']['ec'], '0x3c')

    def test_display_timing_checks_tag_and_duration(self):
        rec = bytearray(sample().ljust(0x218, b'\0'))
        struct.pack_into('<Q4s3I', rec, 0x200, 1, b'DSP4', 13, 16, 0x78a0c000)
        struct.pack_into('<2Q', rec, 0x80, 43, 42*13000000)
        self.assertEqual(diag.trace_at(rec, 0)['display']['timing_seconds'], 42)
        struct.pack_into('<I', rec, 0x20c, 8)
        self.assertIsNone(diag.trace_at(rec, 0))
        struct.pack_into('<2Q', rec, 0x80, 27, 26*13000000 + 6500001)
        self.assertIsNone(diag.trace_at(rec, 0))
        struct.pack_into('<2Q', rec, 0x80, 27, 26*13000000)
        rec[0x208:0x20c] = b'DSP3'
        self.assertIsNone(diag.trace_at(rec, 0))

    def test_compressed_and_private(self):
        raw = b'PRIVATE_DATA ' + 'hw_wdt'.encode('utf-16le') + gzip.compress(b'PRIVATE_DATA' + sample())
        report = diag.summarize(raw)
        self.assertIn('HW_WDT', report['keyword_hints_only'])
        self.assertEqual(report['records'][0]['stage'], 'stopped')
        self.assertNotIn('PRIVATE_DATA', json.dumps(report))

    def test_reject_wrong_target(self):
        for replies in ([b'List of devices attached\n'],
                        [b'List of devices attached\nID\tdevice\nZZ\tdevice\n'],
                        [b'List of devices attached\nID\tdevice\n', b'agate'],
                        [b'List of devices attached\nID\tdevice\n', b'ares', b'2000']):
            with patch.object(diag, 'adb', side_effect=replies) as adb:
                with self.assertRaises(RuntimeError):
                    diag.collect()
                self.assertEqual(adb.call_count, len(replies))

    def test_read_only_and_limited(self):
        replies = [b'List of devices attached\nPRIVATEID\tdevice\n', b'ares', b'0', b'_a',
                   b'16777216', sample().ljust(diag.RING, b'\0'), b'pl_lk', b'', b'', b'']
        with patch.object(diag, 'adb', side_effect=replies) as adb:
            out = diag.collect()
            commands = [call.args for call in adb.call_args_list]
        self.assertNotIn('PRIVATEID', json.dumps(out))
        self.assertTrue(out['expdb_tail']['records'][0]['hob_checked'])
        self.assertIn('skip=3584 count=512', commands[5][-1])
        self.assertTrue(all(c[:3] == ('-s', 'PRIVATEID', 'exec-out') for c in commands[1:]))
        self.assertNotIn(' of=', str(commands))
        self.assertNotIn('reboot', str(commands))

    def test_timeline_wrap_keep_events_separate(self):
        body = diag.RING - 4096
        old = b'PRIVATE WDT_STATUS\n[AB] Current boot: Preloader_b\n'
        new = b'Booting Linux\nandroidboot.slot_suffix=_a\nboot_a\n'
        data = ring([(15, 1, body-7, old), (0, 1, len(old)-7, new),
                     (14, 1, 2000, b'boot_info.c:616 orphan')],
                    cursor=len(old)+len(new)-7, next_slot=1)
        out = diag.boot_timeline(bytes(data))
        self.assertEqual(out['status'], 'contiguous-index-suffix-not-boot-attribution')
        first, second = out['newest_first']
        self.assertEqual((first['slot'], second['slot']), (0,15))
        self.assertEqual((first['slot_markers'], second['slot_markers']), (['_a'], ['_b']))
        self.assertEqual(first['boot_partition_mentions'], ['boot_a'])
        self.assertEqual([e['name'] for e in first['events']], ['linux-handoff-message'])
        self.assertEqual([e['name'] for e in second['events']], ['watchdog-status-message'])
        self.assertNotIn('PRIVATE', json.dumps(out))
        self.assertNotIn('orphan', json.dumps(out))

    def test_timeline_never_stitches_keywords_between_entries(self):
        old, new = b'prefix BOOTING ', b'LINUX\n'
        data = ring([(2,1,50,old), (3, 1, 50+len(old),new)], cursor=50+len(old)+len(new), next_slot=4)
        out = diag.boot_timeline(bytes(data))
        self.assertEqual([row['events'] for row in out['newest_first']], [[], []])

    def test_timeline_gzip_p03_and_loop_bound(self):
        ext = struct.pack('<Q4s3I', 2, b'DSP3', 8, 0x12, 0x78a0c000)
        payload = gzip.compress(sample().ljust(512, b'\0') + ext + b'\n[LK] ASSERT boot_info.c:616\n')
        data = ring([(2,1,1,payload)], cursor=1+len(payload), next_slot=3)
        out = diag.boot_timeline(bytes(data))
        row, = out['newest_first']
        self.assertEqual(row['firmware_records'][0]['display']['state'], 'te-timeout')
        self.assertEqual(row['events'][0]['name'], 'lk-boot-header-assert')
        struct.pack_into('<I', data, diag.RING-4096+4, diag.RING-4096+4)
        self.assertEqual(diag.boot_timeline(bytes(data))['status'], 'cursor-outside-data')
        self.assertEqual(diag.boot_timeline(bytes(data[:200]))['status'], 'not-an-exact-expdb-tail')

    def test_collect_timeline_requests_only_indexed_tail(self):
        replies = [b'List of devices attached\nPRIVATEID\tdevice\n', b'ares', b'0', b'_a',
                   b'16777216', bytes(diag.RING)]
        with patch.object(diag, 'adb', side_effect=replies) as adb:
            out = diag.collect(timeline=True)
            self.assertEqual(adb.call_count, 6)
            self.assertIn('skip=3584 count=512', adb.call_args.args[-1])
            self.assertNotIn(' of=', str(adb.call_args_list))
        self.assertEqual(out['expdb_timeline']['status'], 'no-index')
        self.assertNotIn('PRIVATEID', json.dumps(out))


if __name__ == '__main__':
    unittest.main()
