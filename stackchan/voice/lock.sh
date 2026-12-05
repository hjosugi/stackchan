#!/usr/bin/env bash
# Shared by build.sh and flash.sh; the uploader retains this lock across its build.
require_command flock
mkdir -p "$REPO_ROOT/.local"
voice_lock="$REPO_ROOT/.local/stackchan-flash.lock"
if [[ ! -e /proc/$$/fd/9 || ! /proc/$$/fd/9 -ef $voice_lock ]]; then
  exec 9> "$voice_lock"
fi
flock -n 9 || die "別のStackchanビルド・書き込み処理が実行中です。完了を待ってください。"
