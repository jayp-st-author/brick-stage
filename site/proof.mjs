export async function solve(salt, subtle = crypto.subtle) {
    const encoder = new TextEncoder(), answers = [];
    // Four short searches reduce the variation in completion time.
    for (let i = 0; i < 4; i++) {
        const prefix = salt + ':' + i + ':';
        for (let n = 0; ; n++) {
            const digest = new Uint8Array(await subtle.digest('SHA-256', encoder.encode(prefix + n)));
            if (!digest[0] && digest[1] < 4) {
                answers.push(n);
                break;
            }
        }
    }
    return answers.join(',');
}

if (typeof WorkerGlobalScope !== 'undefined') {
    self.onmessage = async event => {
        try { self.postMessage(await solve(event.data)); }
        catch { self.postMessage(null); }
    };
}
