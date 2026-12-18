#!/bin/sh
# Install only for the current Linux user. Never create pairing credentials.
set -eu
umask 077

fail() { printf '%s\n' "$*" >&2; exit 1; }
usage() {
    printf '%s\n' 'Usage: agent/install.sh install|update [--binary PATH]' \
        '       agent/install.sh enable|doctor|uninstall'
}
action=${1:-help}
case "$action" in
    help|-h|--help) usage; exit 0 ;;
    install|update|enable|doctor|uninstall) shift ;;
    *) usage >&2; exit 2 ;;
esac
binary=
if [ "$#" -ne 0 ]; then
    case "$action" in install|update) ;; *) usage >&2; exit 2 ;; esac
    [ "$#" -eq 2 ] && [ "$1" = --binary ] && [ -n "$2" ] || { usage >&2; exit 2; }
    binary=$2
fi
[ "$(uname -s)" = Linux ] || fail 'Linux is required.'
[ "$(id -u)" != 0 ] || fail 'Run as your regular user without sudo.'
case "${HOME:-}" in /|'') fail 'Invalid HOME.' ;; /*) ;; *) fail 'HOME must be absolute.' ;; esac
base=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
config=$HOME/.config/tokn
state=$HOME/.local/state/tokn
bin=$HOME/.local/bin/tokn
unit=$HOME/.config/systemd/user/tokn.service
manifest=$state/install.sha256
ctl() { systemctl --user "$@"; }

if [ "$action" = doctor ]; then
    [ -x "$bin" ] || fail 'TOKN is not installed.'
    result=0
    "$bin" doctor || result=1
    "$bin" status || result=1
    ctl is-enabled tokn.service || result=1
    ctl is-active tokn.service || result=1
    exit "$result"
fi

# Avoid touching an installation from another package manager or a custom unit.
digest() {
    sha256sum < "$1" || return 1
    sha256sum < "$2"
}
verify() {
    for f in "$bin" "$unit" "$manifest"; do
        [ -f "$f" ] && [ ! -L "$f" ] || fail 'Missing, unmanaged or linked installation file.'
    done
    actual=$(digest "$bin" "$unit")
    [ "$actual" = "$(cat "$manifest")" ] || fail 'Installed files changed. Check them manually.'
}
ctl show --property=Version >/dev/null || fail 'Start a Linux session with systemd --user.'
case "$action" in
    install)
        for f in "$bin" "$unit" "$manifest"; do
            [ ! -e "$f" ] && [ ! -L "$f" ] || fail 'Existing installation found. Check ownership or use update.'
        done ;;
    update) verify ;;
    enable)
        verify
        [ -f "$config/config.json" ] && [ -f "$config/pairing.key" ] ||
            fail 'Create config.json and pair the device before enabling.'
        ctl enable --now tokn.service
        exit 0 ;;
    uninstall)
        verify
        ctl disable --now tokn.service
        rm -f -- "$unit" "$bin" "$manifest"
        ctl daemon-reload
        printf '%s\n' 'Removed TOKN. Configuration, keys and counters were kept.'
        exit 0 ;;
esac

if [ -z "$binary" ]; then
    cargo build --manifest-path "$base/Cargo.toml" --target-dir "$base/target" --release --locked
    binary=$base/target/release/tokn
fi
[ -f "$binary" ] && [ -x "$binary" ] || fail 'Provide an executable Linux binary.'
mkdir -p "$config" "$state" "${bin%/*}" "${unit%/*}"
# Stage all three files first. Each rename stays on the destination filesystem.
tmp_bin= tmp_unit= tmp_manifest=
cleanup() {
    for f in "$tmp_bin" "$tmp_unit" "$tmp_manifest"; do
        if [ -n "$f" ]; then rm -f -- "$f"; fi
    done
}
trap cleanup EXIT
trap 'exit 1' HUP INT TERM
tmp_bin=$(mktemp "$bin.XXXXXX")
tmp_unit=$(mktemp "$unit.XXXXXX")
tmp_manifest=$(mktemp "$manifest.XXXXXX")
install -m 755 -- "$binary" "$tmp_bin"
install -m 644 -- "$base/systemd/tokn.service" "$tmp_unit"
"$tmp_bin" --version
digest "$tmp_bin" "$tmp_unit" > "$tmp_manifest"
mv -f -- "$tmp_bin" "$bin"
mv -f -- "$tmp_unit" "$unit"
mv -f -- "$tmp_manifest" "$manifest"
ctl daemon-reload
if [ "$action" = update ]; then
    ctl try-restart tokn.service
else
    printf '%s\n' 'Installed. Configure TOKN, pair the device, then run agent/install.sh enable.'
fi
