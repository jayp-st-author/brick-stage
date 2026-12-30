export const chartName = 'song.brickchart';
export const audioNames = ['drums.ogg', 'bass.ogg', 'guitar.ogg', 'vocals.ogg', 'backing.ogg'];
export const chartLimit = 2 * 1024 * 1024, audioLimit = 4 * 1024 * 1024;
const instruments = ['drums', 'bass', 'guitar', 'vocals'];
const encoder = new TextEncoder();

function check(ok, reason = 'Invalid chart') {
    if (!ok) throw new Error(reason);
}

export function checkSlug(slug) {
    check(typeof slug === 'string' && slug.length <= 60 && /^[a-z0-9]+(-[a-z0-9]+)*$/.test(slug)
        && !/^(con|prn|aux|nul|com\d|lpt\d)$/.test(slug), 'Invalid song folder name');
}

export function fileLimit(name) {
    check(name === chartName || audioNames.includes(name), 'Unexpected file');
    return name === chartName ? chartLimit : audioLimit;
}

function integer(value, min, max) {
    check(/^[0-9]{1,9}$/.test(value) && +value >= min && +value <= max);
    return +value;
}

function parseChart(bytes, login) {
    const text = new TextDecoder('utf-8', {fatal: true, ignoreBOM: true}).decode(bytes);
    check(text.endsWith('\n') && !/[\x00-\x09\x0b-\x1f\x7f-\x9f\u2028-\u202e\u2066-\u2069]/.test(text));
    // 16 tracks with up to 4,500 additions and 2,250 disjoint removal ranges each.
    const lines = text.split('\n', 108015);
    check(lines.length < 108015);
    lines.pop();
    check(lines[0] === 'BRICKCHART 1');
    let i = 1;
    function field(key, pattern) {
        const line = lines[i++];
        check(line?.startsWith(key + ' '));
        const value = line.slice(key.length + 1);
        check(value && value === value.trim() && pattern.test(value), 'Invalid ' + key);
        return value;
    }
    const d = {id: field('id', /^[0-9a-f]{16}$/), base: null};
    if (lines[i]?.startsWith('base ')) d.base = field('base', /^[\da-f]{8}$/);
    d.title = field('title', /^[^<>]{1,63}$/);
    d.artist = field('artist', /^[^<>]{1,63}$/);
    const charter = /^(-|[a-zA-Z0-9](?:[a-zA-Z0-9-]{0,37}[a-zA-Z0-9])?)$/;
    d.charter = field('charter', charter);
    if (login !== undefined) {
        check(typeof login === 'string' && login !== '-' && charter.test(login));
        lines[i - 1] = 'charter ' + login;
        d.charter = login;
    }
    d.year = integer(field('year', /^\d{4}$/), 1900, 2099);
    d.genre = integer(field('genre', /^\d+$/), 0, 10);
    d.tier = integer(field('tier', /^\d+$/), 0, 4);
    d.start = field('start', /^(drums|bass|guitar|vocals)$/);
    d.length = integer(field('length', /^\d+$/), 1, 600000);
    d.license = field('license', /^(own|CC0-1\.0|CC-BY-4\.0|CC-BY-SA-4\.0|none)$/);
    d.source = field('source', /^[^<>]{1,2048}$/);
    check(!/^(javascript|data|vbscript):/i.test(d.source));
    check(d.license === 'own' || d.source !== '-', 'Include the music source for this license.');
    check(!d.base || d.license === 'none');

    let beat = -1, group = -1, previous, lastNote, phraseEnd;
    const firstNote = Array(16).fill(Infinity);
    let phase, lastRemoved;
    let beats = 0, notes = 0, phrases = 0;
    for (; i < lines.length; i++) {
        check(lines[i].length <= 80, 'Invalid line ' + (i + 1));
        const [word, part, difficulty, time, value, hold, extra] = lines[i].split(' ');
        if (word === 'beat') {
            check(!d.base && group === -1 && time === undefined && ++beats <= 4000);
            beat = integer(part, beat + 1, d.length);
            integer(difficulty, 0, 1);
            continue;
        }
        const kind = d.base ? word.slice(1) : word;
        check(!d.base || /^[+-]/.test(word));
        check(kind === 'note' || kind === 'phrase');
        check(instruments.includes(part) && extra === undefined);
        const next = instruments.indexOf(part) * 4 + integer(difficulty, 0, 3);
        check(next >= group);
        if (next !== group) {
            group = next;
            previous = phraseEnd = 0;
            lastNote = phase = -1;
            notes = phrases = 0;
        }
        const order = word === '-note' ? 0 : word === '-phrase' ? 1 : 2;
        check(order >= phase, 'List note removals, then phrase removals, then additions.');
        if (order !== phase) lastRemoved = -2;
        phase = order;
        if (phase < 2) {
            check(hold === undefined, 'Remove by index range only.');
            const max = kind === 'note' ? 3999 : 499;
            const first = integer(time, lastRemoved + 2, max);
            lastRemoved = integer(value, first, max);
            continue;
        }
        previous = integer(time, previous, d.length);
        if (kind === 'note') {
            check(++notes <= 4000 && previous > lastNote);
            if (lastNote < 0) firstNote[group] = previous;
            lastNote = previous;
            integer(value, 1, 15);
            integer(hold, 0, d.length - previous);
        } else {
            check(hold === undefined && ++phrases <= 500 && previous >= phraseEnd);
            phraseEnd = integer(value, previous + 1, d.length);
        }
    }
    if (d.base) check(group >= 0, 'Change at least one note or phrase.');
    else {
        check(beats >= 2, 'Include at least two beats.');
        const start = instruments.indexOf(d.start) * 4;
        for (let i = 0; i < 4; i++) {
            const time = firstNote[start + i];
            check(time !== Infinity, 'The starting instrument needs a note on every difficulty.');
            for (let j = i; j < 16; j += 4)
                check(firstNote[j] >= time, 'The starting instrument must play first on every difficulty.');
        }
    }
    const chart = login === undefined ? bytes : encoder.encode(lines.join('\n') + '\n');
    check(chart.length <= chartLimit, 'Chart too large');
    return {details: d, chart};
}

// Ogg uses a non-reflected CRC and little-endian page fields.
const crcTable = Uint32Array.from({length: 256}, (_, n) => {
    let crc = n << 24;
    for (let i = 0; i < 8; i++) crc = (crc << 1) ^ (crc >>> 31 ? 0x04c11db7 : 0);
    return crc;
});

export function vorbis(bytes) {
    const view = new DataView(bytes.buffer, bytes.byteOffset, bytes.length);
    const u32 = offset => view.getUint32(offset, true);
    let page = 0, serial, packet = 0, size = 0, rate, samples = 0, ended = false;
    const header = new Uint8Array(30);
    for (let start = 0; start < bytes.length;) {
        check(!ended && start + 27 <= bytes.length && u32(start) === 0x5367674f && !bytes[start + 4]);
        const flags = bytes[start + 5], segments = bytes[start + 26];
        if (!page) serial = u32(start + 14);
        check(segments && flags < 8 && (flags & 3) === (page ? Number(size > 0) : 2));
        check(u32(start + 14) === serial && u32(start + 18) === page++);
        let pos = start + 27 + segments, complete = false;
        check(pos <= bytes.length);
        for (let i = start + 27; i < start + 27 + segments; i++) {
            const n = bytes[i];
            check(pos + n <= bytes.length);
            if (size < header.length) header.set(bytes.subarray(pos, pos + Math.min(n, 30 - size)), size);
            pos += n;
            size += n;
            if (n === 255) continue;
            if (packet < 3) {
                check(size > 7 && header[0] === 1 + 2 * packet &&
                    String.fromCharCode(...header.subarray(1, 7)) === 'vorbis');
                if (!packet) {
                    check(size === 30 && u32(pos - 23) === 0 && [1, 2].includes(header[11]));
                    rate = u32(pos - 18);
                    const small = header[28] & 15, large = header[28] >> 4;
                    check(rate >= 8000 && rate <= 48000 && small >= 6 && small <= large && large <= 13 && header[29] === 1);
                } else if (packet === 1) {
                    check(size >= 16 && new DataView(header.buffer).getUint32(7, true) <= size - 16 && bytes[pos - 1] === 1);
                } else check(size > 11 && header[8] === 0x42 && header[9] === 0x43 && header[10] === 0x56);
            } else check(size && !(header[0] & 1));
            packet++;
            complete = true;
            size = 0;
        }
        let crc = 0;
        for (let i = start; i < pos; i++) {
            const b = i >= start + 22 && i < start + 26 ? 0 : bytes[i];
            crc = (crc << 8) ^ crcTable[(crc >>> 24) ^ b];
        }
        check((crc >>> 0) === u32(start + 22));
        const granule = Number(view.getBigInt64(start + 6, true));
        check(complete ? granule >= samples && granule <= rate * 600 : granule === -1);
        if (complete) samples = granule;
        if (page === 1) check(packet === 1 && !size);
        if (packet <= 3 && complete) check(!samples);
        ended = Boolean(flags & 4);
        start = pos;
    }
    check(ended && !size && packet > 3 && samples > 0);
    return samples * 1000 / rate;
}

export function validate(slug, files, login) {
    checkSlug(slug);
    check(Object.hasOwn(files, chartName), 'Missing chart');
    for (const [name, bytes] of Object.entries(files))
        check(bytes instanceof Uint8Array && bytes.length && bytes.length <= fileLimit(name), 'Invalid file size');
    const result = parseChart(files[chartName], login);
    let longest = 0;
    for (const name of audioNames) {
        if (!Object.hasOwn(files, name)) continue;
        check(result.details.license !== 'none', 'Audio needs a sharing license');
        try { longest = Math.max(longest, vorbis(files[name])); }
        catch { throw new Error('Check Vorbis format of ' + name); }
    }
    check(!longest || Math.abs(longest - result.details.length) <= 1000,
        'The longest audio file must match the chart length within one second.');
    return result;
}
