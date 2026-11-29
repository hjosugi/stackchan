import assert from "node:assert/strict";
import { execFileSync } from "node:child_process";
import { mkdtemp, readFile, rm } from "node:fs/promises";
import { tmpdir } from "node:os";
import { join } from "node:path";
import { test } from "node:test";
import { fileURLToPath } from "node:url";
import { chromium } from "playwright-core";

const root = new URL("../../", import.meta.url);
const source = path => fileURLToPath(new URL(path, root));

test("paired phone opens LCD, camera, and article links", async t => {
  const tmp = await mkdtemp(join(tmpdir(), "stackchan-frame-"));
  t.after(() => rm(tmp, { recursive: true, force: true }));
  const fixture = join(tmp, "frame");
  execFileSync("c++", ["-std=c++17", source("tests/screen-frame.cpp"), "-o", fixture]);
  const bmp = execFileSync(fixture);
  assert.equal(bmp.readUInt32LE(2), bmp.length);
  const html = (await readFile(source("stackchan/voice/StackchanVoice/scv_web.h"), "utf8"))
    .split('R"web(')[1].split(')web"')[0];
  const browser = await chromium.launch({ executablePath: process.env.CHROMIUM_PATH });
  t.after(() => browser.close());
  const page = await browser.newPage({ viewport: { width: 390, height: 844 } });
  const token = "b".repeat(32);
  const longUrl = "https://example.org/article?q=" + "x".repeat(600);
  let showFace = false, cameraFrames = 0, jpeg;
  await page.route("http://stackchan.test/**", async route => {
    const request = route.request();
    const path = new URL(request.url()).pathname;
    if (path === "/") return route.fulfill({ contentType: "text/html; charset=utf-8", body: html });
    if (request.method() !== "POST" || request.headers().authorization !== "Bearer " + token)
      return route.fulfill({ status: 401, json: { error: "接続キーを確認してください" } });
    switch (path) {
      case "/api/status":
        return route.fulfill({ json: { battery_percent: 90, wifi_rssi: -55, head_touches: 0, body: true } });
      case "/api/screen_frame":
        return showFace ? route.fulfill({ contentType: "image/bmp", body: bmp }) :
          route.fulfill({ status: 409, json: { error: "本体で「顔を表示」を選んでください" } });
      case "/api/camera_frame":
        cameraFrames++;
        return route.fulfill({ contentType: "image/jpeg", body: jpeg });
      case "/api/sources":
        return route.fulfill({ json: { sources: [{ title: "元記事", url: longUrl },
          { title: "invalid", url: "data:text/plain,unavailable" }] } });
      default:
        return route.fulfill({ status: 404 });
    }
  });
  await page.goto("http://stackchan.test/#" + token);
  await page.getByText("接続しました").waitFor();
  assert.equal(new URL(page.url()).hash, "");
  const image = page.locator("#photo");
  await page.selectOption("#view", "screen_frame");
  await page.getByText("1枚見る").click();
  await page.getByText("本体で「顔を表示」を選んでください").waitFor();
  assert.equal(await image.isVisible(), false);
  showFace = true;
  await page.getByText("1枚見る").click();
  await page.waitForFunction(() => document.querySelector("#photo").naturalHeight === 240);
  const pixels = await image.evaluate(img => {
    const canvas = document.createElement("canvas");
    canvas.width = img.naturalWidth; canvas.height = img.naturalHeight;
    const ctx = canvas.getContext("2d");
    ctx.drawImage(img, 0, 0);
    return { width: canvas.width, first: [...ctx.getImageData(0, 0, 1, 1).data],
      last: [...ctx.getImageData(319, 239, 1, 1).data], jpeg: canvas.toDataURL("image/jpeg").split(",")[1] };
  });
  assert.equal(pixels.width, 320);
  assert.deepEqual(pixels.first, [255, 0, 0, 255]);
  assert.deepEqual(pixels.last, [0, 0, 255, 255]);
  jpeg = Buffer.from(pixels.jpeg, "base64");
  await page.clock.install();
  await page.selectOption("#view", "camera_frame");
  await page.getByText("連続表示").click();
  await page.waitForFunction(() => document.querySelector("#photo").naturalWidth === 320);
  assert.equal(cameraFrames, 1);
  const next = page.waitForResponse("**/api/camera_frame");
  await page.clock.fastForward(2000);
  await next;
  await page.getByRole("button", { name: "停止" }).click();
  await page.clock.fastForward(4000);
  assert.equal(cameraFrames, 2);
  await page.getByText("出典を表示").click();
  const link = page.getByRole("link", { name: "元記事" });
  await link.waitFor();
  assert.equal(await link.getAttribute("href"), longUrl);
  assert.equal(await link.getAttribute("rel"), "noopener noreferrer");
  assert.equal(await page.locator("#links a").count(), 1);
  for (const target of [page.url(), new URL("docs/index.html", root).href]) {
    await page.goto(target);
    if (target.startsWith("http")) {
      await page.locator("#key").fill(token);
      await page.getByRole("button", { name: "接続", exact: true }).click();
      await page.getByText("接続しました").waitFor();
    }
    for (const width of [1280, 320]) {
      await page.setViewportSize({ width, height: 900 });
      for (const scale of [100, 200]) {
        await page.evaluate(value => { document.documentElement.style.fontSize = value + "%"; }, scale);
        const overflow = await page.evaluate(() => Array.from(document.body.querySelectorAll("*"))
          .filter(el => el.getBoundingClientRect().right > innerWidth + 1)
          .slice(0, 8).map(el => el.id || el.tagName));
        assert.deepEqual(overflow, [], "horizontal overflow in " + target + " at " + width + " px and " + scale + "%");
      }
    }
  }
});
