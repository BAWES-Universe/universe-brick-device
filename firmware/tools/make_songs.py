#!/usr/bin/env python3
"""Pack songs for the Brick's Music screen into songs.bin (written to flash at 0x1030000).

    python make_songs.py FOLDER                        every MP3, M4A, WAV and FLAC in it, by file name
    python make_songs.py --list songs.txt --from DIR   the songs and titles the list names, in its order

A list line is `name = short title`. The name is looked for as DIR/name/audio.mp3, then DIR/name.mp3
(or .m4a, .wav, .flac), then DIR/name.

Each song becomes mono MP3 at 44,100 Hz and one steady bit rate, at about the same loudness. The tool
takes the best rate up to 64 kbit/s that fits; --kbps fixes it instead. It runs on Windows, macOS or
Linux with Python 3.8 or newer and ffmpeg, needs no admin rights (`pip install --user imageio-ffmpeg`
brings an ffmpeg), writes one local file, and uploads nothing.
"""
import argparse
import json
import re
import shutil
import struct
import subprocess
import sys
import tempfile
import unicodedata
import zlib
from pathlib import Path

# The pack, as main/core/pack.h reads it
MAGIC, VERSION = b"BRSG", 1
HEADER, ENTRY, TITLE, MAX_SONGS = 16, 64, 48, 100
LIMIT = 0xDD0000          # songs stay below this; the last 2 MB of storage are kept free
FLASH_AT = 0x1030000

KINDS = (".mp3", ".m4a", ".wav", ".flac")
AUTO_RATES = (64, 56, 48, 40, 32)                               # kbit/s, best first
ALL_RATES = (32, 40, 48, 56, 64, 80, 96, 112, 128)
HZ = 44100
LOUDNESS = -14.0          # LUFS
CEILING = 0.79            # no sample above this, -2 dB: MP3 coding adds a little back


class Trouble(Exception):
    pass


def find_ffmpeg():
    found = shutil.which("ffmpeg")
    if found:
        return found
    try:
        import imageio_ffmpeg
        return imageio_ffmpeg.get_ffmpeg_exe()
    except (ImportError, RuntimeError):
        raise Trouble("ffmpeg was not found. Run:  python -m pip install imageio-ffmpeg")


def run(args):
    done = subprocess.run(args, stdout=subprocess.PIPE, stderr=subprocess.PIPE,
                          encoding="utf-8", errors="replace")
    if done.returncode:
        tail = "\n".join(done.stderr.strip().splitlines()[-4:])
        raise Trouble("ffmpeg could not read or write a song:\n" + tail)
    return done.stdout, done.stderr


def clean_title(text):
    """Only the letters the Brick's font has (printable ASCII), on one line."""
    for old, new in (("\u2018", "'"), ("\u2019", "'"), ("\u201c", '"'), ("\u201d", '"'),
                     ("\u2013", "-"), ("\u2014", "-"), ("\u2026", "...")):
        text = text.replace(old, new)
    text = unicodedata.normalize("NFKD", text)
    text = "".join(c for c in text if " " <= c <= "~" or c.isspace())
    text = " ".join(text.split()).strip(" -_|:")
    return text[:TITLE - 1].rstrip()


def tag_title(ffmpeg, path):
    out, _ = run([ffmpeg, "-v", "error", "-i", str(path), "-f", "ffmetadata", "-"])
    for line in out.splitlines():
        if line.startswith("["):                # chapters and streams follow
            break
        if line.lower().startswith("title="):
            return re.sub(r"\\(.)", r"\1", line[6:])
    return ""


def measure(ffmpeg, path):
    """(seconds, integrated loudness in LUFS or None for silence)"""
    _, err = run([ffmpeg, "-hide_banner", "-nostats", "-i", str(path), "-map", "0:a:0", "-af",
                  "aformat=channel_layouts=mono,loudnorm=print_format=json", "-f", "null", "-"])
    length = re.search(r"Duration: (\d+):(\d\d):(\d\d(?:\.\d+)?)", err)
    report = re.search(r"\{[^{}]*\"input_i\"[^{}]*\}", err)
    if not length or not report:
        raise Trouble("could not measure " + path.name)
    seconds = int(length.group(1)) * 3600 + int(length.group(2)) * 60 + float(length.group(3))
    loud = float(json.loads(report.group(0))["input_i"])
    return seconds, loud if loud > -70 else None


def encode(ffmpeg, path, loud, kbps, out):
    gain = 0.0 if loud is None else max(-30.0, min(20.0, LOUDNESS - loud))
    filters = ("aformat=channel_layouts=mono,volume={:.2f}dB,aresample={},"
               "alimiter=limit={}:attack=5:release=50:level=false").format(gain, HZ, CEILING)
    run([ffmpeg, "-v", "error", "-y", "-i", str(path), "-map", "0:a:0", "-vn", "-af", filters,
         "-ac", "1", "-ar", str(HZ), "-c:a", "libmp3lame", "-b:a", "{}k".format(kbps),
         "-map_metadata", "-1", "-id3v2_version", "0", "-write_xing", "0", "-f", "mp3", str(out)])
    data = out.read_bytes()
    if not data:
        raise Trouble("nothing came out of " + path.name)
    return data


def songs_from_folder(folder):
    if not folder.is_dir():
        raise Trouble("{} is not a folder".format(folder))

    def natural(p):
        return [int(t) if t.isdigit() else t for t in re.split(r"(\d+)", p.name.lower())]

    found = sorted((p for p in folder.iterdir() if p.is_file() and p.suffix.lower() in KINDS), key=natural)
    if not found:
        raise Trouble("no MP3, M4A, WAV or FLAC files in {}".format(folder))
    return [(p, None, p.stem) for p in found]


def songs_from_list(listing, root):
    songs, missing = [], []
    for line in listing.read_text(encoding="utf-8-sig").splitlines():
        line = line.strip()
        if not line or line.startswith("#"):
            continue
        name, _, title = line.partition("=")
        name, title = name.strip(), title.strip()
        places = [root / name / "audio.mp3"] + [root / (name + kind) for kind in KINDS] + [root / name]
        path = next((p for p in places if p.is_file()), None)
        if path:
            songs.append((path, title or None, Path(name).stem))
        else:
            missing.append(name)
    if missing:
        raise Trouble("not found under {}:\n  {}".format(root, "\n  ".join(missing)))
    if not songs:
        raise Trouble("the list names no songs")
    return songs


def pack_size(lengths):
    size = HEADER + ENTRY * len(lengths)
    for n in lengths:
        size = (size + 3) // 4 * 4 + n
    return size


def build(entries):
    """entries: (title, seconds, data)"""
    at = HEADER + ENTRY * len(entries)
    table, body = b"", b""
    for title, seconds, data in entries:
        pad = -at % 4
        body += b"\0" * pad
        at += pad
        table += struct.pack("<48sIIII", title.encode("ascii"), at, len(data), int(round(seconds)),
                             zlib.crc32(data))
        body += data
        at += len(data)
    head = struct.pack("<4sHHII", MAGIC, VERSION, len(entries), at, zlib.crc32(table))
    return head + table + body


def clock(seconds):
    return "{}:{:02d}".format(int(seconds) // 60, int(seconds) % 60)


def too_big(songs, kbps):
    total = sum(s[1] for s in songs)
    lines = ["  {:>6}  {}".format(clock(s[1]), s[0]) for s in songs]
    fit = (LIMIT - HEADER - ENTRY * len(songs)) / (kbps * 125)
    return ("These songs do not fit. They are {} long; about {} fit at {} kbit/s.\n{}\n"
            "Take some out and run again. Nothing was written."
            .format(clock(total), clock(fit), kbps, "\n".join(lines)))


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("folder", nargs="?", type=Path, help="pack every song in this folder")
    ap.add_argument("--list", type=Path, help="pack the songs this list names")
    ap.add_argument("--from", dest="root", type=Path, help="where the list's songs are (default: beside it)")
    ap.add_argument("-o", "--out", type=Path, default=Path("songs.bin"))
    ap.add_argument("--kbps", type=int, choices=ALL_RATES, help="use this rate instead of choosing")
    args = ap.parse_args()
    if bool(args.folder) == bool(args.list):
        ap.error("give a folder, or --list")

    ffmpeg = find_ffmpeg()
    wanted = songs_from_list(args.list, args.root or args.list.parent) if args.list \
        else songs_from_folder(args.folder)
    if len(wanted) > MAX_SONGS:
        raise Trouble("{} songs; the Brick takes at most {}".format(len(wanted), MAX_SONGS))

    songs = []      # (title, seconds, loudness, path)
    for i, (path, title, stem) in enumerate(wanted, 1):
        print("Listening to {} of {}: {}".format(i, len(wanted), path.parent.name if path.stem == "audio" else path.name),
              flush=True)
        title = clean_title(title or tag_title(ffmpeg, path)) or clean_title(stem) or "Song {}".format(i)
        seconds, loud = measure(ffmpeg, path)
        songs.append((title, seconds, loud, path))

    total = sum(s[1] for s in songs)
    rates = (args.kbps,) if args.kbps else AUTO_RATES
    with tempfile.TemporaryDirectory() as tmp:
        for kbps in rates:
            if pack_size([int(s[1] * kbps * 125) for s in songs]) > LIMIT:
                continue                # plainly too big: do not spend time encoding it
            print("Converting at {} kbit/s...".format(kbps), flush=True)
            data = [encode(ffmpeg, s[3], s[2], kbps, Path(tmp) / "{}.mp3".format(i))
                    for i, s in enumerate(songs)]
            if pack_size([len(d) for d in data]) <= LIMIT:
                break
        else:
            raise Trouble(too_big(songs, rates[-1]))

    pack = build([(s[0], s[1], d) for s, d in zip(songs, data)])
    assert len(pack) <= LIMIT and len(pack) == pack_size([len(d) for d in data])
    part = args.out.with_name(args.out.name + ".part")
    part.write_bytes(pack)
    part.replace(args.out)

    print()
    for i, (s, d) in enumerate(zip(songs, data), 1):
        print("{:>3}. {:<28} {:>6} {:>10,} bytes".format(i, s[0], clock(s[1]), len(d)))
    print("\n{}: {} songs, {}, {} kbit/s mono, {:,} bytes (limit {:,}, {:,} to spare)."
          .format(args.out, len(songs), clock(total), kbps, len(pack), LIMIT, LIMIT - len(pack)))
    print("At this rate about {} of music fits.".format(clock((LIMIT - HEADER - ENTRY * len(songs)) / (kbps * 125))))
    print("It goes into the Brick's flash at 0x{:X}. This tool does not touch the board.".format(FLASH_AT))


if __name__ == "__main__":
    try:
        sys.stdout.reconfigure(errors="replace")
        main()
    except (Trouble, OSError) as e:
        print("\n{}".format(e), file=sys.stderr)
        sys.exit(1)
