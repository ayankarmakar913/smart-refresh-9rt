(() => {
  const RRCTL = "/data/adb/modules/smart_refresh_9rt/bin/rrctl";

  const state = {
    status: null,
    apps: [],
    labels: {},
    scope: "launcher",
    filter: "all",
    search: "",
    maxBrightness: 4095,
    curBrightness: 0,
    lastRulesJson: "",
    busy: false
  };

  const $ = (id) => document.getElementById(id);

  function getBridge() {
    if (typeof ksu !== "undefined" && ksu) return ksu;
    if (typeof apatch !== "undefined" && apatch) return apatch;
    if (typeof kernelsu !== "undefined" && kernelsu) return kernelsu;
    return null;
  }

  function showToast(msg) {
    const el = $("toast");
    el.textContent = msg;
    el.classList.remove("hidden");
    clearTimeout(showToast._t);
    showToast._t = setTimeout(() => el.classList.add("hidden"), 2200);
  }

  function execCmd(cmd) {
    return new Promise((resolve, reject) => {
      const api = getBridge();
      if (!api || typeof api.exec !== "function") {
        reject(new Error("WebUI exec API unavailable. Use APatch/MMRL WebUI or rrctl in terminal."));
        return;
      }
      const cbId = "__sr_cb_" + Date.now() + "_" + Math.floor(Math.random() * 1e6);
      window[cbId] = function (errno, stdout, stderr) {
        try {
          delete window[cbId];
        } catch (e) {}
        if (typeof errno === "string" && stdout === undefined) {
          resolve(errno);
          return;
        }
        if (errno && Number(errno) !== 0) {
          reject(new Error((stderr || stdout || "Command failed (" + errno + ")").trim()));
        } else {
          resolve(stdout != null ? String(stdout) : "");
        }
      };
      try {
        const ret = api.exec(cmd, "{}", cbId);
        if (ret && typeof ret.then === "function") {
          ret.then((v) => resolve(typeof v === "string" ? v : JSON.stringify(v))).catch(reject);
        } else if (typeof ret === "string") {
          resolve(ret);
        }
      } catch (err) {
        try {
          api.exec(cmd, cbId);
        } catch (err2) {
          reject(err2);
        }
      }
    });
  }

  function shellQuote(s) {
    return "'" + String(s).replace(/'/g, "'\\''") + "'";
  }

  async function rrctl(args) {
    return execCmd("sh " + RRCTL + " " + args);
  }

  function fallbackLabel(pkg) {
    const parts = pkg.split(".");
    const tail = parts[parts.length - 1] || pkg;
    return tail.charAt(0).toUpperCase() + tail.slice(1);
  }

  function resolveLabels(pkgs) {
    const api = getBridge();
    if (!api || typeof api.getPackagesInfo !== "function") return;
    const missing = pkgs.filter((p) => !state.labels[p]);
    for (let i = 0; i < missing.length; i += 40) {
      const chunk = missing.slice(i, i + 40);
      try {
        const raw = api.getPackagesInfo(JSON.stringify(chunk));
        const info = typeof raw === "string" ? JSON.parse(raw) : raw;
        if (Array.isArray(info)) {
          info.forEach((item) => {
            if (item && item.packageName && item.appLabel) {
              state.labels[item.packageName] = item.appLabel;
            }
          });
        }
      } catch (e) {
        break;
      }
    }
  }

  function formatPolicy(p) {
    if (p === "120") return "Force 120 Hz";
    if (p === "60") return "Force 60 Hz";
    if (p === "auto") return "Auto (60 ↔ 120)";
    return p || "-";
  }

  function renderStatus() {
    const s = state.status;
    if (!s) return;

    const cfg = s.config || {};
    const rt = s.runtime || {};
    state.maxBrightness = Number(rt.max_brightness) || 4095;
    state.curBrightness = Number(rt.brightness) || 0;

    $("toggle-enabled").checked = Boolean(cfg.enabled);
    $("toggle-drift").checked = Boolean(cfg.reapply_on_policy_drift);
    $("toggle-bl-guard").checked = Boolean(cfg.low_brightness_guard);
    $("toggle-bl-apps").checked = Boolean(cfg.low_brightness_override_apps);
    $("bl-settings").classList.toggle("disabled", !cfg.low_brightness_guard);

    const badgeDaemon = $("badge-daemon");
    if (!cfg.enabled) {
      badgeDaemon.textContent = "Paused";
      badgeDaemon.className = "badge badge-muted";
    } else if (s.running) {
      badgeDaemon.textContent = rt.screen_on ? (rt.aod_showing ? "AOD Pause" : "Active") : "Screen Off";
      badgeDaemon.className = "badge badge-ok";
    } else {
      badgeDaemon.textContent = "Stopped";
      badgeDaemon.className = "badge badge-warn";
    }

    $("badge-hz").textContent = rt.applied_hz > 0 ? rt.applied_hz + " Hz" : "-- Hz";
    $("badge-guard").classList.toggle("hidden", !rt.low_brightness_guarded);

    const fgPkg = rt.foreground_pkg || "-";
    const fgLabel = state.labels[fgPkg];
    $("stat-fg").textContent = fgLabel ? `${fgLabel} (${fgPkg})` : fgPkg;
    $("stat-eff").textContent = formatPolicy(rt.effective_policy || cfg.universal_mode);

    const pct = Math.round((state.curBrightness / state.maxBrightness) * 100);
    $("stat-bl").textContent = `${state.curBrightness} / ${state.maxBrightness} (${pct}%)`;
    $("stat-hw").textContent =
      rt.mode_60_id >= 0 && rt.mode_120_id >= 0
        ? `60(${rt.mode_60_id}) / 120(${rt.mode_120_id}) • ${rt.switches_total || 0}`
        : "Not initialized";

    document.querySelectorAll("#seg-universal button").forEach((btn) => {
      btn.classList.toggle("active", btn.dataset.val === cfg.universal_mode);
    });
    document.querySelectorAll("#seg-bl-rate button").forEach((btn) => {
      btn.classList.toggle("active", Number(btn.dataset.val) === Number(cfg.low_brightness_rate));
    });

    const idleMs = Number(cfg.idle_timeout_ms) || 2500;
    $("range-idle").value = idleMs;
    $("val-idle").textContent = (idleMs / 1000).toFixed(2) + " s";

    const wakeMs = Number(cfg.screen_on_boost_ms) || 0;
    $("range-wake").value = wakeMs;
    $("val-wake").textContent = (wakeMs / 1000).toFixed(2) + " s";

    const blThresh = Number(cfg.brightness_threshold) || 600;
    const rangeBl = $("range-bl");
    rangeBl.max = state.maxBrightness;
    rangeBl.value = blThresh;
    $("val-bl-thresh").textContent = blThresh;
    $("val-bl-pct").textContent = Math.round((blThresh / state.maxBrightness) * 100) + "%";
    $("btn-use-cur-bl").textContent = `Use Current (${state.curBrightness})`;

    const rulesObj = s.rules || {};
    const overrideCount = Object.keys(rulesObj).length;
    $("rules-count").textContent = `${overrideCount} override${overrideCount === 1 ? "" : "s"}`;

    const rulesJson = JSON.stringify(rulesObj);
    if (state.apps.length && rulesJson !== state.lastRulesJson) {
      state.lastRulesJson = rulesJson;
      state.apps.forEach((a) => {
        a.rule = rulesObj[a.pkg] || "universal";
      });
      renderApps();
    } else {
      state.lastRulesJson = rulesJson;
    }
  }

  function renderApps() {
    const container = $("apps-list");
    const q = state.search.trim().toLowerCase();

    const filtered = state.apps.filter((app) => {
      if (state.filter === "overridden" && app.rule === "universal") return false;
      if (!q) return true;
      const label = (state.labels[app.pkg] || "").toLowerCase();
      return app.pkg.toLowerCase().includes(q) || label.includes(q);
    });

    filtered.sort((a, b) => {
      const aOv = a.rule !== "universal" ? 0 : 1;
      const bOv = b.rule !== "universal" ? 0 : 1;
      if (aOv !== bOv) return aOv - bOv;
      const al = (state.labels[a.pkg] || a.pkg).toLowerCase();
      const bl = (state.labels[b.pkg] || b.pkg).toLowerCase();
      return al.localeCompare(bl);
    });

    if (!filtered.length) {
      container.innerHTML = `<div class="empty-state">No matching apps found.</div>`;
      return;
    }

    const frag = document.createDocumentFragment();
    filtered.forEach((app) => {
      const row = document.createElement("div");
      row.className = "app-row" + (app.rule !== "universal" ? " overridden" : "");
      const title = state.labels[app.pkg] || fallbackLabel(app.pkg);

      row.innerHTML = `
        <div class="app-meta">
          <div class="app-names">
            <div class="app-title"></div>
            <div class="app-pkg"></div>
          </div>
        </div>
        <div class="app-modes">
          <button type="button" data-mode="universal">Universal</button>
          <button type="button" data-mode="auto">Auto</button>
          <button type="button" data-mode="120">120 Hz</button>
          <button type="button" data-mode="60">60 Hz</button>
        </div>
      `;
      row.querySelector(".app-title").textContent = title;
      row.querySelector(".app-pkg").textContent = app.pkg;
      row.querySelectorAll(".app-modes button").forEach((btn) => {
        btn.classList.toggle("active", btn.dataset.mode === app.rule);
        btn.addEventListener("click", () => setAppRule(app.pkg, btn.dataset.mode));
      });
      frag.appendChild(row);
    });

    container.innerHTML = "";
    container.appendChild(frag);
  }

  async function refreshStatus() {
    try {
      const out = await rrctl("status-json");
      state.status = JSON.parse(out);
      $("api-banner").classList.add("hidden");
      renderStatus();
    } catch (e) {
      const b = $("api-banner");
      b.textContent = e.message;
      b.classList.remove("hidden");
    }
  }

  async function loadApps() {
    $("apps-list").innerHTML = `<div class="empty-state">Loading apps...</div>`;
    try {
      const out = await rrctl("list-apps " + shellQuote(state.scope));
      const list = JSON.parse(out);
      state.apps = Array.isArray(list) ? list : [];
      resolveLabels(state.apps.map((a) => a.pkg));
      renderApps();
    } catch (e) {
      $("apps-list").innerHTML = `<div class="empty-state">Failed loading apps: ${e.message}</div>`;
    }
  }

  async function setConfig(key, value) {
    try {
      await rrctl(`set-config ${shellQuote(key)} ${shellQuote(value)}`);
      await refreshStatus();
      showToast("Saved");
    } catch (e) {
      showToast(e.message);
    }
  }

  async function setAppRule(pkg, mode) {
    try {
      await rrctl(`set-app ${shellQuote(pkg)} ${shellQuote(mode)}`);
      const item = state.apps.find((a) => a.pkg === pkg);
      if (item) item.rule = mode;
      await refreshStatus();
      showToast(`${state.labels[pkg] || pkg}: ${mode}`);
    } catch (e) {
      showToast(e.message);
    }
  }

  function wireEvents() {
    $("btn-refresh").addEventListener("click", refreshStatus);
    $("toggle-enabled").addEventListener("change", (e) => setConfig("enabled", e.target.checked ? "1" : "0"));
    $("toggle-drift").addEventListener("change", (e) => setConfig("reapply_on_policy_drift", e.target.checked ? "1" : "0"));
    $("toggle-bl-guard").addEventListener("change", (e) => setConfig("low_brightness_guard", e.target.checked ? "1" : "0"));
    $("toggle-bl-apps").addEventListener("change", (e) => setConfig("low_brightness_override_apps", e.target.checked ? "1" : "0"));

    document.querySelectorAll("#seg-universal button").forEach((btn) => {
      btn.addEventListener("click", () => setConfig("universal_mode", btn.dataset.val));
    });
    document.querySelectorAll("#seg-bl-rate button").forEach((btn) => {
      btn.addEventListener("click", () => setConfig("low_brightness_rate", btn.dataset.val));
    });

    $("range-idle").addEventListener("input", (e) => {
      $("val-idle").textContent = (Number(e.target.value) / 1000).toFixed(2) + " s";
    });
    $("range-idle").addEventListener("change", (e) => setConfig("idle_timeout_ms", e.target.value));

    $("range-wake").addEventListener("input", (e) => {
      $("val-wake").textContent = (Number(e.target.value) / 1000).toFixed(2) + " s";
    });
    $("range-wake").addEventListener("change", (e) => setConfig("screen_on_boost_ms", e.target.value));

    $("range-bl").addEventListener("input", (e) => {
      const v = Number(e.target.value);
      $("val-bl-thresh").textContent = v;
      $("val-bl-pct").textContent = Math.round((v / state.maxBrightness) * 100) + "%";
    });
    $("range-bl").addEventListener("change", (e) => setConfig("brightness_threshold", e.target.value));

    $("btn-use-cur-bl").addEventListener("click", () => {
      setConfig("brightness_threshold", String(state.curBrightness));
    });

    $("app-search").addEventListener("input", (e) => {
      state.search = e.target.value;
      renderApps();
    });

    document.querySelectorAll("#app-filters button").forEach((btn) => {
      btn.addEventListener("click", () => {
        if (btn.dataset.filter) {
          state.filter = btn.dataset.filter;
          document.querySelectorAll("#app-filters button[data-filter]").forEach((b) =>
            b.classList.toggle("active", b === btn)
          );
          renderApps();
        } else if (btn.dataset.scope) {
          state.scope = btn.dataset.scope;
          document.querySelectorAll("#app-filters button[data-scope]").forEach((b) =>
            b.classList.toggle("active", b === btn)
          );
          loadApps();
        }
      });
    });

    $("btn-load-log").addEventListener("click", async () => {
      try {
        $("daemon-log").textContent = await rrctl("log 40");
      } catch (e) {
        $("daemon-log").textContent = e.message;
      }
    });

    $("btn-sync-daemon").addEventListener("click", async () => {
      try {
        await rrctl("sync");
        await refreshStatus();
        showToast("Synced");
      } catch (e) {
        showToast(e.message);
      }
    });
  }

  async function init() {
    wireEvents();
    await refreshStatus();
    await loadApps();
    setInterval(() => {
      if (!document.hidden) refreshStatus();
    }, 3000);
  }

  init();
})();
