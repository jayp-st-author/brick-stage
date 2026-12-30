"""Check a converted pack against the Python reference, or fuzz the CLI archive reader."""
import argparse
import concurrent.futures
import io
from pathlib import Path
import random
import struct
import subprocess
import tempfile
import zipfile


def fuzz(exe, work):
    rng = random.Random(47)
    z = io.BytesIO()
    with zipfile.ZipFile(z, 'w', zipfile.ZIP_DEFLATED) as archive:
        archive.writestr('ULUS10418/HEARTBREAKER/BEATMATCH.STR.edat', rng.randbytes(4096))
    original = z.getvalue()
    with tempfile.TemporaryDirectory(dir=work) as tmp:
        path = Path(tmp) / 'in.zip'
        out = Path(tmp) / 'out.bricksongs'

        def run(data):
            path.write_bytes(data)
            return subprocess.run([exe, out, path], capture_output=True, timeout=10)

        empty = run(original)
        assert empty.returncode == 1 and b'Heartbreaker: its note chart is encrypted' in empty.stdout
        assert b'1 with encrypted charts' in empty.stderr
        with io.BytesIO() as buf:
            with zipfile.ZipFile(buf, 'w') as archive:
                with archive.open('HEARTBREAKER/chart.rbu', 'w', force_zip64=True) as member:
                    member.write(b'x')
            assert b'ZIP64' in run(buf.getvalue()).stderr
        # A sector number that wraps to zero with 32-bit multiplication.
        prefix = bytearray(256 * 1024 + 1)
        prefix[32768:32775] = b'\x01CD001\x01'
        struct.pack_into('<I', prefix, 32848, 1342275584 // 2048)
        struct.pack_into('<H', prefix, 32896, 2048)
        struct.pack_into('<II', prefix, 32926, 1 << 21, 2048)
        with io.BytesIO() as buf:
            with zipfile.ZipFile(buf, 'w', zipfile.ZIP_DEFLATED) as archive:
                archive.writestr('disc.iso', prefix)
            data = bytearray(buf.getvalue())
            for at in (22, data.index(b'PK\x01\x02') + 24):
                struct.pack_into('<I', data, at, 1342275584)
            assert b'disc directory is outside' in run(data).stderr
        for cut in rng.sample(range(len(original)), 50):
            result = run(original[:cut])
            assert result.returncode == 1 and result.stderr and not result.stdout.startswith(b'Heartbreaker'), (cut, result)
        for bit in rng.sample(range(30*8), 50):
            data = bytearray(original)
            data[bit//8] ^= 1 << (bit%8)
            result = run(data)
            assert result.returncode == 1 and result.stderr and not result.stdout.startswith(b'Heartbreaker'), (bit, result)
        assert not out.exists() and not list(Path(tmp).glob('*.importing'))
    print('50 truncations and 50 ZIP header flips rejected')


def transactions(exe, export, disc, work):
    with tempfile.TemporaryDirectory(dir=work, prefix='試験-') as tmp:
        root = Path(tmp)
        pack = root / 'songs.bin'
        art = root / 'unplugged.rgb'
        stage = root / 'unplugged.rgb.importing'
        pending = root / 'songs.bin.importing'
        starter = export / 'starter-pack'

        def run(code, *args):
            result = subprocess.run([exe, *args], capture_output=True, timeout=180)
            assert result.returncode == code, result
            assert not pending.exists()
            return result

        partial = root / 'partial' / 'full-game' / 'ABC'
        partial.mkdir(parents=True)
        (partial / 'drums.at3').write_bytes(b'bad duplicate')
        pending.write_bytes(b'interrupted')
        run(0, pack, starter, root / 'partial')
        old = pack.read_bytes()
        assert struct.unpack_from('<I', old, 8)[0] == 5
        art.write_bytes(b'old art')
        encrypted = root / 'locked' / 'ABC'
        encrypted.mkdir(parents=True)
        (encrypted / 'ABC.ATM').touch()
        assert b'already in' in run(0, pack, root / 'locked').stdout
        other = root / 'locked' / 'HEARTBREAKER'
        other.mkdir()
        (other / 'BEATMATCH.STR.edat').touch()
        assert b'1 with encrypted charts' in run(1, pack, root / 'locked').stderr
        run(0, '--cancel', pack, starter)
        assert pack.read_bytes() == old and art.read_bytes() == b'old art'

        # Force artwork staging to fail after a different pack has been written.
        stage.mkdir()
        failed = run(1, pack, export / 'dlc', disc)
        assert b'unfinished import' in failed.stderr and b'its audio is encrypted' in failed.stdout
        assert pack.read_bytes() == old and art.read_bytes() == b'old art'
        stage.rmdir()
        stage.write_bytes(b'interrupted')
        run(0, pack, export / 'dlc', disc)
        assert struct.unpack_from('<I', pack.read_bytes(), 8)[0] == 11
        assert art.stat().st_size == 47 * 8192 and not stage.exists()
    print('Retry, duplicate selection, zero imports, aliases, concurrency, cancellation and staging passed')


def compare(pack, reference, ffmpeg):
    import numpy as np
    layout = struct.Struct('<5I128s128s22I')

    def rows(path):
        with path.open('rb') as f:
            assert f.read(8) == b'BRKSONG1'
            count, = struct.unpack('<I', f.read(4))
            assert count == 47
            return [layout.unpack(f.read(layout.size)) for _ in range(count)]

    expected = rows(reference)
    assert pack.stat().st_size == reference.stat().st_size
    for i, (a, b) in enumerate(zip(rows(pack), expected)):
        assert a == b, (i, 'row mismatch', a[:5], b[:5], a[7:], b[7:])

    def asset(path, at, length):
        with path.open('rb') as f:
            f.seek(at)
            data = f.read(length)
            assert len(data) == length
            return data

    def pcm(data):
        # The 18-byte terminator isn't a complete stereo packet.
        assert data[-18:] == bytes.fromhex('8001000e') + bytes(14)
        samples = struct.unpack_from('>I', data, 12)[0] * data[7]
        assert len(data) == 58 + samples // 32 * 18
        raw = subprocess.check_output([ffmpeg, '-nostdin', '-v', 'error', '-f', 'adx',
                                       '-i', '-', '-f', 's16le', '-'], input=data[:-18])
        assert len(raw) == samples * 2
        return np.frombuffer(raw, dtype='<i2').astype('f')

    def check_song(row):
        worst, level = 1., 0.
        for i in range(10, -1, -1):
            at, length = row[7+2*i:9+2*i]
            a, b = (asset(p, at, length) for p in (pack, reference))
            if i >= 5:
                assert a == b, (row[1], i, 'resource mismatch', next(j for j in range(length) if a[j] != b[j]))
                continue
            x, y = pcm(a), pcm(b)
            assert len(x) == len(y) and len(x) > 0
            if np.array_equal(x, y):
                continue
            xx = np.sum(x*x, dtype='d')
            yy = np.sum(y*y, dtype='d')
            level = max(level, abs(10*np.log10(xx/yy)))
            x -= x.mean(dtype='d')
            y -= y.mean(dtype='d')
            corr = np.sum(x*y, dtype='d') / np.sqrt(np.sum(x*x, dtype='d') * np.sum(y*y, dtype='d'))
            assert corr > .999 and level <= .1, (row[1], i, corr, level)
            worst = min(worst, corr)
        return worst, level

    with concurrent.futures.ThreadPoolExecutor(2) as pool:
        results = list(pool.map(check_song, expected))
    print('47 identical rows, 282 identical resources, 235 audio comparisons at zero offset')
    print('minimum correlation', min(c for c, _ in results), 'maximum dB difference', max(l for _, l in results))


if __name__ == '__main__':
    cli = argparse.ArgumentParser()
    cli.add_argument('--fuzz', type=Path)
    cli.add_argument('--transactions', type=Path, nargs=3, metavar=('EXE', 'EXPORT', 'DISC'))
    cli.add_argument('--work', type=Path)
    cli.add_argument('--compare', type=Path, nargs=2, metavar=('PACK', 'REFERENCE'))
    cli.add_argument('--ffmpeg', default='ffmpeg')
    args = cli.parse_args()
    if args.fuzz:
        fuzz(args.fuzz, args.work)
    if args.transactions:
        transactions(*args.transactions, args.work)
    if args.compare:
        compare(*args.compare, args.ffmpeg)
    if not args.fuzz and not args.compare and not args.transactions:
        cli.error('Choose --fuzz, --transactions or --compare.')
