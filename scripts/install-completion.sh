#!/usr/bin/env bash
set -euo pipefail

# task のシェル補完を .local/ に生成し、有効化する1行を表示する。
# シェルの設定ファイルは書き換えない。実機も操作しない。

SCRIPT_DIR=$(CDPATH='' cd -- "$(dirname -- "${BASH_SOURCE[0]}")" && pwd)
# shellcheck source=lib/common.sh
source "$SCRIPT_DIR/lib/common.sh"

(($# <= 1)) || die "使用方法: $0 [bash|zsh|fish]"
require_command task

shell_name=${1:-$(basename -- "${SHELL:-bash}")}
case "$shell_name" in
  bash | zsh | fish) ;;
  *) die "対応していないシェルです: $shell_name（bash / zsh / fish を指定してください）" ;;
esac

out="$M5_REPO_ROOT/.local/task-completion.$shell_name"
mkdir -p "$M5_REPO_ROOT/.local"
task --completion "$shell_name" > "$out.tmp" || {
  rm -f -- "$out.tmp"
  die "task --completion $shell_name に失敗しました。"
}
mv -f -- "$out.tmp" "$out"

log "シェル補完を生成しました: $out"
log "有効にするには、$shell_name の設定ファイルへ次の1行を追加してください。"
printf '  source %q\n' "$out"
if [[ $shell_name == bash ]]; then
  log "bashではbash-completionの読み込みも必要です。"
fi
