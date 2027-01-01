#!/bin/sh
# Firefox harness (chạy từ /opt/apps/org.mozilla.firefox/run.sh khi shell đã nhả DRM).
# Chế độ qua $BASE/mode: phone (mặc định — điện thoại responsive) | kiosk | window.
# Biến thể X qua $BASE/variant: xorg-shadow | xorg-glamor | xorg-plain | xorg-swcursor | xvfb | weston.
#
# Chế độ phone (UI Firefox bằng Rust + thành phần giao diện của OS NovaLinux):
#   - firefox-ui (tools/firefox-rs: Rust + cầu C ffx.c, liên kết nova_ui_x11,
#     nova-kb, nova-clipboard, nova-status, nova-home-indicator) vẽ thanh trạng
#     thái OS, dải an toàn + pill Home, bàn phím OS (Telex VI, trang 123,
#     clipboard, toolbar) và toàn bộ giao diện kiểu Firefox Android (Fenix):
#     Trang chủ, thanh trên/dưới khi duyệt, menu dưới, Cài đặt, khay thẻ.
#     Cửa sổ chrome của Firefox bị ẩn (userChrome.css); nội dung Gecko do
#     firefox-ui điều khiển qua Marionette (cổng 2828, --marionette
#     -remote-allow-system-access): tab, điều hướng, tiêu đề, back/forward.
#     Cửa sổ Firefox nằm giữa thanh trên và thanh dưới: (0,228) 1080x1812
#     (hoặc 1080x1248 khi bàn phím OS 1080x792 tại y=1476 hiện).
#   - nova-touch: đọc trực tiếp touchscreen (EVIOCGRAB) rồi dùng nova-gesture.c
#     (Home/Recents/Control Center/Back/đổi app theo vùng + ngưỡng + gesture.conf
#     của OS) và nova-scroll.c (slop, khoá trục, quán tính) -> XTest: chạm
#     trang = click, kéo dọc = bánh xe có quán tính; chạm vùng UI = chuột.
#     Home/Recents/Control Center/đổi app ghi /opt/state/after_app rồi run.stop
#     để shell OS mở đúng màn hình sau khi app thoát.
#   - Bàn phím/chuột ảo Phase 0 (nb_helper/vtouch) chỉ bật khi có file $BASE/use_helper.
# Khởi động nhanh: chờ Xorg sẵn sàng bằng poll (không sleep 4), 1 lệnh xrandr gộp,
# không chờ helper, Firefox bật ngay; watcher nhẹ (1 lần search xdotool mỗi vòng).
BASE=/opt/state/novabrowser-gecko
ROOT=/opt/geckoroot
LOG=$BASE/run.log
exec >>"$LOG" 2>&1
VARIANT=$(cat "$BASE/variant" 2>/dev/null || echo xorg-shadow)
URL=$(cat "$BASE/url" 2>/dev/null || echo https://example.com)
MODE=$(cat "$BASE/mode" 2>/dev/null || echo phone)
# Chế độ phone: UI Rust tự điều hướng khi người dùng chạm lối tắt/địa chỉ nên
# tab đầu của Firefox phải trống (about:blank). Trước đây Firefox nạp sẵn
# "$URL" (Wikipedia) nên người dùng thấy vào Wikipedia trước rồi mới chuyển
# hướng sang trang muốn truy cập. Kiosk/window (kiểm thử) vẫn mở "$URL".
START_URL="$URL"
if [ "$MODE" = phone ]; then START_URL="about:blank"; fi
rm -f "$BASE/run.stop" "$BASE/run.lock"
touch "$BASE/run.lock"
echo "=== run mode=$MODE variant=$VARIANT url=$URL start_url=$START_URL : $(date +%s.%N)"
T0=$(date +%s.%N)

mountpoint -q $ROOT/proc || mount -t proc proc $ROOT/proc
mountpoint -q $ROOT/sys || mount -t sysfs sysfs $ROOT/sys
mountpoint -q $ROOT/opt/state || mount --bind /opt/state $ROOT/opt/state

# /dev tối thiểu cho chroot: KHÔNG bind /dev/video*.
# Trên máy này /dev/video* là node Venus (msm_vidc): open() gọi
# request_firmware(venus firmware) — firmware không có trên NovaLinux nên
# open() của thread chính Firefox bị treo ~145 s (và kill -9 lúc đó có
# thể làm kernel reboot). Chỉ bind những node Xorg/Firefox thực sự cần.
setup_dev() {
    umount -l $ROOT/dev/pts 2>/dev/null
    umount -l $ROOT/dev/shm 2>/dev/null
    umount -l $ROOT/dev 2>/dev/null
    mkdir -p $ROOT/dev
    mount -t tmpfs -o mode=755,size=16m tmpfs $ROOT/dev
    mkdir -p $ROOT/dev/pts $ROOT/dev/shm $ROOT/dev/dri $ROOT/dev/input $ROOT/dev/snd $ROOT/dev/net
    for n in null zero full random urandom tty console ptmx uinput; do
        if [ -e "/dev/$n" ]; then
            touch "$ROOT/dev/$n"
            mount --bind "/dev/$n" "$ROOT/dev/$n" 2>/dev/null
        fi
    done
    mount --bind /dev/pts $ROOT/dev/pts
    mount -t tmpfs -o mode=1777,size=64m tmpfs $ROOT/dev/shm
    mount --bind /dev/dri $ROOT/dev/dri
    mount --bind /dev/input $ROOT/dev/input
    [ -d /dev/snd ] && mount --bind /dev/snd $ROOT/dev/snd 2>/dev/null
    [ -e /dev/net/tun ] && { touch $ROOT/dev/net/tun; mount --bind /dev/net/tun $ROOT/dev/net/tun 2>/dev/null; }
    chmod 666 $ROOT/dev/null $ROOT/dev/uinput $ROOT/dev/ptmx 2>/dev/null
    ln -sf /proc/self/fd $ROOT/dev/fd
    ln -sf /proc/self/fd/0 $ROOT/dev/stdin
    ln -sf /proc/self/fd/1 $ROOT/dev/stdout
    ln -sf /proc/self/fd/2 $ROOT/dev/stderr
    echo "DEV restricted: $(ls $ROOT/dev | tr '\n' ' ') video_nodes=$(ls $ROOT/dev/video* 2>/dev/null | wc -l)"
}
setup_dev

cleanup() {
    echo "--- cleanup $(date +%s.%N)"
    # Gửi quit cho nb_helper TRƯỚC khi kill nó: nếu không, mở FIFO ghi sẽ block
    # vô hạn (không còn reader) → harness không thoát → shell kẹt wait_foreground.
    if [ -p "$BASE/osk.fifo" ]; then
        printf 'quit\n' > "$BASE/osk.fifo" 2>/dev/null
    fi
    [ -n "$GPID" ] && kill $GPID 2>/dev/null
    [ -n "$KPID" ] && kill $KPID 2>/dev/null
    [ -n "$TPID" ] && kill $TPID 2>/dev/null
    [ -n "$WPID" ] && kill $WPID 2>/dev/null
    # Đóng Firefox mềm trước (SIGTERM, chờ tối đa 4 s) để nó lưu startupCache;
    # kill -9 ngay làm cache mất → lần khởi động sau chậm hơn.
    if [ -n "$FPID" ] && kill -0 $FPID 2>/dev/null; then
        kill $FPID 2>/dev/null
        i=0
        while [ $i -lt 40 ] && kill -0 $FPID 2>/dev/null; do sleep 0.1; i=$((i+1)); done
        kill -0 $FPID 2>/dev/null && kill -9 $FPID 2>/dev/null
    fi
    for p in $(ps | grep -E 'firefox-esr|firefox-bin' | grep -v grep | awk '{print $1}'); do
        kill -9 "$p" 2>/dev/null
    done
    # Xorg: TERM rồi CHỜ THOÁT HẲN trước khi harness trả quyền cho nova-shell.
    # Nếu Xorg còn giữ DRM master khi shell drm_init() -> SETCRTC EACCES (stage=7).
    if [ -n "$XPID" ] && kill -0 $XPID 2>/dev/null; then
        kill $XPID 2>/dev/null
        i=0
        while [ $i -lt 60 ] && kill -0 $XPID 2>/dev/null; do sleep 0.05; i=$((i+1)); done
        if kill -0 $XPID 2>/dev/null; then
            kill -9 $XPID 2>/dev/null
            i=0
            while [ $i -lt 60 ] && kill -0 $XPID 2>/dev/null; do sleep 0.05; i=$((i+1)); done
        fi
    fi
    [ -n "$CPID" ] && kill $CPID 2>/dev/null
    [ -n "$HPID" ] && kill $HPID 2>/dev/null
    [ -n "$VPID" ] && kill $VPID 2>/dev/null
    rm -f /tmp/vtouch
    for p in $(ps | grep -E 'Xorg :0|Xorg :1|Xvfb :1|weston|nb_helper daemon|nova-phone|firefox-ui|nova-touch|nova-clipboardd' | grep -v grep | awk '{print $1}'); do
        kill -9 "$p" 2>/dev/null
    done
    rm -f "$BASE/osk.fifo" "$BASE/osk.fifo.nodes" "$BASE/run.lock"
    echo "=== done $(date +%s.%N)"
}

for p in $(ps | grep -E 'Xorg :0|Xvfb :1|weston|firefox-esr|nb_helper daemon|nova-phone|firefox-ui|nova-touch|nova-clipboardd' | grep -v grep | awk '{print $1}'); do
    kill -9 "$p" 2>/dev/null
done
rm -f $ROOT/tmp/.X0-lock $ROOT/tmp/.X1-lock $ROOT/tmp/.X11-unix/X0 $ROOT/tmp/.X11-unix/X1
mkdir -p $ROOT/tmp/xdg
chmod 700 $ROOT/tmp/xdg
sleep 0.15

# Helper Phase 0 (nb_helper uinput + vtouch) chỉ bật khi có $BASE/use_helper.
# Chế độ phone không cần: matchbox-keyboard gõ bằng XTest (fakekey).
KB=""
MS=""
UT=""
HPID=""
VPID=""
if [ -e "$BASE/use_helper" ]; then
    rm -f "$BASE/osk.fifo" "$BASE/osk.fifo.nodes"
    mkfifo "$BASE/osk.fifo"
    chroot $ROOT /usr/local/bin/nb_helper daemon /opt/state/novabrowser-gecko/osk.fifo &
    HPID=$!
    i=0
    while [ ! -s "$BASE/osk.fifo.nodes" ] && [ $i -lt 30 ]; do sleep 0.05; i=$((i+1)); done
    KB=$(sed -n 's/.*KB=\([^ ]*\).*/\1/p' "$BASE/osk.fifo.nodes" 2>/dev/null)
    MS=$(sed -n 's/.*MOUSE=\([^ ]*\).*/\1/p' "$BASE/osk.fifo.nodes" 2>/dev/null)
    if [ -x "$BASE/vtouch" ]; then
        "$BASE/vtouch" > "$BASE/vtouch.log" 2>&1 &
        VPID=$!
        i=0
        while [ $i -lt 30 ] && [ -z "$UT" ]; do
            for ev in /sys/class/input/event*/device/name; do
                if [ "$(cat "$ev" 2>/dev/null)" = "NovaVirtualTouch" ]; then
                    d=$(dirname "$(dirname "$ev")")
                    UT="/dev/input/$(basename "$d")"
                fi
            done
            sleep 0.05; i=$((i+1))
        done
    fi
fi
TOUCH=""
for ev in /sys/class/input/event*/device/name; do
    if [ "$(cat "$ev" 2>/dev/null)" = "NVTCapacitiveTouchScreen" ]; then
        d=$(dirname "$(dirname "$ev")")
        TOUCH="/dev/input/$(basename "$d")"
    fi
done
if [ -z "$TOUCH" ]; then TOUCH=/dev/input/event1; fi
echo "nodes KB=$KB MS=$MS TOUCH=$TOUCH UT=$UT helper=$HPID"

XPID=""
FPID=""
WPID=""
GPID=""
KPID=""
TPID=""
DISP=""
ENVEXTRA=""
IMENV=""

write_xorg_conf() {
    CONF="$BASE/xorg.conf"
    cat > "$CONF" <<EOF
Section "ServerFlags"
    Option "AutoAddDevices" "false"
EndSection
Section "Device"
    Identifier "ms"
    Driver "modesetting"
    Option "AccelMethod" "$1"
    Option "ShadowFB" "$2"
    Option "SWcursor" "$3"
    Option "PageFlip" "false"
EndSection
Section "Monitor"
    Identifier "mon"
    Option "Primary" "true"
EndSection
Section "Screen"
    Identifier "screen"
    Device "ms"
    Monitor "mon"
    DefaultDepth 24
    SubSection "Display"
        Depth 24
        Modes "1080x2340"
    EndSubSection
EndSection
Section "InputDevice"
    Identifier "touch"
    Driver "evdev"
    Option "Device" "$TOUCH"
    Option "CorePointer" "true"
EndSection
EOF
    if [ -n "$KB" ]; then
        cat >> "$CONF" <<EOF
Section "InputDevice"
    Identifier "oskbd"
    Driver "evdev"
    Option "Device" "$KB"
    Option "CoreKeyboard" "true"
EndSection
EOF
    fi
    if [ -n "$MS" ]; then
        cat >> "$CONF" <<EOF
Section "InputDevice"
    Identifier "osmouse"
    Driver "evdev"
    Option "Device" "$MS"
EndSection
EOF
    fi
    if [ -n "$UT" ]; then
        cat >> "$CONF" <<EOF
Section "InputDevice"
    Identifier "utouch"
    Driver "evdev"
    Option "Device" "$UT"
    Option "SendCoreEvents" "true"
EndSection
EOF
    fi
    cat >> "$CONF" <<EOF
Section "ServerLayout"
    Identifier "layout"
    Screen "screen"
    InputDevice "touch" "CorePointer"
EOF
    [ -n "$KB" ] && echo '    InputDevice "oskbd" "CoreKeyboard"' >> "$CONF"
    [ -n "$MS" ] && echo '    InputDevice "osmouse" "SendCoreEvents"' >> "$CONF"
    [ -n "$UT" ] && echo '    InputDevice "utouch" "SendCoreEvents"' >> "$CONF"
    echo 'EndSection' >> "$CONF"
}

# MSM kernel 4.14 phơi 2 output cùng lúc: DSI-1 (1080x2340, màn thật) và
# Virtual-1 (1792x1344). Root mặc định thành 1792x2340 và cửa sổ Firefox chỉ
# chiếm 972x1040. Tắt Virtual-1, ép fb 1080x2340 trong MỘT lệnh xrandr.
fix_layout() {
    Q=""
    XR="chroot $ROOT /usr/bin/env DISPLAY=:0 /usr/bin/xrandr"
    for i in 1 2 3 4; do
        $XR --output DSI-1 --mode 1080x2340x60x183257 --pos 0x0 --primary \
            --output Virtual-1 --off --fb 1080x2340 >/dev/null 2>&1
        Q=$($XR --query 2>/dev/null | sed -n 's/^Screen 0:.*current \([0-9]*\) x \([0-9]*\).*/\1x\2/p')
        [ "$Q" = "1080x2340" ] && break
        sleep 0.15
    done
    echo "XRANDR screen=$Q at $(date +%s.%N)"
}

# Poll tới khi Xorg nhận kết nối (xrandr --query OK) thay vì sleep 4 cố định.
start_xorg() {
    DISP=":0"
    chroot $ROOT /usr/bin/Xorg :0 -config /opt/state/novabrowser-gecko/xorg.conf \
        -noreset -nolisten tcp -sharevts -novtswitch \
        -logfile /opt/state/novabrowser-gecko/xorg-live.log &
    XPID=$!
    i=0
    ready=""
    while [ $i -lt 200 ]; do
        if ! kill -0 $XPID 2>/dev/null; then
            echo "XORG_DIED at $(date +%s.%N)"
            tail -25 "$BASE/xorg-live.log"
            cleanup
            exit 1
        fi
        if chroot $ROOT /usr/bin/env DISPLAY=:0 /usr/bin/xrandr --query >/dev/null 2>&1; then
            ready=1
            break
        fi
        sleep 0.04; i=$((i+1))
    done
    if [ -z "$ready" ]; then
        echo "XORG_NOT_READY after $i tries"
        tail -25 "$BASE/xorg-live.log"
        cleanup
        exit 1
    fi
    echo "XORG_OK pid=$XPID at $(date +%s.%N)"
    fix_layout
}

case "$VARIANT" in
    xorg-shadow)    write_xorg_conf none true true;   start_xorg ;;
    xorg-glamor)    write_xorg_conf glamor true true; start_xorg ;;
    xorg-plain)     write_xorg_conf none false true;  start_xorg ;;
    xorg-swcursor)  write_xorg_conf none false false; start_xorg ;;
    xvfb)
        DISP=":1"
        chroot $ROOT /usr/bin/Xvfb :1 -screen 0 1080x2340x24 -nolisten tcp -ac -dpi 96 &
        XPID=$!
        i=0
        while [ $i -lt 100 ] && ! chroot $ROOT /usr/bin/env DISPLAY=:1 /usr/bin/xrandr --query >/dev/null 2>&1; do
            kill -0 $XPID 2>/dev/null || break
            sleep 0.05; i=$((i+1))
        done
        if ! kill -0 $XPID 2>/dev/null; then
            echo "XVFB_DIED at $(date)"
            cleanup
            exit 1
        fi
        echo "XVFB_OK pid=$XPID at $(date +%s.%N)"
        ;;
    weston)
        cat > "$BASE/weston.ini" <<EOF
[core]
xwayland=true
idle-time=0
[shell]
kiosk-shell.so
EOF
        chroot $ROOT /usr/bin/env XDG_RUNTIME_DIR=/tmp/xdg LIBSEAT_BACKEND=noop \
            WESTON_CONFIG_FILE=/opt/state/novabrowser-gecko/weston.ini \
            /usr/bin/weston --backend=drm-backend.so --renderer=pixman --socket=wayland-0 \
            --seat=seat0 --log=/opt/state/novabrowser-gecko/weston.log &
        XPID=$!
        sleep 2
        if ! kill -0 $XPID 2>/dev/null; then
            echo "WESTON_DIED at $(date)"
            tail -25 "$BASE/weston.log"
            cleanup
            exit 1
        fi
        echo "WESTON_OK pid=$XPID at $(date +%s.%N)"
        ;;
    *)
        echo "unknown variant $VARIANT"; cleanup; exit 1 ;;
esac

# Firefox ESR on this device currently runs through GTK/X11. Start one
# session-scoped OS clipboard bridge after Xorg is ready and before Gecko;
# it shares /opt/state with every NovaLinux app and is stopped in cleanup.
CPID=""
if [ "$VARIANT" != weston ] && [ -x "$BASE/nova-clipboardd" ]; then
    chroot $ROOT /usr/bin/env DISPLAY=$DISP \\
        /opt/state/novabrowser-gecko/nova-clipboardd \\
        > "$BASE/clipboardd.log" 2>&1 &
    CPID=$!
    i=0
    while [ $i -lt 30 ] && ! grep -q 'READY' "$BASE/clipboardd.log" 2>/dev/null; do
        kill -0 "$CPID" 2>/dev/null || break
        sleep 0.05; i=$((i+1))
    done
    echo "CLIPBOARDD pid=$CPID ready=$(grep -c READY "$BASE/clipboardd.log" 2>/dev/null || echo 0)"
fi

if [ "$VARIANT" = weston ]; then
    ENVEXTRA="MOZ_ENABLE_WAYLAND=1 WAYLAND_DISPLAY=wayland-0 XDG_RUNTIME_DIR=/tmp/xdg"
else
    ENVEXTRA="MOZ_ENABLE_WAYLAND=0 DISPLAY=$DISP"
fi

WIN_W=1080
WIN_H=2340
BAR_H=0
MARIONETTE=""
FF_W=$WIN_W
FF_H=$WIN_H
if [ "$MODE" = phone ]; then
    # Cửa sổ Firefox do firefox-ui (UI Rust) đặt hình học: (0,228) 1080x1812
    # khi duyệt trang, co còn 1080x1248 khi bàn phím OS hiện; chrome Firefox
    # ẩn bằng userChrome.css. --width/--height ban đầu tính theo CSS px (~2.143).
    # Marionette (cổng 2828) là kênh điều khiển tab/điều hướng của firefox-ui.
    WIN_H=2196
    BAR_H=72
    IMENV=""
    MARIONETTE="--marionette -remote-allow-system-access"
    FF_W=504
    FF_H=1025
fi

# Cảm ứng -> cử chỉ/cuộn OS + XTest, thanh trạng thái + pill Home + bàn phím
# hệ thống OS (chỉ X11, chế độ phone).
if [ "$VARIANT" != weston ] && [ "$MODE" = phone ]; then
    if [ -x "$BASE/nova-touch" ]; then
        rm -f "$BASE/touch.log"
        chroot $ROOT /usr/bin/env DISPLAY=$DISP \
            /opt/state/novabrowser-gecko/nova-touch \
            /dev/input/event1 /opt/state/novabrowser-gecko/touch.log \
            /opt/state/novabrowser-gecko/run.stop \
            > "$BASE/touch.err" 2>&1 &
        TPID=$!
    fi
    if [ -x "$BASE/firefox-ui" ]; then
        rm -f "$BASE/gesture.log"
        chroot $ROOT /usr/bin/env DISPLAY=$DISP \
            /opt/state/novabrowser-gecko/firefox-ui \
            /opt/state/novabrowser-gecko/run.stop \
            /opt/state/novabrowser-gecko/gesture.log \
            > "$BASE/phone.err" 2>&1 &
        GPID=$!
    fi
fi

# mode: phone (mặc định, UI Firefox Rust + chrome ẩn) | window
# (UI Firefox nguyên bản 1080x2340) | kiosk (không chrome, full 1080x2340).
if [ "$MODE" = kiosk ]; then
    WIN_W=1080; WIN_H=2340
    # shellcheck disable=SC2086
    chroot $ROOT /usr/bin/env HOME=/opt/state/novabrowser-gecko $ENVEXTRA \
        MOZ_X11_EGL=0 LIBGL_ALWAYS_SOFTWARE=1 GDK_BACKEND=x11 NO_AT_BRIDGE=1 \
        DBUS_SESSION_BUS_ADDRESS=disabled: \
        /usr/bin/firefox-esr --no-remote --profile /opt/state/novabrowser-gecko/profile \
        --kiosk "$URL" > "$BASE/ff.err" 2>&1 &
else
    # shellcheck disable=SC2086
    chroot $ROOT /usr/bin/env HOME=/opt/state/novabrowser-gecko $ENVEXTRA \
        MOZ_X11_EGL=0 LIBGL_ALWAYS_SOFTWARE=1 GDK_BACKEND=x11 NO_AT_BRIDGE=1 \
        DBUS_SESSION_BUS_ADDRESS=disabled: $IMENV \
        /usr/bin/firefox-esr --no-remote $MARIONETTE --profile /opt/state/novabrowser-gecko/profile \
        --width $FF_W --height $FF_H "$START_URL" > "$BASE/ff.err" 2>&1 &
fi
FPID=$!
echo "FIREFOX_START pid=$FPID at $(date +%s.%N) mode=$MODE ${WIN_W}x${WIN_H} url=$START_URL"

# Watcher nhẹ: ghi mốc cửa sổ Firefox, ép kích thước nếu Firefox không tự đặt
# (không có WM nên kiosk/fullsize EWMH không tự phủ), theo dõi tiêu đề trang.
if [ "$VARIANT" != weston ]; then
    (
        fitted=""
        lastname=""
        n=0
        while [ ! -e "$BASE/run.stop" ] && kill -0 $FPID 2>/dev/null && [ $n -lt 36000 ]; do
            n=$((n+1))
            if [ -n "$fitted" ]; then
                nm=$(chroot $ROOT /usr/bin/env DISPLAY=$DISP /usr/bin/xdotool getwindowname "$fitted" 2>/dev/null)
                if [ -n "$nm" ] && [ "$nm" != "$lastname" ]; then
                    echo "WIN id=$fitted at $(date +%s.%N) name=\"$nm\""
                    lastname="$nm"
                fi
                sleep 0.35
                continue
            fi
            ids=$(chroot $ROOT /usr/bin/env DISPLAY=$DISP /usr/bin/xdotool search --onlyvisible --class firefox-esr 2>/dev/null)
            for id in $ids; do
                geo=$(chroot $ROOT /usr/bin/env DISPLAY=$DISP /usr/bin/xdotool getwindowgeometry --shell "$id" 2>/dev/null \
                    | grep -E '^(WIDTH|HEIGHT)=' | tr '\n' ' ')
                gw=$(printf '%s' "$geo" | sed -n 's/.*WIDTH=\([0-9]*\).*/\1/p')
                gh=$(printf '%s' "$geo" | sed -n 's/.*HEIGHT=\([0-9]*\).*/\1/p')
                [ -z "$gw" ] && continue
                if [ "$gw" -lt 50 ] || [ "$gh" -lt 50 ]; then continue; fi
                if [ "$MODE" != phone ]; then
                    if [ "$gw" != "$WIN_W" ] || [ "$gh" != "$WIN_H" ]; then
                        chroot $ROOT /usr/bin/env DISPLAY=$DISP /usr/bin/xdotool windowsize "$id" $WIN_W $WIN_H >/dev/null 2>&1
                        chroot $ROOT /usr/bin/env DISPLAY=$DISP /usr/bin/xdotool windowmove "$id" 0 0 >/dev/null 2>&1
                        echo "FIT id=$id at $(date +%s.%N) $geo -> ${WIN_W}x${WIN_H}+0+0"
                    else
                        echo "FIT id=$id at $(date +%s.%N) already ${WIN_W}x${WIN_H}"
                    fi
                fi
                # phone: firefox-ui sở hữu hình học Firefox (giữa thanh trên/dưới
                # của UI Rust và bàn phím OS); watcher chỉ ghi tên cửa sổ.
                fitted="$id"
                nm=$(chroot $ROOT /usr/bin/env DISPLAY=$DISP /usr/bin/xdotool getwindowname "$id" 2>/dev/null)
                if [ -n "$nm" ]; then
                    echo "WIN id=$id at $(date +%s.%N) name=\"$nm\""
                    lastname="$nm"
                fi
                break
            done
            [ -n "$fitted" ] && sleep 0.35 || sleep 0.15
        done
    ) &
    WPID=$!
else
    WPID=""
fi

# Chờ tới khi run.stop (cử chỉ Home) HOẶC Firefox tự thoát (menu Thoát / đóng cửa sổ).
i=0
while [ ! -e "$BASE/run.stop" ] && kill -0 $FPID 2>/dev/null && [ $i -lt 72000 ]; do
    sleep 0.1; i=$((i+1))
done
if [ -e "$BASE/run.stop" ]; then
    echo "=== stop requested by run.stop at $(date +%s.%N)"
else
    echo "=== firefox exited at $(date +%s.%N)"
fi
cleanup
exit 0
