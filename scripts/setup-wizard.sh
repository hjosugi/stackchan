#!/usr/bin/env bash
set -euo pipefail

# AKFWの設定（Wi-Fi・APIキー・予算）を対話で stackchan/voice/.env に入れるウィザード。
# Wi-Fiの取り込みは既存スクリプトを再利用する。ルートのキーはコピーせず参照する。
# LAN の会話サーバーや PREFER_LOCAL は .env を直接編集する。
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

# リポジトリ直下の .env（M5_ENV_FILE）にあるキーは、コピーせずビルド時に読む。
root_key_available() {
  local value
  value=$(env_get "$1" "$M5_ENV_FILE")
  [[ $value =~ ^[A-Za-z0-9._-]+$ ]] && ! is_unset "$value"
}

ask_opencode_key() {
  if is_unset "$(get_key OPENCODE_API_KEY)" && root_key_available OPENGO; then
    log "OpenCode Go のキーは、リポジトリ直下の .env の OPENGO を使います。"
    return
  fi
  ask OPENCODE_API_KEY "OpenCode Go APIキー" '^[A-Za-z0-9._-]+$' secret
}

ask_abacus_key() {
  if is_unset "$(get_key ABACUS_API_KEY)" && ! is_unset "$(env_get ABACUS_API_KEY "$M5_ENV_FILE")"; then
    log "Abacus のキーは、リポジトリ直下の .env の ABACUS_API_KEY を使います。"
    return
  fi
  ask ABACUS_API_KEY "Abacus RouteLLM APIキー" '^[A-Za-z0-9._~+/-]+=*$' secret
}

ask_abacus_budget() {
  if [[ $(get_key CLOUD_LLM_PROVIDER) == abacus || $(get_key STT_PROVIDER) == abacus ]]; then
    log "Abacus は本体の会話と文字起こしで月間枠の80%を4週に分けます。"
    ask ABACUS_MONTHLY_CREDITS "契約の月間クレジット総数（例 20000）" '^[0-9]{1,7}$'
    ask ABACUS_RENEWAL_JST "毎月の更新日と時刻（日本時間、例 01T12:30）" '^(0[1-9]|[12][0-9]|3[01])T([01][0-9]|2[0-3]):([0-5][0-9])$'
  fi
}

ask_face_id() {
  local current answer
  current=$(get_key FACE_ID)
  current=${current:-0}
  log "PCなしの顔照合: 会話の始めにカメラ画像を1枚 RapidAPI（AI All-in-One）へ送り、登録した人を名前で呼びます。"
  log "写真は本体に保存しません。無料プランは月50回までです。"
  read -r -p "顔照合を使う? [y/n] [Enter: $([[ $current == 1 ]] && echo y || echo n)] " answer
  case "${answer,,}" in
    y | yes) set_key FACE_ID 1 ;;
    n | no) set_key FACE_ID 0 ;;
    *) set_key FACE_ID "$current" ;;
  esac
  [[ $(get_key FACE_ID) == 1 ]] || return 0
  if is_unset "$(get_key RAPIDAPI_KEY)" && root_key_available RAPIDAPI; then
    log "RapidAPI のキーは、リポジトリ直下の .env の RAPIDAPI を使います。"
    return
  fi
  ask RAPIDAPI_KEY "RapidAPI キー（AI All-in-One を購読したもの）" '^[A-Za-z0-9._-]+$' secret
}

ask_chat_provider() {
  local provider answer
  provider=$(get_key CLOUD_LLM_PROVIDER)
  provider=${provider:-deepseek}
  while true; do
    read -r -p "クラウドの会話先  1) DeepSeek  2) OpenAI (GPT)  3) OpenCode Go  4) Abacus (DeepSeek V4.1 Flash)  [Enter: $provider] " answer
    answer=${answer:-$provider}
    case "${answer,,}" in
      1 | deepseek)
        provider=deepseek
        ask DEEPSEEK_API "DeepSeek APIキー" '^[A-Za-z0-9._-]+$' secret
        ;;
      2 | openai | gpt)
        provider=openai
        ask_openai_key "OpenAI APIキー（GPT 会話用）"
        if [[ -z $(get_key OPENAI_MODEL) ]]; then
          set_key OPENAI_MODEL gpt-6.1-terra
        fi
        ask OPENAI_MODEL "GPT 会話モデル（gpt-6.1-terra / gpt-4o-mini）" '^(gpt-6\.1-terra|gpt-4o-mini)$'
        ;;
      3 | opencode-go | go)
        provider=opencode-go
        ask_opencode_key
        if [[ -z $(get_key OPENCODE_MODEL) ]]; then
          set_key OPENCODE_MODEL deepseek-v4.1-flash
        fi
        ask OPENCODE_MODEL "Go 会話モデル（deepseek-v4.1-flash / glm-5.3-flash / hy4-flash）" \
          '^(deepseek-v4\.1-flash|glm-5\.3-flash|hy4-flash)$'
        ;;
      4 | abacus)
        provider=abacus
        ask_abacus_key
        ;;
      *)
        warn "1〜4 のいずれかを選んでください。"
        continue
        ;;
    esac
    set_key CLOUD_LLM_PROVIDER "$provider"
    return
  done
}

ask_stt_provider() {
  local chat setting provider answer
  chat=$(get_key CLOUD_LLM_PROVIDER)
  setting=$(get_key STT_PROVIDER)
  setting=${setting:-auto}
  provider=$(resolve_stt_provider "$setting" "$chat" "$(get_key STT_HOST)")
  while true; do
    read -r -p "本体マイクの音声認識  1) OpenCode Go  2) OpenAI (gpt-transcribe)  3) Deepgram  4) LANのWhisper  5) 互換API (STT_HOST)  6) Abacus (Gemini 3.5 Flash Lite)  0) 自動  [Enter: $setting → $provider] " answer
    case "${answer,,}" in
      '') break ;;
      0 | auto) setting=auto ;;
      1 | opencode-go) setting=opencode-go ;;
      2 | openai) setting=openai ;;
      3 | deepgram) setting=deepgram ;;
      4 | local) setting=local ;;
      5 | compatible) setting=compatible ;;
      6 | abacus) setting=abacus ;;
      *)
        warn "0〜6 のいずれかを選んでください。"
        continue
        ;;
    esac
    break
  done
  provider=$(resolve_stt_provider "$setting" "$chat" "$(get_key STT_HOST)")
  case "$provider" in
    abacus)
      if [[ $chat != abacus ]]; then
        ask_abacus_key
      fi
      ;;
    opencode-go)
      if [[ $chat != opencode-go ]]; then
        ask_opencode_key
      fi
      ;;
    openai)
      if [[ $chat != openai ]]; then
        ask_openai_key "OpenAI APIキー（本体の音声入力を使う場合。不要ならEnter）"
      fi
      ;;
    deepgram) ask DEEPGRAM_API_KEY "Deepgram APIキー（本体の音声認識用）" '^[A-Za-z0-9._-]+$' secret ;;
    local)
      ask LOCAL_HOST "WhisperサーバーのLANアドレス" '^[A-Za-z0-9.-]+$'
      ask LOCAL_STT_PORT "Whisperサーバーのポート（既定 8000）" '^[0-9]+$'
      ask LOCAL_STT_MODEL "WhisperサーバーのモデルID" '^[A-Za-z0-9._/-]+$'
      ;;
    compatible)
      if uses_openai_stt; then
        if [[ $chat != openai ]]; then
          ask_openai_key "OpenAI APIキー（音声認識用）"
        fi
      else
        ask STT_API_KEY "$(get_key STT_HOST) の音声認識キー" '^[A-Za-z0-9._-]+$' secret
      fi
      ;;
    *) die "STT_PROVIDER の設定を確認してください。" ;;
  esac
  set_key STT_PROVIDER "$setting"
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
  ask_stt_provider
  ask_abacus_budget
  ask MONTHLY_BUDGET_USD "1か月の予算USD" '^[0-9]+(\.[0-9]+)?$'
  ask_face_id

  log "設定完了: $firm_env"
  log "次: task stackchan:build （書込みは task stackchan:flash:run）"
}

# 直接実行時のみ main を動かす（source 時はテストが関数だけ使う）。
if [[ ${BASH_SOURCE[0]} == "${0}" ]]; then
  main "$@"
fi
