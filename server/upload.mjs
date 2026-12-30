import crypto, {createHash, createHmac, randomUUID, timingSafeEqual} from 'node:crypto';
import {validate, checkSlug, chartName, fileLimit, vorbis} from '../site/validate.mjs';

const cookie = '__Host-brick-state';
const github = 'https://api.github.com';
const headers = {Accept: 'application/json', 'User-Agent': 'Brick-Stage-Songs'};
const sha256 = bytes => createHash('sha256').update(bytes).digest('hex');

class Busy extends Error {}

async function upstream(url, options) {
    const response = await fetch(url, {...options, redirect: 'error', signal: AbortSignal.timeout(10000)});
    if (response.status === 429 || (response.status === 403 &&
        (response.headers.get('x-ratelimit-remaining') === '0' || response.headers.has('retry-after') ||
        /rate limit/i.test(await response.text())))) throw new Busy();
    return response;
}

async function json(url, options) {
    const response = await upstream(url, options);
    if (!response.ok) throw new Error();
    if (response.status !== 204) return response.json();
}

function mac(env, purpose, data) {
    return createHmac('sha256', env.SESSION_SECRET).update(purpose + ':' + data).digest('base64url');
}

function sign(env, purpose, fields, minutes, start = Date.now()) {
    const data = Buffer.from(JSON.stringify({...fields, exp: start + minutes * 60000})).toString('base64');
    return data + '.' + mac(env, purpose, data);
}

function verify(env, purpose, token) {
    if (typeof token !== 'string' || token.length > 2048) return;
    const [data, signature, extra] = token.split('.');
    if (extra !== undefined || !/^[\w-]{43}$/.test(signature)) return;
    if (!timingSafeEqual(Buffer.from(signature), Buffer.from(mac(env, purpose, data)))) return;
    const value = JSON.parse(Buffer.from(data, 'base64'));
    if (value.exp > Date.now()) return value;
}

async function exchange(env, config, code, state) {
    const {access_token, scope} = await json('https://github.com/login/oauth/access_token', {
        method: 'POST', headers,
        body: new URLSearchParams({client_id: config.clientId, client_secret: env.OAUTH_SECRET,
            code, code_verifier: mac(env, 'pkce', state), redirect_uri: config.api + '/api/upload'})
    });
    if (!access_token || scope) throw new Error();
    return json(github + '/user', {headers: {...headers, Authorization: 'Bearer ' + access_token}});
}

function challenge(env, id, hashes) {
    if (!Object.hasOwn(hashes, chartName)) throw new Error();
    for (const [name, hash] of Object.entries(hashes)) {
        fileLimit(name);
        if (typeof hash !== 'string' || !/^[a-f0-9]{64}$/.test(hash)) throw new Error();
    }
    const salt = randomUUID();
    return {salt, token: sign(env, 'challenge', {id, hashes, salt}, 10)};
}

function robotCheck(env, id, request) {
    const proof = verify(env, 'challenge', request.headers.get('X-Challenge'));
    const answers = request.headers.get('X-Answer')?.split(',');
    if (proof?.id !== id || answers?.length !== 4) return;
    if (answers.every((n, i) => /^\d{1,7}$/.test(n) &&
        /^000[0-3]/.test(sha256(proof.salt + ':' + i + ':' + n)))) return proof;
}

async function repository(env, config) {
    const encode = value => Buffer.from(JSON.stringify(value)).toString('base64url');
    const now = Math.floor(Date.now() / 1000);
    const claims = encode({alg: 'RS256', typ: 'JWT'}) + '.' +
        encode({iat: now - 60, exp: now + 300, iss: env.BOT_CLIENT_ID});
    const signature = crypto.sign('RSA-SHA256', Buffer.from(claims), env.BOT_PRIVATE_KEY);
    const {token} = await json(github + '/app/installations/' + env.BOT_INSTALLATION_ID + '/access_tokens', {
        method: 'POST', body: JSON.stringify({repositories: [config.repository.split('/')[1]]}),
        headers: {...headers, 'Content-Type': 'application/json',
            Authorization: 'Bearer ' + claims + '.' + signature.toString('base64url')}
    });
    if (!token) throw new Error();
    const url = github + '/repos/' + config.repository;
    const auth = {...headers, Authorization: 'Bearer ' + token, 'Content-Type': 'application/json'};
    return {
        get: path => json(url + path, {headers: auth}),
        delete: path => json(url + path, {headers: auth, method: 'DELETE'}),
        async hasBlob(sha) {
            const response = await upstream(url + '/git/blobs/' + sha, {headers: auth});
            await response.body?.cancel();
            if (!response.ok && response.status !== 404) throw new Error();
            return response.ok;
        },
        post: (path, body) => json(url + path, {method: 'POST', headers: auth, body: JSON.stringify(body)})
    };
}

// Fail closed during a Pages update. Only the index for the current songs tree is authoritative.
async function available(repo, config, site, user, song, slug) {
    const [base] = await repo.get('/commits?per_page=1');
    const root = await repo.get('/git/trees/' + base.commit.tree.sha);
    const tree = root.tree.find(entry => entry.path === 'songs' && entry.type === 'tree');
    const index = await json(site.href + 'index-' + tree.sha + '.json');
    if (index.length >= 5000 || index.some(([id, name]) => id === song || name === slug)) return;
    const owner = config.repository.split('/')[0];
    let branch;
    for (const n of [1, 2, 3]) {
        const slot = 'song/' + user.id + '/' + n;
        const head = encodeURIComponent(owner + ':' + slot);
        const pulls = await repo.get('/pulls?state=open&head=' + head);
        if (pulls.some(pr => pr.body?.startsWith('Song ID: ' + song) || pr.title === 'Add song ' + slug)) return;
        if (!pulls.length) branch ??= slot;
    }
    if (branch) return {base, branch};
}

async function upload(request, env, config, site, user, reply) {
    const name = request.headers.get('X-Name');
    const size = Number(request.headers.get('Content-Length'));
    if (!Number.isInteger(size) || size < 1 || size > fileLimit(name)) return reply(413);
    const proof = robotCheck(env, user.id, request);
    if (!proof || !Object.hasOwn(proof.hashes, name)) return reply(403);
    const bytes = Buffer.from(await request.arrayBuffer());
    const hash = sha256(bytes);
    if (size !== bytes.length || hash !== proof.hashes[name]) return reply(400);
    let details;
    if (name === chartName) {
        details = validate('preview', {[name]: bytes}, user.login).details;
    } else {
        const chart = verify(env, 'receipt', request.headers.get('X-Chart'));
        if (chart?.id !== user.id || chart.name !== chartName || chart.salt !== proof.salt) return reply(403);
        details = chart.details;
        if (details.license === 'none' || vorbis(bytes) > details.length + 1000) return reply(400);
    }
    const repo = await repository(env, config);
    const blob = createHash('sha1').update('blob ' + size + '\0').update(bytes).digest('hex');
    if (!await repo.hasBlob(blob)) {
        if (!await available(repo, config, site, user, details.id)) return reply(409);
        const stored = await repo.post('/git/blobs', {content: bytes.toString('base64'), encoding: 'base64'});
        if (stored.sha !== blob) throw new Error();
    }
    const receipt = {id: user.id, name, size, sha256: hash, salt: proof.salt, blob};
    if (name === chartName) receipt.details = {id: details.id, length: details.length, license: details.license};
    // Anchor expiry to challenge issuance so replaying a file always returns the same receipt.
    return reply(201, {receipt: sign(env, 'receipt', receipt, 15, proof.exp - 10 * 60000)});
}

async function submit(env, config, site, user, {slug, receipts}, reply) {
    checkSlug(slug);
    if (!Array.isArray(receipts) || !receipts.length || receipts.length > 6) return reply(400);
    const parts = receipts.map(token => verify(env, 'receipt', token));
    if (parts.some(p => p?.id !== user.id || p.salt !== parts[0].salt)) return reply(403);
    if (new Set(parts.map(p => p.name)).size !== parts.length) return reply(400);
    const repo = await repository(env, config);
    const files = {};
    for (const part of parts) {
        const blob = await repo.get('/git/blobs/' + part.blob);
        const bytes = Buffer.from(blob.content, 'base64');
        if (bytes.length !== part.size || sha256(bytes) !== part.sha256) return reply(400);
        files[part.name] = bytes;
    }
    const {details, chart} = validate(slug, files, user.login);
    const entries = parts.map(p => ({
        path: 'songs/' + slug + '/' + p.name, mode: '100644', type: 'blob',
        ...(p.name === chartName ? {content: Buffer.from(chart).toString()} : {sha: p.blob})
    }));
    const state = await available(repo, config, site, user, details.id, slug);
    if (!state) return reply(409);
    const {base, branch} = state;
    const tree = await repo.post('/git/trees', {base_tree: base.commit.tree.sha, tree: entries});
    const title = 'Add song ' + slug;
    const commit = await repo.post('/git/commits', {message: title, tree: tree.sha, parents: [base.sha]});
    // Creating a ref is atomic. Never update an existing branch.
    await repo.post('/git/refs', {ref: 'refs/heads/' + branch, sha: commit.sha});
    let pr;
    try {
        pr = await repo.post('/pulls', {head: branch, base: 'main', title,
            body: 'Song ID: ' + details.id + '\n\nSubmitted by ' + user.login + ' (GitHub ID ' + user.id +
                '). Review audio rights before merging.'});
    } catch (error) {
        await repo.delete('/git/refs/heads/' + branch);
        throw error;
    }
    try { await repo.post('/issues/' + pr.number + '/labels', {labels: ['song']}); }
    catch { /* The repository workflow applies the label independently. */ }
    return reply(201);
}

export async function handle(request, env, config) {
    const out = new Headers({'Cache-Control': 'no-store', 'Referrer-Policy': 'no-referrer', Vary: 'Origin'});
    const reply = (status, data) => data ? Response.json(data, {status, headers: out}) :
        new Response(status === 429 ? 'Busy, try later.' : status >= 400 ? 'Request rejected' : null, {status, headers: out});
    if (!Object.values(config).every(Boolean) || !env.BOT_CLIENT_ID || !env.BOT_PRIVATE_KEY ||
        !/^\d+$/.test(env.BOT_INSTALLATION_ID) || !env.OAUTH_SECRET ||
        !(env.SESSION_SECRET?.length >= 32)) return reply(503);
    const [owner, repo] = config.repository.split('/');
    const site = new URL('https://' + owner + '.github.io/' + repo + '/');
    const url = new URL(request.url);
    const origin = request.headers.get('Origin');
    if (url.origin !== config.api || url.pathname !== '/api/upload' || (origin && origin !== site.origin))
        return reply(403);
    const action = url.searchParams.get('action');
    try {
        if (['challenge', 'file', 'submit'].includes(action) && origin === site.origin) {
            out.set('Access-Control-Allow-Origin', site.origin);
            out.set('Access-Control-Allow-Methods', 'POST');
            out.set('Access-Control-Allow-Headers', 'Authorization, Content-Type, X-Name, X-Challenge, X-Answer, X-Chart');
            if (request.method === 'OPTIONS') return reply(204);
            if (request.method !== 'POST') return reply(403);
            const auth = request.headers.get('Authorization');
            const user = auth?.startsWith('Bearer ') && verify(env, 'session', auth.slice(7));
            if (!user) return reply(401);
            if (action === 'file') return await upload(request, env, config, site, user, reply);
            const size = Number(request.headers.get('Content-Length'));
            if (!Number.isInteger(size) || size < 1 || size > (action === 'challenge' ? 1024 : 8192)) return reply(413);
            const body = await request.arrayBuffer();
            if (size !== body.byteLength) return reply(400);
            const data = JSON.parse(Buffer.from(body));
            if (action === 'challenge') return reply(200, challenge(env, user.id, data));
            return await submit(env, config, site, user, data, reply);
        }
        if (request.method !== 'GET') return reply(403);
        const setState = (value, age) => out.set('Set-Cookie', cookie + '=' + value +
            '; Path=/; Secure; HttpOnly; SameSite=Lax; Max-Age=' + age);
        if (action === 'login') {
            const tab = url.searchParams.get('nonce');
            if (!/^[a-f0-9-]{36}$/.test(tab)) return reply(400);
            const nonce = randomUUID() + '.' + tab;
            const challenge = createHash('sha256').update(mac(env, 'pkce', nonce)).digest('base64url');
            setState(nonce, 600);
            out.set('Location', 'https://github.com/login/oauth/authorize?' + new URLSearchParams({
                client_id: config.clientId, redirect_uri: config.api + '/api/upload', state: nonce, scope: '',
                code_challenge: challenge, code_challenge_method: 'S256'
            }));
            return reply(302);
        }
        if (action === null) {
            setState('', 0);
            const code = url.searchParams.get('code'), state = url.searchParams.get('state');
            if (!/^[a-f0-9-]{36}\.[a-f0-9-]{36}$/.test(state) ||
                !request.headers.get('Cookie')?.split(/; */).includes(cookie + '=' + state)) return reply(403);
            if (!code) {
                out.set('Location', site.href + '#upload');
                return reply(302);
            }
            const {id, login, created_at} = await exchange(env, config, code, state);
            if (!Number.isSafeInteger(id) || id <= 0 || typeof login !== 'string' || !/^[a-z0-9-]{1,39}$/i.test(login) ||
                typeof created_at !== 'string' || !(Date.now() - Date.parse(created_at) >= 7 * 86400000)) return reply(403);
            const token = sign(env, 'session', {id, login}, 60);
            out.set('Location', site.href + '#session=' + encodeURIComponent(token) + '&nonce=' + state.split('.')[1]);
            return reply(302);
        }
        return reply(404);
    } catch (error) { return reply(error instanceof Busy || error.name === 'TimeoutError' ? 429 : 400); }
}
