#!/bin/bash
# adpcm.h against ffmpeg's Yamaha ADPCM decoder. Needs gcc, ffmpeg.
cd "$(dirname "$0")/.." || exit 1
T=$(mktemp -d)
printf '#include <stdio.h>\n#include "backend/adpcm.h"\nint main(void) { adpcm s = {0, 127}; int c; while ((c = getchar()) != EOF) for (int k = 0; k < 2; k++) { short v = (short)adpcm_next(&s, k ? c >> 4 : c & 15); fwrite(&v, 2, 1, stdout); } return 0; }\n' > "$T/t.c"
gcc -Wall -Wextra -Isrc "$T/t.c" -o "$T/t" || exit 1
ffmpeg -loglevel error -f lavfi -i "aevalsrc='0.9*sin(2*PI*(100+400*t)*t)':d=5:s=44100" -c:a adpcm_yamaha -block_size 1024 "$T/a.wav"
ffmpeg -loglevel error -i "$T/a.wav" -c copy -f data -map 0:a "$T/a.adp"
ffmpeg -loglevel error -i "$T/a.wav" -f s16le "$T/want.raw"
"$T/t" < "$T/a.adp" > "$T/got.raw"; cmp "$T/got.raw" "$T/want.raw" && [ -s "$T/got.raw" ] && echo "adpcm ok"
