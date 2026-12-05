#!/usr/bin/env bash
set -euo pipefail

# AKFWの設定（Wi-Fi・APIキー・予算）を対話で stackchan/voice/.env に入れるウィザード。
# Wi-Fiの取り込みは既存スクリプトを再利用する。実キーはこの.envのみ。
# PC上のAI（PREFER_LOCAL等）はここでは尋ねない。使う場合は.envを直接編集する。
#
# 関数(ask/get_key/set_key)は tests/test-setup-wizard.sh から source して
# 単体テストする。対話フローは main() にまとめ、直接実行時のみ動かす。

SCRIPT_DIR=$(CDPATH='' cd -- "$(dirname -- "${BASH_SOURCE[0]}")" && pwd)
# shellcheck source=lib/common.sh
source "$SCRIPT_DIR/lib/common.sh"

# 対象ファームの.env（main / テストが設定する）。
firm_env=${firm_env:-}

get_key() { env_get "$1" "$firm_env"; }

# .env.example の仮値も未設定として扱う。
is_unset() {
  [[ -z $1 || $1 == change-me || $1 =~ ^sk-x+$ ]]
}

set_key() {
  local key=$1 value=$2 tmp
  tmp=$(mktemp "${firm_env}.tmp.XXXXXX")
  {
    grep -vE "^$key=" "$firm_env" || true
    printf '%s=%s\n' "$key" "$value"
  } > "$tmp"
  chmod 600 "$tmp"
  mv -f -- "$tmp" "$firm_env"
}

# 値を尋ねる共通関数。挙動:
#   未設定・仮値  → 入力を促す（デフォルト）
#   設定済み(通常)→ 変更なければEnterで維持
#   設定済み(秘密)→ 「このまま使う? [Y/n]」でEnter維持、nで変更
#   不正な値      → 上書きせず警告して再入力（Enterで維持/スキップ）
# 引数: key label [pattern] [secret]
#   pattern を渡すと、その正規表現に一致しない入力は拒否（上書きしない）。
#   secret="secret" で入力を伏せる。
# 常に 0 を返す（set -e で落ちないよう if で書く）。
ask() {
  local key=$1 label=$2 pattern=${3:-} secret=${4:-} cur value prompt
  local readflag=()
  cur=$(get_key "$key")
  if is_unset "$cur"; then
    cur=''
  fi
  [[ $secret == secret ]] && readflag=(-s)
  if [[ -n $cur ]]; then
    if [[ $secret == secret ]]; then
      local answer
      read -r -p "$label は設定済み。このまま使う? [Y/n] " answer
      if [[ $answer != n && $answer != N ]]; then
        return 0
      fi
      prompt="$label（新しい値）: "
    else
      prompt="$label（設定済み: $cur）変更なければEnter: "
    fi
  else
    prompt="$label [未設定]: "
  fi
  while true; do
    read -r "${readflag[@]}" -p "$prompt" value
    [[ $secret == secret ]] && echo
    if [[ -z $value ]]; then
      return 0 # 空Enter＝維持(設定済み)/スキップ(未設定)
    fi
    if [[ -n $pattern && ! $value =~ $pattern ]]; then
      warn "形式が正しくありません。上書きしません。入力し直し（Enterで維持）。"
      continue
    fi
    set_key "$key" "$value"
    return 0
  done
}

uses_openai_stt() {
  local host
  host=$(get_key STT_HOST)
  [[ ${host:-api.openai.com} == api.openai.com ]]
}

ask_openai_key() {
  local label=$1 key stt_key='' candidate answer imported=false
  key=$(get_key OPENAI_API_KEY)
  if uses_openai_stt; then
    stt_key=$(get_key STT_API_KEY)
    if is_unset "$key" && ! is_unset "$stt_key"; then
      key=$stt_key
      set_key OPENAI_API_KEY "$key"
    fi
  fi
  if is_unset "$key"; then
    candidate=$(env_get OPENAI_API_KEY "$M5_ENV_FILE")
    if [[ $candidate =~ ^[A-Za-z0-9._-]+$ ]] && ! is_unset "$candidate"; then
      read -r -p "以前のルート .env の OpenAI キーを使う? [y/N] " answer
      if [[ ${answer,,} == y || ${answer,,} == yes ]]; then
        set_key OPENAI_API_KEY "$candidate"
        imported=true
      fi
    fi
  fi
  if [[ $imported == false ]]; then
    ask OPENAI_API_KEY "$label" '^[A-Za-z0-9._-]+$' secret
  fi
  if [[ -n $stt_key ]]; then
    set_key STT_API_KEY ''
  fi
}

ask_chat_provider() {
  local provider answer
  provider=$(get_key CLOUD_LLM_PROVIDER)
  provider=${provider:-deepseek}
  while true; do
    read -r -p "クラウドの会話先  1) DeepSeek  2) OpenAI (GPT)  [Enter: $provider] " answer
    answer=${answer:-$provider}
    case "${answer,,}" in
      1 | deepseek)
        provider=deepseek
        ask DEEPSEEK_API "DeepSeek APIキー" '^[A-Za-z0-9._-]+$' secret
        ;;
      2 | openai | gpt)
        provider=openai
        if uses_openai_stt; then
          ask_openai_key "OpenAI APIキー（GPT 会話・音声認識 共通）"
        else
          ask_openai_key "OpenAI APIキー（GPT 会話用）"
        fi
        if [[ -z $(get_key OPENAI_MODEL) ]]; then
          set_key OPENAI_MODEL gpt-6.1-terra
        fi
        ask OPENAI_MODEL "GPT 会話モデル（gpt-6.1-terra / gpt-4o-mini）" '^(gpt-6\.1-terra|gpt-4o-mini)$'
        ;;
      *)
        warn "1 または 2 を選んでください。"
        continue
        ;;
    esac
    set_key CLOUD_LLM_PROVIDER "$provider"
    return
  done
}

main() {
  local firm_example answer
  (($# == 0)) || [[ $# == 1 && $1 == stackchan ]] || die "使用方法: $0"
  firm_env="$M5_REPO_ROOT/stackchan/voice/.env"
  firm_example="$M5_REPO_ROOT/stackchan/voice/.env.example"

  umask 077
  if [[ ! -f $firm_env ]]; then
    if [[ -f $firm_example ]]; then
      cp "$firm_example" "$firm_env"
    else
      : > "$firm_env"
    fi
    chmod 600 "$firm_env"
    log "$firm_env を作成しました。"
  fi

  log "== AKFW 設定ウィザード =="

  read -r -p "いまPCが使用中のWi-Fiを取り込む? [Y/n] " answer
  if [[ $answer != n && $answer != N ]]; then
    bash "$SCRIPT_DIR/capture-wifi.sh" --yes --env="$firm_env" ||
      warn "Wi-Fi取り込み失敗。手動で設定してください。"
  else
    ask WIFI_SSID "WIFI_SSID"
    ask WIFI_PASSWORD "WIFI_PASSWORD" '^.{8,}$' secret
  fi

  ask_chat_provider
  if ! uses_openai_stt; then
    ask STT_API_KEY "音声認識サービスの専用キー（本体の音声入力を使う場合）" '^[A-Za-z0-9._-]+$' secret
  elif [[ $(get_key CLOUD_LLM_PROVIDER) != openai ]]; then
    ask_openai_key "OpenAI APIキー（本体の音声入力を使う場合。不要ならEnter）"
  fi
  ask MONTHLY_BUDGET_USD "1か月の予算USD" '^[0-9]+(\.[0-9]+)?$'

  log "設定完了: $firm_env"
  log "次: task stackchan:build （書込みは task stackchan:flash:run）"
}

# 直接実行時のみ main を動かす（source 時はテストが関数だけ使う）。
if [[ ${BASH_SOURCE[0]} == "${0}" ]]; then
  main "$@"
fi
