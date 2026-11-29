import { Server } from "@modelcontextprotocol/sdk/server/index.js";
import { StdioServerTransport } from "@modelcontextprotocol/sdk/server/stdio.js";
import { CallToolRequestSchema, ListToolsRequestSchema, type Tool } from "@modelcontextprotocol/sdk/types.js";
import { deviceRequest, pairDevice } from "./device.ts";
import { publishNotice } from "./push.ts";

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
  return deviceRequest(name, args);
}

if (mode === "--pair") {
  await pairDevice();
} else if (mode === "--stop-hook") {
  // Claude Code の Stop イベント。会話本文や作業ファイル名は送らない。
  const deliveries = [invoke("notify", { text: "Claude Code の返答が届いたよ" })
    .catch(() => console.error("StackChan に通知できませんでした"))];
  if (process.env.STACKCHAN_NTFY_URL || process.env.STACKCHAN_NTFY_TOKEN) {
    deliveries.push(publishNotice("finished").catch(() => console.error("スマホ・ブラウザに通知できませんでした")));
  }
  await Promise.all(deliveries);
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
