#!/usr/bin/env bash
set -euo pipefail

SCRIPT_DIR=$(CDPATH='' cd -- "$(dirname -- "${BASH_SOURCE[0]}")" && pwd)
REPO_ROOT=$(CDPATH='' cd -- "$SCRIPT_DIR/../.." && pwd)
# shellcheck source=../../scripts/lib/common.sh
source "$REPO_ROOT/scripts/lib/common.sh"

require_command arduino-cli
# shellcheck source=lock.sh
source "$SCRIPT_DIR/lock.sh"
configure_arduino_env
ci=false
plugin_mask=''
for argument in "$@"; do
  case "$argument" in
    --ci) ci=true ;;
    --plugins=*) plugin_mask=${argument#--plugins=} ;;
    *) die "使用方法: $0 [--ci] [--plugins=数値]" ;;
  esac
done
if [[ -n $plugin_mask ]]; then
  [[ $plugin_mask =~ ^[0-9]+$ ]] || die "プラグインの指定が不正です。"
  plugin_mask=$(python3 "$SCRIPT_DIR/package-info.py" plugin-mask "$plugin_mask")
else
  plugin_mask=$(python3 "$SCRIPT_DIR/package-info.py" plugin-mask)
fi

source_sketch="$SCRIPT_DIR/StackchanVoice"
build_source="$REPO_ROOT/.local/generated/voice/StackchanVoice"
build_dir="$REPO_ROOT/.local/build/voice"

if [[ $ci == true ]]; then
  # CIは公開用の例ヘッダだけでコンパイル可否を確認する（実キー不要）。
  header=$source_sketch/stackchan_voice_secrets.example.h
  build_dir="$REPO_ROOT/.local/build/voice-ci"
else
  env_file="$SCRIPT_DIR/.env"
  [[ -f $env_file ]] || die "$env_file がありません。.env.exampleをコピーし実値を設定してください。"

  WIFI_SSID=''
  WIFI_PASSWORD=''
  CLOUD_LLM_PROVIDER=deepseek
  OPENAI_API_KEY=''
  OPENAI_MODEL=gpt-6.1-terra
  DEEPSEEK_API=''
  DEEPSEEK_HOST=api.deepseek.com
  DEEPSEEK_MODEL=deepseek-chat
  OPENCODE_API_KEY=''
  OPENCODE_MODEL=deepseek-v4.1-flash
  OPENCODE_STT_MODEL=gemini-4-argon
  ABACUS_API_KEY=''
  ABACUS_MONTHLY_CREDITS=20000
  ABACUS_RENEWAL_JST=01T00:00
  STT_PROVIDER=auto
  DEEPGRAM_API_KEY=''
  STT_API_KEY=''
  STT_HOST=api.openai.com
  STT_MODEL=whisper-1
  FACE_ID=0
  RAPIDAPI_KEY=''
  MONTHLY_BUDGET_USD=5
  PREFER_LOCAL=0
  LOCAL_HOST=''
  LOCAL_LLM_PORT=11434
  LOCAL_LLM_MODEL=qwen2.5:3b
  LOCAL_LLM_KEY=ollama
  LOCAL_STT_PORT=8000
  LOCAL_STT_MODEL=Systran/faster-whisper-small

  line_number=0
  while IFS= read -r line || [[ -n $line ]]; do
    ((line_number += 1))
    line=${line%$'\r'}
    [[ -z $line || $line == \#* ]] && continue
    [[ $line == *=* ]] || die "$env_file:$line_number はKEY=VALUE形式ではありません。"
    key=${line%%=*}
    value=${line#*=}
    case "$key" in
      WIFI_SSID | WIFI_PASSWORD | CLOUD_LLM_PROVIDER | OPENAI_API_KEY | OPENAI_MODEL | \
        DEEPSEEK_API | DEEPSEEK_HOST | DEEPSEEK_MODEL | \
        OPENCODE_API_KEY | OPENCODE_MODEL | OPENCODE_STT_MODEL | FACE_ID | RAPIDAPI_KEY | \
        ABACUS_API_KEY | ABACUS_MONTHLY_CREDITS | ABACUS_RENEWAL_JST | \
        STT_PROVIDER | DEEPGRAM_API_KEY | STT_API_KEY | STT_HOST | STT_MODEL | MONTHLY_BUDGET_USD | PREFER_LOCAL | \
        LOCAL_HOST | LOCAL_LLM_PORT | LOCAL_LLM_MODEL | LOCAL_LLM_KEY | LOCAL_STT_PORT | \
        LOCAL_STT_MODEL)
        printf -v "$key" '%s' "$value"
        ;;
      *) die "$env_file:$line_number の未対応キー $key を拒否しました。" ;;
    esac
  done < "$env_file"

  ABACUS_API_KEY=${ABACUS_API_KEY:-$(env_get ABACUS_API_KEY "$M5_ENV_FILE")}
  # .env.exampleの仮値は未設定として扱い、実機へ書き込まない。
  for key in WIFI_SSID WIFI_PASSWORD DEEPSEEK_API OPENAI_API_KEY OPENCODE_API_KEY ABACUS_API_KEY DEEPGRAM_API_KEY STT_API_KEY RAPIDAPI_KEY; do
    if [[ ${!key} == change-me || ${!key} =~ ^sk-x+$ ]]; then
      printf -v "$key" '%s' ''
    fi
  done
  # リポジトリ直下の .env に置いたキー（OPENGO / RAPIDAPI）も使う。値は表示しない。
  OPENCODE_API_KEY=${OPENCODE_API_KEY:-$(env_get OPENGO "$M5_ENV_FILE")}
  RAPIDAPI_KEY=${RAPIDAPI_KEY:-$(env_get RAPIDAPI "$M5_ENV_FILE")}
  for key in OPENCODE_API_KEY RAPIDAPI_KEY; do
    [[ -z ${!key} || ${!key} =~ ^[A-Za-z0-9._-]+$ ]] || die "$key の形式が不正です。"
  done
  # OpenAIの音声認識では会話と同じキーを使う。旧.envの音声認識キーも読み込む。
  if [[ $STT_HOST == api.openai.com ]]; then
    OPENAI_API_KEY=${OPENAI_API_KEY:-$STT_API_KEY}
    STT_API_KEY=${STT_API_KEY:-$OPENAI_API_KEY}
  fi
  [[ -n $WIFI_SSID && -n $WIFI_PASSWORD ]] ||
    die "WIFI_SSID / WIFI_PASSWORD が空か仮値のままです。task setup:stackchan で設定してください。"
  case "$CLOUD_LLM_PROVIDER" in
    abacus)
      llm_host=routellm.abacus.ai
      llm_path=/v1/chat/completions
      llm_model=deepseek-ai/DeepSeek-V4.1-Flash-1214
      llm_key=$ABACUS_API_KEY
      llm_key_name=ABACUS_API_KEY
      ;;
    deepseek)
      llm_host=$DEEPSEEK_HOST
      llm_path=/chat/completions
      llm_model=$DEEPSEEK_MODEL
      llm_key=$DEEPSEEK_API
      llm_key_name=DEEPSEEK_API
      [[ $llm_host =~ ^[A-Za-z0-9.-]+$ ]] || die "DEEPSEEK_HOST が不正です。"
      ;;
    opencode-go)
      llm_host=opencode.ai
      llm_path=/inference/go/openai/v1/chat/completions
      llm_model=$OPENCODE_MODEL
      llm_key=$OPENCODE_API_KEY
      llm_key_name=OPENCODE_API_KEY
      [[ $llm_model == deepseek-v4.1-flash || $llm_model == glm-5.3-flash || $llm_model == hy4-flash ]] ||
        die "OPENCODE_MODEL は deepseek-v4.1-flash / glm-5.3-flash / hy4-flash から選んでください。"
      ;;
    openai)
      llm_host=api.openai.com
      llm_path=/v1/chat/completions
      llm_model=$OPENAI_MODEL
      llm_key=$OPENAI_API_KEY
      llm_key_name=OPENAI_API_KEY
      [[ $llm_model == gpt-6.1-terra || $llm_model == gpt-4o-mini ]] ||
        die "OPENAI_MODEL は gpt-6.1-terra / gpt-4o-mini から選んでください。"
      ;;
    *) die "CLOUD_LLM_PROVIDER は deepseek / openai / opencode-go / abacus から選んでください。" ;;
  esac
  STT_PROVIDER=${STT_PROVIDER:-auto}
  stt_path=/v1/audio/transcriptions
  stt_provider=$(resolve_stt_provider "$STT_PROVIDER" "$CLOUD_LLM_PROVIDER" "$STT_HOST")
  if [[ $CLOUD_LLM_PROVIDER == abacus || $stt_provider == abacus ]]; then
    [[ $ABACUS_API_KEY =~ ^[A-Za-z0-9._~+/-]+=*$ ]] ||
      die "Abacus の ABACUS_API_KEY を .env に設定してください。"
  fi
  stt_tls=true
  stt_port=443
  case "$stt_provider" in
    abacus)
      stt_host=routellm.abacus.ai
      stt_path=/v1/chat/completions
      stt_model=gemini-3.5-flash-lite
      stt_key=$ABACUS_API_KEY
      ;;
    openai)
      stt_host=api.openai.com
      stt_key=$OPENAI_API_KEY
      stt_model=gpt-transcribe
      if [[ $STT_PROVIDER == auto && $STT_HOST == api.openai.com ]]; then
        stt_key=${STT_API_KEY:-$OPENAI_API_KEY}
        stt_model=${STT_MODEL:-whisper-1}
      fi
      ;;
    opencode-go)
      stt_host=opencode.ai
      stt_path=/inference/go/openai/v1/chat/completions
      [[ $OPENCODE_STT_MODEL == gemini-4-argon || $OPENCODE_STT_MODEL == mimo-v2.6-flash ]] ||
        die "OPENCODE_STT_MODEL は gemini-4-argon / mimo-v2.6-flash から選んでください。"
      stt_model=$OPENCODE_STT_MODEL
      stt_key=$OPENCODE_API_KEY
      ;;
    deepgram)
      stt_host=api.deepgram.com
      stt_path='/v1/listen?model=nova-3&language=ja'
      stt_model=nova-3
      stt_key=$DEEPGRAM_API_KEY
      ;;
    local)
      stt_host=$LOCAL_HOST
      stt_port=$LOCAL_STT_PORT
      stt_tls=false
      stt_model=$LOCAL_STT_MODEL
      stt_key=''
      ;;
    compatible)
      stt_host=$STT_HOST
      stt_key=$STT_API_KEY
      stt_model=${STT_MODEL:-whisper-1}
      ;;
    *) die "STT_PROVIDER は auto / opencode-go / openai / deepgram / local / compatible / abacus から選んでください。" ;;
  esac
  [[ $FACE_ID == 0 || $FACE_ID == 1 ]] || die "FACE_ID は0か1です。"
  if [[ $FACE_ID == 1 ]]; then
    [[ -n $RAPIDAPI_KEY ]] || die "顔照合（FACE_ID=1）には RAPIDAPI_KEY が必要です。task setup:stackchan で設定してください。"
    (((plugin_mask & 2) != 0)) || warn "カメラのプラグインが未導入のため、顔照合は動きません。"
  else
    RAPIDAPI_KEY=''
  fi
  if [[ $PREFER_LOCAL != 1 ]]; then
    (((plugin_mask & 16) == 0)) || [[ -n $llm_key ]] || die "AI会話には $llm_key_name が必要です。task setup:stackchan で設定してください。"
    if (((plugin_mask & 1) != 0)); then
      if [[ $stt_provider == local ]]; then
        [[ -n $stt_host ]] || die "LAN の音声認識には LOCAL_HOST が必要です。"
      else
        [[ -n $stt_key ]] || die "本体の音声入力には $stt_provider の API キーが必要です。"
      fi
    fi
  fi
  [[ $stt_provider == local || $stt_host =~ ^[A-Za-z0-9.-]+$ ]] || die "STT_HOST が不正です。"
  [[ -z $LOCAL_HOST || $LOCAL_HOST =~ ^[A-Za-z0-9.-]+$ ]] || die "LOCAL_HOST が不正です。"
  [[ $PREFER_LOCAL == 0 || $PREFER_LOCAL == 1 ]] || die "PREFER_LOCAL は0か1です。"
  for p in "$LOCAL_LLM_PORT" "$LOCAL_STT_PORT"; do
    if [[ ! $p =~ ^[0-9]+$ ]] || ((10#$p < 1 || 10#$p > 65535)); then
      die "ポート番号が不正です: $p"
    fi
  done
  [[ $MONTHLY_BUDGET_USD =~ ^[0-9]+(\.[0-9]+)?$ ]] || die "MONTHLY_BUDGET_USD が不正です。"
  [[ $ABACUS_MONTHLY_CREDITS =~ ^[0-9]{1,7}$ ]] || die "ABACUS_MONTHLY_CREDITS は7桁以内の整数です。"
  [[ $ABACUS_RENEWAL_JST =~ ^(0[1-9]|[12][0-9]|3[01])T([01][0-9]|2[0-3]):([0-5][0-9])$ ]] ||
    die "ABACUS_RENEWAL_JST は更新日と時刻を日本時間で指定します（例 01T12:30）。"
  renewal_day=$((10#${BASH_REMATCH[1]}))
  renewal_minute=$((10#${BASH_REMATCH[2]} * 60 + 10#${BASH_REMATCH[3]}))
  # 整数なら小数点を補い、常に有効なfloatリテラルにする（5 -> 5.0, 5.5 -> 5.5）。
  if [[ $MONTHLY_BUDGET_USD == *.* ]]; then
    budget_literal=$MONTHLY_BUDGET_USD
  else
    budget_literal=$MONTHLY_BUDGET_USD.0
  fi

  escape_c() { printf '%s' "$1" | sed -e 's/\\/\\\\/g' -e 's/"/\\"/g'; }

  mkdir -p "$build_source"
  # arduino-cli upload uses only the sketch name and the verified binary files.
  cp "$source_sketch/StackchanVoice.ino" "$build_source/"
  umask 077
  # 本体とPCの通信専用鍵。再ビルドで変更せず、ブラウザーへも渡さない。
  remote_token_file="$REPO_ROOT/.local/stackchan-remote-token"
  if [[ ! -s $remote_token_file ]]; then
    python3 -c 'import secrets; print(secrets.token_hex(32))' > "$remote_token_file"
  fi
  chmod 600 "$remote_token_file"
  remote_token=$(< "$remote_token_file")
  [[ $remote_token =~ ^[0-9a-f]{64}$ ]] || die "遠隔操作用tokenの形式が不正です。"
  source_id=$(python3 "$SCRIPT_DIR/package-info.py" id "$plugin_mask")
  firmware_version=$(< "$SCRIPT_DIR/VERSION")
  {
    printf '#pragma once\n'
    printf '#define SCV_BUILD_ID "%s"\n' "$source_id"
    printf '#define SCV_FIRMWARE_VERSION "%s"\n' "$firmware_version"
    printf '#define SCV_REMOTE_TOKEN "%s"\n' "$remote_token"
    printf '#define SCV_WIFI_SSID "%s"\n' "$(escape_c "$WIFI_SSID")"
    printf '#define SCV_WIFI_PASSWORD "%s"\n' "$(escape_c "$WIFI_PASSWORD")"
    printf '#define SCV_CLOUD_LLM_HOST "%s"\n' "$(escape_c "$llm_host")"
    printf '#define SCV_CLOUD_LLM_PORT 443\n'
    printf '#define SCV_CLOUD_LLM_PATH "%s"\n' "$llm_path"
    printf '#define SCV_CLOUD_LLM_KEY "%s"\n' "$(escape_c "$llm_key")"
    printf '#define SCV_CLOUD_LLM_MODEL "%s"\n' "$(escape_c "$llm_model")"
    printf '#define SCV_CLOUD_STT_TLS %s\n' "$stt_tls"
    printf '#define SCV_CLOUD_STT_HOST "%s"\n' "$(escape_c "$stt_host")"
    printf '#define SCV_CLOUD_STT_PORT %s\n' "$((10#$stt_port))"
    printf '#define SCV_CLOUD_STT_PATH "%s"\n' "$stt_path"
    printf '#define SCV_CLOUD_STT_KEY "%s"\n' "$(escape_c "$stt_key")"
    printf '#define SCV_CLOUD_STT_MODEL "%s"\n' "$(escape_c "$stt_model")"
    printf '#define SCV_LOCAL_HOST "%s"\n' "$(escape_c "$LOCAL_HOST")"
    printf '#define SCV_LOCAL_LLM_PORT %s\n' "$((10#$LOCAL_LLM_PORT))"
    printf '#define SCV_LOCAL_LLM_PATH "/v1/chat/completions"\n'
    printf '#define SCV_LOCAL_LLM_KEY "%s"\n' "$(escape_c "$LOCAL_LLM_KEY")"
    printf '#define SCV_LOCAL_LLM_MODEL "%s"\n' "$(escape_c "$LOCAL_LLM_MODEL")"
    printf '#define SCV_LOCAL_STT_PORT %s\n' "$((10#$LOCAL_STT_PORT))"
    printf '#define SCV_LOCAL_STT_PATH "/v1/audio/transcriptions"\n'
    printf '#define SCV_LOCAL_STT_KEY ""\n'
    printf '#define SCV_LOCAL_STT_MODEL "%s"\n' "$(escape_c "$LOCAL_STT_MODEL")"
    printf '#define SCV_PREFER_LOCAL %s\n' "$PREFER_LOCAL"
    printf '#define SCV_MONTHLY_BUDGET_USD %s\n' "$budget_literal"
    printf '#define SCV_ABACUS_MONTHLY_CREDITS %d\n' "$((10#$ABACUS_MONTHLY_CREDITS))"
    printf '#define SCV_ABACUS_RENEWAL_DAY %d\n' "$renewal_day"
    printf '#define SCV_ABACUS_RENEWAL_MINUTE %d\n' "$renewal_minute"
    printf '#define SCV_FACE_ID %s\n' "$FACE_ID"
    printf '#define SCV_RAPIDAPI_KEY "%s"\n' "$(escape_c "$RAPIDAPI_KEY")"
  } > "$build_source/stackchan_voice_secrets.h"
  header=$build_source/stackchan_voice_secrets.h
fi

log "AKFW を Rust でビルドします（実機への書き込みなし）。"
bash "$SCRIPT_DIR/rust/build.sh" --firmware "$header" "$plugin_mask" "$build_dir" "$ci"
log "ビルド完了: $build_dir"
if [[ $ci != true ]]; then
  # 呼びかけ（ライブ音声会話）を含むときだけ、本体で「ハイ、スタックチャン」を聞き取るモデルを用意する。
  rm -f "$build_dir/stackchan-models.bin"
  if ((plugin_mask & (1 << 10))); then
    python3 "$SCRIPT_DIR/wake-model.py" build "$build_dir/stackchan-models.bin" > /dev/null
    log "呼びかけモデルを用意しました: Hi, Stack Chan（esp-sr WakeNet9）"
  fi
  python3 "$SCRIPT_DIR/package-info.py" built "$source_id" "$plugin_mask"
fi
