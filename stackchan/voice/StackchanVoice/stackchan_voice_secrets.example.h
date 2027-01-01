#pragma once
#define SCV_REMOTE_TOKEN ""
#define SCV_BUILD_ID "ci"
#define SCV_FIRMWARE_VERSION "0.8.0"

// CI用の安全な例。実機用の値はbuild.shが無視対象の
// stackchan_voice_secrets.h へ生成します。ここには実キーを書かないこと。

#define SCV_WIFI_SSID "change-me"
#define SCV_WIFI_PASSWORD "change-me"

// cloudプロファイル: DeepSeek(頭脳) + OpenAI Whisper(STT)。
#define SCV_CLOUD_LLM_HOST "api.deepseek.com"
#define SCV_CLOUD_LLM_PORT 443
#define SCV_CLOUD_LLM_PATH "/chat/completions"
#define SCV_CLOUD_LLM_KEY "change-me"
#define SCV_CLOUD_LLM_MODEL "deepseek-chat"

#define SCV_CLOUD_STT_TLS true
#define SCV_CLOUD_STT_HOST "api.openai.com"
#define SCV_CLOUD_STT_PORT 443
#define SCV_CLOUD_STT_PATH "/v1/audio/transcriptions"
#define SCV_CLOUD_STT_KEY "change-me"
#define SCV_CLOUD_STT_MODEL "whisper-1"

// localプロファイル: PC上のOpenAI互換サーバ（Ollama + whisperサーバ等）。
#define SCV_LOCAL_HOST "192.0.2.2"
#define SCV_LOCAL_LLM_PORT 11434
#define SCV_LOCAL_LLM_PATH "/v1/chat/completions"
#define SCV_LOCAL_LLM_KEY "ollama"
#define SCV_LOCAL_LLM_MODEL "qwen2.5:3b"

#define SCV_LOCAL_STT_PORT 8000
#define SCV_LOCAL_STT_PATH "/v1/audio/transcriptions"
#define SCV_LOCAL_STT_KEY ""
#define SCV_LOCAL_STT_MODEL "Systran/faster-whisper-small"

// PCが到達可能なら完全ローカルへ自動切替（1=有効）。
#define SCV_PREFER_LOCAL 1

// クラウド会話・音声認識の月額上限（概算USD）と Abacus の契約枠・更新日時。
#define SCV_MONTHLY_BUDGET_USD 5.0f
#define SCV_ABACUS_MONTHLY_CREDITS 20000
#define SCV_ABACUS_RENEWAL_DAY 1
#define SCV_ABACUS_RENEWAL_MINUTE 0

// PCなしの顔照合（RapidAPI AI All-in-One）。CIでは使わない。
#define SCV_FACE_ID 0
#define SCV_RAPIDAPI_KEY ""

#define SCV_EXAMPLE_CONFIG 1
