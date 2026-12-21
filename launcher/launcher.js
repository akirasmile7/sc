'use strict';

const $ = (sel) => document.querySelector(sel);
const $$ = (sel) => document.querySelectorAll(sel);

let currentJob = null;
let pollTimer = null;
let elapsedTimer = null;
let startedMs = 0;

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
  $('#cardNote').hidden = mode !== 'rtest';
  updatePreview();
}

// ---- 入力からデータ収集 ----
function collectForm() {
  const data = { mode: currentMode() };
  $$('.panel [name]').forEach((el) => {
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
  $('#preview').textContent = 'sc.exe ' + previewArgv(collectForm()).join(' ');
}

// ---- 端末風に \r を処理 ----
// 通常行は CRLF（行末に \r）なので先に行末 \r を落とす。
// 残った行中の \r は進捗バーの上書き（キャリッジリターン）なので最後の \r 以降を採用。
function renderConsole(text) {
  return text.split('\n').map((line) => {
    line = line.replace(/\r+$/, '');
    const i = line.lastIndexOf('\r');
    return i >= 0 ? line.slice(i + 1) : line;
  }).join('\n');
}

// ---- 状態バナー ----
const STATE_LABEL = {
  idle: '待機中', starting: '起動しています…', running: '実行中',
  finishing: '仕上げ中…', done: '完了', error: '失敗', stopped: '停止しました', unknown: '状態不明',
};
function setBanner(state, meta) {
  const bar = $('#statusBar');
  const cls = ['running', 'starting', 'finishing'].includes(state) ? 'running'
    : state === 'done' ? 'done'
    : state === 'error' ? 'error'
    : state === 'stopped' ? 'stopped'
    : 'idle';
  bar.className = 'statusBar state-' + cls;
  $('#statusText').textContent = STATE_LABEL[state] || state;
  if (meta !== undefined) $('#statusMeta').textContent = meta;
}
function startElapsed() {
  startedMs = Date.now();
  stopElapsed();
  elapsedTimer = setInterval(() => {
    const s = Math.floor((Date.now() - startedMs) / 1000);
    const mm = String(Math.floor(s / 60)).padStart(2, '0');
    const ss = String(s % 60).padStart(2, '0');
    const pid = currentPid ? ' · PID ' + currentPid : '';
    $('#statusMeta').textContent = '経過 ' + mm + ':' + ss + pid;
  }, 1000);
}
function stopElapsed() { if (elapsedTimer) { clearInterval(elapsedTimer); elapsedTimer = null; } }
let currentPid = null;

// ---- 進捗（"12/39 [####] n" を拾う） ----
function updateProgress(stdoutRaw) {
  const wrap = $('#progressWrap');
  // \r 区切りの最後の進捗トークンを探す
  const flat = stdoutRaw.replace(/\r/g, '\n');
  const lines = flat.split('\n');
  let last = null;
  for (let i = lines.length - 1; i >= 0; i--) {
    const m = lines[i].match(/(\d+)\s*\/\s*(\d+)\s*\[/);
    if (m) { last = m; break; }
  }
  if (!last) { wrap.hidden = true; return; }
  const cur = +last[1], total = +last[2];
  wrap.hidden = false;
  $('#progressLabel').textContent = 'フィンガープリント進捗';
  $('#progressCount').textContent = cur + ' / ' + total;
  $('#progressFill').style.width = total ? Math.round((cur / total) * 100) + '%' : '0%';
}

// ---- 抽出の途中経過（カード番号・世代・ラウンド・確定済み subkey） ----
// ジョブ完了を待たず、ポーリングのたびに「今どこまで分かっているか」を表示する。
function updateExtractionStatus(progress) {
  const wrap = $('#extractionStatus');
  if (!progress || (!progress.cardId && !progress.round && !progress.subkeys.length)) {
    wrap.hidden = true;
    return;
  }
  wrap.hidden = false;
  $('#exCardId').textContent = progress.cardId || '—';
  const gen = $('#exGeneration');
  if (progress.generation) { gen.textContent = '[' + progress.generation + ']'; gen.hidden = false; }
  else { gen.hidden = true; }
  $('#exRound').textContent = progress.round ? progress.round + ' 回目' : '—';
  $('#exSubkeys').textContent = progress.subkeys.length ? progress.subkeys.join(' ') : '（まだ確定なし）';

  const reversedRow = $('#exReversedRow');
  if (progress.success && progress.reversedKey) {
    reversedRow.hidden = false;
    $('#exReversed').textContent = progress.reversedKey;
    wrap.classList.add('is-success');
  } else {
    reversedRow.hidden = true;
    wrap.classList.remove('is-success');
  }
}

// ---- 結果抽出 ----
function extractResult(stdout, stderr, exitCode, state) {
  const text = renderConsole(stdout);
  const lines = text.split('\n').map((l) => l.trim()).filter(Boolean);
  const out = { headline: '', headlineBig: '', rows: [], isError: false };

  const reversed = lines.filter((l) => /^reversed:/i.test(l)).pop();
  const subkeyLine = lines.filter((l) => /^subkey:/i.test(l)).pop();
  const proto = lines.filter((l) => /^protocol:/i.test(l)).pop();
  const keyScheds = lines.filter((l) => /^subkey\d:/i.test(l));          // -K
  const extractions = lines.filter((l) => /\s->\s/.test(l));             // fp -> subkey
  const invalid = lines.some((l) => /invalid key/i.test(l));
  const candidates = lines.filter((l) => /candidates/i.test(l));

  // 見出し: 復元鍵を最優先
  if (reversed) {
    out.headline = '復元された鍵';
    out.headlineBig = reversed.replace(/^reversed:\s*/i, '');
  } else if (keyScheds.length) {
    out.headline = '鍵スケジュール結果';
  } else if (subkeyLine) {
    out.headline = '抽出されたサブキー';
    out.headlineBig = subkeyLine.replace(/^subkey:\s*/i, '');
  } else if (extractions.length) {
    out.headline = 'サブキー抽出結果';
  }

  if (subkeyLine) out.rows.push(['サブキー', subkeyLine.replace(/^subkey:\s*/i, '')]);
  if (proto) out.rows.push(['プロトコル', proto.replace(/^protocol:\s*/i, '')]);
  extractions.forEach((l) => out.rows.push(['抽出', l]));
  keyScheds.forEach((l) => out.rows.push([l.split(':')[0], l.split(':').slice(1).join(':').trim()]));
  candidates.forEach((l) => out.rows.push(['候補', l]));
  if (invalid) { out.rows.push(['注意', 'invalid key（鍵が不正）']); out.isError = true; }

  // エラー終了・stderr
  if (state === 'error' || (exitCode && exitCode !== '0' && exitCode !== 0 && exitCode !== null)) {
    out.isError = true;
    if (!out.headline) {
      out.headline = '失敗しました';
      out.headlineBig = '終了コード ' + (exitCode ?? '不明');
    }
  }
  const errText = renderConsole(stderr || '').trim();
  if (errText) {
    out.isError = out.isError || !out.headline;
    out.rows.push(['エラー出力', errText.split('\n').slice(-3).join(' / ')]);
  }

  // 何も拾えなかったが正常終了
  if (!out.headline) {
    out.headline = state === 'done' ? '完了しました' : '結果';
    if (exitCode === '0' || exitCode === 0) out.headlineBig = '終了コード 0（正常）';
  }
  return out;
}

function renderResult(j) {
  const panel = $('#resultPanel');
  const r = extractResult(j.stdout || '', j.stderr || '', j.exitCode, j.state);
  panel.hidden = false;
  panel.classList.toggle('is-error', r.isError);
  const head = $('#resultHeadline');
  head.innerHTML = '';
  head.append(document.createTextNode(r.headline));
  if (r.headlineBig) {
    const b = document.createElement('span'); b.className = 'big'; b.textContent = r.headlineBig;
    head.append(b);
  }
  const ul = $('#resultLines'); ul.innerHTML = '';
  for (const [k, v] of r.rows) {
    const li = document.createElement('li');
    const ks = document.createElement('span'); ks.className = 'rl-key'; ks.textContent = k;
    const vs = document.createElement('span'); vs.className = 'rl-val'; vs.textContent = v;
    li.append(ks, vs); ul.append(li);
  }
  renderProduced(j.produced || []);
}

// ---- 実行 ----
async function run() {
  $('#formError').hidden = true;
  $('#resultPanel').hidden = true;
  $('#stdout').textContent = '出力待ち…';
  $('#stderr').textContent = ''; $('#stderr').hidden = true; $('#stderrHead').hidden = true;
  $('#produced').innerHTML = '<li class="empty">まだありません。</li>';
  $('#progressWrap').hidden = true;
  $('#extractionStatus').hidden = true;
  currentPid = null;

  setBusy(true);
  setBanner('starting', '起動しています…');
  startElapsed();

  try {
    const res = await fetch('run.php', {
      method: 'POST', headers: { 'Content-Type': 'application/json' },
      body: JSON.stringify(collectForm()),
    });
    const j = await res.json();
    if (!res.ok || !j.ok) {
      showError(j.error || ('HTTP ' + res.status));
      stopElapsed(); setBanner('error', ''); setBusy(false);
      $('#resultPanel').hidden = true;
      return;
    }
    currentJob = j.jobId;
    startPolling();
  } catch (e) {
    showError('通信に失敗しました: ' + e);
    stopElapsed(); setBanner('error', ''); setBusy(false);
  }
}

function startPolling() {
  stopPolling();
  const tick = async () => {
    if (!currentJob) return;
    try {
      const res = await fetch('poll.php?job=' + encodeURIComponent(currentJob));
      const j = await res.json();
      if (!j.ok) return;
      updateLive(j);
      if (j.state === 'done' || j.state === 'error' || j.state === 'unknown') {
        stopPolling();
        // 最終状態を確実に反映するためもう一度だけ取得
        try {
          const r2 = await fetch('poll.php?job=' + encodeURIComponent(currentJob));
          const j2 = await r2.json();
          if (j2.ok) { updateLive(j2); finishRun(j2); return; }
        } catch (e) {}
        finishRun(j);
      }
    } catch (e) { /* 一時失敗は無視 */ }
  };
  tick();
  pollTimer = setInterval(tick, 1200);
}
function stopPolling() { if (pollTimer) { clearInterval(pollTimer); pollTimer = null; } }

function updateLive(j) {
  currentPid = j.pid ?? currentPid;
  const out = $('#stdout'), err = $('#stderr');
  const atBottom = (el) => el.scrollTop + el.clientHeight >= el.scrollHeight - 8;
  const wasOut = atBottom(out);
  out.textContent = renderConsole(j.stdout || '') || '出力待ち…';
  if (wasOut) out.scrollTop = out.scrollHeight;

  const errText = renderConsole(j.stderr || '');
  if (errText.trim()) {
    err.hidden = false; $('#stderrHead').hidden = false;
    err.textContent = errText; err.scrollTop = err.scrollHeight;
    $('#logDetails').open = true; // エラーがあればログを自動で開く
  }

  updateProgress(j.stdout || '');
  updateExtractionStatus(j.progress || null);

  if (j.state === 'running' || j.state === 'starting') setBanner('running');
  else if (j.state === 'finishing') setBanner('finishing');

  renderProduced(j.produced || []);
}

function renderProduced(list) {
  const ul = $('#produced');
  if (!list.length) { ul.innerHTML = '<li class="empty">まだありません。</li>'; return; }
  ul.innerHTML = '';
  for (const f of list) {
    const li = document.createElement('li');
    const tag = document.createElement('span'); tag.className = 'ftag'; tag.textContent = f.ext.toUpperCase();
    const name = document.createElement('span'); name.className = 'fname'; name.textContent = f.rel;
    const meta = document.createElement('span'); meta.className = 'fmeta'; meta.textContent = fmtSize(f.size) + ' · ' + f.mtime;
    li.append(tag, name, meta);
    if (f.ext === 'dat') {
      const a = document.createElement('a');
      a.href = '../viewer/dat-viewer.html'; a.target = '_blank';
      a.textContent = 'ビューアで開く';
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
  stopElapsed();
  const s = Math.floor((Date.now() - startedMs) / 1000);
  const dur = '所要 ' + Math.floor(s / 60) + '分' + (s % 60) + '秒';
  $('#progressWrap').hidden = true;
  const code = j.exitCode;
  if (j.state === 'error' || code === 'launch-failed') {
    setBanner('error', dur);
  } else if (code === '0' || code === 0 || code === null) {
    setBanner('done', dur + (code != null ? ' · 終了コード 0' : ''));
  } else {
    setBanner('error', dur + ' · 終了コード ' + code);
  }
  renderResult(j);
  setBusy(false);
}

async function stop() {
  if (!currentJob) return;
  $('#stopBtn').disabled = true;
  try {
    const res = await fetch('stop.php', {
      method: 'POST', headers: { 'Content-Type': 'application/json' },
      body: JSON.stringify({ job: currentJob }),
    });
    const j = await res.json();
    stopPolling(); stopElapsed();
    setBanner(j.ok ? 'stopped' : 'error', j.ok ? '停止要求を送信' : (j.error || j.result || ''));
    setBusy(false);
  } catch (e) {
    showError('停止要求に失敗: ' + e);
  }
}

function setBusy(busy) {
  $('#runBtn').disabled = busy;
  $('#stopBtn').disabled = !busy;
}
function showError(msg) {
  const el = $('#formError'); el.textContent = msg; el.hidden = false;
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
setBanner('idle', '');
