#!/usr/bin/env bash
set -euo pipefail

SCRIPT_DIR=$(CDPATH='' cd -- "$(dirname -- "${BASH_SOURCE[0]}")" && pwd)
# shellcheck source=lib/common.sh
source "$SCRIPT_DIR/lib/common.sh"

require_command pkexec
require_command setfacl
load_local_env
verify_bound_device

resolved_port=$(readlink -f -- "$M5_PORT")
[[ $resolved_port == /dev/ttyACM* || $resolved_port == /dev/ttyUSB* ]] || die "想定外のデバイスノードです: $resolved_port"

if [[ -r $resolved_port && -w $resolved_port ]]; then
  log "$resolved_port は既に読み書き可能です。"
  exit 0
fi

# nix develop sets SHELL to a build-time bash that pkexec rejects. Use the
# account's registered login shell only if the host accepts it. Authentication
# and the device-specific ACL are still handled by the system polkit policy.
if [[ ${M5STACK_DEV_SHELL:-} == 1 && -r /etc/shells ]] && command -v getent > /dev/null; then
  login_shell=$(getent passwd "$(id -u)" | cut -d: -f7)
  if [[ -x $login_shell ]] && grep -Fqx -- "$login_shell" /etc/shells; then
    export SHELL="$login_shell"
  fi
fi

log "$resolved_port に現在のユーザーだけの一時ACLを付与します。"
pkexec setfacl -m "u:$(id -un):rw" -- "$resolved_port"
[[ -r $resolved_port && -w $resolved_port ]] || die "ACL付与後もポートへアクセスできません。"
log "権限を付与しました。USBを抜くとこのACLは失われます。"
