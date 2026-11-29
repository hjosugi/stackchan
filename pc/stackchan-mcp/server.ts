import { Server } from "@modelcontextprotocol/sdk/server/index.js";
import { StdioServerTransport } from "@modelcontextprotocol/sdk/server/stdio.js";
import { CallToolRequestSchema, ListToolsRequestSchema, type Tool } from "@modelcontextprotocol/sdk/types.js";
import { mkdir, readFile, rename, writeFile } from "node:fs/promises";
import { randomUUID } from "node:crypto";
import { createInterface } from "node:readline/promises";

const local = new URL("../../.local/", import.meta.url);
const credentials = new URL("control.json", local);

function endpoint(url: string, token: string) {
  const target = new URL(url);
  if (!["http:", "https:"].includes(target.protocol) || target.username || target.password ||
      target.pathname !== "/" || target.search || target.hash || !/^[0-9a-f]{32}$/.test(token)) {
    throw Error("本体の URL と32桁の接続キーを確認してください");
  }
  return { url: target.origin, token };
}

async function connection() {
  if (process.env.STACKCHAN_URL || process.env.STACKCHAN_TOKEN) {
    return endpoint(process.env.STACKCHAN_URL ?? "", process.env.STACKCHAN_TOKEN ?? "");
  }
  const data = JSON.parse(await readFile(credentials, "utf8"));
  return endpoint(data.url, data.token);
}

type Parameters = Tool["inputSchema"]["properties"];
function tool(name: string, description: string, properties: Parameters = {}): Tool {
  return { name, description, inputSchema: {
    type: "object", properties, required: Object.keys(properties), additionalProperties: false,
  }};
}

const message = { text: { type: "string", minLength: 1, maxLength: 384, description: "UTF-8で384バイトまで" } };
const allTools = [
  tool("status", "電池、SD、Wi-Fi、加速度、ボディ有無と頭タッチを読む"),
  tool("notify", "机のロボットに字幕を表示", message),
  tool("speak", "本体に字幕を出し、OpenAI の有料音声合成で読み上げる", message),
  tool("listen", "本体のマイクで最長8秒録音し OpenAI に送って文字起こしする"),
  tool("take_photo", "本体のカメラで1枚撮影して画像を返す"),
  tool("set_face", "顔の表情を変える", { face: { type: "string", enum: ["neutral","happy","sad","thinking"] } }),
  tool("move_head", "K151 の首を指定角度へ動かす", {
    yaw: { type: "integer", minimum: -90, maximum: 90 }, pitch: { type: "integer", minimum: 5, maximum: 85 },
  }),
  tool("set_led", "K151 のリング全体の色を設定。000000 で消灯", {
    rgb: { type: "string", pattern: "^[a-fA-F0-9]{6}$" },
  }),
];

const mode = process.argv[2];
if (mode && !["--desk", "--pair", "--stop-hook"].includes(mode)) {
  throw Error("使用方法: node server.ts [--desk | --pair | --stop-hook]");
}
// 共有チャット用。列挙と実行の両方に同じリストを使う。
const deskTools = new Set(["status", "notify", "set_face", "set_led"]);
const tools = mode === "--desk" ? allTools.filter(t => deskTools.has(t.name)) : allTools;

async function invoke(name: string, args: Record<string, unknown>) {
  if (!tools.some(t => t.name === name)) throw Error("Unknown tool");
  const { url, token } = await connection();
  const res = await fetch(url + "/api/" + name, {
    method: "POST", redirect: "error", signal: AbortSignal.timeout(90000),
    headers: { Authorization: "Bearer " + token, "Content-Type": "application/json" },
    body: JSON.stringify(args),
  });
  const data = await res.json();
  if (!res.ok) throw Error(typeof data.error === "string" ? data.error : "Device HTTP " + res.status);
  return data;
}

if (process.argv[2] === "--pair") {
  const terminal = createInterface({ input: process.stdin, output: process.stderr });
  try {
    const url = await terminal.question("本体の URL (http://192.168.../) > ");
    const token = await terminal.question("接続キー > ");
    const config = endpoint(url.trim(), token.trim());
    await mkdir(local, { recursive: true, mode: 0o700 });
    const temporary = new URL("control-" + randomUUID() + ".json", local);
    await writeFile(temporary, JSON.stringify(config), { mode: 0o600, flag: "wx" });
    await rename(temporary, credentials);
    console.error("接続先を .local/control.json に保存しました");
  } finally { terminal.close(); }
} else if (process.argv[2] === "--stop-hook") {
  // Claude Code の Stop イベント。会話本文や作業ファイル名は送らない。
  try { await invoke("notify", { text: "Claude Code の返答が届いたよ" }); }
  catch { console.error("StackChan に通知できませんでした"); }
} else {
  const server = new Server({ name: "stackchan-personal", version: "0.1.0" }, { capabilities: { tools: {} } });
  server.setRequestHandler(ListToolsRequestSchema, async () => ({ tools }));
  server.setRequestHandler(CallToolRequestSchema, async ({ params }) => {
    try {
      const data = await invoke(params.name, params.arguments ?? {});
      if (params.name === "take_photo") {
        const prefix = "data:image/jpeg;base64,";
        if (typeof data.image !== "string" || !data.image.startsWith(prefix)) throw Error("Invalid camera response");
        return { content: [{ type: "image", mimeType: "image/jpeg", data: data.image.slice(prefix.length) }] };
      }
      return { content: [{ type: "text", text: JSON.stringify(data) }] };
    } catch (error) {
      return { isError: true, content: [{ type: "text", text: error instanceof Error ? error.message : "接続失敗" }] };
    }
  });
  await server.connect(new StdioServerTransport());
}
