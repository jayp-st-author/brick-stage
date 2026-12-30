"""Check the four playable vectors of each difficulty in a full Unplugged pack."""
from pathlib import Path
import struct
import sys


def target(data, at):
    delta, packed = struct.unpack_from('<hH', data, at)
    return at + delta * 16 + (packed & 15), packed >> 4


def phrases(data, rank):
    table, size = target(data, 8 + 4 * rank)
    assert size == 1 and 24 <= table <= len(data) - 64
    for track in range(4):
        start, notes = target(data, table + 16 * track + 12)
        assert 24 <= start and start + 12 * notes <= table
        flags = [struct.unpack_from('<H', data, start + 12 * i + 8)[0] for i in range(notes)]
        assert set(flags) <= {0, 128, 132}
        assert all(a != 128 or b for a, b in zip(flags, flags[1:] + [0]))
        assert 132 in flags
        yield [(struct.unpack_from('<I', data, start + 12 * i)[0], flag)
               for i, flag in enumerate(flags) if flag]


with Path(sys.argv[1]).open('rb') as pack:
    assert pack.read(12) == struct.pack('<8sI', b'BRKSONG1', 47)
    row = struct.Struct('<5I128s128s22I')
    songs = [row.unpack(pack.read(row.size)) for _ in range(47)]
    print('Song\tDrums\tBass\tGuitar\tVocals (Easy/Medium/Hard/Expert)')
    total = 0
    for song in songs:
        title = song[5].decode('utf-16le').rstrip('\0')
        ranks = []
        for rank in range(4):
            offset, length = song[17 + 2 * rank:19 + 2 * rank]
            pack.seek(offset)
            ranks.append(list(phrases(pack.read(length), rank)))
        columns = []
        for track in zip(*ranks):
            # Counts often match even when the authored note times differ.
            assert any(part != track[-1] for part in track[:-1]), (title, len(columns), 'all Expert')
            counts = [sum(flag == 132 for _, flag in part) for part in track]
            total += sum(counts)
            columns.append('/'.join(map(str, counts)))
        print(title, *columns, sep='\t')
    print(f'{total} phrases in 47 songs')
