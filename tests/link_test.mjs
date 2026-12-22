// Whole path: mock YouTube page -> Ripper Link extension in Chromium -> Ripper -> grabbed WAV.
// From the SDK folder: PLAYWRIGHT=<folder of the playwright package> node plugins/Ripper/tests/link_test.mjs <fake_mpc binary>
import { spawn, execFileSync } from "node:child_process";
import { createHash } from "node:crypto";
import fs from "node:fs"; import https from "node:https"; import os from "node:os"; import path from "node:path"; import readline from "node:readline";
const { chromium } = await import(path.join(process.env.PLAYWRIGHT, "index.mjs"));
const ext = path.resolve(import.meta.dirname, "../chrome-extension");
const tmp = fs.mkdtempSync(path.join(os.tmpdir(), "ripper-link-"));
const plug = path.join(tmp, "drive/VST2 Plugins/embymatthews - VST - Ripper"), samples = path.join(tmp, "drive/Ripper Samples");
fs.mkdirSync(plug, { recursive: true });
const sleep = (ms) => new Promise((r) => setTimeout(r, ms));
let failed = 0;
const check = (ok, what, got) => { console.log(ok ? "PASS" : "FAIL", what, ok ? "" : `(got ${JSON.stringify(got)})`); failed += !ok; };

// --- mock YouTube: two videos, 440 Hz and 660 Hz, 60 s each
const tone = (hz) => { const n = 44100 * 60, b = Buffer.alloc(44 + n * 2); b.write("RIFF", 0); b.writeUInt32LE(36 + n * 2, 4); b.write("WAVEfmt ", 8);
  b.writeUInt32LE(16, 16); b.writeUInt16LE(1, 20); b.writeUInt16LE(1, 22); b.writeUInt32LE(44100, 24); b.writeUInt32LE(88200, 28); b.writeUInt16LE(2, 32); b.writeUInt16LE(16, 34);
  b.write("data", 36); b.writeUInt32LE(n * 2, 40); for (let i = 0; i < n; i++) b.writeInt16LE(12000 * Math.sin(2 * Math.PI * hz * i / 44100), 44 + i * 2); return b; };
const vids = { aaa: ["Dusty Soul Break", tone(440)], bbb: ["Jazz Piano Loop / 1974", tone(660)] };
execFileSync("openssl", ["req", "-x509", "-newkey", "rsa:2048", "-nodes", "-keyout", `${tmp}/k`, "-out", `${tmp}/c`, "-days", "1", "-subj", "/CN=www.youtube.com"], { stdio: "ignore" });
const list = Object.entries(vids).map(([id, [t]]) => `<a href="/watch?v=${id}">3:45</a><a id="video-title" title="${t}" href="/watch?v=${id}&pp=x">${t}</a>`).join("");
const server = https.createServer({ key: fs.readFileSync(`${tmp}/k`), cert: fs.readFileSync(`${tmp}/c`) }, (q, s) => {
  const u = new URL(q.url, "https://x"); const id = u.searchParams.get("v");
  if (u.pathname === "/tone") { const b = vids[id][1], m = /bytes=(\d+)-(\d*)/.exec(q.headers.range ?? "");
    const a = m ? +m[1] : 0, e = m && m[2] ? +m[2] : b.length - 1;
    s.writeHead(m ? 206 : 200, { "Content-Type": "audio/wav", "Accept-Ranges": "bytes", "Content-Length": e - a + 1, ...(m && { "Content-Range": `bytes ${a}-${e}/${b.length}` }) }); return s.end(b.subarray(a, e + 1)); }
  s.setHeader("Content-Type", "text/html; charset=utf-8");
  s.end(vids[id] ? `<title>(3) ${vids[id][0]} - YouTube</title><video class="html5-main-video" src="/tone?v=${id}"></video>${list}` : `<title>YouTube</title>${list}`);
}).listen(0, "127.0.0.1"); await new Promise((r) => server.once("listening", r));

// --- the plugin
const mpc = spawn(process.argv[2], { env: { ...process.env, MPC_PLUGIN_FOLDER: plug }, stdio: ["pipe", "pipe", "inherit"] });
const lines = readline.createInterface({ input: mpc.stdout })[Symbol.asyncIterator]();
const ask = async (c) => { mpc.stdin.write(c + "\n"); return (await lines.next()).value; };
const P = { sample: 1, link: 7, status: 8, now: 9, video: 10, open: 11, play: 12, pos: 13, grab: 14, row: 24, title: 25 };
const until = async (what, f, ms = 8000) => { let got; for (const end = Date.now() + ms; Date.now() < end; await sleep(100)) if (f(got = await ask(what))) return got; return got; };
await sleep(1200);
const refused = await fetch("http://127.0.0.1:7474/info", { method: "POST" }).then(() => false, () => true);
check(refused, "port closed until the YouTube switch is on");
await ask(`set ${P.link} 1`);
const code = (await until(`text ${P.status}`, (t) => t.startsWith("Code "))).slice(5);
check(/^\d{6}$/.test(code), "shows a 6-digit code", code);
check((await fetch("http://127.0.0.1:7474/info", { method: "POST", headers: { "X-Ripper-Code": code === "000000" ? "1" : "000000" } })).status === 403, "wrong code refused");

// --- the browser
const id = createHash("sha256").update(ext).digest("hex").slice(0, 32).replace(/./g, (c) => String.fromCharCode(97 + parseInt(c, 16)));
const ctx = await chromium.launchPersistentContext(`${tmp}/profile`, { channel: "chromium", ignoreHTTPSErrors: true, ignoreDefaultArgs: ["--mute-audio"], args: [
  `--disable-extensions-except=${ext}`, `--load-extension=${ext}`, `--allowlisted-extension-id=${id}`, "--autoplay-policy=no-user-gesture-required",
  `--host-resolver-rules=MAP www.youtube.com:443 127.0.0.1:${server.address().port}`, "--ignore-certificate-errors"] });
const sw = ctx.serviceWorkers()[0] ?? await ctx.waitForEvent("serviceworker");
const popup = await ctx.newPage(); await popup.setViewportSize({ width: 292, height: 300 }); await popup.goto(`chrome-extension://${id}/popup.html`); await popup.screenshot({ path: `${process.argv[3] ?? tmp}/popup.png` });
const page = await ctx.newPage(); await page.goto("https://www.youtube.com/results"); await page.bringToFront();
const connect = (code) => sw.evaluate(async (code) => {
  const [tab] = await chrome.tabs.query({ url: "https://www.youtube.com/*" });
  const streamId = await chrome.tabCapture.getMediaStreamId({ targetTabId: tab.id });
  await start({ type: "start", host: "127.0.0.1", code, streamId, tabId: tab.id });
}, code);
const link = () => sw.evaluate(async () => (await chrome.storage.session.get("link")).link);
await connect(code === "000000" ? "111111" : "000000"); await sleep(2500);
check(/Wrong code/.test((await link()).status), "extension reports a wrong code", await link());
// Put a second page script in, as Connect does for a tab without one: it must not break the first.
await sw.evaluate(async () => { const [tab] = await chrome.tabs.query({ url: "https://www.youtube.com/*" });
  await chrome.scripting.executeScript({ target: { tabId: tab.id }, files: ["content.js"] }); });
check(await sw.evaluate(async () => { const [tab] = await chrome.tabs.query({ url: "https://www.youtube.com/*" });
  return chrome.tabs.sendMessage(tab.id, { ping: true }); }) === true, "the page script answers");
await connect(code);
check(await until(`text ${P.status}`, (t) => t === "Connected") === "Connected", "connects", await link());

check(await until(`text ${P.video}`, (t) => t === "Dusty Soul Break") === "Dusty Soul Break", "video 1 listed on the MPC", await ask(`text ${P.video}`));
await ask(`set ${P.video} 2`); check(await ask(`text ${P.video}`) === "Jazz Piano Loop / 1974", "video 2 listed");
await ask(`set ${P.video} 1`); check(await ask(`text ${P.title + 1}`) === "Jazz Piano Loop / 1974", "row 2 shows its title", await ask(`text ${P.title + 1}`));
await ask(`set ${P.row} 2`);
check(await until(`text ${P.now}`, (t) => t === "Jazz Piano Loop / 1974") === "Jazz Piano Loop / 1974", "tapping row 2 opens it", await ask(`text ${P.now}`));
check(await until(`get ${P.row}`, (t) => t === "0") === "0", "the row springs back");
const near = (hz) => (t) => { const [f, p] = t.split(" ").map(Number); return Math.abs(f - hz) < 8 && p > 0.05; };
const silent = (t) => +t.split(" ")[1] < 0.001;
await ask(`set ${P.play} 1`);
check(near(660)(await until("hz", near(660))), "Play: its sound comes out of the MPC", await ask("hz"));
await ask(`set ${P.pos} 50`); await sleep(2500);
const t = await page.evaluate(() => document.querySelector("video").currentTime); check(t > 29 && t < 36, "Position seeks", t);
const shown = await until(`text ${P.pos}`, (x) => /^0:3\d \/ 1:00$/.test(x)); check(/^0:3\d \/ 1:00$/.test(shown), "time shown", shown);

await ask(`set ${P.grab} 1`); await sleep(1500); await ask(`set ${P.grab} 0`); await sleep(800);
const files = fs.readdirSync(samples).filter((f) => f.endsWith(".wav"));
check(files.length === 1 && files[0] === "01 Jazz Piano Loop  1974.wav", "Grab saves a WAV named after the video", files);
const w = files[0] ? fs.readFileSync(path.join(samples, files[0])) : Buffer.alloc(44), secs = (w.length - 44) / 176400;
check(secs > 1.35 && secs < 1.65, "it lasts as long as Grab was held", secs);
let jump = 0, loud = 0; for (let i = 48; i + 4 <= w.length; i += 4) jump = Math.max(jump, Math.abs(w.readInt16LE(i) - w.readInt16LE(i - 4))), loud = Math.max(loud, w.readInt16LE(i));
check(loud > 5000 && jump < 1500, "the grab is not silent and has no dropouts", { loud, jump });
await ask(`set ${P.play} 0`);
check(silent(await until("hz", silent)), "Play off pauses it", await ask("hz"));
check(await ask(`text ${P.sample}`) === "01 Jazz Piano Loop  1974", "the grab is selected", await ask(`text ${P.sample}`));
await ask("note 1"); check(near(660)(await until("hz", near(660), 1400)), "and plays from the pads", await ask("hz")); await ask("note 0");

await page.evaluate(() => document.querySelector("video").play()); check(await until(`get ${P.play}`, (x) => x === "1") === "1", "playing in the browser moves the MPC's switch");
await ask(`set ${P.link} 0`); await sleep(2500); check((await link()).status.startsWith("Can't reach"), "switch off: extension says so", await link());
await ask(`set ${P.link} 1`); check(await until(`text ${P.status}`, (x) => x === "Connected") === "Connected", "and it reconnects by itself");
await page.close(); await sleep(1500); check((await link())?.running === false, "closing the tab ends the link", await link());
await ctx.close(); server.close(); mpc.stdin.end(); fs.rmSync(tmp, { recursive: true, force: true });
console.log(failed ? `${failed} FAILED` : "all passed"); process.exit(failed ? 1 : 0);
