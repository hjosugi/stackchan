# StackChan の作業と実機確認

- この作業ツリーで依頼された実装・ローカル検査・動作確認は続けて進める。ユーザーが依頼した本体への反映と、今回の管理サービスの再起動は、同じ対象について会話で許可を取り直さない。
- 次回以降も、同じ対象・範囲で承認済みの作業は確認を繰り返さない。管理画面の修正は全タブのブラウザー検証まで、ファームウェア名の変更は関連表示とビルドの検証まで進める。ファームウェア名と本体の呼び名は別の設定として扱う。
- 実行許可を再利用できるよう、リポジトリのルートで以下の固定コマンドを直接使う。通常の検査に、毎回名前が変わる `/tmp` のスクリプトやシェルのラッパーを作らない。
  - 全体検査は `nix develop --no-write-lock-file -c task check`。
  - 管理画面のブラウザー検証は `task stackchan:control:browser:test`。このPCでは `PLAYWRIGHT_MODULE` と `PLAYWRIGHT_CHROMIUM` を指定したコマンドに保存済みの実行許可がある。そのコマンドをそのまま再利用する。
  - ビルドのみは `nix develop --no-write-lock-file -c task stackchan:build`。
  - 依頼された書き込みは `nix develop --no-write-lock-file -c task stackchan:flash:run`。このタスクが USB の登録情報・復旧用バックアップ・成果物を照合する。
  - 書き込み後は `task --dir /home/hiro/ghq/github.com/hjosugi/stackchan --taskfile /home/hiro/ghq/github.com/hjosugi/stackchan/Taskfile.yml stackchan:status --` で再起動した本体の版と導入記録、音声モードを照合する。管理アプリの修正を反映する場合、ユーザーサービスが起動していれば `systemctl --user restart stackchan-control.service` を使う。
- 任意モデルは `python3 pc/stackchan-control/face_models.py`、PC管理アプリの依存関係は `uv sync --project pc/stackchan-control --frozen`。既存の実行許可を使い、新たにサンドボックスの承認が必要な場合だけ、対象を限定した許可をリクエストする。
- リモート操作は個人の AGENTS.md にあるリポジトリ境界・著者・破壊的操作のルールに従う。ローカル作業への許可から、外部リポジトリの作成や push の権限を推定しない。
- main への通常 push と PR・ブランチ整理を依頼された場合は、承認済みの対象と操作をまとめて一度伝え、検査、push、CI、整理後の状態確認まで進める。同じリポジトリ・対象・操作について会話で確認を繰り返さない。公開前の秘密情報検査は `nix develop --no-write-lock-file -c ./scripts/scan-secrets.sh` の保存済み実行許可を使う。
- CI 待機には保存済みの `gh run list` と `gh run view` を使う。`--repo hjosugi/stackchan` と push したコミットを照合し、完了まで間隔を空けて同じ run を読む。run 番号ごとの新しい実行許可は作らない。
