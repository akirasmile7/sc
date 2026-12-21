"use strict";

(() => {
  const element = (id) => document.getElementById(id);
  const endpoint = new URL("status.php", window.location.href);
  endpoint.searchParams.set("format", "json");
  const dateFormat = new Intl.DateTimeFormat("ja-JP", {
    timeZone: "Asia/Tokyo", year: "numeric", month: "2-digit", day: "2-digit",
    hour: "2-digit", minute: "2-digit", second: "2-digit", hour12: false,
  });
  let timer;
  let busy = false;
  let paused = false;

  function updatePollingLabel() {
    element("polling").textContent = paused ? "自動更新を停止中" :
      document.hidden ? "タブが非表示のため休止中" : "2秒ごとに更新";
  }

  function schedule() {
    clearTimeout(timer);
    updatePollingLabel();
    if (!paused && !document.hidden) timer = setTimeout(refresh, 2000);
  }

  async function refresh() {
    if (busy) return;
    clearTimeout(timer);
    busy = true;
    element("refresh").disabled = true;
    const controller = new AbortController();
    const timeout = setTimeout(() => controller.abort(), 5000);
    const started = performance.now();
    try {
      const response = await fetch(endpoint, { cache: "no-store", signal: controller.signal });
      if (!response.ok) throw new Error(`HTTP ${response.status}`);
      const data = await response.json();
      if (data.status !== "ok" || !data.errors || !Array.isArray(data.errors.lines) ||
          !Number.isFinite(Date.parse(data.serverTime))) {
        throw new Error("応答形式が正しくありません");
      }
      element("connection").className = "pill online";
      element("connection").textContent = "接続済み";
      element("webStatus").textContent = "正常応答";
      element("latency").textContent = `${Math.round(performance.now() - started)} ms`;
      element("serverTime").textContent = dateFormat.format(new Date(data.serverTime));
      element("phpVersion").textContent = data.phpVersion;
      element("logMessage").textContent = data.errors.message;
      element("logMessage").className = data.errors.state === "ok" ? "" : "warning";
      element("logCount").textContent = `${data.errors.lines.length}行`;
      // ログはHTMLとして解釈せず、そのまま文字として表示する。
      element("logOutput").textContent = data.errors.lines.length ? data.errors.lines.join("\n") : "表示するログはありません。";
      element("notice").textContent = data.errors.state === "ok" ? "取得成功" : "WEBは応答しています。エラーログを取得できません。";
      const received = new Date();
      element("lastSuccess").textContent = `${dateFormat.format(received)} JST`;
      element("lastSuccess").dateTime = received.toISOString();
    } catch (error) {
      element("connection").className = "pill offline";
      element("connection").textContent = "接続を確認できません";
      element("webStatus").textContent = "取得失敗";
      element("latency").textContent = "—";
      const reason = error.name === "AbortError" ? "5秒でタイムアウトしました" : error.message;
      element("notice").textContent = `${reason}。時刻・環境情報・ログは前回取得成功時の表示です。`;
    } finally {
      clearTimeout(timeout);
      busy = false;
      element("refresh").disabled = false;
      schedule();
    }
  }

  element("refresh").addEventListener("click", refresh);
  element("toggle").addEventListener("click", () => {
    paused = !paused;
    element("toggle").textContent = paused ? "自動更新を再開" : "一時停止";
    element("toggle").setAttribute("aria-pressed", String(paused));
    schedule();
    if (!paused && !document.hidden) refresh();
  });
  document.addEventListener("visibilitychange", () => {
    schedule();
    if (!paused && !document.hidden) refresh();
  });
  refresh();
})();
