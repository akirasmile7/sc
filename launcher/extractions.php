<?php
declare(strict_types=1);
require __DIR__ . '/common.php';
send_common_headers();
guard_loopback_only();
header('Content-Type: text/html; charset=utf-8');

$pdo = extractions_db();
$rows = [];
if ($pdo !== null) {
    $rows = $pdo->query('SELECT * FROM extractions ORDER BY recorded_at DESC')->fetchAll(PDO::FETCH_ASSOC);
}

function h(?string $s): string
{
    return htmlspecialchars($s ?? '', ENT_QUOTES, 'UTF-8');
}
?>
<!DOCTYPE html>
<html lang="ja">
<head>
<meta charset="utf-8">
<meta name="viewport" content="width=device-width, initial-scale=1">
<title>抽出結果DB — sc.exe ランチャー</title>
<link rel="stylesheet" href="launcher.css">
<style>
table.extractions { width: 100%; border-collapse: collapse; margin-top: 1em; }
table.extractions th, table.extractions td {
  border: 1px solid #3a3a3a; padding: 6px 10px; text-align: left;
  font-family: ui-monospace, "Cascadia Mono", Consolas, monospace; font-size: 0.9em;
}
table.extractions th { background: #222; }
tr.success td { background: rgba(60, 160, 60, 0.12); }
tr.fail td { background: rgba(160, 60, 60, 0.10); }
.badge { padding: 2px 8px; border-radius: 4px; font-weight: bold; }
.badge-ok { background: #2e7d32; color: #fff; }
.badge-fail { background: #8a2e2e; color: #fff; }
</style>
</head>
<body>
<header class="top">
  <h1>抽出結果DB</h1>
  <p class="sub">R-test ジョブ完了を検出するたびに自動記録（<code>launcher/data/extractions.sqlite</code>、ローカルのみ・Git管理外）。
  <a href="index.php">← ランチャーに戻る</a></p>
</header>
<main>
<?php if (!$rows): ?>
  <p>まだ記録がありません。R-test（<code>-C 0/1/2</code>）を実行して完了すると、ここに結果が残ります。</p>
<?php else: ?>
  <table class="extractions">
    <thead>
      <tr>
        <th>記録日時</th><th>Job ID</th><th>カードID</th><th>世代</th>
        <th>結果</th><th>protocol</th><th>subkeys</th><th>reversed key</th>
      </tr>
    </thead>
    <tbody>
      <?php foreach ($rows as $r): ?>
        <tr class="<?= $r['success'] ? 'success' : 'fail' ?>">
          <td><?= h($r['recorded_at']) ?></td>
          <td><?= h($r['job_id']) ?></td>
          <td><?= h($r['card_id']) ?></td>
          <td><?= h($r['generation']) ?></td>
          <td><?php if ($r['success']): ?><span class="badge badge-ok">成功</span><?php else: ?><span class="badge badge-fail">失敗</span><?php endif; ?></td>
          <td><?= h($r['protocol']) ?></td>
          <td><?= h($r['subkeys']) ?></td>
          <td><?= h($r['reversed_key']) ?></td>
        </tr>
      <?php endforeach; ?>
    </tbody>
  </table>
<?php endif; ?>
</main>
</body>
</html>
