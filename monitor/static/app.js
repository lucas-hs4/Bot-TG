(() => {
  let pollTimer = null;
  let currentMode = "idle";
  let filterAlertsOnly = false;
  let cachedEvents = [];

  const $ = (id) => document.getElementById(id);

  const fmtDuration = (sec) => {
    const s = Math.max(0, Math.round(Number(sec) || 0));
    const m = Math.floor(s / 60);
    const r = s % 60;
    return m > 0 ? `${m}m ${r}s` : `${r}s`;
  };

  const fmtTime = (iso) => {
    if (!iso) return "—";
    const parts = String(iso).split("T");
    return parts.length > 1 ? parts[1].slice(0, 8) : iso;
  };

  const statusLabels = {
    online: ["RODANDO", "Em execução ao vivo"],
    idle: ["OCIOSO", "Aguardando próxima rotina"],
    anomaly_halt: ["ANOMALY HALT", "Parada de segurança acionada"],
    signal_lost: ["SEM SINAL", "Heartbeat expirado / interrompido"],
  };

  const renderStatus = (data) => {
    const state = data.state || "idle";
    currentMode = state;
    const [badgeText, subText] = statusLabels[state] || ["IDLE", ""];

    const dot = $("status-dot");
    const badge = $("status-badge");
    dot.className = `pulse-dot ${state}`;
    badge.className = `badge ${state}`;
    badge.textContent = badgeText;
    $("status-subtitle").textContent = subText;
    $("live-updated").textContent = `Atualizado ${fmtTime(data.server_time)}`;

    const run = data.run;
    if (run) {
      $("live-activity").textContent = run.current_activity || run.current_display_name || "Em execução...";
      $("live-routine").textContent = run.routine || "—";
      $("live-day").textContent = run.logical_day || "—";
      $("live-elapsed").textContent = fmtDuration(run.elapsed_sec);
      $("live-counts").textContent = `${run.iterations ?? 0} / ${run.total_actions ?? 0}`;
      $("live-nav-trail").textContent = run.nav_trail || "—";
    } else {
      $("live-activity").textContent = "Nenhuma execução registrada ainda.";
      $("live-routine").textContent = "—";
      $("live-day").textContent = "—";
      $("live-elapsed").textContent = "0s";
      $("live-counts").textContent = "0 / 0";
      $("live-nav-trail").textContent = "—";
    }

    const banner = $("anomaly-banner");
    const anom = (run && run.effective_status === "anomaly_halt") ? run : data.last_anomaly;
    if (anom && anom.anomaly_reason) {
      banner.classList.remove("hidden");
      $("anomaly-details").textContent =
        `Motivo: ${anom.anomaly_reason} | Módulo: ${anom.current_display_name || anom.current_state_id || "—"} | ` +
        `Trilha: ${anom.nav_trail || "—"} | Print: ${anom.anomaly_image || "—"}`;
    } else {
      banner.classList.add("hidden");
    }
  };

  const renderRuns = (runs) => {
    $("runs-count").textContent = String(runs.length);
    const list = $("runs-list");
    if (!runs.length) {
      list.innerHTML = '<div class="empty">Nenhuma run registrada nas últimas 24h.</div>';
      return;
    }
    list.innerHTML = runs.map((r) => {
      const st = r.effective_status || r.status;
      return `
        <div class="run-row">
          <div class="run-top">
            <span>${fmtTime(r.started_iso)} · ${r.routine || "—"}</span>
            <span class="badge ${st}">${st}</span>
          </div>
          <div class="run-sub">
            Duração: ${fmtDuration(r.elapsed_sec)} · Fast Path: ${Number(r.fast_path_pct || 0).toFixed(1)}% ·
            Verify: ${r.verify_retries || 0} retries / ${r.verify_failures || 0} falhas
          </div>
        </div>`;
    }).join("");
  };

  const renderTimeline = () => {
    const list = $("timeline-list");
    const items = filterAlertsOnly
      ? cachedEvents.filter((e) => e.event === "anomaly_halt" || (e.reason && e.reason.toLowerCase() !== "success"))
      : cachedEvents;

    if (!items.length) {
      list.innerHTML = '<li class="empty">Nenhum evento correspondente nas últimas 24h.</li>';
      return;
    }
    list.innerHTML = items.map((e) => {
      const isAlert = e.event === "anomaly_halt" || (e.reason && e.reason.toLowerCase() !== "success");
      const text = e.activity || e.display_name || e.event;
      return `
        <li class="tl-item ${isAlert ? "alert" : ""}">
          <span class="tl-time">${fmtTime(e.timestamp)}</span>
          <span class="tl-text">${text}</span>
        </li>`;
    }).join("");
  };

  const fetchAll = async () => {
    try {
      const [stRes, histRes] = await Promise.all([
        fetch("/api/status", { cache: "no-store" }),
        fetch("/api/history?limit=150", { cache: "no-store" }),
      ]);
      if (stRes.ok) renderStatus(await stRes.json());
      if (histRes.ok) {
        const h = await histRes.json();
        renderRuns(h.runs || []);
        cachedEvents = h.events || [];
        renderTimeline();
      }
    } catch (_) {
      $("status-subtitle").textContent = "Falha de conexão com o servidor";
    }
    scheduleNext();
  };

  const scheduleNext = () => {
    if (pollTimer) clearTimeout(pollTimer);
    if (document.hidden) return;
    const ms = currentMode === "online" ? 3000 : 10000;
    pollTimer = setTimeout(fetchAll, ms);
  };

  $("filter-all").addEventListener("click", () => {
    filterAlertsOnly = false;
    $("filter-all").classList.add("active");
    $("filter-alerts").classList.remove("active");
    renderTimeline();
  });

  $("filter-alerts").addEventListener("click", () => {
    filterAlertsOnly = true;
    $("filter-alerts").classList.add("active");
    $("filter-all").classList.remove("active");
    renderTimeline();
  });

  document.addEventListener("visibilitychange", () => {
    if (document.hidden) {
      if (pollTimer) clearTimeout(pollTimer);
    } else {
      fetchAll();
    }
  });

  if ("serviceWorker" in navigator) {
    navigator.serviceWorker.register("/sw.js").catch(() => {});
  }

  fetchAll();
})();
