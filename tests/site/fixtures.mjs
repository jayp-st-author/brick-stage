import {readFileSync} from 'node:fs';

// Two seconds of 440 Hz sine, generated with ffmpeg lavfi and libvorbis at 8 kHz.
export const tone = readFileSync(new URL('tone.ogg', import.meta.url));
// Half a second of 660 Hz sine at the same sample rate.
export const short = readFileSync(new URL('short.ogg', import.meta.url));
export const chart = `BRICKCHART 1
id 0123456789abcdef
title Neon Rivets
artist Painted Switches
charter demo-band
year 2026
genre 9
tier 2
start guitar
length 2000
license own
source -
beat 0 1
beat 500 0
note guitar 0 500 1 0
note guitar 1 500 1 0
note guitar 2 500 1 0
note guitar 3 500 1 0
phrase guitar 3 500 1500
note guitar 3 1000 2 500
`;
export const changes = readFileSync(new URL('fixtures/charts/ok/separate-removal-lists.brickchart', import.meta.url), 'utf8');
