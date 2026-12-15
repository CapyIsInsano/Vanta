#!/usr/bin/env python3
"""pci.ids -> ui/gpu_ids.h

Tabla de GPUs ordenada por fabricante (Intel, AMD/ATI, NVIDIA, 3dfx, otras) y,
dentro de cada uno, por familia de la más antigua a la más nueva. El orden es
para que el archivo se lea bien: en C se busca por (vid, did).

Uso: tools/gen_gpu_ids.py /usr/share/hwdata/pci.ids > ui/gpu_ids.h
"""
import re
import sys

# lo que no es GPU aunque el nombre lo parezca (puentes, audio HDMI, Thunderbolt…)
NOT_GPU = re.compile(
    r'Host Bridge|DRAM|eSPI|\bLPC\b|SMBus|\bUFS\b|Audio|WiFi|CNVi|\bUSB\b|Graphics Port|Ridge|Thunderbolt|'
    r'Ethernet|SATA|NVMe|Serial|\bI2C\b|\bSPI\b|\bGNA\b|\bNPU\b|\bIPU\b|Sensor|Thermal|Root Port|'
    r'PCIe? (Bridge|Switch)|xHCI|UART|GPIO|Sound|Modem|\bIDE\b|AC\'?97|Firewire|1394|Capture|Tuner|TV Card|'
    r'Bridge\b|Memory Controller Hub$|Ethernet|Network|Mouse|Keyboard|Balloon|Console|Storage|SCSI|Block|RNG|'
    r'Socket|Input|Crypto|Filesystem|Watchdog|Debug|Telemetry|Management|Hub$|\bMEI\b|Secure Digital|KT Controller|'
    r'Conferencing|[Ee]ncoder|[Dd]ecoder|[Ss]witch|Dummy Function', re.I)

GPU_WORDS = re.compile(
    r'Graphics|GPU|GeForce|Radeon|Quadro|Iris|\bUHD\b|\bArc\b|Tesla|TITAN|RTX|GTX|FirePro|FireGL|FireMV|Instinct|'
    r'Riva|TNT|Rage|Mach ?\d|All-in-Wonder|Navi|Vega|Polaris|Rembrandt|Phoenix|Raphael|Cezanne|Renoir|Lucienne|'
    r'Barcelo|Mendocino|Strix|Hawk Point|Van Gogh|Picasso|Raven|Lexa|Ellesmere|Baffin|Tahiti|Hawaii|Fiji|'
    r'Battlemage|Alchemist|NVS|GRID|VGA|SVGA|Video|Display|Voodoo|Banshee|Velocity|Chrome|Savage|ViRGE|Trio|'
    r'Millennium|Mystique|Parhelia|Permedia|Wildcat|Volari|QXL|virtio.*GPU|Laguna|GD ?5\d\d\d|Cyber|Blade|'
    r'Imagine|Verite|Lynx|MagicGraph|\bAST\d|Glint|Poulsbo|Moorestown|GMA|MTT|\bG200|\bG400|\bG450|\bG550|'
    r'Revolution|Ticket to Ride|Mirage|Xabre|\b3D\b|Bochs|Hyper-V video', re.I)

# ---------------------------------------------------------------- Intel
# por device id; orden = cronológico
INTEL = [
    ('i740 / i752 (1998-1999)', lambda d: d >> 8 in (0x78, 0x12)),
    ('i810 / i815 (1999-2000)', lambda d: d >> 8 in (0x71, 0x11)),
    ('Timna (2000)', lambda d: d >> 8 == 0x1a),
    ('i830 / i852 / i855 (2001-2003)', lambda d: d >> 8 == 0x35),
    ('Extreme Graphics: 845G / 865G (2002-2003)', lambda d: d in (0x2562, 0x2572)),
    ('GMA 900 / 950: 915 / 945 (2004-2005)', lambda d: d >> 8 in (0x25, 0x27)),
    ('GMA 3000 / X3100: 946 / 965 / G33 / G35 (2006-2007)', lambda d: d >> 8 == 0x29 or 0x2a00 <= d < 0x2a40),
    ('GMA 4500: 4 Series (2008)', lambda d: d >> 8 == 0x2e or 0x2a40 <= d < 0x2b00),
    ('Atom con PowerVR / GMA 3150 (2008-2012)',
     lambda d: (d >> 8 in (0x81, 0x41, 0x08, 0x0b, 0xa0, 0x50)) and not 0x0bd0 <= d < 0x0c00),
    ('Ironlake HD Graphics (2010)', lambda d: d >> 8 == 0x00),
    ('Gen6 Sandy Bridge (2011)', lambda d: 0x0100 <= d < 0x0130),
    ('Gen7 Ivy Bridge (2012)', lambda d: 0x0150 <= d < 0x0180),
    ('Gen7 Bay Trail (2013)', lambda d: d >> 8 == 0x0f),
    ('Gen7.5 Haswell (2013)', lambda d: d >> 8 in (0x04, 0x0a, 0x0c, 0x0d)),
    ('Gen8 Broadwell (2014)', lambda d: d >> 8 == 0x16),
    ('Gen8 Cherry Trail / Braswell (2015)', lambda d: d >> 8 == 0x22),
    ('Gen9 Skylake (2015)', lambda d: d >> 8 == 0x19),
    ('Gen9 Apollo Lake (2016)', lambda d: d >> 8 == 0x5a),
    ('Gen9.5 Kaby Lake / Amber Lake (2016-2018)', lambda d: d >> 8 in (0x59, 0x87)),
    ('Gen9.5 Gemini Lake (2017)', lambda d: d >> 8 == 0x31),
    ('Gen9.5 Coffee Lake / Whiskey Lake (2017-2018)', lambda d: d >> 8 == 0x3e),
    ('Gen9.5 Comet Lake (2019)', lambda d: d >> 8 == 0x9b),
    ('Gen11 Ice Lake (2019)', lambda d: d >> 8 == 0x8a),
    ('Gen11 Lakefield / Elkhart Lake / Jasper Lake (2020-2021)', lambda d: d >> 8 in (0x45, 0x4e, 0x98)),
    ('Xe-LP Tiger Lake (2020)', lambda d: d >> 8 == 0x9a),
    ('Xe-LP DG1 / Iris Xe MAX (2021)', lambda d: d >> 8 == 0x49),
    ('Xe-LP Rocket Lake (2021)', lambda d: d >> 8 == 0x4c),
    ('Xe-LP Alder Lake (2021-2022)', lambda d: d >> 8 == 0x46),
    ('Xe-LP Raptor Lake (2022-2023)', lambda d: d >> 8 in (0xa7, 0xa6)),
    ('Xe-HPG Arc Alchemist (2022)', lambda d: d >> 8 in (0x56, 0x4f)),
    ('Xe-HPC Data Center GPU Max (2023)', lambda d: 0x0bd0 <= d < 0x0c00),
    ('Xe-LPG Meteor Lake / Arrow Lake (2023-2024)', lambda d: d >> 8 == 0x7d),
    ('Xe2 Lunar Lake (2024)', lambda d: d >> 8 == 0x64),
    ('Xe2 Arc Battlemage (2024-2025)', lambda d: d >> 8 == 0xe2),
    ('Xe3 Panther Lake (2025)', lambda d: d >> 8 in (0xb0, 0xb6, 0xfd)),
]

# ---------------------------------------------------------------- AMD / ATI
# por nombre en clave (lo que pci.ids pone antes del [])
AMD = [
    ('ATI Mach / Rage (1991-1999)', r'Mach|Rage|Mobility M[1-4]\b|Graphics Ultra|Xpression|All-In-Wonder 128'),
    ('ATI R100: Radeon 7000 (2000)', r'^R100|^RV100|^RV200|^RS100|^RS200|^RS250|Radeon 7\d00|Radeon VE'),
    ('ATI R200: Radeon 8500 / 9000 (2001-2002)', r'^R200|^RV250|^RV280|^RS300|^RS350|^RC350|Radeon 8500|Radeon 9[012]\d0'),
    ('ATI R300 / R400: Radeon 9500-X850 (2002-2004)', r'^R3\d\d|^RV3\d\d|^R4\d\d|^RV4\d\d|^RS4\d\d|^RC4\d\d'),
    ('ATI R500: Radeon X1000 (2005-2006)', r'^R5\d\d|^RV5\d\d|^RS6\d\d|^RS690|^RS740|X1\d{3}'),
    ('TeraScale 1: HD 2000-4000 (2007-2008)', r'^R6\d\d|^RV6\d\d|^RS780|^RS880|^RV7\d\d|^R7\d\d|^M9[2-8]|HD [234]\d{3}'),
    ('TeraScale 2/3: HD 5000-6000, Llano, Trinity (2009-2012)',
     r'Cypress|Juniper|Redwood|Cedar|Hemlock|Barts|Turks|Caicos|Cayman|Antilles|Sumo|Wrestler|Palm|Seymour|Whistler|'
     r'Robson|Park|Manhattan|Broadway|Madison|Trinity|Devastator|Scrapper|Richland|Aruba|Blackcomb|Thames|Lombok|'
     r'Granville|Pinewood|Capilano|Vancouver|Lexington|Kauai|Onega|Cozumel|Vail|Cancun'),
    ('GCN 1: HD 7000, R7/R9 200 (2012)', r'Tahiti|Pitcairn|Cape Verde|Oland|Hainan|Mars|Opal|\bSun\b|Exo|Neptune|Venus|'
     r'Heathrow|Chelsea|Curacao|Wimbledon|Trinidad|Malta|New Zealand|\bJet\b|Litho'),
    ('GCN 2: Hawaii, Bonaire, Kaveri (2013-2014)', r'Hawaii|Bonaire|Kabini|Kaveri|Mullins|Temash|Kalindi|Spectre|'
     r'Spooky|Saturn|Vesuvius|Grenada|Emerald|Strato|Godavari|Beema|Tobago'),
    ('GCN 3: Tonga, Fiji, Carrizo (2014-2016)', r'Tonga|Fiji|Iceland|Topaz|Carrizo|Stoney|Amethyst|Antigua|Meso|Weston|Wani'),
    ('GCN 4 Polaris: RX 400 / 500 (2016-2017)', r'Ellesmere|Baffin|Lexa|Polaris'),
    ('GCN 5 Vega y APUs con Vega (2017-2021)', r'Vega|Raven|Picasso|Renoir|Cezanne|Lucienne|Barcelo|Dali|Pollock|Arcturus'),
    ('RDNA 1: RX 5000 (2019)', r'Navi ?1\d'),
    ('RDNA 2: RX 6000 y APUs (2020-2022)', r'Navi 2\d|Rembrandt|Van Gogh|Mendocino|Raphael|Yellow Carp|Cyan Skillfish|'
     r'Beige Goby|Granite Ridge|Aldebaran|Sephiroth|Custom GPU 0405'),
    ('RDNA 3: RX 7000 y APUs (2022-2024)', r'Navi 3\d|[78][46]0M|Phoenix|Hawk Point|Aqua Vanjaram|Dragon Range'),
    ('RDNA 3.5: Strix y Krackan (2024-2025)', r'Strix|Krackan|Sarlak|Gorgon'),
    ('RDNA 4: RX 9000 (2025)', r'Navi 4\d'),
]

# ---------------------------------------------------------------- NVIDIA
# por chip (NV4, G92, GF108, GK104, GM204, GP102, TU102, GA102, AD102, GB202…)
NVIDIA = [
    ('Riva / TNT (1997-1999)', r'^NV[0345]\b|Riva|TNT'),
    ('Celsius: GeForce 256 / 2 / 4 MX (1999-2002)', r'^NV1[01578]|^NV1A|GeForce 256|GeForce2|GeForce4 MX'),
    ('Kelvin: GeForce 3 / 4 Ti (2001-2002)', r'^NV2\d|GeForce3|GeForce4 Ti|XGPU'),
    ('Rankine: GeForce FX (2003)', r'^NV3\d|GeForce FX|GeForce PCX'),
    ('Curie: GeForce 6 / 7 (2004-2006)', r'^NV4\d|^G7\d|^C51|^C61|^C67|^C68|GeForce [67]\d{3}'),
    ('Tesla: GeForce 8 / 9 / 200 / 300 (2006-2010)', r'^G8\d|^G9\d|^GT2\d\d|^MCP\d+|^C7\d|^C89|^ION'),
    ('Fermi: GeForce 400 / 500 (2010-2012)', r'^GF\d'),
    ('Kepler: GeForce 600 / 700 (2012-2014)', r'^GK\d'),
    ('Maxwell: GeForce 750 / 900 (2014-2016)', r'^GM\d'),
    ('Pascal: GeForce 10 (2016-2018)', r'^GP\d'),
    ('Volta (2017)', r'^GV\d'),
    ('Turing: GeForce 16 / RTX 20 (2018-2019)', r'^TU\d'),
    ('Ampere: RTX 30 (2020-2022)', r'^GA\d'),
    ('Hopper (2022)', r'^GH\d'),
    ('Ada Lovelace: RTX 40 (2022-2024)', r'^AD\d'),
    ('Blackwell: RTX 50 (2025)', r'^GB\d'),
]

THREEDFX = '121a'
# otros fabricantes de gráficos: vid -> nombre que se antepone
OTHERS = {
    '1013': 'Cirrus Logic', '1023': 'Trident', '102b': 'Matrox', '1039': 'SiS', '105d': 'Number Nine',
    '10c8': 'NeoMagic', '1106': 'VIA', '1163': 'Rendition', '126f': 'Silicon Motion', '18ca': 'XGI',
    '1a03': 'ASPEED', '3d3d': '3Dlabs', '5333': 'S3', '15ad': 'VMware', '1af4': 'Red Hat', '1b36': 'Red Hat',
    '1234': 'QEMU', '1414': 'Microsoft', '1ed5': 'Moore Threads', '1d17': 'Zhaoxin', '0731': 'Jingjia',
}
VENDOR_NAME = {'8086': 'Intel', '1002': 'AMD', '10de': 'NVIDIA', THREEDFX: '3dfx', **OTHERS}


def short(name):
    m = re.search(r'\[([^\]]+)\]', name)
    if m and m.group(1).strip():
        name = m.group(1)
    return name.replace('\\', '').replace('"', "'").strip()


def main(src):
    ver = ''
    cur = None
    devs = {v: [] for v in VENDOR_NAME}
    for line in open(src, encoding='utf-8', errors='replace'):
        if line.startswith('#'):
            if 'Version:' in line:
                ver = line.split('Version:')[1].strip()
            continue
        if not line.strip():
            continue
        if not line.startswith('\t'):
            cur = line[:4] if line[:4] in VENDOR_NAME else None
            continue
        if cur is None or line.startswith('\t\t'):
            continue
        did = int(line[1:5], 16)
        full = line[7:].strip()
        if NOT_GPU.search(full) or not GPU_WORDS.search(full):
            continue
        devs[cur].append((did, full))

    groups = []  # (título, vid, [(did, nombre completo)])

    def by_rules(vid, title, rules, match):
        buckets = [[] for _ in rules]
        rest = []
        for did, full in sorted(devs[vid]):
            for i, (_, test) in enumerate(rules):
                if match(test, did, full):
                    buckets[i].append((did, full))
                    break
            else:
                rest.append((did, full))
        for (label, _), b in zip(rules, buckets):
            if b:
                groups.append(('%s · %s' % (title, label), vid, b))
        if rest:
            groups.append(('%s · sin familia conocida' % title, vid, rest))

    by_rules('8086', 'Intel', INTEL, lambda t, d, f: t(d))
    by_rules('1002', 'AMD / ATI', AMD, lambda t, d, f: re.search(t, f))
    by_rules('10de', 'NVIDIA', NVIDIA, lambda t, d, f: re.search(t, f))
    if devs[THREEDFX]:
        groups.append(('3dfx · Voodoo (1996-2000)', THREEDFX, sorted(devs[THREEDFX])))
    for name in sorted(set(OTHERS.values()), key=str.lower):
        for vid in sorted(v for v in OTHERS if OTHERS[v] == name):
            if devs[vid]:
                groups.append(('Otras · %s' % name, vid, sorted(devs[vid])))

    total = sum(len(g[2]) for g in groups)
    print('/* generado por tools/gen_gpu_ids.py desde pci.ids %s (%d GPUs).' % (ver, total))
    print(' * Orden: Intel, AMD/ATI, NVIDIA, 3dfx y otras; cada fabricante de la familia más antigua a la más nueva. */')
    print('typedef struct { unsigned short vid, did; const char *name; } GpuId;')
    print('typedef struct { unsigned short vid; const char *name; } GpuVendor;')
    print('static const GpuVendor gpu_vendors[] = {')
    for vid, n in VENDOR_NAME.items():
        print('\t{ 0x%s, "%s" },' % (vid, n))
    print('};')
    print('static const GpuId gpu_ids[] = {')
    last = None
    for title, vid, items in groups:
        if title != last:
            print('\t/* ---- %s ---- */' % title)
            last = title
        for did, full in items:
            n = short(full)
            if vid == '1002' and title.startswith('AMD / ATI · ATI') and not n.upper().startswith('ATI'):
                n = 'ATI ' + n
            print('\t{ 0x%s, 0x%04x, "%s" },' % (vid, did, n))
    print('};')


if __name__ == '__main__':
    main(sys.argv[1])
