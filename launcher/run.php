<?php
declare(strict_types=1);

require __DIR__ . '/common.php';

send_common_headers();
guard_loopback_only();

if (($_SERVER['REQUEST_METHOD'] ?? 'GET') !== 'POST') {
    json_error('POST で呼び出してください。', 405);
}

// JSON ボディ or フォームの両対応
$raw = file_get_contents('php://input');
$in  = [];
if ($raw !== '' && $raw !== false) {
    $decoded = json_decode($raw, true);
    if (is_array($decoded)) $in = $decoded;
}
if (!$in) $in = $_POST;

[$ok, $argv, $errors, $summary, $needsCard] = array_pad(build_argv($in), 5, null);
if (!$ok) {
    json_error(implode("\n", $errors), 422);
}

if (!is_file($SC_EXE)) {
    json_error('sc.exe が見つかりません: ' . $SC_EXE, 500);
}

// ---- ジョブ用ディレクトリ ----
if (!is_dir($JOBS_DIR) && !mkdir($JOBS_DIR, 0775, true) && !is_dir($JOBS_DIR)) {
    json_error('ジョブ用フォルダを作成できません。', 500);
}
$jobId  = date('Ymd-His') . '-' . bin2hex(random_bytes(3));
$jobDir = $JOBS_DIR . '/' . $jobId;
if (!mkdir($jobDir, 0775, true)) {
    json_error('ジョブ用フォルダを作成できません。', 500);
}

$outFile  = $jobDir . '/console.out';
$errFile  = $jobDir . '/console.err';
$pidFile  = $jobDir . '/pid.txt';
$exitFile = $jobDir . '/exitcode.txt';
$runner   = $jobDir . '/runner.ps1';

// ---- PowerShell の引数配列リテラルを安全に作る ----
// ここに来る $argv は build_argv() でホワイトリスト検証済み。
// さらに二重防御として、各トークンの一重引用符を倍にしてから単一引用符で囲む。
$psQuote = static function (string $s): string {
    return "'" . str_replace("'", "''", $s) . "'";
};
$argList = implode(', ', array_map($psQuote, $argv));
$exeQ    = $psQuote(str_replace('/', '\\', $SC_EXE));
$cwdQ    = $psQuote(str_replace('/', '\\', $SC_ROOT));
$outQ    = $psQuote(str_replace('/', '\\', $outFile));
$errQ    = $psQuote(str_replace('/', '\\', $errFile));
$pidQ    = $psQuote(str_replace('/', '\\', $pidFile));
$exitQ   = $psQuote(str_replace('/', '\\', $exitFile));

// runner.ps1: sc.exe を起動 → PID 記録 → 終了待ち → 終了コード記録。
// このランナー自身は start /B で親から切り離して走らせる（HTTP はすぐ返る）。
// 注意1: Start-Process は 1 行で書く（バックティック継続は環境で壊れやすい）。
// 注意2: パスに非ASCII（例: sc172j改3+）が含まれるため、runner.ps1 は UTF-8 BOM 付きで
//        書き出し、Windows PowerShell 5.1 が CP932 と誤読して文字化けするのを防ぐ。
$argLiteral = $argList === '' ? '@()' : "@($argList)";
$startLine = "\$p = Start-Process -FilePath {$exeQ} -ArgumentList {$argLiteral} -WorkingDirectory {$cwdQ} -RedirectStandardOutput {$outQ} -RedirectStandardError {$errQ} -PassThru -WindowStyle Hidden";
$ps = <<<PS1
\$ErrorActionPreference = 'Stop'
try {
    {$startLine}
    \$null = \$p.Handle
    [string]\$p.Id | Out-File -FilePath {$pidQ} -Encoding ascii -NoNewline
    \$p.WaitForExit()
    [string]\$p.ExitCode | Out-File -FilePath {$exitQ} -Encoding ascii -NoNewline
}
catch {
    \$_ | Out-String | Out-File -FilePath {$errQ} -Encoding utf8 -Append
    'launch-failed' | Out-File -FilePath {$exitQ} -Encoding ascii -NoNewline
}
PS1;

// UTF-8 BOM 付きで書き出す（PowerShell 5.1 の既定コードページ誤読対策）。
file_put_contents($runner, "\xEF\xBB\xBF" . $ps);

// console ファイルを先に空で用意（ポーリングが落ちないように）
file_put_contents($outFile, '');
file_put_contents($errFile, '');

// メタ情報を保存（ポーリング時の生成物判定に使う）
$meta = [
    'jobId'     => $jobId,
    'mode'      => $in['mode'] ?? 'rtest',
    'needsCard' => (bool)$needsCard,
    'summary'   => $summary,
    'argv'      => $argv,
    'startedAt' => time(),
    'startedAtText' => date('Y-m-d H:i:s'),
];
file_put_contents($jobDir . '/meta.json', json_encode($meta, JSON_UNESCAPED_UNICODE | JSON_UNESCAPED_SLASHES | JSON_PRETTY_PRINT));

// ---- ランナーをデタッチ起動（start /B で即リターン） ----
$runnerWin = str_replace('/', '\\', $runner);
$cmd = 'cmd /c start "" /B powershell -NoProfile -ExecutionPolicy Bypass -WindowStyle Hidden -File "' . $runnerWin . '"';
pclose(popen($cmd, 'r'));

json_out([
    'ok'        => true,
    'jobId'     => $jobId,
    'summary'   => $summary,
    'needsCard' => (bool)$needsCard,
    'startedAt' => $meta['startedAtText'],
]);
