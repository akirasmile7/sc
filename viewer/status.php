<?php
declare(strict_types=1);

// XAMPPのApacheエラーログ。設置先が異なる場合はこの固定パスを変更する。
$apacheErrorLog = 'C:/xampp/apache/logs/error.log';

header('Cache-Control: no-store, max-age=0');
header('X-Content-Type-Options: nosniff');
header("Content-Security-Policy: default-src 'none'; script-src 'self'; style-src 'self'; connect-src 'self'; frame-ancestors 'none'; base-uri 'none'; form-action 'none'");
header('Referrer-Policy: no-referrer');

// 転送ヘッダーを信用せず、直接接続した端末だけを許可する。
$remoteAddress = $_SERVER['REMOTE_ADDR'] ?? '';
if (!in_array($remoteAddress, ['127.0.0.1', '::1', '::ffff:127.0.0.1'], true)) {
    http_response_code(403);
    header('Content-Type: text/plain; charset=utf-8');
    echo 'この画面は同じPCの localhost から開いてください。';
    exit;
}

/** 最新40行を取得する。大きなログでも読み込みは末尾32KiBまで。 */
function recentApacheErrors(string $path): array
{
    $stream = @fopen($path, 'rb');
    if ($stream === false) {
        return ['state' => 'unavailable', 'message' => 'エラーログを開けません。設定パスと読み取り権限を確認してください。', 'lines' => []];
    }

    try {
        $stat = fstat($stream);
        if ($stat === false) {
            return ['state' => 'unavailable', 'message' => 'エラーログの情報を取得できません。', 'lines' => []];
        }
        $offset = max(0, $stat['size'] - 32768);
        if (fseek($stream, $offset) !== 0) {
            return ['state' => 'unavailable', 'message' => 'エラーログの末尾を読み込めません。', 'lines' => []];
        }
        $text = stream_get_contents($stream, 32768);
        if ($text === false) {
            return ['state' => 'unavailable', 'message' => 'エラーログを読み込めません。', 'lines' => []];
        }
        if ($offset > 0) {
            // チャンク先頭の不完全な行は表示しない。
            $newline = strpos($text, "\n");
            $text = $newline === false ? '' : substr($text, $newline + 1);
        }
        $text = rtrim($text, "\r\n");
        $lines = $text === '' ? [] : preg_split('/\r?\n/', $text);

        return [
            'state' => 'ok',
            'message' => $lines === [] ? 'エラーログは空です。' : '新しい順に最大40行。時刻はログの記録表記です。',
            'lines' => array_reverse(array_slice($lines, -40)),
        ];
    } finally {
        fclose($stream);
    }
}

if (($_GET['format'] ?? '') === 'json') {
    header('Content-Type: application/json; charset=utf-8');
    echo json_encode([
        'status' => 'ok',
        'serverTime' => (new DateTimeImmutable('now', new DateTimeZone('Asia/Tokyo')))->format(DateTimeInterface::ATOM),
        'phpVersion' => PHP_VERSION,
        'errors' => recentApacheErrors($apacheErrorLog),
    ], JSON_UNESCAPED_UNICODE | JSON_INVALID_UTF8_SUBSTITUTE | JSON_THROW_ON_ERROR);
    exit;
}
?>
<!doctype html>
<html lang="ja">
<head>
  <meta charset="utf-8">
  <meta name="viewport" content="width=device-width, initial-scale=1">
  <title>WEB 稼働モニター</title>
  <link rel="stylesheet" href="status.css">
  <script src="status.js" defer></script>
</head>
<body>
  <main>
    <header>
      <div><p class="eyebrow">LOCALHOST / XAMPP</p><h1>WEB 稼働モニター</h1></div>
      <span class="pill" id="connection">確認中</span>
    </header>
    <p class="intro">WEBの応答とApacheのエラーログを自動更新します。</p>
    <div class="toolbar">
      <span id="polling">2秒ごとに更新</span>
      <div class="actions"><button id="toggle" type="button" aria-pressed="false">一時停止</button><button id="refresh" type="button">今すぐ更新</button></div>
    </div>
    <p id="notice" role="status" aria-live="polite">最初の応答を待っています。</p>
    <section class="metrics" aria-label="WEBの稼働状況">
      <article><h2>WEB応答</h2><p id="webStatus">—</p><small>この画面のAPIへの接続結果</small></article>
      <article><h2>応答時間</h2><p id="latency">—</p><small>ブラウザからの往復時間</small></article>
      <article><h2>サーバー時刻</h2><p id="serverTime" class="compact">—</p><small>日本標準時 / JST</small></article>
      <article><h2>PHPバージョン</h2><p id="phpVersion">—</p><small>WEBサーバーの実行環境</small></article>
    </section>
    <section class="logs" aria-labelledby="logTitle">
      <div class="log-heading"><h2 id="logTitle">Apache エラーログ</h2><span id="logCount">0行</span></div>
      <p id="logMessage">読み込み中…</p>
      <pre id="logOutput" tabindex="0" aria-label="最新のエラーログ">—</pre>
    </section>
    <footer><span>最終取得成功: <time id="lastSuccess">—</time></span><span>非表示のタブでは自動更新を休止します。</span></footer>
    <noscript><p>自動更新するにはJavaScriptを有効にしてください。</p></noscript>
  </main>
</body>
</html>
