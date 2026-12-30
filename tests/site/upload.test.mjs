import test from 'node:test';
import assert from 'node:assert/strict';
import nodeCrypto, {createHash} from 'node:crypto';
import {handle} from '../../server/upload.mjs';
import entry from '../../server/api/upload.mjs';
import {solve} from '../../site/proof.mjs';
import {chartName, audioLimit, chartLimit} from '../../site/validate.mjs';
import {chart, tone, short} from './fixtures.mjs';
import settings from '../../site/config.js';

const config = {repository: 'demo/stage', api: 'https://api.invalid', clientId: 'demo'};
const origin = 'https://demo.github.io', endpoint = config.api + '/api/upload';
const hash = bytes => createHash('sha256').update(bytes).digest('hex');
const forge = token => token.slice(0, -1) + (token.endsWith('A') ? 'B' : 'A');

test('only the sign-in started by this tab can set its session', async t => {
    const elements = {}, data = new Map(), original = {...settings};
    Object.assign(settings, config);
    t.after(() => Object.assign(settings, original));
    const browser = {
        document: {querySelector: key => elements[key] ??= {}}, window: {addEventListener() {}},
        location: {hash: ''}, history: {replaceState() {}},
        sessionStorage: {getItem: k => data.get(k), setItem: (k,v) => data.set(k,v), removeItem: k => data.delete(k)}
    };
    for (const [name, value] of Object.entries(browser)) {
        const prior = Object.getOwnPropertyDescriptor(globalThis, name);
        Object.defineProperty(globalThis, name, {value, configurable: true});
        t.after(() => prior ? Object.defineProperty(globalThis, name, prior) : delete globalThis[name]);
    }
    t.mock.method(globalThis, 'fetch', async () => new Response(null, {status: 404}));
    const token = btoa(JSON.stringify({login: 'demo', exp: Date.now() + 60000}));
    async function visit(hash) {
        location.hash = hash;
        await import('../../site/site.js?' + crypto.randomUUID());
        assert.equal(data.has('brick-login'), false);
    }
    const start = () => {
        elements['#login'].onclick();
        const nonce = new URL(elements['#login'].href).searchParams.get('nonce');
        assert.ok(nonce && data.get('brick-login') === nonce);
        return nonce;
    };
    const fragment = nonce => '#session=' + encodeURIComponent(token) + '&nonce=' + nonce;
    await visit('');
    const cancelled = start();
    await visit('#upload');
    await visit(fragment(cancelled));
    assert.equal(data.has('brick-session'), false);
    assert.notEqual(start(), cancelled);
    await visit(fragment(cancelled));
    assert.equal(data.has('brick-session'), false);
    await visit(fragment(start()));
    assert.equal(data.get('brick-session'), token);
});

test('sign-in, proof, raw files and review with all network calls intercepted', async t => {
    const env = {SESSION_SECRET: crypto.randomUUID(), OAUTH_SECRET: crypto.randomUUID(),
        BOT_CLIENT_ID: 'app', BOT_INSTALLATION_ID: '123', BOT_PRIVATE_KEY: 'fake'};
    const signer = t.mock.method(nodeCrypto, 'sign', () => Buffer.from('fake'));
    const calls = [], unexpected = [], refs = [], pulls = [], index = [], blobs = new Map();
    const created = new Date(Date.now() - 7 * 86400000).toISOString();
    let account = {id: 17, login: 'demo-user', created_at: created};
    let failure;
    const mock = t.mock.method(globalThis, 'fetch', async (url, options) => {
        const {method = 'GET', body, headers} = options;
        calls.push({url, method, body, headers, signal: options.signal});
        const response = value => Response.json(value);
        if (url === 'https://github.com/login/oauth/access_token') return response({access_token: 'ephemeral'});
        if (url === 'https://api.github.com/user') return response(account);
        if (url === 'https://api.github.com/app/installations/123/access_tokens' &&
            JSON.stringify({repositories: ['stage']}) === body) return response({token: 'scoped'});
        if (url === origin + '/stage/index-songs.json' && !headers) return response(index);
        const path = url.replace('https://api.github.com/repos/demo/stage/', '');
        if (path === failure) return new Response(null, {status: 403, headers: {'x-ratelimit-remaining': '0'}});
        if (method === 'GET') {
            if (path === 'commits?per_page=1') return response([{sha: 'base', commit: {tree: {sha: 'tree'}}}]);
            if (path === 'git/trees/tree') return response({tree: [{path: 'songs', type: 'tree', sha: 'songs'}]});
            const slot = /^pulls\?state=open&head=demo:(song\/17\/[123])$/.exec(decodeURIComponent(path));
            if (slot) return response(pulls.filter(pr => pr.head.ref === slot[1]));
            if (path.startsWith('git/blobs/')) return blobs.has(path.slice(10)) ?
                response(blobs.get(path.slice(10))) : new Response(null, {status: 404});
        } else if (method === 'DELETE' && path === 'git/refs/heads/song/17/3') {
            refs.splice(refs.indexOf(path.slice(4)), 1);
            return new Response(null, {status: 204});
        } else if (method === 'POST') {
            const data = JSON.parse(body);
            if (path === 'git/blobs') {
                const bytes = Buffer.from(data.content, 'base64');
                const sha = createHash('sha1').update('blob ' + bytes.length + '\0').update(bytes).digest('hex');
                blobs.set(sha, data);
                return response({sha});
            }
            if (path === 'git/refs') {
                if (refs.includes(data.ref)) return new Response(null, {status: 422});
                refs.push(data.ref);
                return response({});
            }
            if (path === 'pulls') {
                pulls.push({...data, head: {ref: data.head, repo: {full_name: config.repository}}});
                return response({number: 42});
            }
            if (['git/trees', 'git/commits', 'issues/42/labels'].includes(path)) return response({sha: 'new'});
        }
        unexpected.push(url);
        throw new Error('Unexpected request');
    });
    const send = (suffix, options) => handle(new Request(endpoint + suffix, options), env, config);
    assert.equal((await entry.fetch(new Request(endpoint))).status, 503);
    assert.equal((await send('?action=login')).status, 400);
    const nonce = crypto.randomUUID();
    const login = await send('?action=login&nonce=' + nonce);
    const location = new URL(login.headers.get('Location'));
    assert.equal(location.searchParams.get('scope'), '');
    assert.equal(location.searchParams.get('redirect_uri'), endpoint);
    const cookie = login.headers.get('Set-Cookie').split(';')[0];
    const callback = '?code=sample&state=' + location.searchParams.get('state');
    const signIn = () => send(callback, {headers: {cookie}});
    const cancelled = await send(callback.replace('code=sample', 'error=access_denied'), {headers: {cookie}});
    assert.equal(cancelled.headers.get('Location'), origin + '/stage/#upload');
    assert.match(cancelled.headers.get('Set-Cookie'), /Max-Age=0/);
    assert.equal((await send(callback)).status, 403);
    assert.equal((await send(callback, {headers: {cookie: cookie.replace(/=./, '=x')}})).status, 403);
    assert.equal(calls.length, 0);
    const signed = await signIn();
    const redirect = new URL(signed.headers.get('Location'));
    assert.equal(redirect.href.split('#')[0], origin + '/stage/');
    const digest = createHash('sha256').update(calls[0].body.get('code_verifier')).digest('base64url');
    assert.equal(location.searchParams.get('code_challenge'), digest);
    assert.equal(calls[1].headers.Authorization, 'Bearer ephemeral');
    assert.equal(new URLSearchParams(redirect.hash.slice(1)).get('nonce'), nonce);
    const session = res => new URLSearchParams(new URL(res.headers.get('Location')).hash.slice(1)).get('session');
    const token = session(signed);
    assert.deepEqual(Object.keys(JSON.parse(atob(token.split('.')[0]))), ['id', 'login', 'exp']);
    assert.ok(!token.includes('ephemeral'));
    account = {id: 18, login: 'new-user', created_at: new Date().toISOString()};
    assert.equal((await signIn()).status, 403);
    delete account.created_at;
    assert.equal((await signIn()).status, 403);
    account.created_at = created;
    const other = {Authorization: 'Bearer ' + session(await signIn())};
    const post = (action, body, extra) => send('?action=' + action, {method: 'POST', body, headers: {
        Origin: origin, Authorization: 'Bearer ' + token, 'Content-Length': String(Buffer.byteLength(body)), ...extra
    }});
    const hashes = JSON.stringify({[chartName]: hash(chart), 'backing.ogg': hash(tone), 'bass.ogg': hash(short)});
    const start = headers => post('challenge', hashes, headers);
    const preflight = await send('?action=file', {headers: {Origin: origin}, method: 'OPTIONS'});
    assert.equal(preflight.status, 204);
    assert.equal(preflight.headers.get('Access-Control-Allow-Origin'), origin);
    const denied = await start({Origin: 'https://other.invalid'});
    assert.equal(denied.status, 403);
    assert.equal(denied.headers.get('Access-Control-Allow-Origin'), null);
    assert.equal((await start({Authorization: 'Bearer ' + forge(token)})).status, 401);
    function advance(minutes) {
        const time = Date.now() + minutes * 60000;
        return t.mock.method(Date, 'now', () => time);
    }
    let clock = advance(61);
    assert.equal((await start()).status, 401);
    clock.mock.restore();
    assert.equal((await start({'Content-Length': '1025'})).status, 413);
    assert.equal((await post('submit', '{}', {'Content-Length': '8193'})).status, 413);
    assert.equal((await post('challenge', '{"../foo":"bad"}')).status, 400);

    const puzzle = await (await start()).json();
    // Avoid one thread-pool round trip per digest in Node on Windows.
    const subtle = {digest: (algorithm, bytes) => createHash(algorithm).update(bytes).digest()};
    const proof = {'X-Challenge': puzzle.token, 'X-Answer': await solve(puzzle.salt, subtle)};
    const file = (name, data, extra) => post('file', data, {...proof, 'X-Name': name, ...extra});
    const upload = extra => file(chartName, chart, extra);
    const audio = receipt => file('backing.ogg', tone, {'X-Chart': receipt});
    const submit = (receipts, slug = 'neon-rivets', extra) => post('submit', JSON.stringify({slug, receipts}), extra);
    const before = calls.length;
    assert.equal((await upload({'Content-Length': String(chartLimit + 1)})).status, 413);
    assert.equal((await file('bass.ogg', tone, {'Content-Length': String(audioLimit + 1)})).status, 413);
    assert.equal((await file('../bass.ogg', tone)).status, 400);
    assert.equal((await upload({'X-Answer': 'bad'})).status, 403);
    assert.equal((await upload({'X-Challenge': forge(puzzle.token)})).status, 403);
    assert.equal((await upload(other)).status, 403);
    assert.equal((await file(chartName, chart.replace('Rivets', 'Lights'))).status, 400);
    assert.equal((await audio('bad')).status, 403);
    clock = advance(11);
    assert.equal((await upload()).status, 403);
    clock.mock.restore();
    assert.equal(calls.length, before);
    index.push(['0123456789abcdef', 'other-folder']);
    assert.equal((await upload()).status, 409);
    assert.equal(blobs.size, 0);
    index.pop();
    pulls.push(...Array.from({length: 100}, () => ({head: {ref: 'feature'}})));
    const slot = n => ({head: {repo: {full_name: config.repository}, ref: 'song/17/' + n}});
    pulls.push(slot(1), slot(2));
    const first = (await (await upload()).json()).receipt;
    const receipt = JSON.parse(atob(first.split('.')[0]));
    assert.equal(receipt.sha256, hash(chart));
    assert.equal(receipt.size, chart.length);
    assert.equal(receipt.id, 17);
    assert.equal(receipt.name, chartName);
    assert.ok(blobs.has(receipt.blob));
    const prior = calls.length;
    assert.equal((await (await upload()).json()).receipt, first);
    assert.equal(calls.length, prior + 2); // Installation token and blob lookup only.
    assert.ok(calls.at(-1).url.endsWith('/git/blobs/' + receipt.blob));
    assert.equal((await file('backing.ogg', tone, {'X-Chart': first, 'X-Answer': ''})).status, 403);
    assert.equal((await file('backing.ogg', tone.subarray(1), {'X-Chart': first})).status, 400);
    assert.equal(blobs.size, 1);
    const second = (await (await audio(first)).json()).receipt;
    const audioId = JSON.parse(atob(second.split('.')[0])).blob;
    assert.equal((await (await audio(first)).json()).receipt, second);
    const stem = await file('bass.ogg', short, {'X-Chart': first});
    assert.equal(stem.status, 201);
    const third = (await stem.json()).receipt;
    assert.equal((await submit([first, third])).status, 400);
    const receipts = [first, second, third];
    assert.equal((await submit(receipts, '../bad')).status, 400);
    assert.equal((await submit([first, first])).status, 400);
    assert.equal((await submit([forge(first)])).status, 403);
    assert.equal((await submit(receipts, 'other', other)).status, 403);
    clock = advance(16);
    assert.equal((await submit(receipts)).status, 403);
    clock.mock.restore();
    // Valid individual receipt, invalid whole song. The final validator must reject it.
    assert.equal((await submit([second])).status, 400);
    assert.ok(calls.at(-1).url.endsWith('/git/blobs/' + audioId));
    const stored = blobs.get(audioId);
    blobs.set(audioId, {content: Buffer.alloc(tone.length).toString('base64')});
    assert.equal((await submit(receipts)).status, 400);
    blobs.set(audioId, stored);
    assert.equal(refs.length, 0);
    index.push(['0123456789abcdef', 'other-folder']);
    assert.equal((await submit(receipts)).status, 409);
    index.pop();
    pulls.push(slot(3));
    assert.equal((await submit(receipts)).status, 409);
    pulls.pop();
    failure = 'pulls';
    const busy = await submit(receipts);
    assert.equal(busy.status, 429);
    assert.match(await busy.text(), /Busy, try later/);
    assert.equal(calls.at(-1).method, 'DELETE');
    assert.deepEqual(refs, []);
    failure = 'issues/42/labels';
    assert.equal((await submit(receipts)).status, 201);
    failure = null;
    assert.equal((await submit(receipts, 'renamed')).status, 409);
    assert.equal((await (await upload()).json()).receipt, first);
    assert.deepEqual(refs, ['refs/heads/song/17/3']);
    assert.equal(signer.mock.calls[0].arguments[0], 'RSA-SHA256');
    const writes = calls.filter(c => c.method !== 'GET' && c.url.startsWith('https://api.github.com/repos/'));
    assert.equal(writes.length, 13);
    assert.ok(calls.every(c => c.signal instanceof AbortSignal));
    assert.ok(writes.every(c => !c.url.includes('main') && c.headers.Authorization === 'Bearer scoped'));
    const sent = suffix => JSON.parse(writes.find(c => c.url.endsWith(suffix)).body);
    const tree = sent('trees').tree;
    assert.match(tree[0].content, /\ncharter demo-user\n/);
    assert.equal(tree[0].path, 'songs/neon-rivets/song.brickchart');
    assert.equal(tree[1].sha, audioId);
    assert.equal(tree[2].path, 'songs/neon-rivets/bass.ogg');
    assert.equal(sent('pulls').head, 'song/17/3');
    assert.equal(sent('pulls').base, 'main');
    assert.deepEqual(sent('labels').labels, ['song']);
    assert.equal(mock.mock.callCount(), calls.length);
    assert.deepEqual(unexpected, []);
    assert.ok(calls.every(c => !c.url.includes(token) && !c.url.includes('main')));
});
