#!/usr/bin/env bash
set -euo pipefail
umask 077

SCRIPT_DIR=$(CDPATH='' cd -- "$(dirname -- "${BASH_SOURCE[0]}")" && pwd)
# shellcheck source=lib/common.sh
source "$SCRIPT_DIR/lib/common.sh"

# NixOS manages /etc/udev/rules.d as an immutable link into the Nix store.
# /usr/local is also searched by systemd-udevd and survives system switches.
rules=/etc/udev/rules.d
acl=/usr/bin/setfacl
if [[ -e /etc/NIXOS ]]; then
  rules=/usr/local/lib/udev/rules.d
  acl=/run/current-system/sw/bin/setfacl
fi

(($# <= 1)) || die "指定できる引数は1つだけです。"
case ${1:-} in
  --install | --check) ;;
  '')
    log "登録済みのUSB機器1台に現在のユーザーの読み書き権限を付けます。"
    log "照合のみ: ./scripts/install-udev-rule.sh --check"
    log "実行: task device:grant:persist:run（管理者認証が必要です）"
    log "配置先: $rules / 解除は表示されたファイルのみを削除し udev を再読込してください。"
    exit 0
    ;;
  *) die "指定できる引数は --check または --install です。" ;;
esac

require_command udevadm
require_command getfacl
[[ -x $acl ]] || die "$acl がありません。ホストに acl を導入してください。"
load_local_env
require_model_config
verify_bound_device
port=$(readlink -f -- "$M5_PORT")
[[ $port =~ ^/dev/tty(ACM|USB)[0-9]+$ && -c $port ]] || die "対象がUSBシリアルポートではありません。"
uid=$(id -u)
rule=$(bound_serial_rule "$uid" "$acl")
name="99-stackchan-$uid-$(device_hash).rules"
dest="$rules/$name"
log "$port を登録と照合しました。対象 UID $uid / $dest"
work=$(mktemp -d)
trap 'rm -rf -- "$work"' EXIT
printf '%s\n' "$rule" > "$work/$name"
if udevadm --help | grep -w verify > /dev/null; then
  udevadm verify "$work/$name" > "$work/verify" 2>&1 || die "udev ルール検査に失敗しました。"
fi
test_device_rule() {
  local action
  for action in add change; do
    udevadm test --action="$action" "$@" "$port" > "$work/test" 2>&1
    grep -Fq -- "$acl -m u:$uid:rw -- $port" "$work/test" || die "実機の $action で ACL 設定が選ばれません。"
  done
  log 'udev の add / change 照合 OK'
}

has_serial_acl() {
  [[ -r $port && -w $port ]] && getfacl -ncp -- "$port" | grep -Fx "user:$uid:rw-" > /dev/null
}

if [[ -e $dest || -L $dest ]]; then
  if [[ ! -f $dest || -L $dest || $(stat -c '%u:%a' "$dest") != 0:644 ]] || ! cmp -s "$work/$name" "$dest"; then
    die "既存ファイルが異なるため上書きしません。"
  fi
  test_device_rule
  if has_serial_acl; then
    log '永続ルールと現在の読み書き ACL が一致しています。'
    exit 0
  fi
  log '永続ルールはあります。現在の ACL は未反映です。'
else
  if udevadm test --help | grep -F -- '--extra-rules-dir' > /dev/null; then
    test_device_rule --extra-rules-dir="$work"
  fi
  [[ $1 != --check ]] || log '永続ルールは未導入です。'
fi
[[ $1 == --install ]] || exit 0

# Only pass the verified rule on stdin. No device ID in pkexec/sudo argv,
# no sourcing .env with privileges, no triggering unrelated ttys.
if command -v sudo > /dev/null && [[ -t 0 && -t 2 ]]; then
  auth=(sudo)
else
  require_command pkexec
  auth=(pkexec --disable-internal-agent)
  if [[ ${M5STACK_DEV_SHELL:-} == 1 && -r /etc/shells ]]; then
    login_shell=$(getent passwd "$uid" | cut -d: -f7)
    if [[ -x $login_shell ]] && grep -Fqx -- "$login_shell" /etc/shells; then
      export SHELL="$login_shell"
    fi
  fi
fi
digest=$(sha256sum < "$work/$name" | cut -d' ' -f1)
# shellcheck disable=SC2016
"${auth[@]}" /bin/sh -ec '
  PATH=/run/current-system/sw/bin:/usr/sbin:/usr/bin:/sbin:/bin
  export PATH
  umask 022
  dir=$1 dest=$1/$2
  if [ ! -d "$dir" ]; then install -d -m 0755 "$dir"; fi
  tmp=$(mktemp "$dir/.stackchan.XXXXXXXX")
  trap '\''rm -f -- "$tmp"'\'' EXIT
  cat > "$tmp"
  [ "$(sha256sum < "$tmp" | cut -d" " -f1)" = "$3" ] || exit 1
  chmod 0644 "$tmp"
  if [ ! -e "$dest" ]; then ln -T -- "$tmp" "$dest"; fi
  [ ! -L "$dest" ] && [ "$(stat -c "%u:%a" "$dest")" = 0:644 ] && cmp -s "$tmp" "$dest" || exit 1
  udevadm control --reload-rules
  udevadm trigger --settle --action=change "$4"
' stackchan-udev "$rules" "$name" "$digest" "$port" < "$work/$name"

verify_bound_device
test_device_rule
if ! cmp -s "$work/$name" "$dest" || ! has_serial_acl; then
  die "ルールとUSBポートの権限を確認できませんでした。"
fi
log "永続ルールを導入し、$port の読み書きを確認しました。"
