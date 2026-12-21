"use strict";

// Download button: points at the newest release, or says that there is none yet.
(function () {
  const config = window.GLACIER_LINK || {};
  const owner = String(config.owner || "").trim();
  const repo = String(config.repo || "").trim();
  const button = document.getElementById("download");
  const note = document.getElementById("release");
  if (!/^[\w-]+$/.test(owner) || !/^[\w.-]+$/.test(repo)) return;

  const file = "Glacier-Link-Launcher.exe";
  const page = "https://github.com/" + owner + "/" + repo + "/releases";

  function ready(text) {
    button.href = page + "/latest/download/" + file;
    button.textContent = "DOWNLOAD";
    button.classList.remove("soon");
    note.textContent = text;
    document.getElementById("releases").href = page;
    document.getElementById("github").hidden = false;
  }

  const stop = new AbortController();
  const timer = setTimeout(function () { stop.abort(); }, 6000);
  fetch("https://api.github.com/repos/" + owner + "/" + repo + "/releases/latest", {
    headers: { Accept: "application/vnd.github+json" },
    signal: stop.signal
  }).then(function (answer) {
    if (answer.status === 404) return null;            // no public release yet
    if (!answer.ok) throw new Error("GitHub answered " + answer.status);
    return answer.json();
  }).then(function (release) {
    const asset = release && (release.assets || []).find(function (a) { return a.name === file; });
    if (!asset) return;                                // the button keeps saying "coming soon"
    const version = String(release.tag_name || "").replace(/^v/i, "");
    ready("Version " + version + " for Windows, " + Math.round(asset.size / 1048576) + " MB");
  }).catch(function () {
    ready("Latest version for Windows");               // GitHub's API is busy or blocked; the link still works
  }).finally(function () { clearTimeout(timer); });
})();

// The launcher's drifting stars.
(function () {
  const canvas = document.getElementById("stars");
  const pen = canvas.getContext("2d");
  const still = window.matchMedia("(prefers-reduced-motion: reduce)");
  let wide = 0, high = 0, visible = true, frame = 0;

  function draw(ms) {
    const t = ms / 1000;
    pen.clearRect(0, 0, wide, high);
    pen.lineWidth = 1;
    for (let i = 0; i < 58; i++) {
      const x = (i * 317.3 + t * (2 + i % 4)) % 944, y = (i * 137.17 + 531 - t * 3 % 531) % 531;
      if (x > 195 && x < 751 && y > 192 && y < 351) continue;   // keeps the logo clear
      const r = .6 + .65 * (1 + Math.sin(t * 1.6 + i)), px = x * wide / 944, py = y * high / 531;
      pen.strokeStyle = "rgba(198,234,255," + (.32 * r) + ")";
      pen.beginPath();
      pen.moveTo(px - r * 1.4, py); pen.lineTo(px + r * 1.4, py);
      pen.moveTo(px, py - r * 1.4); pen.lineTo(px, py + r * 1.4);
      pen.stroke();
    }
  }
  function loop(ms) { draw(ms); frame = requestAnimationFrame(loop); }
  function update() {
    cancelAnimationFrame(frame);
    if (still.matches) draw(0);
    else if (visible) frame = requestAnimationFrame(loop);
  }
  function resize() {
    const scale = window.devicePixelRatio || 1;
    wide = canvas.clientWidth; high = canvas.clientHeight;
    canvas.width = wide * scale; canvas.height = high * scale;
    pen.setTransform(scale, 0, 0, scale, 0, 0);
    update();
  }
  new IntersectionObserver(function (seen) { visible = seen[0].isIntersecting; update(); }).observe(canvas);
  still.addEventListener("change", update);
  window.addEventListener("resize", resize);
  resize();
})();
