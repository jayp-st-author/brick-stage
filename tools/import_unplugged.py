"""Build Brick Stage assets from an already-readable Unplugged song export."""

import argparse
from bisect import bisect_right
from concurrent.futures import ThreadPoolExecutor
import json
from pathlib import Path
import shutil
import struct
import subprocess
import tempfile
import unicodedata
import zlib

import numpy as np


CATALOG = """\
3SAND7S|3's & 7's|Queens of the Stone Age|2007|0
ABC|ABC|The Jackson 5|1970|7
ACEOFSPADES|Ace of Spades '08|Motörhead|2008|5
AFAVORHOUSEATLANTIC|A Favor House Atlantic|Coheed and Cambria|2004|10
ALIVE|Alive|Pearl Jam|1991|0
AQUALUNG|Aqualung|Jethro Tull|1971|1
BUDDYHOLLY|Buddy Holly|Weezer|1994|0
CARRYONWAYWARDSON|Carry On Wayward Son|Kansas|1976|1
CHOPSUEY|Chop Suey!|System of a Down|2001|5
COMEOUTANDPLAY|Come Out and Play (Keep 'Em Separated)|The Offspring|1994|8
DELUXE|Deluxe|Lush|1990|0
DRAINYOU|Drain You|Nirvana|1991|0
DRFEELGOOD|Dr. Feelgood|Mötley Crüe|1989|5
EVERLONG|Everlong|Foo Fighters|1997|0
FLOATON|Float On|Modest Mouse|2004|4
GASOLINE|Gasoline|Audioslave|2002|10
HEARTBREAKER|Heartbreaker|Pat Benatar|1979|1
HOLIDAYINCAMBODIA|Holiday in Cambodia|Dead Kennedys|1980|8
IWASWRONG|I Was Wrong|Social Distortion|1996|8
KILLINGJAR|The Killing Jar|Siouxsie and the Banshees|1988|0
KRYPTONITE|Kryptonite|3 Doors Down|2000|10
LAIDTOREST|Laid to Rest|Lamb of God|2004|5
LESSTALKMOREROKK|Less Talk More Rokk|Freezepop|2006|6
LIVINONAPRAYER|Livin' on a Prayer|Bon Jovi|1986|10
LUCIDDREAMS|Lucid Dreams|Franz Ferdinand|2009|0
MESSAGEINABOTTLE|Message in a Bottle|The Police|1979|10
MISSMURDER|Miss Murder|AFI|2006|0
MORETHANAFEELING|More Than a Feeling|Boston|1976|1
MOVEALONG|Move Along|All-American Rejects|2005|2
MRBRIGHTSIDE|Mr. Brightside|The Killers|2004|0
MYOWNWORSTENEMY|My Own Worst Enemy|Lit|1999|7
OURTRUTH|Our Truth|Lacuna Coil|2006|5
PAINKILLER|Painkiller|Judas Priest|1990|5
PERFECTDRUG|The Perfect Drug|Nine Inch Nails|1997|0
PINBALLWIZARD|Pinball Wizard|The Who|1969|1
PRIDEANDJOY|Pride and Joy|Stevie Ray Vaughan and Double Trouble|1983|10
RIADNTHEBEDOUINS|Riad N' the Bedouins|Guns N' Roses|2008|10
ROCKYOURSOCKS|Rock Your Socks|Tenacious D|2001|10
SHOWMETHEWAY|Show Me the Way|Black Tide|2008|5
SPOONMAN|Spoonman|Soundgarden|1994|0
THEMIDDLE|The Middle|Jimmy Eat World|2001|7
THETREES|The Trees (Vault Edition)|Rush|1978|10
TODAY|Today|The Smashing Pumpkins|1993|0
WHATSMYAGEAGAIN|What's My Age Again?|Blink-182|1999|8
WHEREDYOUGO|Where'd You Go?|The Mighty Mighty Bosstones|1997|8
WHITEWEDDING|White Wedding (Part 1)|Billy Idol|1982|10
WOULD|Would?|Alice in Chains|1992|0
"""

RATE = 24546
STEMS = ('drums', 'bass_guitar', 'lead_guitar', 'vocals', 'fill')
PSP_NOTE = struct.Struct('<fIHHHBBI')
PSP_CHART_BASE = 0x096e9a80
RBU_HEADER = struct.Struct('<I48s48sIIIII124x')
DS_NOTE = struct.Struct('<IIHBB')
DS_BEAT = struct.Struct('<II')
PACK_ROW = struct.Struct('<5I128s128s22I')


def psp_charts(path):
    data = path.read_bytes()
    charts = [[] for _ in STEMS[:-1]]
    if len(data) < 0x4800:
        raise ValueError(f'{path}: truncated beatmatch stream directory')
    # Only the active difficulty's vectors in each snapshot have overdrive flags.
    for rank in range(4):
        start, size, end = struct.unpack_from('<III', data, 0x1f80 + 64 * rank)
        if start < 0x4800 or start + size != end or end > len(data):
            raise ValueError(f'{path}: invalid beatmatch stream directory')
        image = memoryview(data)[start:end]

        def pointer(at):
            if not 0 <= at <= size - 4:
                raise ValueError(f'{path}: invalid chart pointer')
            offset = struct.unpack_from('<I', image, at)[0] - PSP_CHART_BASE
            if not 0 <= offset < size:
                raise ValueError(f'{path}: chart pointer outside snapshot')
            return offset

        for track in range(4):
            holder = pointer(pointer(pointer(0x2a0 + 4 * track)) + 8)
            offset = pointer(holder + 8)
            if holder + 20 > size:
                raise ValueError(f'{path}: truncated instrument vector')
            capacity, count = struct.unpack_from('<II', image, holder + 12)
            limit = offset + count * PSP_NOTE.size
            if not 0 < count <= capacity or count > 6000 or limit > size:
                raise ValueError(f'{path}: invalid instrument vector')
            rows = list(PSP_NOTE.iter_unpack(image[offset:limit]))
            if any(not (0 <= n[0] < 800000 and n[1] < 1400000 and n[5] & 15) for n in rows) or any(
                a[0] > b[0] or a[1] > b[1] for a, b in zip(rows, rows[1:])
            ):
                raise ValueError(f'{path}: invalid instrument notes')
            charts[track].append(rows)
    return charts


def rbu_charts(path, title, artist):
    data = memoryview(path.read_bytes())
    offset = RBU_HEADER.size
    if len(data) < offset:
        raise ValueError(f'{path}: truncated chart header')
    version, raw_title, raw_artist, *_ = RBU_HEADER.unpack_from(data)
    if version != 2 or any(normalize(raw.split(b'\0', 1)[0].decode('utf-8')) != normalize(expected)
                           for raw, expected in ((raw_title, title), (raw_artist, artist))):
        raise ValueError(f'{path}: expected a version 2 chart for {title} by {artist}')

    def word(limit):
        nonlocal offset
        if offset + 4 > limit:
            raise ValueError(f'{path}: truncated chart section')
        value, = struct.unpack_from('<I', data, offset)
        offset += 4
        return value

    def array(layout, limit):
        nonlocal offset
        count = word(limit)
        end = offset + count * layout.size
        if end > limit:
            raise ValueError(f'{path}: chart table exceeds its section')
        rows = list(layout.iter_unpack(data[offset:end]))
        offset = end
        return rows

    tempos = array(struct.Struct('<fII'), len(data))
    beat_ticks = array(DS_BEAT, len(data))
    array(struct.Struct('<IIII'), len(data))  # Measure map. The beat map carries its downbeat flags.
    tempo_ticks = [row[1] for row in tempos]
    if (not tempos or tempo_ticks[0] != 0 or any(a >= b for a, b in zip(tempo_ticks, tempo_ticks[1:]))
            or any(not (0 <= ms < 800000 and 0 < usec <= 4000000) for ms, _, usec in tempos)):
        raise ValueError(f'{path}: invalid tempo map')
    beats, bars = [], []
    for tick, downbeat in beat_ticks:
        ms, start, usec = tempos[bisect_right(tempo_ticks, tick) - 1]
        time = round(ms + (tick - start) * usec / (480 * 1000))
        if time >= 800000 or (beats and time <= beats[-1]) or downbeat not in (0, 1):
            raise ValueError(f'{path}: invalid beat map')
        beats.append(time)
        if downbeat:
            bars.append(time)
    if len(beats) < 2 or not bars:
        raise ValueError(f'{path}: missing beat or downbeat markers')

    charts = [[] for _ in STEMS[:-1]]
    for _ in range(4):
        length = word(len(data))
        end = offset + length
        if end > len(data):
            raise ValueError(f'{path}: truncated difficulty section')
        for track in charts:
            rows = array(PSP_NOTE, end)
            if (not rows or len(rows) >= 4096 or any(not (0 <= n[0] < 800000 and n[5] & 15) for n in rows)
                    or any(a[0] > b[0] or a[1] > b[1] for a, b in zip(rows, rows[1:]))):
                raise ValueError(f'{path}: invalid instrument notes')
            track.append(rows)
        # PSP bar and solo records belong to its scoring system. Validate them
        # while reading the container, then let the DS apply its own scoring.
        for layout in (struct.Struct('<16x'), struct.Struct('<20x')):
            for _ in charts:
                array(layout, end)
        if offset != end:
            raise ValueError(f'{path}: unexpected data in difficulty section')
    if offset != len(data):
        raise ValueError(f'{path}: unexpected chart data after Expert')
    return charts, beats, bars


def relative(at, target, length):
    delta = target - at
    if not (-524288 <= delta < 524288 and 0 <= length < 4096):
        raise ValueError('DS table exceeds its packed offset or count')
    return struct.pack('<hH', delta >> 4, (length << 4) | (delta & 15))


def begin_resource():
    return bytearray(8)


def finish_resource(data, tag):
    data.extend(struct.pack('<I', tag))
    struct.pack_into('<II', data, 0, tag, len(data) - 12)
    return data


def psp_beats(charts, end):
    timing = {0: 0.0}
    for difficulties in charts:
        timing.update((n[1], n[0]) for n in difficulties[-1])
    ticks, times = zip(*sorted(timing.items()))
    step = 480
    positions = np.interp(range(0, ticks[-1] + 1, step), ticks, times).round().astype(int).tolist()
    spacing = positions[-1] - positions[-2]
    while positions[-1] < end + 750:
        positions.append(positions[-1] + max(160, spacing))
    return positions


def beat_resource(positions, bars):
    out = begin_resource()
    out.extend(relative(8, 20, len(positions)))
    out.extend(relative(12, 20 + 8 * len(positions), 1))
    out.extend(bytes(4))
    downbeats = set(bars)
    for position in positions:
        out.extend(DS_BEAT.pack(position, int(position in downbeats)))
    # Multiplayer looks up every mask with at least two players. Our charts
    # have no authored multiplayer timing windows, so each matching leaf is empty.
    masks = [mask for mask in range(16) if mask.bit_count() >= 2]
    offset = len(out) + 6 * len(masks)
    leaves = bytearray()
    for mask in masks:
        players = [bit for bit in (1, 2, 4, 8) if mask & bit]
        out.extend(relative(len(out), offset + len(leaves), len(players)))
        out.extend(bytes((mask, 0)))
        for player in players:
            leaves.extend(bytes((0, 0, 0, 0, player, 0)))
    out.extend(leaves)
    out.extend(bytes((-len(out)) % 4))
    return finish_resource(out, 0x23b27427)


def stage_events(end):
    events = [(0, 0, 7), (end - 400, 0, 0), (end - 400, 0, 3), (end - 180, 0, 2), (end - 24, 0, 1)]
    out = begin_resource()
    out.extend(relative(8, 16, len(events)))
    out.extend(bytes(4))
    out.extend(b''.join(struct.pack('<III', *row) for row in events))
    return finish_resource(out, 0x728aedbd)


def note_resource(parts, difficulty, beats, bars):
    out = begin_resource()
    out.extend(bytes(16))
    records = []
    # The fifth stream is used by the game when a gig substitutes the lead part.
    for notes in (*parts, parts[2]):
        rows=[(ms,length,style,lane,1+bisect_right(beats,ms+length)-bisect_right(beats,ms))
              for ms,length,style,lane in notes]
        start = len(out)
        out.extend(b''.join(DS_NOTE.pack(*row) for row in rows))
        records.append((start, len(rows), sum(row[4] for row in rows), len({bisect_right(bars, row[0]) for row in rows})))
    anchor = len(out)
    for index in (4, 0, 1, 2, 3):
        start, count, score, measures = records[index]
        out.extend(struct.pack('<III', count, score, measures))
        out.extend(relative(len(out), start, count))
    out.extend(relative(len(out), anchor, 1))
    at = 8 + 4 * difficulty
    out[at:at + 4] = relative(at, anchor + 16, 1)
    return finish_resource(out, 0xdc06f989)


def ds_notes(rows, drums):
    result = []
    for i, row in enumerate(rows):
        ms, _, length, _, _, lane, mode, flags = row
        if drums or mode & 2 or length < 120:
            length = 0
        if length and i + 1 < len(rows):
            length = max(0, min(length, int(rows[i + 1][0] - ms)))
        style = (128 if flags & 0x02000000 else 0) | (132 if flags & 0x04000000 else 0)
        # Some authored runs lack the end bit. LEGO awards only on the last gem.
        if style == 128 and (i + 1 == len(rows) or not rows[i + 1][7] & 0x02000000):
            style = 132
        lane &= 15
        result.append((round(ms), length, style, lane))
    return result


def pcm(executable, path, rate, channels):
    if path.suffix.lower() != '.at3':
        raise ValueError(f'Expected playable ATRAC audio at {path}')
    with path.open('rb') as stream:
        header = stream.read(12)
    if header[:4] != b'RIFF' or header[8:] != b'WAVE':
        raise ValueError(f'{path}: expected a readable RIFF/WAVE stem')
    result = subprocess.check_output([executable, '-nostdin', '-v', 'error', '-xerror', '-i', str(path),
                                      '-af', 'asetpts=N/SR/TB',
                                      '-ar', str(rate), '-ac', str(channels), '-f', 's16le', '-'])
    return np.frombuffer(result, dtype='<i2')


def adx(executable, audio, channels, source_rate, rate, output):
    args = [executable, '-nostdin', '-v', 'error', '-y', '-f', 's16le', '-ar', str(source_rate),
            '-ac', str(channels), '-i', '-', '-ar', str(rate), '-c:a', 'adpcm_adx', str(output)]
    subprocess.run(args, input=audio.astype('<i2', copy=False).tobytes(), check=True)
    data = bytearray(output.read_bytes())
    if data[:2] != b'\x80\0' or data[18:20] != b'\x03\0' or data[30:36] != b'(c)CRI':
        raise ValueError('Unexpected ADX encoder output')
    blocks, remainder = divmod(len(data) - 36 - 18, 18 * channels)
    if remainder or data[-18:-16] != b'\x80\x01':
        raise ValueError('ADX end marker is missing or misaligned')
    # FFmpeg includes its end marker in the declared sample count.
    struct.pack_into('>I', data, 12, blocks * 32)
    # FFmpeg writes v3. The DS reader expects the v4 header with zero initial history.
    data[2:4] = b'\0\x24'
    data[18] = 4
    data[20:20] = bytes(4)
    output.write_bytes(data)


def audible_end(audio):
    width = RATE // 10
    frames = audio[:len(audio) // width * width].reshape(-1, width).astype(np.float32)
    rms = np.sqrt(np.mean(frames ** 2, axis=1))
    audible = np.flatnonzero(rms > max(12, rms.max(initial=0) * 0.002))
    return (int(audible[-1]) + 1) * width if len(audible) else 0


def stage_song(item, donor, output, executable, metadata):
    name, source, chart = item
    source_dir = donor / source / name
    title, artist, year, genre = metadata
    if chart.suffix.lower() == '.rbu':
        original, beats, bars = rbu_charts(chart, title, artist)
    else:
        original = psp_charts(chart)
        beats = []
    directory = output / name
    directory.mkdir(exist_ok=True)
    sounds = [pcm(executable, source_dir / (stem + '.at3'), RATE, 1) for stem in STEMS]
    last = max(row[0] + (0 if row[6] & 2 else row[2]) for diffs in original for rows in diffs for row in rows)
    end = max(audible_end(sound) for sound in sounds) + RATE // 2
    end = max(end, round((last + 400) * RATE / 1000))
    end_ms = round(end * 1000 / RATE)
    parts = [np.pad(sound[:end], (0, max(0, end - len(sound)))) for sound in sounds]

    chart_parts = [[ds_notes(part[rank], inst == 0)
                    for inst, part in enumerate(original)] for rank in range(4)]
    if beats:
        if beats[-1] < end_ms + 750:
            beats.append(end_ms + 750)  # End marker for the DS outro, beyond playable notes.
    else:
        beats = psp_beats(original, end_ms)
        bars = beats[::4]

    lift = parts[-1].astype(np.int32) // 4
    for slot, track in enumerate(parts[:4]):
        mixed = np.clip((track.astype(np.int32) + lift) * 0.8, -32768, 32767)
        adx(executable, mixed, 1, RATE, RATE // 2 if slot == 1 else RATE, directory / f'{slot}.adx')
    preview = pcm(executable, source_dir / (name + '_PREVIEW.AT3'), 32728, 2)[:32728 * 2 * 16]
    adx(executable, preview, 2, 32728, 32728, directory / '4.adx')
    assets = [directory / f'{i}.adx' for i in range(5)]
    for rank, rows in enumerate(chart_parts):
        asset = directory / f'{5 + rank}.bin'
        asset.write_bytes(note_resource(rows, rank, beats, bars))
        assets.append(asset)
    beat_file, event_file = directory / 'beat.bin', directory / 'events.bin'
    beat_file.write_bytes(beat_resource(beats, bars))
    event_file.write_bytes(stage_events(end_ms))
    assets.extend((beat_file, event_file))
    density = sum(len(rows) for rows in chart_parts[-1]) * 250 / end_ms
    tier = bisect_right((1.9, 2.6, 3.35, 4.15), density)
    print(f'{title} · {artist} · {end_ms / 1000:.1f}s · original charts', flush=True)
    return name, title, artist, year, genre, tier, assets


def label(name):
    value = name.encode('utf-16le') + b'\0\0'
    if len(value) > 128:
        raise ValueError(f'Song label is too long: {name}')
    return value


def write_pack(path, songs, slots):
    rows = []
    ids = set()
    with path.open('wb') as out:
        out.write(b'BRKSONG1' + struct.pack('<I', len(songs)))
        out.write(bytes(PACK_ROW.size * len(songs)))
        for name, title, artist, year, genre, tier, assets in songs:
            pointers = []
            for asset in assets:
                length = asset.stat().st_size
                pointers.extend((out.tell(), length))
                with asset.open('rb') as stream:
                    shutil.copyfileobj(stream, out)
                out.write(bytes((-length) % 4))
            song_id = zlib.crc32(f'brickstage:unplugged:{name}'.encode())
            if not song_id or song_id in ids:
                raise ValueError(f'Duplicate song ID for {title}')
            ids.add(song_id)
            rows.append(PACK_ROW.pack(song_id, slots[name], tier, genre, year // 10 - 196,
                                      label(title), label(artist), *pointers))
        out.seek(12)
        out.write(b''.join(rows))


def normalize(name):
    return ''.join(c for c in unicodedata.normalize('NFKD', name.casefold()) if c.isalnum())


def main():
    cli = argparse.ArgumentParser(description=__doc__)
    cli.add_argument('source', type=Path)
    cli.add_argument('output', type=Path)
    cli.add_argument('--ffmpeg', default='ffmpeg')
    args = cli.parse_args()
    catalog = {}
    for row in CATALOG.splitlines():
        name, title, artist, year, genre = row.split('|')
        catalog[name] = title, artist, int(year), int(genre)
    manifest = json.loads((args.source / 'manifest.json').read_text(encoding='utf-8'))
    items = {}
    for row in sorted(manifest['songs'], key=lambda song: song['source'] != 'full-game'):
        name, source = row['id'], row['source']
        if name not in catalog or source not in ('full-game', 'starter-pack', 'dlc'):
            raise ValueError('Unexpected Unplugged export entry')
        items.setdefault(name, source)
    if items.keys() != catalog.keys():
        raise ValueError('The export is missing songs from its catalog')
    if len({normalize(title) for title, *_ in catalog.values()}) != len(items):
        raise ValueError('Duplicate titles in the local catalog')
    slots = {name: slot for slot, name in enumerate(catalog)}
    playable = []
    for name, source in sorted(items.items()):
        chart = args.source / source / name / 'BEATMATCH.STR'
        if not chart.is_file() and source == 'dlc':
            chart = chart.with_name('chart.rbu')
        if chart.is_file():
            playable.append((name, source, chart))
        elif source == 'dlc':
            print(f'Pending {catalog[name][0]}: original chart is missing', flush=True)
        else:
            raise FileNotFoundError(chart)
    with tempfile.TemporaryDirectory(prefix='unplugged-', dir=args.output.parent) as work:
        path = Path(work)
        with ThreadPoolExecutor(4) as pool:
            tracks = list(pool.map(lambda item: stage_song(item, args.source, path, args.ffmpeg, catalog[item[0]]), playable))
        pack = path / args.output.name
        write_pack(pack, tracks, slots)
        pack.replace(args.output)
    print(f'Wrote {len(tracks)} songs to {args.output}')


if __name__ == '__main__':
    main()
