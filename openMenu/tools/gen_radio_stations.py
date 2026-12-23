#!/usr/bin/env python3
"""Makes src/openmenu/src/backend/radio_stations.inc, the web radio's station list, from dcplaya's station files.

    python3 gen_radio_stations.py <dcplaya>/dist/stations

The folder has IDX.TXT ("G <genre> <count> <file>", or a G line without a file and its parts as "P <from to> <count> <file>") and one M3U a
file ("#EXTINF:0,<name>" and "/http/<host/path><endpath><force-mp3>"). The list is one text: a line "\\1<genre>", then a line a station,
"<name>\\t<host/path>" (all of them http). Collected by enfilade for https://github.com/enfilade99/dcplaya.
"""
import html, os, re, sys, unicodedata

def clean(name):
    name = html.unescape(name.replace("\\", ""))
    out = ""
    for c in name:
        if 32 <= ord(c) < 127 or 160 <= ord(c) <= 255:  # what the BIOS font has
            out += c
        else:
            out += "".join(d for d in unicodedata.normalize("NFKD", c) if 32 <= ord(d) < 127)
    return re.sub(r"\s+", " ", out).strip(" -|/")

def main(folder):
    genres, seen, dropped = [], set(), 0
    for line in open(os.path.join(folder, "IDX.TXT"), encoding="latin-1"):
        f = line.rstrip("\r\n").split("\t")
        if f[0] == "G":
            genres.append((f[1], []))
        name = f[3] if len(f) > 3 else ""
        if not name:
            continue
        lines = open(os.path.join(folder, name), encoding="utf-8", errors="replace").read().splitlines()
        for info, path in zip(lines, lines[1:]):
            if not info.startswith("#EXTINF") or not path.startswith("/http/"):
                continue
            url = re.sub(r"<.*", "", path[6:]).strip()
            title = clean(info.split(",", 1)[1])
            # one entry a stream; no video, AAC or Ogg (the player decodes MP3 only)
            if not title or url in seen or re.search(r"\.(nsv|aac|ogg|m3u8)$", url, re.I) or len(url) > 200:
                dropped += 1
                continue
            seen.add(url)
            genres[-1][1].append((title[:44], url))
    out = ["/* Made by tools/gen_radio_stations.py from dcplaya's station files (collected by enfilade): do not edit. */"]
    total = 0
    def quote(s):
        return "".join("\\\\" if c == "\\" else '\\"' if c == '"' else c if 32 <= ord(c) < 127 and c != "?" else "\\%03o" % ord(c) for c in s)
    for genre, items in genres:
        items.sort(key=lambda i: (i[0].lower(), i[1]))
        out.append('"\\001%s\\n"' % quote(genre))
        for title, url in items:
            out.append('"%s\\t%s\\n"' % (quote(title), quote(url)))
            total += len(title) + len(url) + 2
    path = os.path.join(os.path.dirname(os.path.abspath(__file__)), "../src/openmenu/src/backend/radio_stations.inc")
    open(path, "w").write("\n".join(out) + "\n")
    print("%d stations in %d genres, %d bytes, %d left out" % (sum(len(i) for _, i in genres), len(genres), total, dropped))

main(sys.argv[1])
