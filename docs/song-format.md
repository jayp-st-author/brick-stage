# Community song format

A shared song is a folder, `songs/<slug>/`, with one chart and, when the music may be shared, its audio.

| File | Needed | Contents |
| --- | --- | --- |
| `song.brickchart` | yes | Song details and notes, as text |
| `drums.ogg`, `bass.ogg`, `guitar.ogg`, `vocals.ogg` | no | One Ogg Vorbis file per instrument |
| `backing.ogg` | no | Everything else. A song with a single mix uses only this file |

Limits: chart 2 MB, each audio file 4 MB, 10 minutes, 4,000 notes per instrument and difficulty
(the game itself stops at 4,095), 4,000 beats, 500 overdrive phrases per instrument and difficulty.

## Chart

UTF-8, one entry per line, `\n` line ends, no blank lines. The first line is `BRICKCHART 1`. Details come first, in this
order, then beats, then notes and phrases together, sorted by instrument (in the order of `start` below), difficulty
and time. Times are whole milliseconds from
the start of the audio. An unknown word or a value out of range makes the file invalid.

A full chart has at least two beats. Its `start` instrument has at least one note on every difficulty, and on each
difficulty no other instrument plays a note earlier.

This excerpt shows one line of each kind. A real chart also has notes on the other difficulties.

```
BRICKCHART 1
id 3f1c0a9be2d74c55
title Garage Sunrise
artist The Example Band
charter example-user
year 2026
genre 0
tier 2
start guitar
length 184000
license CC-BY-4.0
source https://example.org/garage-sunrise
beat 512 1
beat 1012 0
note guitar 3 2012 1 0
phrase guitar 3 2012 6012
note guitar 3 2512 2 480
```

| Line | Meaning |
| --- | --- |
| `id` | 16 lowercase hex digits, random, made once by the editor. Scores belong to it |
| `title`, `artist` | 1 to 63 UTF-16 units, no control characters |
| `charter` | Set by the website to the uploader's account name. `-` in a local file |
| `year` | 1900 to 2099 |
| `genre` | 0 to 10, the game's own genre list |
| `tier` | 0 to 4, the game's difficulty groups |
| `start` | `drums`, `bass`, `guitar` or `vocals` |
| `length` | Length of the song |
| `license` | `own`, `CC0-1.0`, `CC-BY-4.0`, `CC-BY-SA-4.0`, or `none` |
| `source` | Where the music comes from. Only `license own` may use `-` |
| `beat` | time, then 1 on the first beat of a bar, else 0 |
| `note` | instrument, difficulty 0 to 3, time, lane bits 1 to 15, held length or 0 |
| `phrase` | overdrive phrase: instrument, difficulty, start, end |

## Music

Audio is accepted only with a license other than `none`: the uploader made the music, or its license allows sharing.
The longest file must match `length` within one second. `license` and `source` of a downloaded song cannot be edited.
With `license none` the folder holds the chart alone. The app then asks the player for their own audio file and
compares its length with `length`.

## Changed official songs

A chart that starts from a song in Rock Band 3 or Rock Band Unplugged is stored as changes, never as the full chart. It
has a `base <8 hex digits>` line after `id`, has `license none` and leaves out `beat` lines. The player needs the
original game for it to work. At least one note or phrase must change.

| Line | Meaning |
| --- | --- |
| `-note guitar 3 12 15` | Drops notes 12 to 15 of the original guitar part on difficulty 3, counted from 0 in time order |
| `-phrase guitar 3 0 0` | The same for its overdrive phrases |
| `+note`, `+phrase` | Adds a note or phrase, written like `note` and `phrase` |

Within one instrument and difficulty the order is `-note`, `-phrase`, then `+note` and `+phrase` together by time. Ranges
rise and never touch or overlap. Moving a note is one drop and one addition. The file never repeats what the original
contains, so a dropped note's time and lanes are not written.

## Catalogue

`catalog.json` on the project page lists every accepted song. UTF-8 JSON, at most 4 MB and 5,000 songs, sorted by slug.
All keys are required. A reader ignores keys it does not know and skips a song whose values break the rules above.

```json
{
  "version": 1,
  "songs": [
    {
      "slug": "garage-sunrise",
      "id": "3f1c0a9be2d74c55",
      "base": null,
      "title": "Garage Sunrise",
      "artist": "The Example Band",
      "charter": "example-user",
      "year": 2026,
      "genre": 0,
      "tier": 2,
      "start": "guitar",
      "length": 184000,
      "license": "CC-BY-4.0",
      "source": "https://example.org/garage-sunrise",
      "files": [
        { "name": "song.brickchart", "size": 48213, "sha256": "<64 lowercase hex digits>" }
      ]
    }
  ]
}
```

- `slug`: 1 to 60 characters, `a-z`, `0-9` and single hyphens between them.
- `base`: the 8 hex digits of the official song, or `null`.
- `files`: names only from the table at the top. A file's address is `songs/<slug>/<name>` beside `catalog.json`.

The app downloads over HTTPS from that one address, never from a link in the catalogue, and checks each size and hash
before a song enters the library.
