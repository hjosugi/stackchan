import { copyFileSync, mkdirSync, readFileSync, writeFileSync } from "node:fs";
import { fileURLToPath } from "node:url";
import { join } from "node:path";
import { execFileSync } from "node:child_process";
import { stripTypeScriptTypes } from "node:module";

const output = fileURLToPath(new URL("../../../.local/build/mod-desk/", import.meta.url));
const modules = join(output, "modules");
mkdirSync(modules, { recursive: true });
const source = readFileSync(new URL("mod.ts", import.meta.url), "utf8");
const js = join(modules, "mod.js");
writeFileSync(js, stripTypeScriptTypes(source));
copyFileSync(new URL("manifest.json", import.meta.url), join(modules, "manifest.json"));
execFileSync("xsc", ["-e", "-o", modules, js], { stdio: "inherit" });
execFileSync("xsl", ["-a", "-b", modules, "-n", "desk.stackchan.hjosugi",
  "-o", output, "-r", "desk", join(modules, "mod.xsb")], { stdio: "inherit" });
const archive = join(output, "desk.xsa");
const bytes = readFileSync(archive);
if (bytes.readUInt32BE(0) !== bytes.length || bytes.toString("ascii", 4, 8) !== "XS_A") {
  throw Error("MOD archive header mismatch");
}
if (bytes.toString("ascii", 12, 16) !== "VERS" || bytes[16] !== 17 || bytes[17] !== 9) {
  throw Error("Moddable SDK 10.1.0 (XS 17.9) が必要です");
}
console.log(archive + " (" + bytes.length + " bytes)");
