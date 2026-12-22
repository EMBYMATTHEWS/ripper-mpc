// Holds the tab's sound and streams it to the MPC. Every reply carries the MPC's latest commands.
let link = null, queue = [], info = null, seen = null, lastStatus = "";

const tell = (m) => chrome.runtime.sendMessage({ to: "background", ...m });
const status = (s) => { if (s !== lastStatus) tell({ type: "status", status: (lastStatus = s) }); };

chrome.runtime.onMessage.addListener((m, sender) => {
  if (m.to !== "offscreen") return;
  if (m.type === "start") start(m).catch((e) => tell({ type: "ended", status: "Could not capture the tab: " + e.message }));
  if (m.type === "info" && sender.tab?.id === link?.tabId) info = m.body;
});

async function start(m) {
  const stream = await navigator.mediaDevices.getUserMedia({
    audio: { mandatory: { chromeMediaSource: "tab", chromeMediaSourceId: m.streamId } },
  });
  link = m;
  stream.getAudioTracks()[0].onended = () => tell({ type: "ended", status: "The YouTube tab was closed" });
  const ctx = new AudioContext({ sampleRate: 44100 });   // the MPC's rate
  await ctx.audioWorklet.addModule("worklet.js");
  const node = new AudioWorkletNode(ctx, "packer", { numberOfOutputs: 1, channelCount: 2, channelCountMode: "explicit" });
  node.port.onmessage = (e) => { queue.push(e.data); if (queue.length > 60) queue.splice(0, queue.length - 10); };   // over ~3 s behind: skip ahead
  ctx.createMediaStreamSource(stream).connect(node).connect(ctx.destination);   // silent output: it only keeps the node running
  pump();
}

async function post(path, body) {
  const r = await fetch(`http://${link.host}:7474${path}`, {
    method: "POST", body, headers: { "X-Ripper-Code": link.code }, signal: AbortSignal.timeout(3000),
  });
  if (r.status === 403) { tell({ type: "ended", status: "Wrong code. Check Ripper's YOUTUBE page." }); throw new Error("code"); }
  if (!r.ok) throw new Error("HTTP " + r.status);
  const [playSeq, play, seekSeq, seek, openSeq, open] = (await r.text()).split(" ").map(Number);
  const command = {};
  if (seen) {   // the first reply only says where the counters stand; they restart from 0 with the plugin
    if (playSeq > seen.playSeq) command.play = !!play;
    if (seekSeq > seen.seekSeq) command.seek = seek;
    if (openSeq > seen.openSeq) command.open = open;
  }
  seen = { playSeq, seekSeq, openSeq };
  if (Object.keys(command).length) tell({ type: "command", tabId: link.tabId, command });
}

async function pump() {
  for (;;) {
    try {
      if (info !== null) { const body = info; info = null; await post("/info", body); }
      else if (queue.length) { const blocks = queue.splice(0, 20); await post("/audio", new Blob(blocks)); }
      else { await new Promise((r) => setTimeout(r, 10)); continue; }
      status("Connected. The sound now plays from your MPC.");
    } catch (e) {
      if (e.message === "code") return;
      status(`Can't reach ${link.host}. Is Ripper's YouTube switch on?`);
      await new Promise((r) => setTimeout(r, 1000));
    }
  }
}
