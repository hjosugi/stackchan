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

export async function deviceRequest(name: string, args: Record<string, unknown>) {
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

export async function pairDevice() {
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
}
