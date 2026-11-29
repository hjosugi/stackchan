import { resolve } from "node:path";
import { setTimeout as delay } from "node:timers/promises";
import { fileURLToPath } from "node:url";
import { deviceRequest } from "./device.ts";

const messages = {
  test: "StackChan の通知を受信できました。",
  finished: "机のアシスタントから返答が届きました。",
  battery: "StackChan の電池残量が20%以下になりました。",
};

export function pushSettings(env: NodeJS.ProcessEnv) {
  const address = env.STACKCHAN_NTFY_URL ?? "";
  const token = env.STACKCHAN_NTFY_TOKEN?.trim();
  if (!URL.canParse(address)) throw Error("通知先の HTTPS トピック URL を設定してください");
  const url = new URL(address);
  if (url.protocol !== "https:" || url.username || url.password || url.search || url.hash ||
      !/^\/[A-Za-z0-9_-]{1,64}$/.test(url.pathname) || !token || /\s/.test(token)) {
    throw Error("通知先の HTTPS トピック URL と送信用トークンを確認してください");
  }
  return { origin: url.origin, topic: url.pathname.slice(1), token };
}

export async function publishNotice(event: keyof typeof messages, env = process.env, request = fetch) {
  const { origin, topic, token } = pushSettings(env);
  const response = await request(origin, {
    method: "POST", redirect: "error", signal: AbortSignal.timeout(10000),
    headers: { Authorization: "Bearer " + token, "Content-Type": "application/json" },
    body: JSON.stringify({ topic, title: "StackChan", message: messages[event] }),
  });
  if (!response.ok) throw Error("通知サービスが送信を拒否しました (HTTP " + response.status + ")");
}

// 電池値が揺れても同じ低下を繰り返し通知しない。送信に失敗したら次回再試行する。
export async function checkBattery(alreadySent: boolean, level: unknown, notify: () => Promise<void>) {
  if (typeof level !== "number" || !Number.isInteger(level) || level < 0 || level > 100) return alreadySent;
  if (!alreadySent && level <= 20) {
    await notify();
    return true;
  }
  return alreadySent && level < 25;
}

if (process.argv[1] && resolve(process.argv[1]) === fileURLToPath(import.meta.url)) {
  try {
    const mode = process.argv[2];
    if (mode === "test") {
      await publishNotice("test");
      console.log("通知サービスがテスト通知を受け付けました");
    } else if (mode === "watch-battery") {
      pushSettings(process.env);
      let sent = false;
      for (;;) {
        try {
          const status = await deviceRequest("status", {});
          sent = await checkBattery(sent, status.battery_percent, () => publishNotice("battery"));
        } catch { console.error("本体または通知サービスに接続できません。1分後に再試行します"); }
        await delay(60000);
      }
    } else throw Error("push.ts test または watch-battery を指定してください");
  } catch (err) {
    console.error(err instanceof Error ? err.message : "通知に失敗しました");
    process.exitCode = 1;
  }
}
