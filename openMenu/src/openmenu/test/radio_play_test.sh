#!/bin/bash
# Plays the test station's streams with the real player and checks what would be heard. Needs gcc, python3 with numpy, ffmpeg.
cd "$(dirname "$0")/.." || exit 1
T=$(mktemp -d); trap 'kill $S 2>/dev/null' EXIT
gcc -std=gnu17 -O1 -g -Wall -fsanitize=${SAN:-address,undefined} -Itest/radio_stub -Isrc -Isrc/backend -I../bios_rom/include -I../../external/minimp3 test/radio_play_test.c src/backend/radio.c src/backend/heard.c \
    src/backend/radio_list.c src/backend/radio_proto.c -lpthread -lm -o "$T/play" || exit 1
ffmpeg -loglevel error -y -f lavfi -i "aevalsrc='0.4*sin(2*PI*(200+20*t)*t)|0.4*sin(2*PI*(900-9*t)*t)':d=40:s=44100" -b:a 128k "$T/a.mp3"
ffmpeg -loglevel error -y -i "$T/a.mp3" -f s16le "$T/a.raw"
python3 test/radio_server.py 8123 "$T/a.mp3" 128 & S=$!
sleep 0.5; fail=0
run() { # path, seconds, seconds of sound expected in one piece
    echo "--- $1"; "$T/play" "$([ -f "${1#/sd}" ] && echo "$1" || echo "127.0.0.1:8123$1")" $2 "$T/h.raw" $4 2>"$T/err" || { fail=1; cat "$T/err"; }
    python3 - "$T" "$3" <<'P' || fail=1
import sys, numpy as np
T, want = sys.argv[1], float(sys.argv[2])
a = np.fromfile(T + "/a.raw", "<i2").reshape(-1, 2).astype(float); h = np.fromfile(T + "/h.raw", "<i2").reshape(-1, 2).astype(float)
if want < 0: sys.exit(0) # only that it does not crash
if want == 0: sys.exit(0 if len(h) < 44100 * 3 else 1)
# where a piece of what is heard is in the file (the MP3 starts with some silence); everything after the start must follow
s = h[30000:34000, 0]
at = min(range(-6000, 6000), key=lambda k: np.abs(a[30000 + k:34000 + k, 0] - s).sum())
n = min(len(h), len(a) - max(at, 0)); d = np.abs(h[-min(at, 0):n] - a[max(at, 0):][:n + min(at, 0)]).max(axis=1)
bad = np.nonzero(d[3000:] > 40)[0] + 3000; good = (bad[0] if len(bad) else len(d)) / 44100
print("starts %d samples into the file, exact for %.2f s of %.2f" % (at, good, len(h) / 44100))
sys.exit(0 if good >= want else 1)
P
    [ $fail = 0 ] || { echo "FAILED"; tail -5 "$T/err"; exit 1; }
}
if [ -n "$1" ]; then run "$@"; exit; fi
# songs from the disc: all of it is heard, to the last sample; one with a tag and a picture's worth of bytes before the music
ffmpeg -loglevel error -y -i "$T/a.mp3" -t 7 -c copy -write_xing 0 -id3v2_version 0 "$T/s.mp3"; ffmpeg -loglevel error -y -i "$T/s.mp3" -f s16le "$T/s.raw"
python3 -c "import sys; d=open(sys.argv[1],'rb').read(); n=70000; open(sys.argv[2],'wb').write(b'ID3\3\0\0'+bytes([n>>21&127,n>>14&127,n>>7&127,n&127])+b'\xff\xfb\x90\0'*(n//4)+d+b'TAG'+bytes(125))" "$T/s.mp3" "$T/tag.mp3"
cp "$T/a.raw" "$T/a.full"; cp "$T/s.raw" "$T/a.raw"
run "$T/s.mp3" 10 6.9
run "$T/tag.mp3" 10 6.9
run "/sd$T/tag.mp3" 10 6.9
run "$T/s.mp3" 8 -1 zap
head -c 60000 /dev/zero > "$T/no.mp3"; run "$T/no.mp3" 3 0
cp "$T/a.full" "$T/a.raw"
run "/sd$T/a.mp3" 24 20 # read in halves of the ring
run /live 20 16
run /chunked 9 5
run /moved 9 5
run /plain 9 5
run /gap 24 7
run /drop 22 8
run /aac 3 0
run /gone 3 0
run /https 3 0
run /live 12 -1 zap
echo "radio_play_test ok"
