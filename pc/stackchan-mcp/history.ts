import { resolve } from "node:path";
import { fileURLToPath } from "node:url";
import { deviceRequest } from "./device.ts";

type Reading = { battery_percent: number | null, head_touches: number, uptime_s: number };
type Settings = { url: string, key: string, email: string, password: string };

export function historySettings(env: NodeJS.ProcessEnv): Settings {
  const url = new URL(env.STACKCHAN_DB_URL ?? "");
  const key = env.STACKCHAN_DB_PUBLISHABLE_KEY, email = env.STACKCHAN_DB_EMAIL, password = env.STACKCHAN_DB_PASSWORD;
  if (url.protocol !== "https:" || url.username || url.password || url.pathname !== "/" || url.search || url.hash ||
      !key?.startsWith("sb_publishable_") || !email || !password) {
    throw Error("Supabase の HTTPS URL、publishable key、登録済みメールとパスワードを確認してください");
  }
  return { url: url.origin, key, email, password };
}

export function reading(data: Record<string, unknown>): Reading {
  function counter(name: string) {
    const n = data[name];
    if (typeof n !== "number" || !Number.isSafeInteger(n) || n < 0) throw Error("本体の状態を読み取れません");
    return n;
  }
  const battery = data.battery_percent;
  return {
    battery_percent: typeof battery === "number" && Number.isInteger(battery) && battery >= 0 && battery <= 100 ? battery : null,
    head_touches: counter("head_touches"), uptime_s: counter("uptime_s"),
  };
}

export async function history(settings: Settings, sample?: Reading, request: typeof fetch = fetch) {
  const auth = await request(settings.url + "/auth/v1/token?grant_type=password", {
    method: "POST", redirect: "error", signal: AbortSignal.timeout(15000),
    headers: { apikey: settings.key, "Content-Type": "application/json" },
    body: JSON.stringify({ email: settings.email, password: settings.password }),
  });
  if (!auth.ok) throw Error("Supabase にログインできません (HTTP " + auth.status + ")");
  const session = await auth.json();
  if (typeof session.access_token !== "string" || !session.access_token) throw Error("認証応答にトークンがありません");
  const query = sample ? "" : "?select=created_at,battery_percent,head_touches,uptime_s&order=created_at.desc&limit=20";
  const result = await request(settings.url + "/rest/v1/stackchan_readings" + query, {
    method: sample ? "POST" : "GET", redirect: "error", signal: AbortSignal.timeout(15000),
    headers: { apikey: settings.key, Authorization: "Bearer " + session.access_token,
               "Content-Type": "application/json", Prefer: "return=minimal" },
    body: sample ? JSON.stringify(sample) : undefined,
  });
  if (!result.ok) throw Error("履歴の読み書きに失敗しました (HTTP " + result.status + ")");
  return sample ? "本体の状態を保存しました" : await result.json();
}

if (process.argv[1] && resolve(process.argv[1]) === fileURLToPath(import.meta.url)) {
  try {
    const action = process.argv[2];
    if (action !== "save" && action !== "list") throw Error("history.ts save または list を指定してください");
    const settings = historySettings(process.env);
    const sample = action === "save" ? reading(await deviceRequest("status", {})) : undefined;
    console.log(await history(settings, sample));
  } catch (error) {
    console.error(error instanceof Error ? error.message : "履歴処理に失敗しました");
    process.exitCode = 1;
  }
}
