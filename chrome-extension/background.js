// Starts and stops the hidden page that holds the audio, and passes the MPC's commands on to the YouTube tab.
const setLink = (link) => chrome.storage.session.set({ link });

chrome.runtime.onMessage.addListener((m) => {
  if (m.to !== "background") return;
  if (m.type === "start") start(m);
  if (m.type === "stop") stop("Not connected");
  if (m.type === "ended") stop(m.status);
  if (m.type === "status") setLink({ status: m.status, running: true });
  if (m.type === "command") chrome.tabs.sendMessage(m.tabId, m.command).catch(() => {});   // the page may be mid-load
});

async function stop(status) {
  if (await chrome.offscreen.hasDocument()) await chrome.offscreen.closeDocument();
  await setLink({ status, running: false });
}

// A tab that was open before the extension was added or reloaded, or a site Chrome only lets it into on click,
// has no page script: then the MPC's video list and buttons do nothing. Put one in if it does not answer.
async function ensurePageScript(tabId) {
  const alive = await chrome.tabs.sendMessage(tabId, { ping: true }).catch(() => false);
  if (!alive) await chrome.scripting.executeScript({ target: { tabId }, files: ["content.js"] }).catch(() => {});
}

async function start(m) {
  await stop("Connecting…");
  await ensurePageScript(m.tabId);
  await chrome.offscreen.createDocument({
    url: "offscreen.html", reasons: ["USER_MEDIA"], justification: "Send the tab's sound to the MPC",
  });
  await setLink({ status: "Connecting…", running: true });
  chrome.runtime.sendMessage({ ...m, to: "offscreen" });
}
