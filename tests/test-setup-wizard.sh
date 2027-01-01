#!/usr/bin/env bash
set -euo pipefail

# setup-wizard.sh の get_key/set_key/ask を source して単体テストする。
# 対話フローは main() に隔離してあるので、source しても実行されない。

TEST_ROOT=$(mktemp -d)
trap 'rm -rf -- "$TEST_ROOT"' EXIT

REPO_ROOT=$(CDPATH='' cd -- "$(dirname -- "${BASH_SOURCE[0]}")/.." && pwd)

# 関数だけ読み込む（main は BASH_SOURCE != $0 なので走らない）。
# shellcheck source=../scripts/setup-wizard.sh
source "$REPO_ROOT/scripts/setup-wizard.sh"

firm_env="$TEST_ROOT/.env"
: > "$firm_env"

fail() {
  printf 'FAIL: %s\n' "$1" >&2
  exit 1
}

# ask を任意の入力で呼ぶ。set -e で落ちないことも確認するため rc を拾う。
run_ask() {
  local input=$1
  shift
  local rc
  set +e
  ask "$@" > /dev/null 2>&1 <<< "$input"
  rc=$?
  set -e
  [[ $rc == 0 ]] || fail "ask が非0を返した (args: $*, rc=$rc)"
}

# --- get_key / set_key ラウンドトリップ ---
set_key FOO bar
[[ $(get_key FOO) == bar ]] || fail "set_key/get_key roundtrip"
set_key FOO baz # 既存キーは重複せず置換される
[[ $(get_key FOO) == baz ]] || fail "set_key 置換"
[[ $(grep -c '^FOO=' "$firm_env") == 1 ]] || fail "FOO が重複した"

# --- 未設定 + 値入力 → セットされる ---
: > "$firm_env"
run_ask 'newval' WIFI_SSID "SSID"
[[ $(get_key WIFI_SSID) == newval ]] || fail "未設定に値を入れられない"

# --- .env.exampleの仮値は未設定扱い。空Enterで仮値を設定済みとして維持しない ---
set_key WIFI_SSID change-me
run_ask 'home-ap' WIFI_SSID "SSID"
[[ $(get_key WIFI_SSID) == home-ap ]] || fail "仮値の上に入力できない"
set_key DEEPSEEK_API sk-xxxxxxxx
run_ask 'sk-real' DEEPSEEK_API "APIキー" '^[A-Za-z0-9._-]+$' secret
[[ $(get_key DEEPSEEK_API) == sk-real ]] || fail "秘密の仮値を設定済みとして扱った"

# --- 未設定 + 空Enter → 何も書かない（スキップ） ---
: > "$firm_env"
run_ask '' WIFI_SSID "SSID"
[[ -z $(get_key WIFI_SSID) ]] || fail "未設定の空Enterで値が入った"

# --- 設定済み + 空Enter → 現状維持 ---
set_key LOCAL_LLM_MODEL "qwen2.5:3b"
run_ask '' LOCAL_LLM_MODEL "モデル"
[[ $(get_key LOCAL_LLM_MODEL) == "qwen2.5:3b" ]] || fail "空Enterで維持されない"

# --- 設定済み + 新しい正しい値 → 上書き ---
run_ask 'llama3.2:3b' LOCAL_LLM_MODEL "モデル"
[[ $(get_key LOCAL_LLM_MODEL) == "llama3.2:3b" ]] || fail "正しい値で上書きされない"

# --- 不正な値 → 上書きしない（その後 空Enterで維持） ---
set_key MONTHLY_BUDGET_USD 5
# "y"(不正) の後に 空Enter を与える → 5 のまま
run_ask $'y\n' MONTHLY_BUDGET_USD "予算" '^[0-9]+(\.[0-9]+)?$'
[[ $(get_key MONTHLY_BUDGET_USD) == 5 ]] || fail "不正値で上書きされた"

# --- 不正 → 正しい値 の順で最終的に採用 ---
run_ask $'abc\n7.5\n' MONTHLY_BUDGET_USD "予算" '^[0-9]+(\.[0-9]+)?$'
[[ $(get_key MONTHLY_BUDGET_USD) == 7.5 ]] || fail "再入力の正しい値が採用されない"

# --- 秘密: 設定済み + "Y"(このまま) → 変更しない ---
set_key DEEPSEEK_API "sk-original"
run_ask 'Y' DEEPSEEK_API "APIキー" '^[A-Za-z0-9._-]+$' secret
[[ $(get_key DEEPSEEK_API) == "sk-original" ]] || fail "秘密Yで維持されない"

# --- 秘密: 設定済み + "n" → 新しい値を入力して上書き ---
run_ask $'n\nsk-newkey' DEEPSEEK_API "APIキー" '^[A-Za-z0-9._-]+$' secret
[[ $(get_key DEEPSEEK_API) == "sk-newkey" ]] || fail "秘密nで上書きされない"

# --- 秘密: 不正な新値は上書きしない（nの後に不正→空Enterで維持） ---
set_key DEEPSEEK_API "sk-keepme"
run_ask $'n\nbad key with space\n' DEEPSEEK_API "APIキー" '^[A-Za-z0-9._-]+$' secret
[[ $(get_key DEEPSEEK_API) == "sk-keepme" ]] || fail "秘密の不正値で上書きされた"

# 実際のウィザードを専用ディレクトリで動かす。PCのWi-Fiは取り込まない。
M5_REPO_ROOT=$TEST_ROOT
M5_ENV_FILE=$TEST_ROOT/.env.old
mkdir -p "$TEST_ROOT/stackchan/voice"
cp "$REPO_ROOT/stackchan/voice/.env.example" "$TEST_ROOT/stackchan/voice/"
printf '%s\n' n demo-wifi demo-password invalid 2 demo-chat '' '' 7.5 '' | main > /dev/null 2>&1
firm_env="$TEST_ROOT/stackchan/voice/.env"
[[ $(get_key CLOUD_LLM_PROVIDER) == openai && $(get_key OPENAI_API_KEY) == demo-chat ]] ||
  fail "初回設定でGPTの会話先とキーが保存されない"
[[ $(get_key OPENAI_MODEL) == gpt-6.1-terra ]] || fail "GPTの既定モデルが保存されない"
[[ -z $(get_key STT_API_KEY) && $(get_key MONTHLY_BUDGET_USD) == 7.5 ]] ||
  fail "GPTとOpenAI音声認識では共通キーを1回だけ尋ねる"
[[ $(stat -c %a "$firm_env") == 600 ]] || fail "保存先の権限が600ではない"
[[ $(get_key FACE_ID) == 0 ]] || fail "顔照合が既定で有効になった"

ask_chat_provider <<< $'\n\ngpt-4o-mini' > /dev/null
[[ $(get_key OPENAI_API_KEY) == demo-chat && $(get_key OPENAI_MODEL) == gpt-4o-mini ]] ||
  fail "GPTのキー維持とモデルの変更"
ask_chat_provider <<< $'1\ndeepseek-test' > /dev/null
[[ $(get_key CLOUD_LLM_PROVIDER) == deepseek && $(get_key DEEPSEEK_API) == deepseek-test ]] ||
  fail "DeepSeekへの切替"
[[ $(get_key OPENAI_API_KEY) == demo-chat ]] || fail "切替時にGPTキーが失われた"

set_key OPENAI_API_KEY ''
printf 'OPENAI_API_KEY=previous-chat-test\n' > "$M5_ENV_FILE"
ask_chat_provider <<< $'2\ny\n' > /dev/null
[[ $(get_key OPENAI_API_KEY) == previous-chat-test ]] || fail "以前のGPTキーを引き継げない"
: > "$M5_ENV_FILE"
set_key OPENAI_API_KEY ''
set_key STT_API_KEY audio-test
ask_chat_provider <<< $'2\n\n' > /dev/null
[[ $(get_key OPENAI_API_KEY) == audio-test && -z $(get_key STT_API_KEY) ]] ||
  fail "旧OpenAI音声認識キーを共通キーに移行できない"
ask_chat_provider <<< $'2\nn\nrotated-test\n' > /dev/null
[[ $(get_key OPENAI_API_KEY) == rotated-test && -z $(get_key STT_API_KEY) ]] ||
  fail "共通キーの更新"
printf '%s\n' n '' '' 1 '' '' '' 8 '' | main > /dev/null 2>&1
[[ $(get_key CLOUD_LLM_PROVIDER) == deepseek && $(get_key MONTHLY_BUDGET_USD) == 8 ]] || fail "DeepSeekの再設定"
[[ $(get_key OPENAI_API_KEY) == rotated-test && -z $(get_key STT_API_KEY) ]] ||
  fail "DeepSeekに戻すとOpenAI音声認識のキーが失われる"
set_key OPENAI_API_KEY ''
set_key STT_HOST example.org
set_key STT_API_KEY other-service
ask_chat_provider <<< $'2\nseparate-chat\n' > /dev/null
[[ $(get_key OPENAI_API_KEY) == separate-chat && $(get_key STT_API_KEY) == other-service ]] ||
  fail "他社音声認識サービスの専用キーを維持できない"

# OpenCode Go: 会話と本体マイクの文字起こしで同じキーを使う。
: > "$M5_ENV_FILE"
ask_chat_provider <<< $'3\ngo-test-key\n' > /dev/null
[[ $(get_key CLOUD_LLM_PROVIDER) == opencode-go && $(get_key OPENCODE_API_KEY) == go-test-key ]] ||
  fail "OpenCode Go の会話先とキーが保存されない"
[[ $(get_key OPENCODE_MODEL) == deepseek-v4.1-flash ]] || fail "Go の既定モデルが保存されない"
ask_chat_provider <<< $'go\n\nbad-model\nglm-5.3-flash\n' > /dev/null
[[ $(get_key OPENCODE_API_KEY) == go-test-key && $(get_key OPENCODE_MODEL) == glm-5.3-flash ]] ||
  fail "Go のキー維持とモデルの変更"
# リポジトリ直下の .env の OPENGO はコピーせず、ビルド時に読む。
set_key OPENCODE_API_KEY ''
printf 'OPENGO=root-go-key\nRAPIDAPI=root-rapid-key\n' > "$M5_ENV_FILE"
ask_chat_provider <<< $'3\n\n' > /dev/null
[[ -z $(get_key OPENCODE_API_KEY) ]] || fail "ルート .env の Go キーを複製した"
! grep -q 'root-go-key' "$firm_env" || fail "ルート .env の Go キーが本体用 .env に入った"
printf '%s\n' n '' '' 3 '' '' '' '' | main > /dev/null 2>&1
[[ $(get_key CLOUD_LLM_PROVIDER) == opencode-go && $(get_key FACE_ID) == 0 ]] ||
  fail "Go の再設定で音声認識キーを尋ねた"

[[ $(get_key STT_PROVIDER) == auto ]] || fail "Enter で従来の自動選択が失われた"
ask_stt_provider <<< $'invalid\n3\nfixture-deepgram' > /dev/null 2>&1
[[ $(get_key STT_PROVIDER) == deepgram && $(get_key DEEPGRAM_API_KEY) == fixture-deepgram &&
$(get_key CLOUD_LLM_PROVIDER) == opencode-go ]] || fail "Go の会話設定を保って Deepgram に切り替える"
ask_stt_provider <<< $'4\nwhisper.lan\n8080\nsmall' > /dev/null
[[ $(get_key STT_PROVIDER) == local && $(get_key LOCAL_HOST) == whisper.lan &&
$(get_key LOCAL_STT_PORT) == 8080 && $(get_key LOCAL_STT_MODEL) == small ]] || fail "LAN の Whisper の設定"
ask_stt_provider <<< $'5\n' > /dev/null
[[ $(get_key STT_PROVIDER) == compatible && $(get_key STT_API_KEY) == other-service &&
$(get_key DEEPGRAM_API_KEY) == fixture-deepgram ]] || fail "互換 API のキーを維持する"
ask_stt_provider <<< $'2\n' > /dev/null
[[ $(get_key STT_PROVIDER) == openai && $(get_key OPENAI_API_KEY) == separate-chat &&
$(get_key STT_API_KEY) == other-service ]] || fail "OpenAI と互換 API のキーを分ける"
ask_chat_provider <<< $'1\n' > /dev/null
ask_stt_provider <<< '1' > /dev/null
[[ $(get_key STT_PROVIDER) == opencode-go && -z $(get_key OPENCODE_API_KEY) ]] || fail "音声認識だけで Go のルートキーを使う"
ask_stt_provider <<< $'0\n' > /dev/null
[[ $(get_key STT_PROVIDER) == auto &&
$(resolve_stt_provider '' opencode-go example.org) == opencode-go &&
$(resolve_stt_provider auto deepseek example.org) == compatible &&
$(resolve_stt_provider '' deepseek '') == openai ]] || fail "既存設定の自動選択"

# Abacus を選んでも以前のプロバイダーの登録値を保持する。
printf 'ABACUS_API_KEY=root-abacus-test\n' >> "$M5_ENV_FILE"
set_key OPENCODE_STT_MODEL gemini-4-argon
ask_chat_provider <<< '4' > /dev/null
ask_stt_provider <<< '6' > /dev/null
ask_abacus_budget <<< $'14000\n08T09:05' > /dev/null
ask_abacus_budget <<< $'\n' > /dev/null
[[ $(get_key ABACUS_MONTHLY_CREDITS) == 14000 && $(get_key ABACUS_RENEWAL_JST) == 08T09:05 ]] ||
  fail "Abacus の契約情報の登録と維持"
[[ $(get_key CLOUD_LLM_PROVIDER) == abacus && $(get_key STT_PROVIDER) == abacus &&
-z $(get_key ABACUS_API_KEY) && $(get_key OPENCODE_MODEL) == glm-5.3-flash &&
$(get_key OPENCODE_STT_MODEL) == gemini-4-argon && $(get_key STT_API_KEY) == other-service &&
$(env_get OPENGO "$M5_ENV_FILE") == root-go-key ]] || fail "Abacus の設定と従来の登録値"
[[ $(resolve_stt_provider auto abacus example.org) == abacus &&
$(resolve_stt_provider abacus opencode-go '') == abacus &&
$(resolve_stt_provider local abacus '') == local ]] || fail "Abacus の自動選択と明示指定"

# 実機用の設定生成まで進め、コンパイラの代わりに終了コード 77 で止める。
(
  cd "$TEST_ROOT"
  mkdir -p scripts/lib bin
  cp "$REPO_ROOT/versions.env" .
  cp "$REPO_ROOT"/scripts/lib/{common,rust-paths}.sh scripts/lib/
  cp "$REPO_ROOT"/stackchan/voice/{VERSION,plugins.json,build.sh,lock.sh,package-info.py,wake-model.py} stackchan/voice/
  cp -R "$REPO_ROOT/stackchan/voice/StackchanVoice" stackchan/voice/
  cp -R "$REPO_ROOT/stackchan/voice/rust" stackchan/voice/
  mkdir -p stackchan/voice/firmware
  cp -R "$REPO_ROOT"/stackchan/voice/firmware/{src,Cargo.toml,Cargo.lock,build.py,sdk.h} stackchan/voice/firmware/
  printf 'exit 77\n' > stackchan/voice/rust/build.sh
  : > stackchan/voice/patch-avatar.py
  printf '#!/usr/bin/env bash\nexit 77\n' > bin/arduino-cli
  chmod +x bin/arduino-cli
  export PATH="$TEST_ROOT/bin:$PATH" M5_ENV_FILE
  code=0
  bash stackchan/voice/build.sh --plugins=17 > /dev/null || code=$?
  [[ $code == 77 ]] || fail "Abacus の設定でコンパイルに到達しない"
  header=.local/generated/voice/StackchanVoice/stackchan_voice_secrets.h
  for role in LLM STT; do
    grep -Fqx "#define SCV_CLOUD_${role}_HOST \"routellm.abacus.ai\"" "$header"
    grep -Fqx "#define SCV_CLOUD_${role}_PATH \"/v1/chat/completions\"" "$header"
    grep -Fqx "#define SCV_CLOUD_${role}_KEY \"root-abacus-test\"" "$header"
  done
  grep -Fqx '#define SCV_CLOUD_LLM_MODEL "deepseek-ai/DeepSeek-V4.1-Flash-1214"' "$header"
  grep -Fqx '#define SCV_CLOUD_STT_MODEL "gemini-3.5-flash-lite"' "$header"
  grep -Fqx '#define SCV_ABACUS_MONTHLY_CREDITS 14000' "$header"
  grep -Fqx '#define SCV_ABACUS_RENEWAL_DAY 8' "$header"
  grep -Fqx '#define SCV_ABACUS_RENEWAL_MINUTE 545' "$header"
  ! grep -Eq 'root-go-key|gemini-4-argon' "$header" || fail "Go の設定が混入した"
  for bad in 00T00:00 32T00:00 01T24:00 10T23:60; do
    set_key ABACUS_RENEWAL_JST "$bad"
    code=0
    bash stackchan/voice/build.sh --plugins=17 > /dev/null 2>&1 || code=$?
    [[ $code == 1 ]] || fail "無効な更新時刻を許可した"
  done
  set_key ABACUS_RENEWAL_JST 01T00:00
  set_key ABACUS_MONTHLY_CREDITS 10000000
  code=0
  bash stackchan/voice/build.sh --plugins=17 > /dev/null 2>&1 || code=$?
  [[ $code == 1 ]] || fail "過大な月間枠を許可した"
  set_key ABACUS_MONTHLY_CREDITS 20000
  printf 'OPENGO=root-go-key\n' > .env
  code=0
  M5_ENV_FILE="$TEST_ROOT/.env" bash stackchan/voice/build.sh --plugins=17 > /dev/null 2>&1 || code=$?
  [[ $code == 1 ]] || fail "Abacus キーなしで Go に戻ってはいけない"
)

# 顔照合は選んだときだけ有効にする。キーはルート .env か本体用 .env。
ask_face_id <<< 'y' > /dev/null
[[ $(get_key FACE_ID) == 1 && -z $(get_key RAPIDAPI_KEY) ]] || fail "ルート .env の RapidAPI キーで顔照合を有効にできない"
ask_face_id <<< '' > /dev/null
[[ $(get_key FACE_ID) == 1 ]] || fail "Enter で顔照合の設定が維持されない"
ask_face_id <<< 'n' > /dev/null
[[ $(get_key FACE_ID) == 0 ]] || fail "顔照合を無効にできない"
: > "$M5_ENV_FILE"
set_key CLOUD_LLM_PROVIDER opencode-go
ask_stt_provider <<< $'abacus\nfixture-abacus' > /dev/null
[[ $(get_key ABACUS_API_KEY) == fixture-abacus && $(get_key CLOUD_LLM_PROVIDER) == opencode-go ]] ||
  fail "音声認識のみ Abacus に切り替える"
ask_face_id <<< $'y\nrapid-test-key\n' > /dev/null
[[ $(get_key FACE_ID) == 1 && $(get_key RAPIDAPI_KEY) == rapid-test-key ]] || fail "RapidAPI キーを保存できない"

printf 'setup-wizard tests: OK\n'
