#![forbid(unsafe_code)]
mod catalog;
mod device;

use catalog::Entry;
use device::Device;
use rmcp::model::*;
use rmcp::service::{RequestContext, RoleServer};
use rmcp::transport::async_rw::AsyncRwTransport;
use rmcp::{ServerHandler, ServiceExt};
use std::sync::Arc;

#[derive(Clone)]
struct StackChan {
    entries: Arc<Vec<Entry>>,
    device: Arc<Device>,
}

impl ServerHandler for StackChan {
    fn get_info(&self) -> ServerConfig {
        ServerConfig::new(ServerCapabilities::builder().enable_tools().build())
            .with_server_info(Implementation::new(env!("CARGO_PKG_NAME"),env!("CARGO_PKG_VERSION")))
            .with_instructions("StackChan の実機を操作します。首を動かす、撮影する、録音や質問を外部に送るときは利用者の指示を確認してください。")
    }

    fn get_tool(&self, name: &str) -> Option<Tool> {
        self.entries
            .iter()
            .find(|e| e.name == name)
            .map(Entry::tool)
    }

    async fn list_tools(
        &self,
        request: Option<PaginatedRequestParams>,
        _: RequestContext<RoleServer>,
    ) -> Result<ListToolsResult, rmcp::ErrorData> {
        if request.is_some_and(|p| p.cursor.is_some()) {
            return Err(rmcp::ErrorData::invalid_params("unknown cursor", None));
        }
        Ok(ListToolsResult::with_all_items(
            self.entries.iter().map(Entry::tool).collect(),
        ))
    }

    async fn call_tool(
        &self,
        request: CallToolRequestParams,
        _: RequestContext<RoleServer>,
    ) -> Result<CallToolResponse, rmcp::ErrorData> {
        let entry = self
            .entries
            .iter()
            .find(|e| e.name == request.name)
            .ok_or_else(|| {
                rmcp::ErrorData::invalid_params("未対応または無効なツールです。", None)
            })?;
        let args = request.arguments.unwrap_or_default();
        let command = entry
            .validate(args)
            .map_err(|msg| rmcp::ErrorData::invalid_params(msg, None))?;
        let response = match self.device.execute(entry, command).await {
            Ok(result) => result,
            Err(msg) => CallToolResult::error(vec![ContentBlock::text(msg)]),
        };
        Ok(response.into())
    }
}

#[tokio::main(flavor = "current_thread")]
async fn main() -> std::process::ExitCode {
    let flags: Vec<_> = std::env::args().skip(1).collect();
    if flags.iter().any(|s| s == "--help" || s == "-h") {
        eprintln!("{}", catalog::USAGE);
        return std::process::ExitCode::SUCCESS;
    }
    let (Ok(entries), Ok(device)) = (catalog::select(&flags), Device::local()) else {
        eprintln!("{}", catalog::USAGE);
        return std::process::ExitCode::FAILURE;
    };
    let server = StackChan {
        entries: Arc::new(entries),
        device: Arc::new(device),
    };
    let io =
        AsyncRwTransport::new(tokio::io::stdin(), tokio::io::stdout()).with_max_line_length(65536);
    if let Ok(running) = server.serve(io).await
        && running.waiting().await.is_ok()
    {
        return std::process::ExitCode::SUCCESS;
    }
    eprintln!("MCP の通信を終了しました。");
    std::process::ExitCode::FAILURE
}
