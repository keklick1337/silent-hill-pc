#!/usr/bin/env bash
# A light adb helper for debugging the game on a test phone (docs/DEVELOPMENT.md, section "Debugging on a phone").
#
#   shdbg.sh -s <serial> <subcommand> [args]
#
#   cmd "<console command>"     run console commands in the running game, print what they printed
#   shot <out.jpg> [width]      a screenshot, downscaled (default 540 px wide)
#   log [n] [pattern]           the last n lines (default 40) of the game's newest log, those matching pattern (grep -E)
#   start [game args...]        start the game afresh with the command inbox (and its log file) on
#   stop                        stop the game
#   status                      running or not, the installed version, the coop_status line
#   cfg-backup | cfg-restore    config.cfg and mods/load_order.json, byte for byte (kept in .tmp/shdbg/<serial>/)
#   tap <x> <y> | swipe <x1> <y1> <x2> <y2> [ms] | key <keycode>
#   install <apk>
#
# `cmd` goes through the game's command inbox (--command-inbox <dir>, engine/app/command_script.h): this script pushes
# <dir>/command.txt, the game runs it and writes <dir>/reply.txt. Nothing listens on a port. The game looks there only
# when started with that option, which Android passes from the launching intent only to a debuggable build; the
# folder is the app's own on the shared storage, which other apps cannot write. Only adb is used: no network.
set -euo pipefail

PKG=io.github.keklick1337.silenthillpc
ACTIVITY=.SilentHillActivity
FILES=/sdcard/Android/data/$PKG/files
INBOX=$FILES/debug
ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)"
# Serials this script refuses, one a line: phones that are not for tests (.tmp/ is ignored by git).
DENY="$ROOT/.tmp/shdbg/deny"

die() {
    echo "shdbg: $*" >&2
    exit 1
}

SERIAL=""
while [[ $# -gt 0 ]]; do
    case "$1" in
        -s) SERIAL="${2:-}"; shift 2 ;;
        -h|--help) sed -n '2,20p' "$0" | sed 's/^# \{0,1\}//'; exit 0 ;;
        *) break ;;
    esac
done
[[ -n "$SERIAL" ]] || die "give the phone: -s <serial>"
if [[ -f "$DENY" ]] && grep -qxF -- "$SERIAL" "$DENY"; then die "refused: $SERIAL is not a test phone ($DENY)"; fi
[[ $# -gt 0 ]] || die "no subcommand (-h lists them)"
SUB="$1"
shift

a() { adb -s "$SERIAL" "$@"; }
WORK="$ROOT/.tmp/shdbg/$SERIAL"

running() { a shell pidof "$PKG" >/dev/null 2>&1; }

# Runs the commands of "$1" through the inbox; prints the reply's lines. $2: seconds to wait (default 10).
run_cmd() {
    local text="$1" wait="${2:-10}" id tmp reply
    id="$(date +%s)-$$-$RANDOM"
    tmp="$(mktemp)"
    printf '#%s\n%s\n' "$id" "$text" >"$tmp"
    a shell rm -f "$INBOX/reply.txt" >/dev/null
    if ! a push "$tmp" "$INBOX/command.tmp" >/dev/null 2>&1; then
        rm -f "$tmp"
        die "cannot write $INBOX (shdbg start first)"
    fi
    rm -f "$tmp"
    a shell mv "$INBOX/command.tmp" "$INBOX/command.txt"
    local tries=$((wait * 4))
    for ((i = 0; i < tries; i++)); do
        reply="$(a exec-out cat "$INBOX/reply.txt" 2>/dev/null || true)"
        if [[ "$(head -n1 <<<"$reply")" == "#$id" && "$(tail -n1 <<<"$reply")" == "#end" ]]; then
            a shell rm -f "$INBOX/reply.txt" >/dev/null
            sed '1d;$d' <<<"$reply"
            return 0
        fi
        sleep 0.25
    done
    a shell rm -f "$INBOX/command.txt" >/dev/null
    echo "shdbg: no reply in ${wait} s (is the game running from shdbg start?)" >&2
    return 1
}

case "$SUB" in
    cmd)
        [[ $# -ge 1 ]] || die "cmd \"<console command>\""
        run_cmd "$*"
        ;;
    shot)
        [[ $# -ge 1 ]] || die "shot <out.jpg> [width]"
        out="$1" width="${2:-540}"
        png="$(mktemp --suffix=.png)"
        a exec-out screencap -p >"$png"
        if command -v magick >/dev/null; then
            magick "$png" -resize "${width}x" -quality 80 "$out"
        elif command -v ffmpeg >/dev/null; then
            ffmpeg -loglevel error -y -i "$png" -vf "scale=${width}:-1" "$out"
        elif python3 -I -c 'import PIL' 2>/dev/null; then
            python3 -I -c 'import sys; from PIL import Image; im = Image.open(sys.argv[1]).convert("RGB"); w = int(sys.argv[3]); im.resize((w, im.height * w // im.width)).save(sys.argv[2], quality=80)' "$png" "$out" "$width"
        else
            out="${out%.*}.png"
            cp "$png" "$out"
        fi
        rm -f "$png"
        echo "$out"
        ;;
    log)
        n="${1:-40}" pattern="${2:-}"
        file="$(a shell "ls -t $FILES/logs/*.log 2>/dev/null | head -n1" | tr -d '\r')"
        [[ -n "$file" ]] || die "no log in $FILES/logs (shdbg start writes one)"
        if [[ -n "$pattern" ]]; then
            a exec-out cat "$file" | grep -E -- "$pattern" | tail -n "$n" || true
        else
            a exec-out cat "$file" | tail -n "$n"
        fi
        ;;
    start)
        a shell am force-stop "$PKG"
        a shell mkdir -p "$INBOX"
        a shell rm -f "$INBOX/command.txt" "$INBOX/reply.txt"
        a shell am start -n "$PKG/$ACTIVITY" --es args "'--command-inbox $INBOX $*'" >/dev/null
        echo "started"
        ;;
    stop)
        a shell am force-stop "$PKG"
        echo "stopped"
        ;;
    status)
        version="$(a shell dumpsys package "$PKG" | grep -m1 versionName | tr -d '\r' | sed 's/^ *//')"
        if running; then
            line="$(run_cmd coop_status 5 2>/dev/null | head -n1 || true)"
            echo "running, ${version:-not installed}, ${line:-no inbox reply}"
        else
            echo "not running, ${version:-not installed}"
        fi
        ;;
    cfg-backup)
        mkdir -p "$WORK"
        for f in config.cfg mods/load_order.json; do
            local_name="$WORK/$(basename "$f")"
            if a shell "[ -f $FILES/$f ]"; then
                a exec-out cat "$FILES/$f" >"$local_name"
                rm -f "$local_name.absent"
                echo "$f: $(wc -c <"$local_name") bytes"
            else
                rm -f "$local_name"
                touch "$local_name.absent"
                echo "$f: absent"
            fi
        done
        ;;
    cfg-restore)
        [[ -d "$WORK" ]] || die "no backup in $WORK"
        for f in config.cfg mods/load_order.json; do
            local_name="$WORK/$(basename "$f")"
            if [[ -f "$local_name.absent" ]]; then
                a shell rm -f "$FILES/$f"
                echo "$f: removed (absent in the backup)"
            elif [[ -f "$local_name" ]]; then
                a push "$local_name" "$FILES/$f" >/dev/null 2>&1 || die "$f: cannot push"
                if cmp -s "$local_name" <(a exec-out cat "$FILES/$f"); then
                    echo "$f: restored, identical"
                else
                    die "$f: restored but differs"
                fi
            fi
        done
        ;;
    tap)
        [[ $# -eq 2 ]] || die "tap <x> <y>"
        a shell input tap "$1" "$2"
        ;;
    swipe)
        [[ $# -ge 4 ]] || die "swipe <x1> <y1> <x2> <y2> [ms]"
        a shell input swipe "$@"
        ;;
    key)
        [[ $# -eq 1 ]] || die "key <keycode>"
        a shell input keyevent "$1"
        ;;
    install)
        [[ $# -eq 1 && -f "$1" ]] || die "install <apk>"
        a install -r "$1" | tail -n1
        ;;
    *)
        die "unknown subcommand $SUB (-h lists them)"
        ;;
esac
