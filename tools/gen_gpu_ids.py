#!/usr/bin/env python3
"""pci.ids -> gpu_ids.h: solo GPUs de Intel, AMD y NVIDIA (los nombres entre [] cuando hay)."""
import re, sys
src = sys.argv[1]
vend = {'8086': 'Intel', '1002': 'AMD', '10de': 'NVIDIA'}
pat = re.compile(r'Graphics|GPU|GeForce|Radeon|Quadro|Iris|UHD|\bArc\b|Tesla|TITAN|RTX|GTX|FirePro|Instinct|'
                 r'Navi|Vega|Polaris|Rembrandt|Phoenix|Raphael|Cezanne|Renoir|Lucienne|Barcelo|Mendocino|'
                 r'Strix|Hawk Point|Van Gogh|Picasso|Raven|Lexa|Ellesmere|Baffin|Tahiti|Hawaii|Fiji|'
                 r'Battlemage|Alchemist|Lunar Lake|Meteor Lake', re.I)
cur = None; out = {}; ver = ''
for l in open(src, encoding='utf-8', errors='replace'):
    if l.startswith('#'):
        if 'Version:' in l: ver = l.split('Version:')[1].strip()
        continue
    if not l.strip(): continue
    if not l.startswith('\t'):
        cur = l[:4] if l[:4] in vend else None; continue
    if cur is None or l.startswith('\t\t'): continue
    did = l[1:5]; name = l[7:].strip()
    if not pat.search(name): continue
    m = re.search(r'\[([^\]]+)\]', name)
    if m: name = m.group(1)
    # "Iris Xe Graphics" ya lo antepone el fabricante en C
    name = name.replace('\\', '').replace('"', "'")
    out.setdefault(cur, []).append((int(did, 16), name))
print('/* generado por tools/gen_gpu_ids.py desde pci.ids %s: solo GPUs Intel/AMD/NVIDIA */' % ver)
print('typedef struct { unsigned short vid, did; const char *name; } GpuId;')
print('static const GpuId gpu_ids[] = {')
for v in ('8086', '1002', '10de'):
    for did, n in sorted(out.get(v, [])):
        print('\t{ 0x%s, 0x%04x, "%s" },' % (v, did, n))
print('};')
