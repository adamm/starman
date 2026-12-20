#!/bin/bash
# Convert a recording to what the modem easter egg plays when a person answers.
#
# It's trimmed, with a short fade so that it doesn't click.  The speaker can barely play anything
# below its resonance at 800 Hz, which would only take up room, so it's removed.  The rest is made
# evenly loud, bright, and a little overdriven, to carry on such a small speaker.
#
# Usage: ./make-voice.sh <recording>    (needs ffmpeg)

set -e
here="$(dirname "$0")"
out="$here/main/assets/hello.raw"

if [ ! -f "$1" ]; then
    echo "Usage: $0 <recording>" >&2
    exit 1
fi

temp="$(mktemp -t voice)"
work="$temp.wav"
trap 'rm -f "$temp" "$work"' EXIT
trim="silenceremove=start_periods=1:start_threshold=-40dB:start_silence=0.05"

# Trimming only works on the beginning, so reverse it to trim the end.
ffmpeg -loglevel error -y -i "$1" -ac 1 -af "
    highpass=f=600, highpass=f=600, highpass=f=600, lowpass=f=3400,
    $trim, areverse, $trim, afade=t=in:d=0.08, areverse, afade=t=in:d=0.01,
    speechnorm=peak=0.95:expansion=3:raise=0.001,
    acompressor=threshold=0.1:ratio=4:attack=5:release=80:makeup=3,
    equalizer=f=2000:t=o:w=2:g=10,
    volume=1.6, asoftclip=type=tanh:threshold=0.7:output=1,
    alimiter=limit=0.95:level=false,
    aresample=16000" -c:a pcm_f32le "$work"

# Then make it as loud as possible, with its peak just below full scale.
peak=$(ffmpeg -i "$work" -af volumedetect -f null - 2>&1 | sed -n 's/.*max_volume: \(.*\) dB/\1/p')
ffmpeg -loglevel error -y -i "$work" -af "volume=$(echo "-0.45 - ($peak)" | bc)dB" -f s16le "$out"

bytes=$(wc -c < "$out")
echo "Wrote $out: $((bytes / 32)) ms, $((bytes / 1024)) KB"
