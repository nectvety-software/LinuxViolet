#!/bin/sh
# Read-only audio audit: sound cards, PCMs, mixer names, codec driver state.
DIR=$(cd "$(dirname "$0")" && pwd)
. "$DIR/common.sh"

section "sound cards"
[ -r /proc/asound/cards ] && cat /proc/asound/cards || say '(no /proc/asound)'
[ -r /proc/asound/pcm ] && { say '-- pcm'; head -n 25 /proc/asound/pcm; }
ls /dev/snd 2>/dev/null | head -n 20 || say '(no /dev/snd)'

section "mixer controls (names only)"
if have tinymix; then
    tinymix 2>&1 | head -n 40 || true
else
    say '(tinymix missing)'
fi

section "codec / DSP dmesg"
dmesg_grep 'wcd937|tas2563|lpass|adsp|apr |pdr|q6|slimbus|soundwire'

section "playback state"
for st in /proc/asound/card*/pcm*p/sub*/status; do
    [ -r "$st" ] && printf '%s: %s\n' "$st" "$(head -n 2 "$st" | tr '\n' ' ')"
done

say ''
say 'AUDIT_AUDIO_DONE'
