#!/usr/bin/env bash
set -euo pipefail

cd -- "$(dirname -- "${BASH_SOURCE[0]}")/.."
umask 077
snapshot=$(mktemp -d)
trap 'rm -rf -- "$snapshot"' EXIT
git ls-files --cached --others --exclude-standard -z > "$snapshot/files"
mkdir "$snapshot/tree"
while IFS= read -r -d '' path; do
  if [[ $path == .local/* ]]; then
    echo "公開対象にローカル生成物があります: $path" >&2
    exit 1
  fi
  case "${path##*/}" in
    .env.example) ;;
    .env | .env.* | *_secrets.h | openai.key)
      echo "公開対象に秘密設定ファイルがあります: $path" >&2
      exit 1
      ;;
  esac
  if [[ -f $path && ! -L $path ]]; then
    cp --parents -- "$path" "$snapshot/tree/"
  fi
done < "$snapshot/files"
gitleaks dir --redact=100 --no-banner "$snapshot/tree"
gitleaks git --redact=100 --no-banner --staged
gitleaks git --redact=100 --no-banner --log-opts=--all
