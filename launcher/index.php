<?php
declare(strict_types=1);
require __DIR__ . '/common.php';
send_common_headers();
guard_loopback_only();
header('Content-Type: text/html; charset=utf-8');

$datFiles = array_keys(list_dat_files());
?>
<!DOCTYPE html>
<html lang="ja">
<head>
<meta charset="utf-8">
<meta name="viewport" content="width=device-width, initial-scale=1">
<title>sc.exe ランチャー</title>
<link rel="stylesheet" href="launcher.css">
</head>
<body>
<header class="top">
  <h1>sc.exe ランチャー</h1>
  <p class="sub">オプションをフォームで選んで <code>sc.exe</code> を起動し、進捗と生成物（.dat / .txt）を確認します。
  同じPCの <strong>localhost 限定</strong>で動作します。
  <a href="extractions.php">抽出結果DBを見る →</a></p>
</header>

<main>
  <section class="panel">
    <h2>1. モード</h2>
    <div class="modes" id="modes">
      <label class="mode"><input type="radio" name="mode" value="rtest" checked>
        <span class="mode-title">R-test 計測</span>
        <span class="mode-card card-yes">カード必要</span>
        <span class="mode-desc">リーダに挿したカードへ R-test を実行し、応答時間を .dat に記録。</span>
      </label>
      <label class="mode"><input type="radio" name="mode" value="recount">
        <span class="mode-title">再集計（-I）</span>
        <span class="mode-card card-no">カード不要</span>
        <span class="mode-desc">既存の .dat を読み直して解析だけやり直す。</span>
      </label>
      <label class="mode"><input type="radio" name="mode" value="extract">
        <span class="mode-title">サブキー抽出（-E）</span>
        <span class="mode-card card-no">カード不要</span>
        <span class="mode-desc">fp-code からサブキーを総当たり抽出する。</span>
      </label>
      <label class="mode"><input type="radio" name="mode" value="keysched">
        <span class="mode-title">鍵スケジュール（-K）</span>
        <span class="mode-card card-no">カード不要</span>
        <span class="mode-desc">鍵（16進）から鍵スケジュールを前進計算する。</span>
      </label>
      <label class="mode"><input type="radio" name="mode" value="rks">
        <span class="mode-title">4サブキー → 鍵</span>
        <span class="mode-card card-no">カード不要</span>
        <span class="mode-desc">4個のサブキー（各8桁hex）から鍵を復元する。</span>
      </label>
    </div>
  </section>

  <section class="panel">
    <h2>2. オプション</h2>

    <!-- 計測専用（-I と併用できない / カードへのコマンド指定） -->
    <div class="group" data-modes="rtest">
      <div class="field">
        <label>-C コマンド</label>
        <select name="C">
          <option value="0">0 = EMM（既定・-w不要）</option>
          <option value="1">1 = ECM（-w必要）</option>
          <option value="2">2 = CHK（-w必要）</option>
        </select>
      </div>
      <div class="field">
        <label>-w ワークキー (XXYY, 4桁hex)</label>
        <input type="text" name="w" maxlength="4" placeholder="例: 00ff">
      </div>
      <div class="field">
        <label>-n コマンド数/テスト</label>
        <input type="text" name="n" placeholder="既定 1">
      </div>
      <div class="field">
        <label>-m 計測方式</label>
        <select name="m">
          <option value="">（既定 0=Each-One）</option>
          <option value="0">0 = Each-One</option>
          <option value="1">1 = Batch</option>
        </select>
      </div>
      <div class="field adv">
        <label>-b ブロック数 <span class="warn">（不明なら空欄）</span></label>
        <input type="text" name="b" placeholder="任意">
      </div>
    </div>

    <!-- R-test / 再集計 共通の解析系（-I と併用可） -->
    <div class="group" data-modes="rtest recount">
      <div class="field">
        <label>-p プロトコル (1〜2桁hex)</label>
        <input type="text" name="p" maxlength="2" placeholder="任意">
      </div>
      <div class="field">
        <label>-t スコアしきい値</label>
        <input type="text" name="t" placeholder="既定 2.0">
      </div>
      <div class="field">
        <label>-x サンプル数上限</label>
        <input type="text" name="x" placeholder="0=無限">
      </div>
      <div class="field">
        <label>-v 詳細表示 (a/p/f/g)</label>
        <input type="text" name="v" maxlength="4" placeholder="例: apf">
      </div>
      <div class="flags">
        <label><input type="checkbox" name="one_round"> -1 1ラウンドのみ</label>
        <label><input type="checkbox" name="skip_bruteforce"> -l 抽出をスキップ</label>
        <label><input type="checkbox" name="early_bad_fp"> -e 早期に不良FP検出</label>
        <label><input type="checkbox" name="cut_filter"> -f 高/低カットフィルタ</label>
        <label><input type="checkbox" name="gnuplot"> -g gnuplot（要インストール）</label>
      </div>
    </div>

    <!-- R-test 専用 -->
    <div class="group" data-modes="rtest">
      <div class="field wide">
        <label>既知サブキー（任意・位置引数, 各8桁hex, 空白/カンマ区切り, 最大4個）</label>
        <input type="text" name="subkeys" placeholder="例: 1a2b3c4d 5e6f7a8b">
      </div>
    </div>

    <!-- 再集計 専用 -->
    <div class="group" data-modes="recount">
      <div class="field wide">
        <label>-I 再集計する .dat</label>
        <select name="recount_file">
          <option value="">— 選択してください —</option>
          <?php foreach ($datFiles as $f): ?>
            <option value="<?= htmlspecialchars($f, ENT_QUOTES) ?>"><?= htmlspecialchars($f, ENT_QUOTES) ?></option>
          <?php endforeach; ?>
        </select>
        <?php if (!$datFiles): ?><p class="hint">リポジトリ内に .dat が見つかりません。</p><?php endif; ?>
      </div>
    </div>

    <!-- 抽出 専用 -->
    <div class="group" data-modes="extract">
      <div class="field wide">
        <label>fp-code（英数字6〜16桁, 空白/カンマ区切り, 最大32個）</label>
        <input type="text" name="codes" placeholder="例: Ab3xZ9 ...">
      </div>
    </div>

    <!-- 鍵スケジュール 専用 -->
    <div class="group" data-modes="keysched">
      <div class="field wide">
        <label>鍵（16進, 1〜16桁, 空白/カンマ区切り, 最大32個）</label>
        <input type="text" name="keys" placeholder="例: 0123456789abcdef">
      </div>
      <div class="flags">
        <label><input type="checkbox" name="s"> -s 入力をサブキーとして解釈</label>
      </div>
    </div>

    <!-- 4サブキー 専用 -->
    <div class="group" data-modes="rks">
      <div class="field wide">
        <label>サブキー4個（各8桁hex, 空白/カンマ区切り）</label>
        <input type="text" name="rks_subkeys" placeholder="例: 1a2b3c4d 5e6f7a8b 9c0d1e2f 3a4b5c6d">
      </div>
    </div>
  </section>

  <section class="panel">
    <h2>3. 実行</h2>
    <pre id="preview" class="preview">sc.exe</pre>
    <div class="actions">
      <button id="runBtn" class="primary">▶ 実行する</button>
      <button id="stopBtn" class="danger" disabled>■ 停止</button>
    </div>
    <p id="cardNote" class="cardnote" hidden>⚠ このモードはリーダに挿した実カードへアクセスします。</p>
    <p id="formError" class="error" hidden></p>
  </section>

  <!-- 状態バナー（常に見える・一目で分かる） -->
  <section class="panel statusPanel" id="statusPanel">
    <div class="statusBar state-idle" id="statusBar">
      <span class="statusDot" id="statusDot"></span>
      <span class="statusText" id="statusText">待機中</span>
      <span class="statusMeta" id="statusMeta"></span>
    </div>
    <div class="progressWrap" id="progressWrap" hidden>
      <div class="progressInfo"><span id="progressLabel">進捗</span><span id="progressCount"></span></div>
      <div class="progressTrack"><div class="progressFill" id="progressFill"></div></div>
    </div>
    <!-- R-test の途中経過。完了を待たず、カード番号・世代・ラウンド・確定済み subkey を常時更新する。
         ここを見て「このまま待つか／止めてオプションを変えるか」を判断できるようにする。 -->
    <div class="extractionStatus" id="extractionStatus" hidden>
      <div class="exRow"><span class="exLabel">カード</span><span id="exCardId" class="exVal">—</span><span id="exGeneration" class="exBadge"></span></div>
      <div class="exRow"><span class="exLabel">ラウンド</span><span id="exRound" class="exVal">—</span></div>
      <div class="exRow"><span class="exLabel">確定サブキー</span><span id="exSubkeys" class="exVal exMono">—</span></div>
      <div class="exRow" id="exReversedRow" hidden><span class="exLabel">復元鍵</span><span id="exReversed" class="exVal exMono exStrong">—</span></div>
    </div>
  </section>

  <!-- 結果サマリ（完了時に大きく出す） -->
  <section class="panel resultPanel" id="resultPanel" hidden>
    <h2>結果</h2>
    <div id="resultHeadline" class="resultHeadline"></div>
    <ul id="resultLines" class="resultLines"></ul>
    <div class="result-files">
      <h3>生成されたファイル</h3>
      <ul id="produced" class="produced"><li class="empty">まだありません。</li></ul>
    </div>
  </section>

  <section class="panel">
    <h2>詳細ログ</h2>
    <details id="logDetails">
      <summary>コンソール出力を開く（進捗・全ログ）</summary>
      <div class="console-head"><span>標準出力</span></div>
      <pre id="stdout" class="console"><span class="phplaceholder">出力待ち…</span></pre>
      <div class="console-head" id="stderrHead" hidden><span class="errlabel">⚠ 標準エラー（メッセージ・例外）</span></div>
      <pre id="stderr" class="console err" hidden></pre>
    </details>
  </section>
</main>

<footer class="foot">
  <p>起動するバイナリは <code>sc172j改3+/x64/sc.exe</code> に固定。全オプションはサーバ側でホワイトリスト検証しています。
  外部へは公開しないでください（リバースプロキシ非対応）。</p>
</footer>

<script src="launcher.js"></script>
</body>
</html>
