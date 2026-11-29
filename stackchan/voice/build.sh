#!/usr/bin/env bash
set -euo pipefail

SCRIPT_DIR=$(CDPATH='' cd -- "$(dirname -- "${BASH_SOURCE[0]}")" && pwd)
# shellcheck source=../../scripts/lib/common.sh
source "$SCRIPT_DIR/../../scripts/lib/common.sh"

require_command arduino-cli
configure_arduino_env
umask 077

source_sketch="$SCRIPT_DIR/StackchanVoice"
sketch="$M5_REPO_ROOT/.local/generated/voice/StackchanVoice"
build_dir="$M5_REPO_ROOT/.local/build/voice"

case "${1:-}" in
  --ci)
    # CI は実機用ヘッダやビルドキャッシュを共有しない。
    sketch="$M5_REPO_ROOT/.local/generated/voice-ci/StackchanVoice"
    build_dir="$M5_REPO_ROOT/.local/build/voice-ci"
    ;;
  '') ;;
  *) die "使用方法: $0 [--ci]" ;;
esac
mkdir -p "$sketch"
cp "$source_sketch"/*.ino "$source_sketch"/scv_*.h "$sketch/"
if [[ ${1:-} == --ci ]]; then
  cp "$source_sketch/stackchan_voice_secrets.example.h" "$sketch/stackchan_voice_secrets.h"
else
  # .env は実行せず、必要な値だけを読む。Wi-Fi は本体からも入力できる。
  voice_env="$SCRIPT_DIR/.env"
  api_key=$(env_get OPENAI_API_KEY "$M5_REPO_ROOT/.env")
  [[ -z $api_key || $api_key =~ ^[A-Za-z0-9._-]+$ ]] || die "ルート .env の OPENAI_API_KEY を確認してください。"
  ssid=$(env_get WIFI_SSID "$voice_env")
  password=$(env_get WIFI_PASSWORD "$voice_env")
  model=$(env_get OPENAI_MODEL "$voice_env")
  budget=$(env_get MONTHLY_BUDGET_USD "$voice_env")
  model=${model:-gpt-6.1-terra}
  budget=${budget:-5}
  [[ $model == gpt-6.1-terra || $model == gpt-4o-mini ]] || die "OPENAI_MODEL は gpt-6.1-terra / gpt-4o-mini から選択してください。"
  [[ $budget =~ ^[0-9]+(\.[0-9]+)?$ ]] || die "MONTHLY_BUDGET_USD が不正です。"
  [[ $budget == *.* ]] || budget+=.0
  escape_c() { printf '%s' "$1" | sed -e 's/\\/\\\\/g' -e 's/"/\\"/g'; }

  header=$(mktemp "$sketch/.secrets.XXXXXX")
  trap 'rm -f -- "$header"' EXIT
  {
    printf '#pragma once\n'
    printf '#define SCV_WIFI_SSID "%s"\n' "$(escape_c "$ssid")"
    printf '#define SCV_WIFI_PASSWORD "%s"\n' "$(escape_c "$password")"
    printf '#define SCV_OPENAI_KEY "%s"\n' "$api_key"
    printf '#define SCV_OPENAI_MODEL "%s"\n' "$model"
    printf '#define SCV_MONTHLY_BUDGET_USD %sf\n' "$budget"
  } > "$header"
  mv -- "$header" "$sketch/stackchan_voice_secrets.h"
fi

arduino_cli compile --fqbn m5stack:esp32:m5stack_cores3 --build-path "$build_dir" --warnings all "$sketch"
log "ビルド完了: $build_dir"
