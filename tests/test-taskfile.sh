#!/usr/bin/env bash
set -euo pipefail

REPO_ROOT=$(CDPATH='' cd -- "$(dirname -- "${BASH_SOURCE[0]}")/.." && pwd)

[[ -f $REPO_ROOT/Taskfile.yml ]] || {
  echo "Taskfile.ymlがありません。" >&2
  exit 1
}
[[ ! -e $REPO_ROOT/Makefile ]] || {
  echo "Makefileが残っています。" >&2
  exit 1
}

task_list_json=$(task --dir "$REPO_ROOT" --list-all --json)
expected_tasks=(
  check
  setup:stackchan
  setup:completion
  device:detect
  device:init
  device:select
  device:grant-port
  device:grant:persist
  device:grant:persist:run
  device:backup:run
  arduino:setup
  stackchan:build
  stackchan:rust:test
  stackchan:mcp:build
  stackchan:mcp:verify
  stackchan:mcp
  stackchan:build:ci
  stackchan:flash
  stackchan:flash:run
  stackchan:control
  stackchan:control:test
  stackchan:factory:setup
  stackchan:factory:build
  stackchan:community:install
  stackchan:screen-link:build
  stackchan:screen-link:ci
)
for task_name in "${expected_tasks[@]}"; do
  jq -e --arg task_name "$task_name" \
    '.tasks | any(.name == $task_name)' <<< "$task_list_json" > /dev/null || {
    printf '必須taskがありません: %s\n' "$task_name" >&2
    exit 1
  }
done

task --silent --dir "$REPO_ROOT" list > /dev/null
if task --dir "$REPO_ROOT" device:select > /dev/null 2>&1; then
  echo "MODELなしのdevice:selectが成功しました。" >&2
  exit 1
fi

printf 'Taskfile tests: OK\n'
