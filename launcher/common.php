<?php
declare(strict_types=1);

/*
 * sc.exe ランチャー 共通処理。
 *
 * 方針（安全側）:
 *  - 直接接続元が localhost のときだけ応答する（status.php と同じ）。
 *  - 起動するのは固定パスの sc.exe ただ1つ。ユーザーがバイナリやパスを指定する余地はない。
 *  - 全オプションをホワイトリスト検証し、argv を「配列」で組み立てる。
 *    文字列連結してシェルに渡すことはしない（コマンドインジェクション防止）。
 *  - 作業ディレクトリは sc172j改3+/x64/ に固定（出力 .dat/.txt がそこに生成される）。
 *    旧 sc_145改/ は使用停止（過去データの参照のみ、Git履歴に保持）。
 */

// タイムゾーン。XAMPP の php.ini 既定（例: Europe/Berlin）だと OS の時計と
// ずれて表示されるため、この環境（JST）に合わせて明示する。別地域では変更する。
date_default_timezone_set('Asia/Tokyo');

// ---- 置き場所（このファイルからの相対で解決） -------------------------------
const LAUNCHER_DIR = __DIR__;
$SC_ROOT   = dirname(__DIR__) . '/sc172j改3+/x64'; // sc.exe のあるフォルダ（2026-12-21付で sc_145改 から切替）
$SC_EXE    = $SC_ROOT . '/sc.exe';                // 起動する唯一のバイナリ
$JOBS_DIR  = __DIR__ . '/jobs';                   // ジョブごとの作業・ログ置き場
$REPO_ROOT = dirname(__DIR__);                    // リポジトリ直下（-I の .dat 探索範囲）
$DATA_DIR  = __DIR__ . '/data';                   // 抽出結果DB置き場（.gitignore 対象、外部に出さない）
$EXTRACTIONS_DB = $DATA_DIR . '/extractions.sqlite';

// ---- 共通ヘッダ -------------------------------------------------------------
function send_common_headers(): void
{
    header('Cache-Control: no-store, max-age=0');
    header('X-Content-Type-Options: nosniff');
    header('Referrer-Policy: no-referrer');
}

// ---- ループバック限定 -------------------------------------------------------
function guard_loopback_only(): void
{
    $remote = $_SERVER['REMOTE_ADDR'] ?? '';
    if (!in_array($remote, ['127.0.0.1', '::1', '::ffff:127.0.0.1'], true)) {
        http_response_code(403);
        header('Content-Type: text/plain; charset=utf-8');
        echo 'この画面は同じPCの localhost から開いてください。';
        exit;
    }
}

// ---- JSON 応答 --------------------------------------------------------------
function json_out($data, int $code = 200): void
{
    http_response_code($code);
    header('Content-Type: application/json; charset=utf-8');
    echo json_encode($data, JSON_UNESCAPED_UNICODE | JSON_UNESCAPED_SLASHES);
    exit;
}

function json_error(string $message, int $code = 400): void
{
    json_out(['ok' => false, 'error' => $message], $code);
}

// ---- 検証ヘルパ -------------------------------------------------------------
function is_int_in_range($v, int $min, int $max): bool
{
    if (!is_string($v) && !is_int($v)) return false;
    $s = (string)$v;
    if (!preg_match('/^\d+$/', $s)) return false;
    $n = (int)$s;
    return $n >= $min && $n <= $max;
}

function is_float_in_range($v, float $min, float $max): bool
{
    if (!is_string($v) && !is_numeric($v)) return false;
    $s = (string)$v;
    if (!preg_match('/^\d+(\.\d+)?$/', $s)) return false;
    $n = (float)$s;
    return $n >= $min && $n <= $max;
}

/** リポジトリ配下の .dat を列挙（-I の選択肢）。範囲外・シンボリックリンク等は返さない。 */
function list_dat_files(): array
{
    global $REPO_ROOT;
    $root = realpath($REPO_ROOT);
    if ($root === false) return [];

    $found = [];
    $it = new RecursiveIteratorIterator(
        new RecursiveDirectoryIterator($root, FilesystemIterator::SKIP_DOTS),
        RecursiveIteratorIterator::SELF_FIRST
    );
    foreach ($it as $file) {
        if (!$file->isFile()) continue;
        if (strtolower($file->getExtension()) !== 'dat') continue;
        $real = realpath($file->getPathname());
        if ($real === false) continue;
        // リポジトリ配下に限定（realpath で範囲を担保）
        if (strpos($real, $root) !== 0) continue;
        // jobs/ 配下は対象外
        if (strpos($real, realpath($root . '/launcher') . DIRECTORY_SEPARATOR . 'jobs') === 0) continue;
        $rel = str_replace('\\', '/', substr($real, strlen($root) + 1));
        $found[$rel] = $real;
    }
    ksort($found);
    return $found; // 相対パス => 絶対パス
}

/**
 * 入力（POST 連想配列）からモード別に argv を組み立てる。
 * 戻り値: [bool ok, array argv, array errors, string summary]
 * argv はオプション群（実行ファイル名は含めない）。
 */
function build_argv(array $in): array
{
    $errors = [];
    $argv   = [];
    $needsCard = false;

    $mode = $in['mode'] ?? 'rtest';
    $allowedModes = ['rtest', 'recount', 'extract', 'keysched', 'rks'];
    if (!in_array($mode, $allowedModes, true)) {
        return [false, [], ['不明なモードです。'], ''];
    }

    // ---- 計測専用オプション（-C/-w/-n/-m/-b）。-I とは併用できないので R-test のみ。 ----
    $addMeasurementOptions = function (array $in, array &$argv, array &$errors): void {
        // -C コマンド 0/1/2
        $C = (string)($in['C'] ?? '0');
        if (!in_array($C, ['0', '1', '2'], true)) {
            $errors[] = '-C は 0/1/2 のいずれかです。';
        }

        // -w ワークキー（C!=0 のとき）。4桁hex XXYY。
        $w = trim((string)($in['w'] ?? ''));
        if ($C !== '0') {
            if ($w === '' || !preg_match('/^[0-9a-fA-F]{4}$/', $w)) {
                $errors[] = '-w（ワークキー）は 4 桁の16進 XXYY で、-C1/-C2 では必須です。';
            }
        }

        // 検証を通した分だけ argv へ
        if (in_array($C, ['0', '1', '2'], true)) {
            $argv[] = '-C';
            $argv[] = $C;
        }
        if ($C !== '0' && preg_match('/^[0-9a-fA-F]{4}$/', $w)) {
            $argv[] = '-w';
            $argv[] = strtolower($w);
        }

        // -n コマンド数/テスト（1..100000）任意
        $n = trim((string)($in['n'] ?? ''));
        if ($n !== '') {
            if (!is_int_in_range($n, 1, 100000)) {
                $errors[] = '-n は 1〜100000 の整数です。';
            } else {
                $argv[] = '-n';
                $argv[] = (string)(int)$n;
            }
        }

        // -b ブロック数（1..64）任意・上級
        $b = trim((string)($in['b'] ?? ''));
        if ($b !== '') {
            if (!is_int_in_range($b, 1, 64)) {
                $errors[] = '-b は 1〜64 の整数です（不明なら未指定）。';
            } else {
                $argv[] = '-b';
                $argv[] = (string)(int)$b;
            }
        }

        // -m 計測方式 0/1 任意
        $m = trim((string)($in['m'] ?? ''));
        if ($m !== '') {
            if (!in_array($m, ['0', '1'], true)) {
                $errors[] = '-m は 0（Each-One）か 1（Batch）です。';
            } else {
                $argv[] = '-m';
                $argv[] = $m;
            }
        }
    };

    // ---- 解析系オプション（-p/-t/-x/-v + 単純フラグ）。R-test と再集計の両方で有効。 ----
    $addAnalysisOptions = function (array $in, array &$argv, array &$errors): void {
        // -p プロトコル（1〜2桁hex）任意
        $p = trim((string)($in['p'] ?? ''));
        if ($p !== '') {
            if (!preg_match('/^[0-9a-fA-F]{1,2}$/', $p)) {
                $errors[] = '-p（プロトコル）は 1〜2 桁の16進です。';
            } else {
                $argv[] = '-p';
                $argv[] = strtolower($p);
            }
        }

        // -t スコアしきい値（0.1..100）任意
        $t = trim((string)($in['t'] ?? ''));
        if ($t !== '') {
            if (!is_float_in_range($t, 0.1, 100.0)) {
                $errors[] = '-t は 0.1〜100 の数値です。';
            } else {
                $argv[] = '-t';
                $argv[] = $t;
            }
        }

        // -x サンプル数上限（0..100000000）任意。0=無限。
        $x = trim((string)($in['x'] ?? ''));
        if ($x !== '') {
            if (!is_int_in_range($x, 0, 100000000)) {
                $errors[] = '-x は 0〜100000000 の整数です（0=無限）。';
            } else {
                $argv[] = '-x';
                $argv[] = (string)(int)$x;
            }
        }

        // -v 詳細表示フラグ（a/p/f/g の部分集合）任意
        $v = trim((string)($in['v'] ?? ''));
        if ($v !== '') {
            if (!preg_match('/^[apfg]+$/', $v)) {
                $errors[] = '-v は a/p/f/g の組み合わせです。';
            } else {
                $argv[] = '-v';
                $argv[] = $v;
            }
        }

        // 単純フラグ群
        foreach (['1' => 'one_round', 'l' => 'skip_bruteforce', 'e' => 'early_bad_fp', 'f' => 'cut_filter', 'g' => 'gnuplot'] as $flag => $key) {
            if (!empty($in[$key])) {
                $argv[] = '-' . $flag;
            }
        }
    };

    switch ($mode) {
        case 'rtest': // R-test 計測（カード必要）
            $needsCard = true;
            $addMeasurementOptions($in, $argv, $errors);
            $addAnalysisOptions($in, $argv, $errors);

            // 任意: 既知サブキー（位置引数, 8桁hex, 最大4個）
            $subkeys = parse_hex_list($in['subkeys'] ?? '', 8, 8, 4, $errors, '既知サブキー');
            foreach ($subkeys as $sk) $argv[] = $sk;
            break;

        case 'recount': // -I で既存 .dat を再集計（カード不要）
            $sel = (string)($in['recount_file'] ?? '');
            $datMap = list_dat_files();
            if (!isset($datMap[$sel])) {
                $errors[] = '再集計する .dat を一覧から選んでください。';
            } else {
                // -I は $SC_ROOT を作業ディレクトリに走らせるため絶対パスを渡す。
                $argv[] = '-I';
                $argv[] = $datMap[$sel]; // 検証済みの実パス（絶対）
            }
            // 再集計では -C を付けない（-I と併用不可）。解析系のみ有効。
            $addAnalysisOptions($in, $argv, $errors);
            break;

        case 'extract': // -E サブキー抽出（fp-code, カード不要）
            $argv[] = '-E';
            $codes = preg_split('/[\s,]+/', trim((string)($in['codes'] ?? '')), -1, PREG_SPLIT_NO_EMPTY);
            if (!$codes) {
                $errors[] = 'fp-code を1つ以上入力してください。';
            }
            if (count($codes) > 32) {
                $errors[] = 'fp-code が多すぎます（最大32個）。';
            }
            foreach ($codes as $c) {
                if (!preg_match('/^[0-9A-Za-z]{6,16}$/', $c)) {
                    $errors[] = "fp-code の形式が不正です: {$c}（英数字6〜16桁）";
                } else {
                    $argv[] = $c;
                }
            }
            break;

        case 'keysched': // -K 鍵スケジュール（key hex, カード不要）
            $argv[] = '-K';
            if (!empty($in['s'])) $argv[] = '-s'; // サブキー入力として解釈
            $keys = parse_hex_list($in['keys'] ?? '', 1, 16, 32, $errors, '鍵');
            if (!$keys) $errors[] = '鍵（16進）を1つ以上入力してください。';
            foreach ($keys as $k) $argv[] = $k;
            break;

        case 'rks': // 4サブキー → 鍵スケジュール（argc==5, カード不要）
            $subkeys = parse_hex_list($in['rks_subkeys'] ?? '', 8, 8, 4, $errors, 'サブキー');
            if (count($subkeys) !== 4) {
                $errors[] = 'サブキーをちょうど4個（各8桁hex）入力してください。';
            }
            foreach ($subkeys as $sk) $argv[] = $sk;
            break;
    }

    if ($errors) {
        return [false, [], $errors, ''];
    }

    $summary = 'sc.exe ' . implode(' ', array_map('summary_token', $argv));
    return [true, $argv, [], $summary, $needsCard];
}

/** スペース/カンマ区切りの16進リストを検証して配列で返す。桁は $minDigits..$maxDigits。 */
function parse_hex_list(string $raw, int $minDigits, int $maxDigits, int $maxCount, array &$errors, string $label): array
{
    $raw = trim($raw);
    if ($raw === '') return [];
    $parts = preg_split('/[\s,]+/', $raw, -1, PREG_SPLIT_NO_EMPTY);
    if (count($parts) > $maxCount) {
        $errors[] = "{$label} が多すぎます（最大 {$maxCount} 個）。";
        return [];
    }
    $out = [];
    foreach ($parts as $p) {
        if (!preg_match('/^[0-9a-fA-F]{' . $minDigits . ',' . $maxDigits . '}$/', $p)) {
            $errors[] = "{$label} の形式が不正です: {$p}（{$minDigits}〜{$maxDigits}桁の16進）";
            continue;
        }
        $out[] = strtolower($p);
    }
    return $out;
}

/** プレビュー表示用に、長い絶対パスは末尾だけ見せる。 */
function summary_token(string $tok): string
{
    if (preg_match('#[/\\\\]#', $tok) && strlen($tok) > 40) {
        return '…/' . basename($tok);
    }
    return $tok;
}

// ---- 抽出結果DB（ローカル SQLite、private data。.gitignore で外部に出さない） ----

/** DB 接続を返す（初回はテーブルを作成）。失敗したら null（呼び出し側は致命的に扱わない）。 */
function extractions_db(): ?PDO
{
    global $DATA_DIR, $EXTRACTIONS_DB;
    try {
        if (!is_dir($DATA_DIR)) {
            mkdir($DATA_DIR, 0700, true);
        }
        $pdo = new PDO('sqlite:' . $EXTRACTIONS_DB);
        $pdo->setAttribute(PDO::ATTR_ERRMODE, PDO::ERRMODE_EXCEPTION);
        $pdo->exec(
            'CREATE TABLE IF NOT EXISTS extractions (
                job_id        TEXT PRIMARY KEY,
                card_id       TEXT,
                generation    TEXT,
                protocol      TEXT,
                subkeys       TEXT,
                reversed_key  TEXT,
                success       INTEGER NOT NULL,
                recorded_at   TEXT NOT NULL
            )'
        );
        return $pdo;
    } catch (Throwable $e) {
        return null;
    }
}

/**
 * 実行中ジョブの console.out から、今わかっている範囲の進捗を読み取る（ジョブ完了を待たない）。
 * ラウンドが進むたびに確定した subkey を提示し、ユーザーが「このまま待つか、止めて
 * オプションを変えるか」を途中で判断できるようにするための軽量パーサー。
 * 戻り値: ['round'=>int,'subkeys'=>string[],'reversedKey'=>?string,'success'=>bool,'cardId'=>?string,'generation'=>?string]
 *         何も読み取れなければ null。
 */
function parse_live_progress(string $consoleOut): ?array
{
    if ($consoleOut === '') return null;

    $cardId = null;
    $generation = null;
    if (preg_match('/Card ID:\s*([0-9A-Za-z-]+)\s*\[([0-9A-Za-z]+)\]/', $consoleOut, $m)) {
        $cardId = $m[1];
        $generation = $m[2];
    }

    // 何ラウンド目まで開始したか（"======== Nth round" / "1st round" 等の見出し数）
    $round = preg_match_all('/^========\s*\S+\s*round/mi', $consoleOut);

    // 完了していれば最終行（subkey/protocol/reversed）を優先
    if (preg_match('/^\s*subkey:\s*([0-9a-fA-F ]+)\r?\nprotocol:\s*([0-9a-fA-F]+)\r?\nreversed:\s*([0-9a-fA-F]+)/m', $consoleOut, $m)) {
        $subkeys = preg_split('/\s+/', trim($m[1]), -1, PREG_SPLIT_NO_EMPTY);
        return [
            'round'       => $round,
            'subkeys'     => array_map('strtolower', $subkeys),
            'reversedKey' => strtolower($m[3]),
            'success'     => true,
            'cardId'      => $cardId,
            'generation'  => $generation,
        ];
    }

    // 途中経過: 直近の "# subkey: xx yy" 行（その時点までに確定した分）
    // CRLF 改行でも拾えるよう、行末は \r? を明示する（$ だけだと \r が残りマッチしない）。
    $subkeys = [];
    if (preg_match_all('/^#\s*subkey:\s*([0-9a-fA-F ]+?)\r?$/m', $consoleOut, $mm)) {
        $last = trim(end($mm[1]));
        if ($last !== '') $subkeys = preg_split('/\s+/', $last, -1, PREG_SPLIT_NO_EMPTY);
    }

    if ($round === 0 && !$subkeys && $cardId === null) return null;

    return [
        'round'       => $round,
        'subkeys'     => array_map('strtolower', $subkeys),
        'reversedKey' => null,
        'success'     => false,
        'cardId'      => $cardId,
        'generation'  => $generation,
    ];
}

/**
 * ジョブの console.out から抽出結果を読み取る。
 * 戻り値: ['cardId'=>?string,'generation'=>?string,'protocol'=>?string,
 *          'subkeys'=>string[],'reversedKey'=>?string,'success'=>bool] / 判定不能なら null
 */
function parse_extraction_result(string $consoleOut): ?array
{
    if ($consoleOut === '') return null;

    $cardId = null;
    $generation = null;
    if (preg_match('/Card ID:\s*([0-9A-Za-z-]+)\s*\[([0-9A-Za-z]+)\]/', $consoleOut, $m)) {
        $cardId = $m[1];
        $generation = $m[2];
    }
    if ($cardId === null) return null; // カードを使わないジョブ（recount/extract 等）は対象外

    // 最終的に成功した場合、末尾付近に以下の3行が出る:
    //   subkey: xx xx xx xx
    // protocol: xx
    // reversed: xxxxxxxxxxxxxxxx
    if (preg_match('/^\s*subkey:\s*([0-9a-fA-F ]+)\r?\nprotocol:\s*([0-9a-fA-F]+)\r?\nreversed:\s*([0-9a-fA-F]+)/m', $consoleOut, $m)) {
        $subkeys = preg_split('/\s+/', trim($m[1]), -1, PREG_SPLIT_NO_EMPTY);
        return [
            'cardId'      => $cardId,
            'generation'  => $generation,
            'protocol'    => strtolower($m[2]),
            'subkeys'     => array_map('strtolower', $subkeys),
            'reversedKey' => strtolower($m[3]),
            'success'     => true,
        ];
    }

    // 失敗（ブルートフォース失敗等）。途中まで確定した subkey があれば拾う（"# subkey: xx xx" 行、無ければ空）。
    // CRLF 改行でも拾えるよう、行末は \r? を明示する（$ だけだと \r が残りマッチしない）。
    $partial = [];
    if (preg_match_all('/^#\s*subkey:\s*([0-9a-fA-F ]+?)\r?$/m', $consoleOut, $mm)) {
        $last = trim(end($mm[1]));
        if ($last !== '') $partial = preg_split('/\s+/', $last, -1, PREG_SPLIT_NO_EMPTY);
    }
    return [
        'cardId'      => $cardId,
        'generation'  => $generation,
        'protocol'    => null,
        'subkeys'     => array_map('strtolower', $partial),
        'reversedKey' => null,
        'success'     => false,
    ];
}

/** 抽出結果を DB へ記録する（job_id は一意、既存なら何もしない＝べき等）。 */
function record_extraction_result(string $jobId, array $result): void
{
    $pdo = extractions_db();
    if ($pdo === null) return; // DB が使えなくても計測結果の表示自体は止めない
    try {
        $stmt = $pdo->prepare(
            'INSERT OR IGNORE INTO extractions
                (job_id, card_id, generation, protocol, subkeys, reversed_key, success, recorded_at)
             VALUES (:job_id, :card_id, :generation, :protocol, :subkeys, :reversed_key, :success, :recorded_at)'
        );
        $stmt->execute([
            ':job_id'       => $jobId,
            ':card_id'      => $result['cardId'],
            ':generation'   => $result['generation'],
            ':protocol'     => $result['protocol'],
            ':subkeys'      => implode(' ', $result['subkeys']),
            ':reversed_key' => $result['reversedKey'],
            ':success'      => $result['success'] ? 1 : 0,
            ':recorded_at'  => date('Y-m-d H:i:s'),
        ]);
    } catch (Throwable $e) {
        // 記録できなくても致命的にはしない
    }
}
