"""Run all Quickplay charts through the desktop build and check the original stems."""
import argparse
import concurrent.futures
import hashlib
from pathlib import Path
import re
import struct
import subprocess
import sys

parser = argparse.ArgumentParser(description=__doc__)
parser.add_argument('exe', type=Path)
parser.add_argument('image', type=Path)
parser.add_argument('logs', type=Path)
parser.add_argument('rock_band_3', type=Path, nargs='?')
parser.add_argument('--pack', type=Path)
parser.add_argument('--only-pack', action='store_true')
parser.add_argument('--difficulty', type=int, choices=range(5), action='append')
parser.add_argument('--song-id', type=lambda value: int(value, 16), action='append', help='filter by hexadecimal song ID')
args = parser.parse_args()
exe, image, logs = args.exe, args.image, args.logs
extra = [args.rock_band_3] if args.rock_band_3 else []
if extra:
    with extra[0].open('rb') as f:
        if hashlib.file_digest(f, 'sha256').hexdigest() != 'ad5cddaae59af5468b916ff3d4189f79cd15e47deaa1f503a63214fb8a80350a':
            raise SystemExit('Expected the original Rock Band 3 DS USA cartridge.')
logs.mkdir(parents=True, exist_ok=True)
# Glob.bin entry numbers in Quickplay order, excluding the Play All rows.
stems = (4348,4344,2455,3949,1140, 3953,1949,2271,3987,668, 1166,3787,2117,
         4079,2081, 4327,3044,2235,2459,2376, 3979,663,4158,4083,2127)
tiers = [[] for _ in range(5)]
with image.open('rb') as f:
    if hashlib.file_digest(f, 'sha256').hexdigest() != '5e09534a1f8685204cb26e70caceea3004b172a31852cb328c49df336060814d':
        raise SystemExit('Expected the original BLRP copy.')
    archive = 1679872
    f.seek(archive)
    offsets = struct.unpack('<5226I', f.read(5226*4))
    f.seek(archive+offsets[2009])
    stock = f.read(25*128)
    for i, base in enumerate(stems):
        blocks = 0
        for part in (0, 2, 3, 4) if base == 2127 else range(4):
            f.seek(archive+offsets[base+part])
            header = f.read(16)
            assert header[:2] == b'\x80\0' and header[5:8] == bytes([18,4,1])
            blocks += (int.from_bytes(header[12:16], 'big')+31)//32
        tiers[i//5].append((struct.unpack_from('<I', stock, 128*i)[0], blocks))

if extra:
    with extra[0].open('rb') as f:
        archive = 1527296
        f.seek(archive)
        offsets = struct.unpack('<4164I', f.read(4164*4))
        f.seek(archive+offsets[714]+54520)
        for _ in range(25):
            row = f.read(152)
            tiers[struct.unpack_from('<I', row, 80)[0]].append((struct.unpack_from('<I', row)[0], r'\d+'))

pack_ids = set()
if args.pack:
    with args.pack.open('rb') as f:
        assert f.read(8) == b'BRKSONG1'
        count, = struct.unpack('<I', f.read(4))
        layout = struct.Struct('<5I128s128s22I')
        pack_rows = [layout.unpack(f.read(layout.size)) for _ in range(count)]
        for song, _, tier, _, _, _, _, *pointers in pack_rows:
            assert song not in pack_ids
            pack_ids.add(song)
            blocks = 0
            for at in pointers[:8:2]:
                f.seek(at + 12)
                samples, = struct.unpack('>I', f.read(4))
                blocks += (samples + 31) // 32
            tiers[tier].append((song, blocks))

expected = {}
item = 2
for songs in tiers:
    item += 1
    for song in songs:
        expected[item] = song
        item += 1
assert len({song[0] for song in expected.values()}) == len(expected) == (50 if extra else 25) + len(pack_ids)
if args.only_pack:
    assert args.pack
    expected = {item: song for item, song in expected.items() if song[0] in pack_ids}
if args.song_id:
    selected = set(args.song_id)
    expected = {item: song for item, song in expected.items() if song[0] in selected}
    if len(expected) != len(selected):
        parser.error('one or more requested songs are missing from the test library')

sources = extra or (['-'] if args.pack else [])
if args.pack:
    sources.append(args.pack)

def play(pair):
    item, level = pair
    log = logs/f'{item}-{level}.log'
    with log.open('wb') as out:
        run = subprocess.run([exe,image,str(item),str(level),*sources],stderr=out)
    result = log.read_text().splitlines()[-1]
    song, blocks = expected[item]
    ok = not run.returncode and re.fullmatch(
        rf'item {item} difficulty {level} song {song:08x} frames \d+ scenes \d+ active \d+ audible \d+ '
        rf'blocks {blocks} panels 10958 11830 failed 0', result)
    print('PASS' if ok else 'FAIL', result, flush=True)
    return bool(ok)

levels = args.difficulty or range(5)
checks = [(i, d) for d in levels for i in expected]
with concurrent.futures.ThreadPoolExecutor(6) as pool:
    passed = sum(pool.map(play, checks))
print(passed, f'of {len(checks)} song and difficulty combinations passed')
sys.exit(passed != len(checks))
