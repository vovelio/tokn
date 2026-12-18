#!/bin/sh
# No system bus, no real HOME, no builds. Test the actual installer in isolation.
set -eu
sandbox=$(mktemp -d)
trap 'rm -rf -- "$sandbox"' EXIT
base=$(CDPATH= cd -- "$(dirname -- "$0")/.." && pwd)
export HOME="$sandbox/user home" PATH="$sandbox/mock:$PATH"
mkdir -p "$HOME" "$sandbox/mock" "$sandbox/package"
cp -R "$base/install.sh" "$base/systemd" "$sandbox/package/"
script="$sandbox/package/install.sh"
cat > "$sandbox/mock/systemctl" <<'STUB'
#!/bin/sh
[ "$1" = --user ] || exit 1
echo "$*" >> "$HOME/actions"
[ "${BUS:-available}" = available ]
STUB
printf '%s\n' '#!/bin/sh' 'echo Linux' > "$sandbox/mock/uname"
printf '%s\n' '#!/bin/sh' 'echo "${UID_TEST:-1000}"' > "$sandbox/mock/id"
cat > "$sandbox/mock/cargo" <<'STUB'
#!/bin/sh
set -eu
[ "$1" = build ] && [ "$4" = --target-dir ] && [ "$7" = --locked ] || exit 1
mkdir -p "$5/release"
cp "$HOME/synthetic" "$5/release/tokn"
STUB
cat > "$HOME/synthetic" <<'STUB'
#!/bin/sh
echo "$1" >> "$HOME/actions"
echo 'tokn 1'
STUB
chmod +x "$sandbox/mock/"* "$HOME/synthetic"
[ "$(command -v systemctl)" = "$sandbox/mock/systemctl" ] || exit 1
reject() {
    if "$script" "$@" >/dev/null 2>&1; then
        echo "Unexpected success: $*" >&2
        exit 1
    fi
}
bin="$HOME/.local/bin/tokn"
unit="$HOME/.config/systemd/user/tokn.service"
config="$HOME/.config/tokn"
state="$HOME/.local/state/tokn"
reject unknown
reject install --wrong
reject update
reject uninstall
(export UID_TEST=0; reject install)
(export BUS=absent; reject install)
[ ! -e "$bin" ]
"$script" install
[ -x "$bin" ]
cmp "$base/systemd/tokn.service" "$unit"
grep -qx 'ExecStart=%h/.local/bin/tokn' "$unit"
[ ! -e "$config/config.json" ] && [ ! -e "$config/pairing.key" ] || exit 1
if grep -Eq 'enable|start' "$HOME/actions"; then exit 1; fi
reject install
reject enable
echo '{"source":"desktop"}' > "$config/config.json"
printf '%032d' 0 > "$config/pairing.key"
chmod 600 "$config/pairing.key"
echo '{"seq":42}' > "$state/desktop.json"
"$script" enable
grep -qx -- '--user enable --now tokn.service' "$HOME/actions"
"$script" doctor
grep -qx doctor "$HOME/actions"
grep -qx status "$HOME/actions"
(export BUS=absent; reject doctor)
reject update --binary "$HOME/missing"
printf '%s\n' '#!/bin/sh' 'exit 1' > "$HOME/unusable"
chmod +x "$HOME/unusable"
reject update --binary "$HOME/unusable"
cmp "$bin" "$HOME/synthetic"
echo '# updated' >> "$HOME/synthetic"
"$script" update --binary "$HOME/synthetic"
cmp "$bin" "$HOME/synthetic"
grep -qx -- '--user try-restart tokn.service' "$HOME/actions"
echo '# custom' >> "$unit"
reject update
reject uninstall
cp "$base/systemd/tokn.service" "$unit"
"$script" uninstall
grep -qx -- '--user disable --now tokn.service' "$HOME/actions"
[ ! -e "$bin" ] && [ ! -e "$unit" ] && [ ! -e "$state/install.sha256" ] || exit 1
grep -qx '{"seq":42}' "$state/desktop.json"
grep -qx '{"source":"desktop"}' "$config/config.json"
grep -qx '00000000000000000000000000000000' "$config/pairing.key"
ln -s "$HOME/absent" "$bin"
reject install
echo 'Installer tests passed'
