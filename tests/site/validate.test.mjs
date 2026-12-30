import test from 'node:test';
import assert from 'node:assert/strict';
import {readdirSync, readFileSync} from 'node:fs';
import {validate, chartName, chartLimit, audioLimit} from '../../site/validate.mjs';
import {chart, changes, tone, short} from './fixtures.mjs';

function run(text, files = {}, slug = 'new-song') {
    return validate(slug, {[chartName]: Buffer.from(text), ...files});
}

for (const group of ['ok', 'bad']) {
    const folder = new URL('fixtures/charts/' + group + '/', import.meta.url);
    for (const name of readdirSync(folder).filter(name => name.endsWith('.brickchart'))) {
        test(group + '/' + name, () => {
            const bytes = readFileSync(new URL(name, folder));
            if (group === 'ok') run(bytes);
            else assert.throws(() => run(bytes));
        });
    }
}

test('accept local and shared charts, change lists, one mix or five parts', () => {
    assert.equal(run(chart.replace('demo-band', '-')).details.charter, '-');
    assert.equal(run(changes).details.base, 'abcd0012');
    assert.deepEqual(run(chart, {'backing.ogg': tone}).details, run(chart).details);
    run(chart.replace('own', 'CC-BY-SA-4.0').replace('source -', 'source Demo'), Object.fromEntries(
        ['drums', 'bass', 'guitar', 'vocals', 'backing'].map(name => [name + '.ogg', tone])));
});

for (const [from, to] of [
    ['BRICKCHART 1', 'BRICKCHART 2'], ['id ', 'id 0'], ['id ', 'base aaaaaaaa\nid '],
    ['title', 'artist'], ['Neon Rivets', ''], ['title Neon', 'title <img onerror=alert(1)>'],
    ['Neon', 'a'.repeat(64)], ['Painted', '\x7f'], ['demo-band', 'x/y'], ['2026', '1899'],
    ['genre 9', 'genre 11'], ['tier 2', 'tier 5'], ['start guitar', 'start keys'],
    ['length 2000', 'length 600001'], ['length 2000', 'length 2e3'], ['own', 'private'],
    ['source -', 'source javascript:alert(1)'], ['source -', 'source <script>'],
    ['beat 0 1', 'beat 0 2'], ['beat 500', 'beat 2001'], ['beat 500', 'beat 0'],
    ['note guitar', 'note basses'], ['note guitar 3', 'note guitar 4'], ['500 1 0', '500 0 0'],
    ['500 1 0', '500 16 0'], ['1000 2', '499 2'], ['1000 2 500', '1000 2 1001'],
    ['500 1500', '500 500'], ['phrase', 'unknown'], ['phrase guitar', 'phrase bass'],
    ['phrase', '+phrase'], ['phrase', '\nphrase'], ['1500', '1500 0'], ['1500', '1500\r'],
    ['1500', '1500\nbeat 1500 0'], ['1500', '1500\n'], ['1500', '1500\nphrase guitar 3 600 1600'],
    ['1000 2', '500 2'], ['phrase guitar 3 500', 'phrase guitar 3 499']
]) test('reject ' + from + ' → ' + JSON.stringify(to.slice(0, 32)), () => {
    assert.throws(() => run(chart.replace(from, to)));
});

test('reject invalid encodings, too many beats and notes', () => {
    assert.throws(() => run(Buffer.concat([Buffer.from(chart), Buffer.from([255])])));
    const beats = Array.from({length: 4001}, (_, i) => 'beat ' + i + ' 1');
    const withBeats = rows => chart.replace('beat 0 1\nbeat 500 0', rows.join('\n')).replace('length 2000', 'length 5000');
    run(withBeats(beats.slice(0, 4000)));
    assert.throws(() => run(withBeats(beats)));
    assert.throws(() => run(chart.trimEnd()));
    const header = chart.split('note guitar 3')[0].replace('length 2000', 'length 5000');
    const notes = Array.from({length: 4001}, (_, i) => 'note guitar 3 ' + i + ' 1 0\n');
    const phrases = Array.from({length: 501}, (_, i) => 'phrase guitar 3 ' + i + ' ' + (i + 1) + '\n');
    assert.throws(() => run(header + notes.join('')));
    run(header + notes.slice(1).join(''));
    assert.throws(() => run(header + notes[0] + phrases.join('')));
    run(header + notes[0] + phrases.slice(1).join(''));
    assert.throws(() => run(Buffer.alloc(chartLimit + 1)));
});

test('index ranges are separate from added events and from other difficulties', () => {
    const header = changes.split('-note')[0];
    for (const op of ['-note', '-phrase']) {
        const row = op + ' bass 0 ';
        run(header + row + '0 0\n');
        run(header + row + '1 3\n' + row + '5 8\n' + op + ' bass 1 0 0\n');
        for (const range of ['3 2', '-1 0', '0', '0 1 2', '2 3\n' + row + '0 0',
            '1 3\n' + row + '3 4', '0 0\n' + row + '1 2'])
            assert.throws(() => run(header + row + range + '\n'));
    }
    run(header + '+phrase bass 0 0 100\n');
    assert.throws(() => run(header + '+phrase bass 0 10 100\n+note bass 0 9 2 0\n'));
});

test('reject full or licensed official edits', () => {
    for (const text of [changes.replace('none', 'own'), changes.replace('+note', 'note'),
        changes.replace('-phrase', 'phrase'), changes.replace('-note', 'beat 0 1\n-note'),
        changes.replace('abcd0012', 'xx')]) assert.throws(() => run(text));
    assert.throws(() => run(changes, {'backing.ogg': tone}));
});

test('reject traversal and unexpected files', () => {
    for (const slug of ['../a', 'x/y', 'x\\y', 'a--b', 'a-', 'con', 'a'.repeat(61), '%2f', '<html>'])
        assert.throws(() => run(chart, {}, slug));
    for (const name of ['../bass.ogg', 'mix.ogg', 'x\\bass.ogg', 'constructor', '__proto__'])
        assert.throws(() => run(chart, {[name]: tone}));
});

test('only the longest audio file must match, in either order', () => {
    run(chart, {'bass.ogg': short, 'backing.ogg': tone});
    run(chart, {'bass.ogg': tone, 'backing.ogg': short});
    assert.throws(() => run(chart, {'bass.ogg': short}), /longest/);
    const brief = chart.split('phrase')[0].replace('length 2000', 'length 999');
    assert.throws(() => run(brief, {'drums.ogg': tone, 'bass.ogg': short}), /longest/);
    run(brief.replace('999', '1000'), {'drums.ogg': tone, 'bass.ogg': short});
});

test('reject unlicensed, mistimed, corrupt and oversized audio', () => {
    const mix = {'backing.ogg': tone};
    for (const license of ['none', 'CC0-1.0', 'CC-BY-4.0', 'CC-BY-SA-4.0'])
        assert.throws(() => run(chart.replace('own', license)), /source/);
    assert.throws(() => run(chart.replace('own', 'none').replace('source -', 'source Demo'), mix), /sharing license/);
    assert.throws(() => run(chart.replace('length 2000', 'length 3001'), mix));
    run(chart.replace('length 2000', 'length 3000'), mix);
    for (const audio of [Buffer.alloc(audioLimit + 1), tone.subarray(0, -1), Buffer.concat([tone, tone]),
        Buffer.from('OggS'), tone.map((b, i) => i === 39 ? 3 : b), tone.map((b, i) => i === 43 ? 255 : b),
        tone.map((b, i) => i === 300 ? b ^ 1 : b)])
        assert.throws(() => run(chart, {'bass.ogg': audio}));
});
