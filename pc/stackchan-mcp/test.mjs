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
