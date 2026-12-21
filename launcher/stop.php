<?php
declare(strict_types=1);

require __DIR__ . '/common.php';

send_common_headers();
guard_loopback_only();

if (($_SERVER['REQUEST_METHOD'] ?? 'GET') !== 'POST') {
    json_error('POST で呼び出してください。', 405);
}

$jobId = (string)($_POST['job'] ?? $_GET['job'] ?? '');
if ($jobId === '') {
    $raw = file_get_contents('php://input');
    $d = json_decode((string)$raw, true);
    if (is_array($d)) $jobId = (string)($d['job'] ?? '');
}
if (!preg_match('/^\d{8}-\d{6}-[0-9a-f]{6}$/', $jobId)) {
    json_error('ジョブIDが不正です。', 400);
}

$jobDir = $JOBS_DIR . '/' . $jobId;
if (!is_dir($jobDir)) {
    json_error('ジョブが見つかりません。', 404);
}

$pidRaw = @file_get_contents($jobDir . '/pid.txt');
if ($pidRaw === false || !preg_match('/\d+/', $pidRaw, $mm)) {
    json_error('PID がまだ記録されていません（起動直後の可能性）。少し待って再試行してください。', 409);
}
$pid = (int)$mm[0];

// プロセスツリーごと強制終了
$out = [];
$rc  = 0;
@exec('taskkill /PID ' . $pid . ' /T /F 2>&1', $out, $rc);

json_out([
    'ok'     => $rc === 0,
    'pid'    => $pid,
    'result' => implode("\n", $out),
]);
