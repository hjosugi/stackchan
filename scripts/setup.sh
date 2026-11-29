#!/usr/bin/env bash
set -euo pipefail

SCRIPT_DIR=$(CDPATH='' cd -- "$(dirname -- "${BASH_SOURCE[0]}")" && pwd)
# shellcheck source=lib/common.sh
source "$SCRIPT_DIR/lib/common.sh"

require_command arduino-cli
configure_arduino_env

log "M5Stack Board Managerの索引を更新します。"
arduino_cli core update-index
arduino_cli core install "m5stack:esp32@$M5_CORE_VERSION"

while IFS=$'\t' read -r key _model fqbn _chip _flash_bytes; do
  [[ -z $key || $key == \#* ]] && continue
  arduino_cli board details --fqbn "$fqbn" > /dev/null || die "Board ManagerにFQBNがありません: $fqbn"
done < "$M5_REPO_ROOT/config/boards.tsv"

install_library() {
  local name=$1
  local version=$2
  log "$name $version を導入します。"
  arduino_cli lib install --no-deps "$name@$version"
}

# 依存の自動解決で将来版が混ざらないよう、すべて個別に固定する。
install_library M5GFX "$M5GFX_VERSION"
install_library M5Unified "$M5UNIFIED_VERSION"
install_library M5CoreS3 "$M5CORES3_VERSION"
install_library ArduinoJson "$ARDUINOJSON_VERSION"
install_library M5Stack_Avatar "$M5STACK_AVATAR_VERSION"
install_library M5StackChan "$M5STACKCHAN_VERSION"
