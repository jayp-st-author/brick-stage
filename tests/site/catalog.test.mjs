import test from 'node:test';
import assert from 'node:assert/strict';
import {execFileSync, spawnSync} from 'node:child_process';
import {mkdtempSync, mkdirSync, readFileSync, writeFileSync, unlinkSync, rmdirSync, readdirSync} from 'node:fs';
import {tmpdir} from 'node:os';
import {join} from 'node:path';
import {fileURLToPath} from 'node:url';
import {createHash} from 'node:crypto';
import {chart, tone, short} from './fixtures.mjs';
import {vorbis} from '../../site/validate.mjs';

test('required song check runs on every PR to main with the base validator', () => {
    const read = path => readFileSync(new URL('../../' + path, import.meta.url), 'utf8');
    const workflow = read('.github/workflows/songs.yml');
    assert.match(workflow, /^  pull_request:$/m);
    assert.match(workflow, /^    branches: \[main\]$/m);
    assert.doesNotMatch(workflow, /paths|: write/);
    assert.match(workflow, /ref: \$\{\{ github.event.pull_request.base.sha \}\}/);
    assert.match(workflow, /UPLOAD_BOT: .*user.login == vars.SONG_BOT/);
    const job = workflow.match(/^    name: (.+)$/m)[1];
    const protection = JSON.parse(read('docs/community-songs.md').split("<<'JSON'")[1].split('\nJSON')[0]);
    assert.equal(protection.enforce_admins, false);
    assert.equal(protection.required_status_checks.strict, true);
    assert.ok(protection.required_status_checks.contexts.includes(job));
});

test('only the closed same-repository song branch at the original SHA is released', () => {
    const workflow = readFileSync(new URL('../../.github/workflows/release-song.yml', import.meta.url), 'utf8');
    assert.match(workflow, /if: github\.event\.pull_request\.head\.repo\.full_name == github\.repository/);
    assert.doesNotMatch(workflow, /uses:|checkout/);
    const shell = process.platform === 'win32' ? join(process.env.ProgramFiles, 'Git', 'bin', 'bash.exe') : 'bash';
    const script = workflow.split('run: |')[1].replaceAll('\r', '');
    function run(branch, open = 0, sha = 'original') {
        const input = `PATH=''
            gh() {
                case "$1" in
                    api) case "$2" in
                    *"pulls?state=open&head=demo:$BRANCH&per_page=1") echo "$OPEN" ;;
                    */matching-refs/*) echo "$CURRENT" ;;
                    *) exit 1 ;;
                    esac ;;
                    auth) : ;;
                    *) exit 1 ;;
                esac
            }
            git() {
                case "$1" in
                    init|remote) : ;;
                    push) echo "$*" ;;
                    *) exit 1 ;;
                esac
            }
            ${script}`;
        return execFileSync(shell, ['--noprofile', '--norc', '-eu'], {input, encoding: 'utf8', env: {
            ...process.env, BASH_ENV: '', BRANCH: branch, OPEN: open, CURRENT: sha,
            GITHUB_REPOSITORY: 'demo/stage', SHA: 'original', NUMBER: '42'
        }}).trim();
    }
    for (const branch of ['main', 'song/17/4', 'song/17/1/extra', 'song/../1', 'song/a/2'])
        assert.equal(run(branch), '');
    assert.equal(run('song/17/1', 1), '');
    assert.equal(run('song/17/1', 0, 'updated'), '');
    assert.equal(run('song/17/1', 0, ''), '');
    assert.equal(run('song/17/1'), 'push --force-with-lease=refs/heads/song/17/1:original origin :refs/heads/song/17/1');
});

test('catalogue and review of git blobs without checkout', t => {
    const cwd = mkdtempSync(join(tmpdir(), 'brick-songs-'));
    const script = fileURLToPath(new URL('../../.github/songs.mjs', import.meta.url));
    const env = {...process.env, UPLOAD_BOT: 'false'};
    const run = (...args) => execFileSync(process.execPath, [script, ...args], {cwd, stdio: 'pipe', env});
    const dir = join(cwd, 'songs', 'neon-rivets');
    const file = join(dir, 'song.brickchart');
    const catalog = join(cwd, 'catalog.json');
    mkdirSync(dir, {recursive: true});
    mkdirSync(join(cwd, 'site'));
    writeFileSync(file, chart);
    run('build', catalog);
    const data = JSON.parse(readFileSync(catalog));
    assert.equal(data.version, 1);
    assert.equal(data.songs[0].base, null);
    assert.equal(data.songs[0].slug, 'neon-rivets');
    assert.deepEqual(data.songs[0].files, [{name: 'song.brickchart', size: chart.length,
        sha256: createHash('sha256').update(chart).digest('hex')}]);
    unlinkSync(catalog);

    // Minimal local object store, no remote, refs or commits.
    const objects = join(cwd, 'objects');
    mkdirSync(objects);
    mkdirSync(join(cwd, 'refs'));
    writeFileSync(join(cwd, 'HEAD'), 'ref: refs/heads/test\n');
    t.after(() => {
        unlinkSync(file);
        rmdirSync(dir);
        rmdirSync(join(cwd, 'songs'));
        rmdirSync(join(cwd, 'site'));
        for (const prefix of readdirSync(objects)) {
            const folder = join(objects, prefix);
            for (const name of readdirSync(folder)) unlinkSync(join(folder, name));
            rmdirSync(folder);
        }
        rmdirSync(objects);
        rmdirSync(join(cwd, 'refs'));
        unlinkSync(join(cwd, 'HEAD'));
        rmdirSync(cwd);
    });
    const git = (input, ...args) => execFileSync('git', args, {cwd, input, encoding: 'utf8'}).trim();
    const blob = git(chart, 'hash-object', '-w', '--stdin');
    const tree = lines => git(lines, 'mktree');
    const base = tree('');
    const folder = tree('100644 blob ' + blob + '\tsong.brickchart\n');
    const songs = '040000 tree ' + tree('040000 tree ' + folder + '\tneon-rivets\n') + '\tsongs\n';
    const outside = tree('100644 blob ' + blob + '\toutside\n');
    run('check', base, outside);
    env.UPLOAD_BOT = 'true';
    assert.throws(() => run('check', base, outside), /must add a song/);
    assert.throws(() => run('check', tree(songs), base), /cannot remove/);
    assert.throws(() => run('check', base, tree(songs)), /Duplicate song folder/);
    const another = tree('040000 tree ' + folder + '\tother-song\n');
    assert.throws(() => run('check', base, tree('040000 tree ' + another + '\tsongs\n')), /Duplicate song ID/);
    writeFileSync(file, chart.replace('01234', '88888'));
    run('check', base, tree('040000 tree ' + another + '\tsongs\n'));
    const oneBeat = git(chart.replace('beat 500 0\n', ''), 'hash-object', '-w', '--stdin');
    const invalid = tree('100644 blob ' + oneBeat + '\tsong.brickchart\n');
    const proposal = tree('040000 tree ' + invalid + '\tother-song\n');
    assert.throws(() => run('check', base, tree('040000 tree ' + proposal + '\tsongs\n')), /at least two beats/);
    env.UPLOAD_BOT = 'false';
    run('check', tree(songs), base);
    assert.throws(() => run('check', base, tree(songs + '100644 blob ' + blob + '\toutside\n')));
    const link = tree('120000 blob ' + blob + '\tsong.brickchart\n');
    const bad = tree('040000 tree ' + link + '\tneon-rivets\n');
    assert.throws(() => run('check', base, tree('040000 tree ' + bad + '\tsongs\n')));
    return t.test('decode audio even when Ogg framing is valid', {skip: !!spawnSync('ffmpeg', ['-version']).error}, () => {
        const stem = git(short, 'hash-object', '-w', '--stdin');
        function checkMix(bytes) {
            const audio = git(bytes, 'hash-object', '-w', '--stdin');
            const mix = tree('100644 blob ' + audio + '\tbacking.ogg\n100644 blob ' + stem +
                '\tbass.ogg\n100644 blob ' + blob + '\tsong.brickchart\n');
            const both = tree('040000 tree ' + mix + '\tother-song\n');
            run('check', base, tree('040000 tree ' + both + '\tsongs\n'));
        }
        checkMix(tone);
        assert.throws(() => checkMix(short), /longest/);
        const broken = Buffer.from(tone);
        broken[348] = 0; // Damage the second codebook and restore the page CRC.
        broken.writeUInt32LE(0x91561e65, 80);
        assert.equal(vorbis(broken), 2000);
        assert.throws(() => checkMix(broken), /ffmpeg/);
    });
});
