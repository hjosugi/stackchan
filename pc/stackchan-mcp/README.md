# StackChan MCP

[日本語の設定手順と操作一覧](../../docs/ja/stackchan-mcp.md) · [Setup and tool reference](../../docs/stackchan-mcp.md)

Run these commands in the repository root.

```sh
nix develop --no-write-lock-file -c task stackchan:mcp:build
.local/build/mcp/release/stackchan-mcp --help
nix develop --no-write-lock-file -c task stackchan:rust:test
```

Run `.local/build/mcp/release/stackchan-mcp` as a stdio process in the client. The default profile exposes twelve read-only tools. Set `STACKCHAN_HOME` to the absolute path of the paired checkout's `.local` directory if you move the binary. Tool discovery and host tests work offline.
