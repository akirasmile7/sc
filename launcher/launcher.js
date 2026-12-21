'use strict';

const $ = (sel) => document.querySelector(sel);
const $$ = (sel) => document.querySelectorAll(sel);

let currentJob = null;
let pollTimer = null;

// ---- モード切替で該当グループだけ表示 ----
function currentMode() {
  const r = document.querySelector('input[name="mode"]:checked');
  return r ? r.value : 'rtest';
}
function applyMode() {
  const mode = currentMode();
  $$('.group').forEach((g) => {
    const modes = (g.dataset.modes || '').split(/\s+/);
    g.hidden = !modes.includes(mode);
  });
  const needsCard = mode === 'rtest';
  $('#cardNote').hidden = !needsCard;
  updatePreview();
}

// ---- 入力からプレビュー用 argv を組み立て（表示専用。実検証はサーバ側） ----
function collectForm() {
  const data = { mode: currentMode() };
  $$('#modes ~ * [name], .panel [name]').forEach((el) => {
    if (el.name === 'mode') return;
    if (el.type === 'checkbox') data[el.name] = el.checked ? 1 : 0;
    else data[el.name] = el.value.trim();
  });
  return data;
}

function previewArgv(d) {
  const a = [];
  const push = (...xs) => a.push(...xs);
  const flagMap = { one_round: '-1', skip_bruteforce: '-l', early_bad_fp: '-e', cut_filter: '-f', gnuplot: '-g' };

  const rtestOpts = () => {
    if (d.C) push('-C', d.C);
    if (d.C !== '0' && d.w) push('-w', d.w);
    if (d.p) push('-p', d.p);
    if (d.n) push('-n', d.n);
    if (d.b) push('-b', d.b);
    if (d.m) push('-m', d.m);
    if (d.t) push('-t', d.t);
    if (d.x !== '' && d.x !== undefined) push('-x', d.x);
    if (d.v) push('-v', d.v);
    for (const k in flagMap) if (d[k]) push(flagMap[k]);
  };

  switch (d.mode) {
    case 'rtest':
      rtestOpts();
      if (d.subkeys) push(...d.subkeys.split(/[\s,]+/).filter(Boolean));
      break;
    case 'recount':
      if (d.recount_file) push('-I', '…/' + d.recount_file.split('/').pop());
      rtestOpts();
      break;
    case 'extract':
      push('-E');
      if (d.codes) push(...d.codes.split(/[\s,]+/).filter(Boolean));
      break;
    case 'keysched':
      push('-K');
      if (d.s) push('-s');
      if (d.keys) push(...d.keys.split(/[\s,]+/).filter(Boolean));
      break;
    case 'rks':
      if (d.rks_subkeys) push(...d.rks_subkeys.split(/[\s,]+/).filter(Boolean));
      break;
  }
  return a;
}

function updatePreview() {
  const argv = previewArgv(collectForm());
  $('#preview').textContent = 'sc.exe ' + argv.join(' ');
}

// ---- 端末風に \r を処理して表示 ----
function renderConsole(text) {
  return text.split('\n').map((line) => {
    const i = line.lastIndexOf('\r');
    return i >= 0 ? line.slice(i + 1) : line;
  }).join('\n');
}

// ---- 実行 ----
async function run() {
  $('#formError').hidden = true;
  $('#stdout').textContent = '';
  $('#stderr').textContent = '';
  $('#produced').innerHTML = '<li class="empty">まだありません。</li>';

  const body = collectForm();
  setBusy(true, '起動中…');
  try {
    const res = await fetch('run.php', {
      method: 'POST',
      headers: { 'Content-Type': 'application/json' },
      body: JSON.stringify(body),
    });
    const j = await res.json();
    if (!res.ok || !j.ok) {
      showError(j.error || ('HTTP ' + res.status));
      setBusy(false, '');
      return;
    }
    currentJob = j.jobId;
    $('#runState').textContent = '実行中（' + j.startedAt + ' 開始）';
    $('#runState').className = 'state running';
    startPolling();
  } catch (e) {
    showError('通信に失敗しました: ' + e);
    setBusy(false, '');
  }
}

function startPolling() {
  stopPolling();
  const tick = async () => {
    if (!currentJob) return;
    try {
      const res = await fetch('poll.php?job=' + encodeURIComponent(currentJob));
      const j = await res.json();
      if (!j.ok) { showError(j.error || 'poll 失敗'); return; }
      updateFromPoll(j);
      if (j.state === 'done' || j.state === 'error' || j.state === 'unknown') {
        stopPolling();
        finishRun(j);
      }
    } catch (e) {
      // 一時的な失敗は無視して継続
    }
  };
  tick();
  pollTimer = setInterval(tick, 1200);
}
function stopPolling() { if (pollTimer) { clearInterval(pollTimer); pollTimer = null; } }

function updateFromPoll(j) {
  const out = $('#stdout'), err = $('#stderr');
  const atBottom = (el) => el.scrollTop + el.clientHeight >= el.scrollHeight - 8;
  const wasOut = atBottom(out), wasErr = atBottom(err);
  out.textContent = renderConsole(j.stdout || '');
  err.textContent = renderConsole(j.stderr || '');
  if (wasOut) out.scrollTop = out.scrollHeight;
  if (wasErr) err.scrollTop = err.scrollHeight;
  renderProduced(j.produced || []);

  const label = {
    starting: '起動準備中…', running: '実行中…', finishing: '終了処理中…',
    done: '完了', error: 'エラー', unknown: '状態不明',
  }[j.state] || j.state;
  if (j.state === 'running' || j.state === 'starting' || j.state === 'finishing') {
    $('#runState').textContent = label + '（PID ' + (j.pid ?? '—') + '）';
    $('#runState').className = 'state running';
  }
}

function renderProduced(list) {
  const ul = $('#produced');
  if (!list.length) { ul.innerHTML = '<li class="empty">まだありません。</li>'; return; }
  ul.innerHTML = '';
  for (const f of list) {
    const li = document.createElement('li');
    const name = document.createElement('span');
    name.className = 'fname'; name.textContent = f.rel;
    const tag = document.createElement('span');
    tag.className = 'ftag'; tag.textContent = f.ext.toUpperCase();
    const meta = document.createElement('span');
    meta.className = 'fmeta'; meta.textContent = fmtSize(f.size) + ' · ' + f.mtime;
    li.append(tag, name, meta);
    if (f.ext === 'dat') {
      const a = document.createElement('a');
      // ビューアで開く（launcher/ から見た相対: ../<rel>）
      a.href = '../viewer/dat-viewer.html';
      a.target = '_blank';
      a.textContent = 'ビューアを開く';
      a.title = f.rel + ' をドラッグ＆ドロップで表示';
      li.append(a);
    }
    ul.append(li);
  }
}
function fmtSize(n) {
  if (n < 1024) return n + ' B';
  if (n < 1024 * 1024) return (n / 1024).toFixed(1) + ' KB';
  return (n / 1024 / 1024).toFixed(1) + ' MB';
}

function finishRun(j) {
  const code = j.exitCode;
  if (j.state === 'error' || code === 'launch-failed') {
    $('#runState').textContent = '起動失敗';
    $('#runState').className = 'state error';
  } else if (code === '0' || code === 0 || code === null) {
    $('#runState').textContent = '完了' + (code != null ? '（終了コード ' + code + '）' : '');
    $('#runState').className = 'state done';
  } else {
    $('#runState').textContent = '終了（コード ' + code + '）';
    $('#runState').className = 'state ' + (code === '0' ? 'done' : 'error');
  }
  setBusy(false, '');
}

async function stop() {
  if (!currentJob) return;
  $('#stopBtn').disabled = true;
  try {
    const res = await fetch('stop.php', {
      method: 'POST',
      headers: { 'Content-Type': 'application/json' },
      body: JSON.stringify({ job: currentJob }),
    });
    const j = await res.json();
    $('#runState').textContent = j.ok ? '停止しました' : ('停止要求: ' + (j.error || j.result || ''));
    $('#runState').className = 'state ' + (j.ok ? 'done' : 'error');
  } catch (e) {
    showError('停止要求に失敗: ' + e);
  }
}

function setBusy(busy, stateText) {
  $('#runBtn').disabled = busy;
  $('#stopBtn').disabled = !busy;
  if (stateText !== undefined && stateText !== '') {
    $('#runState').textContent = stateText;
    $('#runState').className = 'state running';
  }
}
function showError(msg) {
  const el = $('#formError');
  el.textContent = msg; el.hidden = false;
}

// ---- 配線 ----
document.addEventListener('input', updatePreview);
document.addEventListener('change', (e) => {
  if (e.target.name === 'mode') applyMode();
  else updatePreview();
});
$('#runBtn').addEventListener('click', run);
$('#stopBtn').addEventListener('click', stop);
applyMode();
