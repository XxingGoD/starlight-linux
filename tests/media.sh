#!/usr/bin/env bash
# Offline, isolated command checks. An optional argument selects an exported bin directory.
set -euo pipefail
bin=$(realpath "${1:-$(dirname "$0")/../internal/presets/assets/bin}")
root=$(mktemp -d)
trap 'rm -rf -- "$root"' EXIT
cd "$root"
export HOME=$root XDG_CONFIG_HOME=$root/config XDG_CACHE_HOME=$root/cache TMPDIR=$root
unset WAYLAND_DISPLAY DISPLAY DBUS_SESSION_BUS_ADDRESS
expect_failure() { if "$@" >out 2>err; then echo "意外成功：$*" >&2; exit 1; fi; [[ -s err ]]; }
mkdir isolated
ln -s "$(command -v bash)" isolated/bash
for cmd in preview lsi media-info compressvideos video2gif satty-clipboard timer; do
    PATH=$root/isolated "$bin/$cmd" --help >out
    grep -q "$cmd" out
done
printf 'first line\n' >'a file'
seq 1 250 >>'a file'
"$bin/preview" 'a file' >out
[[ $(wc -l <out) == 200 && $(head -n1 out) == 'first line' ]]
expect_failure env PATH="$root/isolated" "$bin/preview" 'a file'
grep -q file err
expect_failure "$bin/preview" .
mkdir archives
tar -cf archives/list.tar 'a file'
python3 - <<'PY'
from zipfile import ZipFile
from pathlib import Path
with ZipFile('archives/list.zip', 'w') as archive:
    archive.write('a file')
for name, stream in [('page', b'BT /F1 12 Tf 10 20 Td (Media check) Tj ET'), ('scan', b'0 0 100 50 re f')]:
    data = bytearray(b'%PDF-1.4\n')
    offsets = []
    for obj in [b'<< /Type /Catalog /Pages 2 0 R >>',
                b'<< /Type /Pages /Kids [3 0 R] /Count 1 >>',
                b'<< /Type /Page /Parent 2 0 R /MediaBox [0 0 100 50] /Resources << /Font << /F1 4 0 R >> >> /Contents 5 0 R >>',
                b'<< /Type /Font /Subtype /Type1 /BaseFont /Helvetica >>',
                b'<< /Length %d >>\nstream\n%s\nendstream' % (len(stream), stream)]:
        offsets.append(len(data))
        data.extend(b'%d 0 obj\n%s\nendobj\n' % (len(offsets), obj))
    xref = len(data)
    data.extend(b'xref\n0 6\n0000000000 65535 f \n')
    for offset in offsets:
        data.extend(b'%010d 00000 n \n' % offset)
    data.extend(b'trailer\n<< /Size 6 /Root 1 0 R >>\nstartxref\n%d\n%%%%EOF\n' % xref)
    Path(name + '.pdf').write_bytes(data)
PY
rm 'a file'
for archive in archives/*; do
    [[ $("$bin/preview" "$archive") == 'a file' && ! -e 'a file' ]]
done
[[ $("$bin/preview" page.pdf) == *'Media check'* ]]
"$bin/preview" scan.pdf >out
[[ -s out ]]
mkdir images
ffmpeg -loglevel error -f lavfi -i testsrc=size=64x48:rate=8:duration=1 -f lavfi -i sine=duration=1 \
    -map 0:v -map 1:a -c:v libx264 -pix_fmt yuv420p -c:a aac './-example clip.mp4' \
    -map 0:v -frames:v 1 images/a.png -map 1:a sound.wav
cp sound.wav images/not-an-image
"$bin/lsi" -s 15x6 images >out
grep -q images/a.png out
if grep -q not-an-image out; then exit 1; fi
expect_failure "$bin/lsi" sound.wav
"$bin/preview" images/a.png >out
[[ -s out ]]
for path in sound.wav '-example clip.mp4'; do
    "$bin/preview" -- "$path" >out
    grep -q 'Duration' out
    "$bin/media-info" --json -- "$path" >info
    python3 -c 'import json; assert json.load(open("info"))["media"]["track"][0]["Duration"]'
done
cp -- '-example clip.mp4' another.mp4
"$bin/compressvideos" -q 30 -- '-example clip.mp4' another.mp4
probe() { ffprobe -v error -show_entries stream=codec_name -of csv=p=0 "$1"; }
for video in ./*.compressed.mp4; do [[ $(probe "$video") == $'h264\naac' ]]; done
"$bin/video2gif" -w 32 -r 4 -- '-example clip.mp4'
[[ $(probe './-example clip.gif') == gif ]]
[[ $(ffprobe -v error -show_entries stream=width,height,nb_frames -of csv=p=0 './-example clip.gif') == 32,24,4 ]]
printf 'keep' >existing
ln -s missing link
for cmd in compressvideos video2gif; do
    expect_failure "$bin/$cmd" -o existing another.mp4
    expect_failure "$bin/$cmd" -o link another.mp4
    expect_failure "$bin/$cmd" -o failed sound.wav
    [[ $(<existing) == keep && -L link && ! -e missing && ! -e failed ]]
    expect_failure env PATH="$root/isolated" "$bin/$cmd" another.mp4
    grep -q ffmpeg err
done
expect_failure "$bin/video2gif" -w 0 another.mp4
expect_failure "$bin/compressvideos" -q 52 another.mp4
[[ $("$bin/timer" 0.001s 'time is up') == 'time is up' ]]
expect_failure "$bin/timer" -1
expect_failure env PATH="$root/isolated" "$bin/timer" --notify 0
expect_failure "$bin/satty-clipboard"
grep -q Wayland err
echo 'PASS: offline media commands and output protection'
