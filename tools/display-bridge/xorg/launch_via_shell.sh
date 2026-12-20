#!/bin/sh
# NovaBrowser Phase 0 — mở NovaBrowser qua shell (đúng luồng handoff):
#   gửi "screen apps" qua kênh debug của shell, chạm tile NovaBrowser,
#   chờ harness.sh (gọi từ /opt/apps/org.mozilla.firefox/run.sh) tạo run.lock.
# Dùng khi shell khỏe và đang giữ DRM. Nếu shell đã nhả DRM (hoặc chạy
# harness trực tiếp từ SSH) thì không cần script này.
BASE=/opt/state/novabrowser-gecko
CMD=/opt/state/debug/cmd
# Tile NovaBrowser trong app drawer của shell VQ (tools/shell-vq): lưới 4 cột,
# plate 166, gap 88, margin 76, row_h 296, y0 318; app index 14 -> hàng 3 cột 2
# => tâm (667, 1322) trên canvas 1080x2340. (Toạ độ cũ 667/1618 trúng tile
# Browser builtin nova-browser-c ở hàng 4 cột 3.)
TILE_X=${1:-667}
TILE_Y=${2:-1322}

SPID=$(ps | grep '[n]ova-shell' | awk '{print $1}' | head -1)
if [ -z "$SPID" ]; then echo "no nova-shell"; exit 1; fi
echo "shell pid=$SPID card0=$(ls -l /proc/$SPID/fd 2>/dev/null | grep -c 'dri/card0')"
if ! ls -l /proc/$SPID/fd 2>/dev/null | grep -q 'dri/card0'; then
    echo "shell không giữ card0 (đã nhả hoặc degraded)"
fi
i=0
while [ -e "$CMD" ] && [ $i -lt 50 ]; do sleep 0.1; i=$((i+1)); done
for k in 1 2 3; do
    printf 'screen apps\n' > "$CMD"
    i=0
    while [ -e "$CMD" ] && [ $i -lt 20 ]; do sleep 0.1; i=$((i+1)); done
    sleep 0.3
done
printf 'tap %s %s\n' "$TILE_X" "$TILE_Y" > "$CMD"
i=0; launched=0
while [ $i -lt 120 ]; do
    if [ -e "$BASE/run.lock" ]; then launched=1; break; fi
    sleep 0.1; i=$((i+1))
done
if [ $launched = 1 ]; then
    echo "LAUNCHED at $(date +%s.%N) tile=$TILE_X,$TILE_Y"
else
    echo "NOT launched tile=$TILE_X,$TILE_Y"
    rm -f "$CMD"
    exit 2
fi
