#!/usr/bin/env python3
"""Bind mshidkmdf to the VHF child in an offline WinPE SYSTEM hive (needs python3-hivex).

WinPE ships hidvhf.inf without mshidkmdf.inf, so the vhfdevice.NT configuration has
no Service value and the virtual touch screen never starts. Edit a copy of the hive.
SPDX-License-Identifier: BSD-2-Clause-Patent
"""
import struct, sys
import hivex

if len(sys.argv) != 2:
    sys.exit('usage: fix_vhf_hive.py <copy of Windows/System32/config/SYSTEM>')
path = sys.argv[1]
head = open(path, 'rb').read(12)
a, b = struct.unpack_from('<II', head, 4)
if head[:4] != b'regf' or a != b:
    sys.exit('not a clean registry hive')

def configs(h):
    n = h.root()
    for k in ('DriverDatabase', 'DriverPackages'):
        n = h.node_get_child(n, k)
        if not n:
            sys.exit('missing ' + k)
    found = []
    for p in h.node_children(n):
        if h.node_name(p).lower().startswith('hidvhf.inf_arm64_'):
            c = h.node_get_child(p, 'Configurations')
            c = c and h.node_get_child(c, 'vhfdevice.NT')
            if c:
                found.append(c)
    return found

h = hivex.Hivex(path, write=True)
nodes = configs(h)
if len(nodes) != 1:
    sys.exit(f'expected one hidvhf.inf package, found {len(nodes)}')
h.node_set_value(nodes[0], {'key': 'Service', 't': 1, 'value': 'mshidkmdf\0'.encode('utf-16le')})
h.commit(None)
h = hivex.Hivex(path)
assert h.value_string(h.node_get_value(configs(h)[0], 'Service')) == 'mshidkmdf'
print('Service=mshidkmdf written and verified')
