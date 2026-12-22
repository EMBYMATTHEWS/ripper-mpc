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

async function start(m) {
  await stop("Connecting…");
  await chrome.offscreen.createDocument({
    url: "offscreen.html", reasons: ["USER_MEDIA"], justification: "Send the tab's sound to the MPC",
  });
  await setLink({ status: "Connecting…", running: true });
  chrome.runtime.sendMessage({ ...m, to: "offscreen" });
}
