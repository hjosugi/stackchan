import { history, historySettings, reading } from "./history.ts";
import { checkBattery, publishNotice, pushSettings } from "./push.ts";
import test from "node:test";
import assert from "node:assert/strict";
import { createServer } from "node:http";
import { Client } from "@modelcontextprotocol/sdk/client/index.js";
import { StdioClientTransport } from "@modelcontextprotocol/sdk/client/stdio.js";
import { fileURLToPath } from "node:url";

test("Claude-compatible client connects over stdio and receives authenticated device replies", async t => {
  const token = "a".repeat(32);
  const calls = [];
  const device = createServer(async (req, res) => {
    assert.equal(req.headers.authorization, "Bearer " + token);
    assert.equal(req.method, "POST");
    let body = "";
    for await (const chunk of req) body += chunk;
    calls.push([req.url, JSON.parse(body)]);
    res.setHeader("Content-Type", "application/json");
    if (req.url === "/api/take_photo") res.end(JSON.stringify({ image: "data:image/jpeg;base64,/9j/2Q==" }));
    else if (req.url === "/api/move_head") { res.statusCode = 409; res.end('{"error":"no body"}'); }
    else res.end('{"ok":true}');
  });
  await new Promise(resolve => device.listen(0, "127.0.0.1", resolve));
  t.after(() => new Promise(resolve => device.close(resolve)));
  const client = new Client({ name: "integration-test", version: "1" });
  const transport = new StdioClientTransport({
    command: process.execPath, args: [fileURLToPath(new URL("./server.ts", import.meta.url))],
    env: { STACKCHAN_URL: "http://127.0.0.1:" + device.address().port, STACKCHAN_TOKEN: token },
  });
  await client.connect(transport);
  t.after(() => client.close());
  const { tools } = await client.listTools();
  assert.equal(tools.length, 8);
  assert.equal((await client.callTool({name:"take_photo", arguments:{}})).content[0].type, "image");
  const notice = { text: "集中時間が終わったよ" };
  assert.deepEqual((await client.callTool({name:"notify", arguments:notice})).content, [{type:"text",text:'{"ok":true}'}]);
  assert.deepEqual(calls[1], ["/api/notify", notice]);
  assert.equal((await client.callTool({name:"move_head",arguments:{yaw:0,pitch:45}})).isError, true);
});

test("shared desk mode omits camera and microphone and rejects direct calls", async t => {
  const client = new Client({ name: "desk-test", version: "1" });
  await client.connect(new StdioClientTransport({
    command: process.execPath,
    args: [fileURLToPath(new URL("server.ts", import.meta.url)), "--desk"],
  }));
  t.after(() => client.close());
  const listing = await client.listTools();
  assert.deepEqual(listing.tools.map(t => t.name).sort(), ["notify", "set_face", "set_led", "status"]);
  for (const name of ["take_photo", "listen", "speak", "move_head"]) {
    const result = await client.callTool({ name, arguments: {} });
    assert.equal(result.isError, true);
    assert.match(result.content[0].text, /Unknown tool/);
  }
});

test("history sends only measured counters after successful user authentication", async () => {
  const sample = reading({ battery_percent: -1, head_touches: 3, uptime_s: 40, text: "private", wifi_rssi: -61 });
  assert.deepEqual(sample, { battery_percent: null, head_touches: 3, uptime_s: 40 });
  assert.throws(() => reading({ head_touches: 0, uptime_s: -1 }));
  const settings = historySettings({ STACKCHAN_DB_URL: "https://project.example.org",
    STACKCHAN_DB_PUBLISHABLE_KEY: "sb_publishable_example", STACKCHAN_DB_EMAIL: "user@example.org", STACKCHAN_DB_PASSWORD: "fixture" });
  assert.throws(() => historySettings({ STACKCHAN_DB_URL: "http://project.example.org" }));
  const calls = [];
  async function request(url, init) {
    calls.push({ url, init });
    return url.includes("/token?") ? Response.json({ access_token: "local-user-session" }) : new Response(null,{status:201});
  }
  await history(settings, sample, request);
  assert.equal(calls.length, 2);
  assert.equal(calls[1].init.headers.Authorization, "Bearer local-user-session");
  assert.deepEqual(JSON.parse(calls[1].init.body), sample);
  assert.equal(calls[1].init.redirect, "error");
  let count = 0;
  await assert.rejects(history(settings, sample, async () => { count++; return new Response(null, {status:401}); }), /401/);
  assert.equal(count, 1);
});

test("push sends only a fixed notice and the dedicated token to the configured HTTPS topic", async () => {
  const env = { STACKCHAN_NTFY_URL: "https://notify.example.org/desk", STACKCHAN_NTFY_TOKEN: "test-notify",
    STACKCHAN_TOKEN: "private-pairing-value", OPENAI_API_KEY: "private-model-value" };
  for (const url of ["http://notify.example.org/desk", "https://user@notify.example.org/desk",
    "https://notify.example.org/desk?secret=x", "https://notify.example.org/desk/extra"]) {
    assert.throws(() => pushSettings({ ...env, STACKCHAN_NTFY_URL: url }));
  }
  assert.throws(() => pushSettings({ ...env, STACKCHAN_NTFY_TOKEN: "" }));
  await publishNotice("finished", env, async (url, init) => {
    assert.equal(url, "https://notify.example.org");
    assert.deepEqual(init.headers, { Authorization: "Bearer test-notify", "Content-Type": "application/json" });
    assert.equal(init.redirect, "error");
    assert.deepEqual(JSON.parse(init.body), { topic: "desk", title: "StackChan", message: "机のアシスタントから返答が届きました。" });
    return Response.json({ id: "test" });
  });
  await assert.rejects(publishNotice("test", env, async () => new Response(null, { status: 403 })), /403/);
});

test("low battery alerts retry after failure and rearm after charging", async () => {
  let sent = false, count = 0;
  const notify = async () => { count++; };
  await assert.rejects(checkBattery(sent, 20, async () => { throw Error("offline"); }));
  for (const n of [null, -1, 19, 18, 22, null, 20, 25, 24, 20])
    sent = await checkBattery(sent, n, notify);
  assert.equal(sent, true);
  assert.equal(count, 2);
});
