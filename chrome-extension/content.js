// Runs in the YouTube page: reports what is playing and which videos are listed, and obeys play / seek / open.
// In a block, so that it can be put into a page that still holds an old copy from before the extension was reloaded.
{
  let listed = [], last = "";

  const clean = (s) => (s ?? "").replace(/\s+/g, " ").trim();

  // Title links only, on search, home and beside a playing video; thumbnails and "19 videos" badges link there too.
  const TITLES = 'a#video-title, a#video-title-link, a[class*="MetadataViewModelTitle"], a:has(h3), a:has(#video-title)';

  function findVideos() {
    const found = new Map();
    const current = new URLSearchParams(location.search).get("v");
    for (const a of document.querySelectorAll(TITLES)) {
      const id = a.pathname === "/watch" && new URLSearchParams(a.search).get("v");
      const title = clean(a.title || a.querySelector("#video-title, h3")?.textContent || a.textContent);
      if (id && title && id !== current && !found.has(id)) found.set(id, { id, title });
      if (found.size >= 49) break;
    }
    return [...found.values()];
  }

  function report(force) {
    const v = document.querySelector("video.html5-main-video") ?? document.querySelector("video");
    const onVideo = location.pathname === "/watch" && v;
    listed = findVideos();
    const now = onVideo ? clean(document.title.replace(/^\(\d+\)\s*/, "").replace(/ - YouTube$/, "")) : "";
    const state = onVideo ? `${v.paused ? 0 : 1} ${Math.floor(v.currentTime)} ${Math.floor(v.duration) || 0}` : "0 0 0";
    const body = [state, now, ...listed.map((x) => x.title)].join("\n");
    if (body === last && !force) return;
    last = body;
    chrome.runtime.sendMessage({ to: "offscreen", type: "info", body }).catch(() => {});   // nobody listens until connected
  }

  chrome.runtime.onMessage.addListener((c, _from, reply) => {
    if (c.ping) { reply(true); return; }
    const v = document.querySelector("video.html5-main-video") ?? document.querySelector("video");
    if ("play" in c && v) c.play ? v.play().catch(() => {}) : v.pause();
    if ("seek" in c && v && isFinite(v.duration)) v.currentTime = (v.duration * c.seek) / 100;
    if ("open" in c && listed[c.open]) location.href = "/watch?v=" + encodeURIComponent(listed[c.open].id);
    report(true);
  });

  let tick = 0;
  setInterval(() => report(++tick % 5 === 0), 1000);   // a full report every 5 s, so a new connection catches up
  report(true);
}
