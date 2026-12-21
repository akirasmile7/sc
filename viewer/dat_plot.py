#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""
sc .dat 計測ログの可視化（解析・レポート用）

使い方:
    python dat_plot.py path/to/p0-1st.dat
    python dat_plot.py path/to/p0-1st.dat -o out.png   # 画面表示せずPNG保存
    python dat_plot.py path/to/p0-1st.dat --no-show -o out.png

.dat 形式: 先頭に "# key: value" のヘッダ行、以降は各行が1サンプルで
           33列（入力 R 別の応答時間 ms）。

4種の可視化:
  1. 列ごとの分布・統計 (平均±std, min-max)
  2. 0/1 分離（max-gap しきい値で二値化, 推定 fp を表示）
  3. ヒートマップ（全サンプル×33列）
  4. S/N・ノイズ指標（テキスト）

matplotlib と numpy が必要: pip install matplotlib numpy
"""
import argparse
import sys

import numpy as np
import matplotlib
import matplotlib.pyplot as plt


def parse_dat(path):
    """ .dat を (header dict, data ndarray[n_samples, n_cols]) に分解 """
    header = {}
    rows = []
    with open(path, "r", encoding="utf-8", errors="replace") as f:
        for ln in f:
            t = ln.strip()
            if not t:
                continue
            if t.startswith("#"):
                body = t[1:].strip()
                if ":" in body:
                    k, v = body.split(":", 1)
                    header[k.strip()] = v.strip()
                continue
            nums = []
            for tok in t.split():
                try:
                    nums.append(float(tok))
                except ValueError:
                    pass
            if len(nums) >= 2:
                rows.append(nums)
    if not rows:
        raise ValueError("数値データが見つかりません: %s" % path)
    ncol = max(len(r) for r in rows)
    # 短い行は NaN 埋めして矩形化
    data = np.full((len(rows), ncol), np.nan)
    for i, r in enumerate(rows):
        data[i, : len(r)] = r
    return header, data


def max_gap_threshold(vals):
    """ ソートして最大の隙間で割る max-gap しきい値 """
    s = np.sort(vals)
    gaps = np.diff(s)
    i = int(np.argmax(gaps))
    return (s[i] + s[i + 1]) / 2.0


def compute_snr(data):
    col_mean = np.nanmean(data, axis=0)
    col_std = np.nanstd(data, axis=0)
    signal = np.nanstd(col_mean)        # 列平均の広がり = 信号振幅
    noise = np.nanmean(col_std)         # 列内ばらつきの平均 = ノイズ
    snr = signal / noise if noise > 0 else float("inf")
    return signal, noise, snr


def main():
    ap = argparse.ArgumentParser(description="sc .dat 計測ログの可視化")
    ap.add_argument("datfile", help="入力 .dat ファイル")
    ap.add_argument("-o", "--out", help="PNG 保存先（指定時は保存）")
    ap.add_argument("--no-show", action="store_true", help="画面表示しない")
    args = ap.parse_args()

    if args.no_show and not args.out:
        matplotlib.use("Agg")

    header, data = parse_dat(args.datfile)
    n_samples, ncol = data.shape
    col_mean = np.nanmean(data, axis=0)
    col_std = np.nanstd(data, axis=0)
    col_min = np.nanmin(data, axis=0)
    col_max = np.nanmax(data, axis=0)
    signal, noise, snr = compute_snr(data)

    # --- 0/1 分離と推定 fp ---
    thr = max_gap_threshold(col_mean)
    bits = (col_mean < thr).astype(int)          # しきい値より速い=1
    fp = "".join(str(b) for b in bits)
    fp_grouped = "-".join(fp[i : i + 4] for i in range(0, len(fp), 4))

    # --- コンソール要約 ---
    print("=" * 60)
    print("ファイル     :", args.datfile)
    for k in ("Card ID", "Card Reader", "Command", "Start"):
        if k in header:
            print(f"{k:<12}:", header[k])
    print(f"サンプル数   : {n_samples}  列数(FPN): {ncol}")
    print(f"全体平均     : {np.nanmean(data):.4f} ms  レンジ: {np.nanmax(data)-np.nanmin(data):.4f} ms")
    print("-" * 60)
    print(f"信号振幅     : {signal*1000:.1f} us  (列平均の標準偏差)")
    print(f"ノイズ       : {noise*1000:.1f} us  (列内ばらつき平均)")
    verdict = "抽出しやすい" if snr >= 1 else ("ぎりぎり" if snr >= 0.5 else "ノイズ優勢・困難")
    print(f"S/N 比       : {snr:.3f}  ({verdict})")
    print(f"推定 fp      : {fp_grouped}")
    print("=" * 60)

    # --- 作図 ---
    fig = plt.figure(figsize=(13, 10))
    fig.suptitle("sc .dat visualization  —  " + header.get("Card ID", args.datfile),
                 fontsize=12)
    x = np.arange(ncol)

    # 1. 列ごとの分布
    ax1 = fig.add_subplot(2, 2, 1)
    ax1.vlines(x, col_min, col_max, color="#cfd8dc", lw=1, label="min-max")
    ax1.errorbar(x, col_mean, yerr=col_std, fmt="o", ms=3, color="#1976d2",
                 ecolor="#64b5f6", capsize=2, label="mean +/- std")
    ax1.set_title("1. Per-column distribution")
    ax1.set_xlabel("input R index"); ax1.set_ylabel("response time (ms)")
    ax1.legend(fontsize=8); ax1.grid(alpha=0.3)

    # 2. 0/1 分離
    ax2 = fig.add_subplot(2, 2, 2)
    dev = col_mean - thr
    colors = ["#43a047" if b else "#e53935" for b in bits]  # 速い=緑 遅い=赤
    ax2.bar(x, dev * 1000, color=colors)
    ax2.axhline(0, color="#555", lw=1)
    ax2.set_title("2. 0/1 split (threshold=max-gap)")
    ax2.set_xlabel("input R index"); ax2.set_ylabel("mean - threshold (us)")
    ax2.text(0.5, -0.28, "fp: " + fp_grouped, transform=ax2.transAxes,
             ha="center", fontsize=8, family="monospace")
    ax2.grid(alpha=0.3)

    # 3. ヒートマップ（外れ値で潰れないよう中央98%でクリップ）
    ax3 = fig.add_subplot(2, 2, 3)
    flat = data[~np.isnan(data)]
    lo, hi = np.percentile(flat, 2), np.percentile(flat, 98)
    im = ax3.imshow(data, aspect="auto", cmap="coolwarm", vmin=lo, vmax=hi,
                    interpolation="nearest")
    ax3.set_title("3. Heatmap (sample x R)")
    ax3.set_xlabel("input R index"); ax3.set_ylabel("sample #")
    fig.colorbar(im, ax=ax3, label="ms (clipped 2-98%)")

    # 4. S/N 指標（テキストパネル）
    ax4 = fig.add_subplot(2, 2, 4)
    ax4.axis("off")
    lines = [
        ("Samples", f"{n_samples}"),
        ("Columns (FPN)", f"{ncol}"),
        ("Overall mean", f"{np.nanmean(data):.3f} ms"),
        ("Overall range", f"{np.nanmax(data)-np.nanmin(data):.3f} ms"),
        ("", ""),
        ("Signal amplitude", f"{signal*1000:.1f} us"),
        ("Noise", f"{noise*1000:.1f} us"),
        ("S/N ratio", f"{snr:.3f}  ({verdict})"),
        ("Base std-dev", f"{np.nanstd(flat)*1000:.1f} us"),
    ]
    y = 0.95
    ax4.text(0.0, 1.02, "4. S/N & noise metrics", fontsize=11, weight="bold",
             transform=ax4.transAxes)
    for k, v in lines:
        if k:
            ax4.text(0.02, y, k, fontsize=9, transform=ax4.transAxes)
            ax4.text(0.98, y, v, fontsize=9, ha="right", family="monospace",
                     transform=ax4.transAxes)
        y -= 0.09

    fig.tight_layout(rect=(0, 0, 1, 0.96))

    if args.out:
        fig.savefig(args.out, dpi=130)
        print("保存:", args.out)
    if not args.no_show:
        plt.show()


if __name__ == "__main__":
    try:
        main()
    except Exception as e:  # noqa
        print("エラー:", e, file=sys.stderr)
        sys.exit(1)
