<?php
declare(strict_types=1);

require __DIR__ . '/common.php';

send_common_headers();
guard_loopback_only();

$jobId = (string)($_GET['job'] ?? '');
if (!preg_match('/^\d{8}-\d{6}-[0-9a-f]{6}$/', $jobId)) {
    json_error('ジョブIDが不正です。', 400);
}
$jobDir = $JOBS_DIR . '/' . $jobId;
if (!is_dir($jobDir)) {
    json_error('ジョブが見つかりません。', 404);
}

$meta = [];
$metaRaw = @file_get_contents($jobDir . '/meta.json');
if ($metaRaw !== false) {
    $m = json_decode($metaRaw, true);
    if (is_array($m)) $meta = $m;
}

/** ファイル末尾を最大 $max バイト読む。 */
function tail_file(string $path, int $max = 65536): string
{
    $f = @fopen($path, 'rb');
    if ($f === false) return '';
    try {
        $stat = fstat($f);
        $size = $stat['size'] ?? 0;
        $offset = max(0, $size - $max);
        if ($offset > 0) fseek($f, $offset);
        $text = stream_get_contents($f);
        if ($text === false) return '';
        // 先頭の UTF-8 BOM は表示しない
        if ($offset === 0 && strncmp($text, "\xEF\xBB\xBF", 3) === 0) {
            $text = substr($text, 3);
        }
        return $text;
    } finally {
        fclose($f);
    }
}

$pid = null;
$pidRaw = @file_get_contents($jobDir . '/pid.txt');
if ($pidRaw !== false && preg_match('/\d+/', $pidRaw, $mm)) {
    $pid = (int)$mm[0];
}

$exitRaw = @file_get_contents($jobDir . '/exitcode.txt');
$exitCode = ($exitRaw === false || $exitRaw === '') ? null : trim($exitRaw);

// ---- 生死判定 ----
$running = false;
if ($pid !== null && $exitCode === null) {
    // tasklist で該当 PID の存在確認
    $out = [];
    @exec('tasklist /FI "PID eq ' . $pid . '" /NH /FO CSV 2>NUL', $out);
    foreach ($out as $line) {
        if (strpos($line, '"' . $pid . '"') !== false) { $running = true; break; }
    }
}

// R-test（カード使用）ジョブなら、実行中・完了を問わず console.out を多めに tail して
// 進捗（カードID・世代・現時点までの subkey）を読み取る。完了していれば同じ内容から
// 最終結果を判定して DB に一度だけ記録する。
$progress = null;
$consoleOutForProgress = null;
if (!empty($meta['needsCard'])) {
    $consoleOutForProgress = tail_file($jobDir . '/console.out', 262144);
    $progress = parse_live_progress($consoleOutForProgress);
}

if ($exitCode !== null) {
    $state = ($exitCode === 'launch-failed') ? 'error' : 'done';
    // R-test（カード使用）が完了していれば、抽出結果を一度だけ DB に記録する。
    if ($state === 'done' && !empty($meta['needsCard']) && $consoleOutForProgress !== null) {
        $result = parse_extraction_result($consoleOutForProgress);
        if ($result !== null) {
            record_extraction_result($jobId, $result);
        }
    }
} elseif ($running) {
    $state = 'running';
} elseif ($pid === null) {
    // まだ PID が書かれていない（起動直後）
    $state = (time() - (int)($meta['startedAt'] ?? time()) < 15) ? 'starting' : 'unknown';
} else {
    // PID はあるが tasklist にない & 終了コードもない → 直後の収束 or 不明
    $state = 'finishing';
}

// ---- 生成された .dat/.txt（ジョブ開始後に更新されたもの） ----
$startedAt = (int)($meta['startedAt'] ?? 0);
$produced = [];
if ($startedAt > 0) {
    $root = realpath($SC_ROOT);
    if ($root !== false) {
        $it = new RecursiveIteratorIterator(
            new RecursiveDirectoryIterator($root, FilesystemIterator::SKIP_DOTS),
            RecursiveIteratorIterator::SELF_FIRST
        );
        foreach ($it as $file) {
            if (!$file->isFile()) continue;
            $ext = strtolower($file->getExtension());
            if ($ext !== 'dat' && $ext !== 'txt') continue;
            if ($file->getMTime() < $startedAt - 2) continue; // 開始時刻以降に更新
            $real = realpath($file->getPathname());
            if ($real === false) continue;
            $repoRoot = realpath($REPO_ROOT);
            $relRepo = str_replace('\\', '/', substr($real, strlen($repoRoot) + 1));
            $produced[] = [
                'name'  => str_replace('\\', '/', $file->getFilename()),
                'rel'   => $relRepo,         // リポジトリ直下からの相対（ビューアのリンク用）
                'ext'   => $ext,
                'size'  => $file->getSize(),
                'mtime' => date('H:i:s', $file->getMTime()),
            ];
        }
        usort($produced, fn($a, $b) => strcmp($b['mtime'], $a['mtime']));
    }
}

json_out([
    'ok'       => true,
    'jobId'    => $jobId,
    'state'    => $state,
    'pid'      => $pid,
    'exitCode' => $exitCode,
    'stdout'   => tail_file($jobDir . '/console.out'),
    'stderr'   => tail_file($jobDir . '/console.err'),
    'produced' => $produced,
    'progress' => $progress, // カードID・世代・現時点までの subkey（R-test のみ、null可）
    'meta'     => [
        'mode'      => $meta['mode'] ?? '',
        'summary'   => $meta['summary'] ?? '',
        'needsCard' => $meta['needsCard'] ?? false,
        'startedAt' => $meta['startedAtText'] ?? '',
    ],
]);
