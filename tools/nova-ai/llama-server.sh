#!/bin/sh
# Nova Native wrapper for llama-server.
# - Startup service passes no -m: pick the first GGUF model in /opt/model
#   (excluding mmproj), matching ai_agent.c find_model().
# - On-demand spawn from nova-ai already passes -m <model>: pass through.
# - /opt/state/ai_disabled disables the local AI runtime at boot.
if [ -e /opt/state/ai_disabled ]; then
    exit 0
fi
BIN=/usr/bin/llama-server.bin
[ -x "$BIN" ] || BIN=/opt/llama/llama-server
if [ ! -x "$BIN" ]; then
    echo "llama-server: runtime binary not found" >&2
    exit 1
fi
has_model=0
for a in "$@"; do
    case "$a" in
        -m|--model) has_model=1 ;;
    esac
done
if [ "$has_model" = 0 ]; then
    MODEL=""
    for f in /opt/model/*.gguf; do
        [ -f "$f" ] || continue
        case "${f##*/}" in
            *mmproj*) continue ;;
        esac
        MODEL="$f"
        break
    done
    if [ -z "$MODEL" ]; then
        echo "llama-server: no GGUF model in /opt/model" >&2
        exit 1
    fi
    exec "$BIN" -m "$MODEL" "$@"
fi
exec "$BIN" "$@"
