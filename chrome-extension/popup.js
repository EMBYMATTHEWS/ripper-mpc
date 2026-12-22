const $ = (id) => document.getElementById(id);

function show({ status = "Not connected", running = false }) {
  $("status").textContent = status;
  $("go").textContent = running ? "Disconnect" : "Connect this tab";
  $("go").dataset.running = running ? "1" : "";
}

chrome.storage.local.get({ host: "mpc-live-ii.local", code: "" }).then((s) => { $("host").value = s.host; $("code").value = s.code; });
chrome.storage.session.get({ link: {} }).then((s) => show(s.link));
chrome.storage.session.onChanged.addListener((c) => c.link && show(c.link.newValue ?? {}));

$("form").addEventListener("submit", async (e) => {
  e.preventDefault();
  if ($("go").dataset.running) { chrome.runtime.sendMessage({ to: "background", type: "stop" }); return; }
  const host = $("host").value.trim(), code = $("code").value.trim();
  const mpc = { origins: [`http://${host}/*`] };
  chrome.storage.local.set({ host, code });
  // Chrome's "site access" menu can limit us to youtube.com, and then every reply from the MPC is thrown away.
  if (!(await chrome.permissions.contains(mpc))) {
    show({ status: "Choose Allow so Ripper Link can talk to your MPC, then press Connect again." });
    if (!(await chrome.permissions.request(mpc).catch(() => false))) return;
  }
  const [tab] = await chrome.tabs.query({ active: true, currentWindow: true });
  if (!tab?.url?.startsWith("https://www.youtube.com/")) { show({ status: "Open a YouTube tab first, then connect." }); return; }
  try {
    const streamId = await chrome.tabCapture.getMediaStreamId({ targetTabId: tab.id });
    chrome.runtime.sendMessage({ to: "background", type: "start", host, code, streamId, tabId: tab.id });
  } catch (err) { show({ status: "Chrome would not share this tab: " + err.message }); }
});
