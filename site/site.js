import config from './config.js';
import {chartName, checkSlug, fileLimit, validate} from './validate.mjs';

const $ = selector => document.querySelector(selector);
const list = $('#list'), search = $('#search'), genre = $('#genre'), tier = $('#tier');
let songs = [], limit = 30;

function add(parent, tag, text, className = '') {
    const child = document.createElement(tag);
    child.textContent = text;
    child.className = className;
    parent.append(child);
    return child;
}

const genres = ['Alternative', 'Classic Rock', 'Emo', 'Glam', 'Indie Rock', 'Metal', 'Other', 'Pop Rock', 'Punk', 'Country', 'Rock'];

function track(song) {
    const row = add(list, 'tr', '');
    const cell = (label, text) => {
        const td = add(row, 'td', text);
        td.dataset.label = label;
        return td;
    };
    const title = cell('Song', '');
    add(title, 'b', song.title);
    add(title, 'span', song.artist + ', ' + song.year);
    add(title, 'span', song.base ? 'Needs Rock Band 3 or Unplugged' :
        song.files.length > 1 ? 'Audio included' : 'Needs your own audio file');
    cell('Genre', genres[song.genre]);
    cell('Difficulty', song.tier + 1 + ' of 5');
    const sec = Math.floor(song.length / 1000);
    cell('Length', Math.floor(sec / 60) + ':' + String(sec % 60).padStart(2, '0'));
    cell('Charter', song.charter);
    const license = cell('License', '');
    add(license, 'span', song.license);
    if (song.source !== '-') add(license, 'span', song.source);
    const files = cell('Files', '');
    for (const file of song.files) {
        const link = add(files, 'a', file.name + ' (' + Math.ceil(file.size / 1024) + ' KB)');
        link.href = 'songs/' + song.slug + '/' + file.name;
        link.download = file.name;
    }
}

function show() {
    const query = search.value.trim().toLowerCase();
    const matches = songs.filter(s => (!genre.value || String(s.genre) === genre.value) &&
        (!tier.value || String(s.tier) === tier.value) &&
        [s.title, s.artist, s.charter].some(text => text.toLowerCase().includes(query)));
    $('#count').textContent = matches.length ? matches.length + (matches.length === 1 ? ' song' : ' songs') :
        songs.length ? 'No matches. Try changing a filter.' : 'No songs published yet.';
    list.replaceChildren();
    $('#table').hidden = !matches.length;
    matches.slice(0, limit).forEach(track);
    $('#more').hidden = matches.length <= limit;
}

async function load() {
    const response = await fetch('catalog.json');
    if (!response.ok) throw new Error();
    const data = await response.json();
    if (data.version !== 1 || data.songs.length > 5000) throw new Error();
    songs = data.songs.filter(song => {
        try {
            checkSlug(song.slug);
            return [song.title, song.artist, song.charter].every(v => typeof v === 'string') &&
                song.files.some(f => f.name === chartName) && song.files.every(f => fileLimit(f.name));
        } catch { return false; }
    });
    for (const [select, key] of [[genre, 'genre'], [tier, 'tier']]) {
        const values = new Set(songs.map(s => s[key]));
        for (const value of [...values].sort((a, b) => a - b))
            select.add(new Option(select === tier ? value + 1 : genres[value], value));
    }
    for (const input of [search, genre, tier])
        input.oninput = () => { limit = 30; show(); };
    $('#more').onclick = () => {
        const next = limit;
        limit += 30;
        show();
        list.children[next].querySelector('a').focus();
    };
    show();
}

const form = $('form'), result = $('#result'), login = $('#login');
async function readFiles() {
    const files = Object.create(null);
    for (const file of $('#files').files) {
        if (files[file.name] || file.size > fileLimit(file.name))
            throw new Error('Check file names and sizes.');
        files[file.name] = new Uint8Array(await file.arrayBuffer());
    }
    return files;
}

function uploads() {
    const storage = 'brick-session';
    const pending = sessionStorage.getItem('brick-login');
    sessionStorage.removeItem('brick-login');
    window.addEventListener('pageshow', event => {
        if (event.persisted) sessionStorage.removeItem('brick-login');
    });
    if (location.hash.startsWith('#session=')) {
        const params = new URLSearchParams(location.hash.slice(1));
        history.replaceState(null, '', '#upload');
        if (pending && params.get('nonce') === pending) sessionStorage.setItem(storage, params.get('session'));
    }
    let token = sessionStorage.getItem(storage);
    const api = config.api + '/api/upload?action=';
    login.href = api + 'login';
    const robot = $('#robot'), status = $('#verification'), button = $('#submit'), input = $('#files');
    let proof, worker, attempt = 0, timer;
    function resetCheck(message = 'Select files first. Verification runs on this device.') {
        attempt++;
        worker?.terminate();
        clearTimeout(timer);
        proof = null;
        robot.checked = false;
        button.disabled = true;
        status.textContent = message;
    }
    login.onclick = () => {
        const nonce = crypto.randomUUID();
        sessionStorage.setItem('brick-login', nonce);
        login.href = api + 'login&nonce=' + nonce;
    };
    function signOut() {
        resetCheck();
        sessionStorage.removeItem(storage);
        token = null;
        form.hidden = true;
        login.hidden = false;
        $('#availability').textContent = 'Sign in to submit a chart. No password or repository access is needed here.';
    }
    $('#logout').onclick = signOut;
    if (!token) return signOut();
    let identity;
    try { identity = JSON.parse(atob(token.split('.')[0])); }
    catch { return signOut(); }
    if (!(identity?.exp > Date.now())) return signOut();
    $('#availability').textContent = 'Submitting as ' + identity.login + '. Your GitHub login will be the chart credit.';
    form.hidden = false;
    async function post(action, body, headers) {
        const response = await fetch(api + action, {
            method: 'POST', redirect: 'error', body,
            headers: {Authorization: 'Bearer ' + token, ...headers}
        });
        if (response.status === 401) signOut();
        if (response.status === 429) throw new Error('Busy, try later.');
        if (!response.ok) throw new Error(response.status === 409 ?
            'Check the song ID, folder name and your three open submission slots.' :
            'Submission failed. Check your sign-in and try again.');
        return response;
    }

    input.onchange = async () => {
        resetCheck('Check the box to verify these files.');
        result.textContent = '';
        try {
            const {details: d} = validate('preview', await readFiles());
            $('#preview').textContent = d.title + ' · ' + d.artist + ' · Difficulty ' + (d.tier + 1) + ' of 5' + ' · License: ' + d.license;
        } catch (error) { $('#preview').textContent = error.message; }
    };

    robot.onchange = async function robotCheck() {
        if (!robot.checked) return resetCheck('Check the box to verify these files.');
        const current = ++attempt;
        status.textContent = 'Verifying on this device…';
        result.textContent = '';
        try {
            const files = await readFiles();
            validate('preview', files);
            const hashes = {};
            for (const [name, bytes] of Object.entries(files)) {
                const digest = new Uint8Array(await crypto.subtle.digest('SHA-256', bytes));
                hashes[name] = Array.from(digest, n => n.toString(16).padStart(2, '0')).join('');
            }
            if (attempt !== current) return;
            const challenge = await (await post('challenge', JSON.stringify(hashes))).json();
            if (attempt !== current) return;
            worker = new Worker(new URL('./proof.mjs', import.meta.url), {type: 'module'});
            worker.onerror = () => resetCheck('Verification failed. Try again.');
            worker.onmessage = ({data}) => {
                if (attempt !== current) return;
                if (!data) return resetCheck('Verification failed. Try again.');
                worker.terminate();
                proof = {'X-Challenge': challenge.token, 'X-Answer': data};
                status.textContent = 'Verified. Ready to submit.';
                button.disabled = false;
            };
            timer = setTimeout(() => resetCheck('Verification expired. Check the box again.'), 590000);
            worker.postMessage(challenge.salt);
        } catch (error) {
            if (attempt === current) resetCheck(error.message);
        }
    };

    form.onsubmit = async event => {
        event.preventDefault();
        if (!proof || button.disabled) return;
        const headers = proof;
        button.disabled = input.disabled = robot.disabled = true;
        result.textContent = 'Checking files…';
        try {
            const slug = $('#slug').value;
            const files = await readFiles();
            validate(slug, files);
            const receipts = [];
            for (const name of [chartName, ...Object.keys(files).filter(name => name !== chartName)]) {
                result.textContent = 'Uploading ' + name + '…';
                const response = await post('file', files[name], {...headers, 'X-Name': name,
                    'Content-Type': 'application/octet-stream', 'X-Chart': receipts[0] || ''});
                receipts.push((await response.json()).receipt);
            }
            result.textContent = 'Submitting for review…';
            await post('submit', JSON.stringify({slug, receipts}));
            form.reset();
            $('#preview').textContent = '';
            result.textContent = 'Submitted for review. Track the pull request on GitHub.';
        } catch (error) { result.textContent = error.message; }
        finally {
            input.disabled = robot.disabled = false;
            resetCheck(input.files.length ? 'Verify again before submitting.' : undefined);
        }
    };
}

if (config.repository) {
    const home = 'https://github.com/' + config.repository;
    $('#source').hidden = $('#release').hidden = false;
    $('#soon').hidden = true;
    $('#source').href = home;
    $('#release').href = home + '/releases/latest';
    $('#report').href = home + '/issues/new?template=song-report.yml';
}
if (Object.values(config).every(Boolean)) uploads();
load().catch(() => { $('#count').textContent = 'Could not load songs. Please reload.'; });

// Standard gamepads use the D-pad to move focus and the south button to select.
window.addEventListener('gamepadconnected', ({gamepad}) => {
    let held = false;
    function poll() {
        const pad = navigator.getGamepads()[gamepad.index];
        if (!pad || pad.mapping !== 'standard') return;
        const pressed = n => pad.buttons[n]?.pressed;
        const step = pressed(12) || pressed(14) ? -1 : pressed(13) || pressed(15) ? 1 : 0;
        if (!held && step) {
            const items = [...document.querySelectorAll('a[href], input:enabled, select, button:enabled')]
                .filter(el => el.getClientRects().length);
            const index = items.indexOf(document.activeElement);
            items[(index + step + items.length) % items.length].focus();
        } else if (!held && pressed(0)) document.activeElement.click();
        held = step || pressed(0);
        requestAnimationFrame(poll);
    }
    poll();
});
