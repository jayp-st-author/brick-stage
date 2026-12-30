import {execFileSync} from 'node:child_process';
import {createHash} from 'node:crypto';
import {readdirSync, readFileSync, lstatSync, writeFileSync} from 'node:fs';
import {checkSlug, fileLimit, validate} from '../site/validate.mjs';

function checkSong(slug, files) {
    const {details} = validate(slug, files);
    if (details.charter === '-') throw new Error('Missing charter');
    return details;
}

function git(...args) {
    return execFileSync('git', args, {maxBuffer: 8 * 1024 * 1024});
}

function records(...args) {
    return git(...args).toString().split('\0').slice(0, -1);
}

// Never check out the proposed tree. Even its filenames are untrusted.
function checkPull(base, head) {
    if (![base, head].every(s => /^[a-f0-9]{40}$/.test(s))) throw new Error('Invalid revision');
    const paths = records('diff', '--name-only', '-z', '--no-renames', '--no-ext-diff', '--no-textconv', base, head);
    const song = paths.find(p => p === 'songs' || p.startsWith('songs/'));
    const bot = process.env.UPLOAD_BOT === 'true';
    if (!song && !bot) return;
    if (!song) throw new Error('Upload bot must add a song');
    const slug = song.split('/')[1];
    checkSlug(slug);
    const prefix = 'songs/' + slug + '/';
    for (const p of paths) {
        if (!p.startsWith(prefix)) throw new Error('Change only one song folder');
        fileLimit(p.slice(prefix.length));
    }
    const files = {};
    for (const entry of records('ls-tree', '-rz', head, '--', prefix)) {
        const match = /^100644 blob ([a-f0-9]{40})\t(.+)$/.exec(entry);
        if (!match || !match[2].startsWith(prefix)) throw new Error('Expected ordinary files');
        const name = match[2].slice(prefix.length);
        const limit = fileLimit(name);
        if (Object.hasOwn(files, name) || Number(git('cat-file', '-s', match[1])) > limit)
            throw new Error('Duplicate or oversized file');
        files[name] = git('cat-file', 'blob', match[1]);
    }
    if (!Object.keys(files).length) {
        if (bot) throw new Error('Upload bot cannot remove songs');
        return; // Reviewers can remove an entire song.
    }
    build(slug, files);
    for (const [name, input] of Object.entries(files)) {
        if (name.endsWith('.ogg')) execFileSync('ffmpeg', ['-v', 'error', '-xerror', '-err_detect', 'explode',
            '-abort_on', 'empty_output', '-f', 'ogg', '-i', 'pipe:0', '-map', '0:a', '-f', 'null', '-'],
            {input, timeout: 60000});
    }
}

function readSong(dir) {
    if (!lstatSync(dir).isDirectory()) throw new Error('Invalid song folder');
    const data = {};
    for (const name of readdirSync(dir)) {
        const path = dir + '/' + name;
        const stat = lstatSync(path);
        if (!stat.isFile() || stat.size > fileLimit(name)) throw new Error('Invalid song file');
        data[name] = readFileSync(path);
    }
    return data;
}

function build(proposed, files) {
    const songs = [], ids = new Set();
    const folders = readdirSync('songs');
    if (proposed) {
        if (folders.includes(proposed)) throw new Error('Duplicate song folder');
        folders.push(proposed);
    }
    let total = 0;
    for (const slug of folders.sort()) {
        if (slug === '.gitkeep') continue;
        checkSlug(slug);
        if (songs.length >= 5000) throw new Error('Too many songs');
        const data = slug === proposed ? files : readSong('songs/' + slug);
        const details = checkSong(slug, data);
        if (ids.has(details.id)) throw new Error('Duplicate song ID');
        ids.add(details.id);
        const entries = Object.keys(data).sort().map(name => {
            total += data[name].length;
            return {name, size: data[name].length, sha256: createHash('sha256').update(data[name]).digest('hex')};
        });
        songs.push({slug, ...details, files: entries});
    }
    const json = JSON.stringify({version: 1, songs});
    if (Buffer.byteLength(json) > 4 * 1024 * 1024) throw new Error('Catalogue too large');
    const index = JSON.stringify(songs.map(s => [s.id, s.slug])) + '\n';
    total += Buffer.byteLength(json) + Buffer.byteLength(index);
    for (const path of readdirSync('site', {recursive: true})) {
        const stat = lstatSync('site/' + path);
        if (stat.isFile()) total += stat.size;
    }
    if (total > 900000000) throw new Error('Published site would exceed 900 MB. Remove songs before adding more.');
    return {json, index};
}

const [, , mode, first, second] = process.argv;
if (mode === 'check') checkPull(first, second);
else if (mode === 'build') {
    const {json, index} = build();
    writeFileSync(first, json);
    if (second) writeFileSync(second, index);
} else throw new Error('Expected check or build');
