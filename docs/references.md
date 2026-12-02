# 参考資料と出典

状態: Step 0 時点。「確認の状況」の列に、原文を読んで確かめたものと、まだ確かめていないものを分けて書く。

## 1. 音響モデル

| 番号 | 資料 | 使っている箇所 | 確認の状況 |
|---|---|---|---|
| R1 | J. B. Allen, D. A. Berkley, "Image method for efficiently simulating small-room acoustics," J. Acoust. Soc. Am. 65(4), 943–950, 1979 | 直方体の鏡像音源の列挙（acoustic-model.md 4.2 節） | 式は広く知られた形を記載。原論文との照合は Step 3 で行う |
| R2 | M. Vorländer, "Auralization: Fundamentals of Acoustics, Modelling, Simulation, Algorithms and Acoustic Virtual Reality," Springer, 2008（第 2 版 2020） | レイトレーシング、受音球、ヒストグラムから IR への変換、材質データの表（付録） | 未確認（手元に原文なし）。Step 2 と Step 5 までに該当箇所を確認する |
| R3 | D. Schröder, "Physically Based Real-Time Auralization of Interactive Virtual Environments," 学位論文, RWTH Aachen, 2011（Aachener Beiträge zur Technischen Akustik 11）。https://publications.rwth-aachen.de/record/50580 | ハイブリッド方式（ISM＋レイトレーシング）、拡散レイン、ポアソン分布のパルス列による後期残響の合成 | 書誌情報と「RAVEN が ISM とレイトレーシングを組み合わせる」ことは検索で確認。パルス列の発生率や密度上限などの細部は記憶に基づく記載で、原文との照合は Step 5 までに行う |
| R4 | R. Scheibler, E. Bezzam, I. Dokmanić, "Pyroomacoustics: A Python package for audio room simulations and array processing algorithms," ICASSP 2018（arXiv:1710.04196）と、同ソフトウェアのドキュメント https://pyroomacoustics.readthedocs.io/ | ISM＋レイトレーシングのハイブリッドの実装例。数値の照合用の参照実装の候補 | ハイブリッド方式を持つこと、レイ数・散乱係数・エネルギー閾値・受音球半径が設定項目であることをドキュメントで確認。内部の式は未確認 |
| R5 | ISO 9613-1:1993, "Acoustics — Attenuation of sound during propagation outdoors — Part 1: Calculation of the absorption of sound by the atmosphere" | 空気吸収の式（acoustic-model.md 2.2 節） | 式は記憶に基づく記載。規格の表の値との照合を Step 2 のテストで行う |
| R6 | H. Kuttruff, "Room Acoustics," CRC Press（第 5 版 2009、第 6 版 2016） | 反射密度 `4πc³t²/V`、Sabine 式と Eyring 式、拡散音場の 2 点間の相関（sinc 関数。元は R. K. Cook ほか, J. Acoust. Soc. Am. 27, 1072, 1955） | 式は広く知られた形を記載。原文との照合は Step 5 までに行う |
| R7 | ISO 17497-1:2004, "Acoustics — Sound-scattering properties of surfaces — Part 1: Measurement of the random-incidence scattering coefficient in a reverberation room" | 散乱係数の定義 | 規格名のみ参照 |
| R8 | M. R. Schroeder, "New method of measuring reverberation time," J. Acoust. Soc. Am. 37, 409–412, 1965。および ISO 3382-1:2009, "Acoustics — Measurement of room acoustic parameters — Part 1: Performance spaces" | EDC の逆積分、RT60（T20、T30）、EDT、C80 の定義（acoustic-model.md 6 節） | 定義は広く知られた形を記載。規格との照合は Step 5 で行う |
| R9 | L. Savioja, U. P. Svensson, "Overview of geometrical room acoustic modeling techniques," J. Acoust. Soc. Am. 138(2), 708–730, 2015 | 幾何音響の手法の全体像と限界 | 未確認（概説として参照予定） |
| R10 | W. G. Gardner, "Efficient convolution without input-output delay," J. Audio Eng. Soc. 43(3), 127–136, 1995 | 不均一分割の畳み込み（自前エンジンを作る場合） | 未確認 |

「記憶に基づく記載」とした式と数値は、該当する Step で原文と照合し、違いがあれば設計書を直す。照合が済んだら、この表の状況を更新する。

## 2. 材質データ（Step 2 で記入）

Step 0 では材質の数値を決めていない。Step 2 で、次の候補から値を書き写し、材質 × 帯域ごとに出典（資料名、表番号、ページ）を記録する。

| 候補 | 内容 | 備考 |
|---|---|---|
| R2 の付録 | 吸音率と散乱係数の表 | 書籍。入手が必要 |
| R6 の表 | 代表的な材料の吸音率 | 書籍 |
| T. J. Cox, P. D'Antonio, "Acoustic Absorbers and Diffusers," CRC Press | 付録に吸音率の表 | 書籍 |
| PTB（ドイツ物理工学研究所）の吸音率データベース | 公開されている吸音率の表 | 公開場所と利用条件を Step 2 で確認する |
| pyroomacoustics の材質データベース | 上記の文献などからまとめた表（出典つき） | 出典をたどって一次資料を記録する。データの利用条件を確認する |

記録の規則:

- 表にない帯域（多くは 8 kHz）を埋めた値は「外挿」と書く。
- 散乱係数で、測定値でないものは「推定」と書く。
- 出典のない数値は入れない。

## 3. ソフトウェアとライセンス

確認日: 2026-12-02。

| 依存 | 版 | ライセンス | 確認の方法 |
|---|---|---|---|
| JUCE | 9.0.6（タグ `9.0.6`） | AGPLv3 と商用ライセンス（JUCE 9 EULA）の二者択一 | リポジトリの `LICENSE.md` と https://juce.com/legal/juce-9-licence/ 、https://juce.com/get-juce/ を読んだ |
| VST3 SDK | JUCE に同梱の版（Step 1 で `JUCE.spdx.json` を確認） | Steinberg のリポジトリ（`steinbergmedia/vst3sdk`）の master の `LICENSE.txt` は MIT License | `LICENSE.txt` を読んだ。JUCE 同梱版のライセンス表記と、「VST」の商標・ロゴの使用条件は未確認 |
| Catch2 | v3.16.1 | BSL-1.0（未確認。Step 1 でリポジトリの `LICENSE.txt` を確認） | 版はタグの一覧で確認 |
| pluginval | v1.0.4（最新は v2.0.0-beta3 だがベータ） | GPLv3（未確認。Step 1 で確認）。検証に使うだけで、製品にはリンクしない | 版はタグの一覧で確認 |

### JUCE 9 のライセンスの要点

公式ページの記載による。法的な判断ではない。

| プラン | 価格 | 収入の上限（直近 12 か月） |
|---|---|---|
| Starter | 無料 | 20,000 ドルまで |
| Indie | 月 40 ドル／人、または買い切り 800 ドル／人 | 300,000 ドルまで |
| Pro | 月 175 ドル／人（12 か月契約）、または買い切り 3,500 ドル／人 | 上限なし |
| Educational | 無料 | 教育機関と学術研究のみ。営利目的は不可 |

- 個人の場合、収入の上限は JUCE を使った製品の売上だけでなく、あらゆる収入が対象と書かれている（EULA 1.2.1）。該当するかは EULA の原文で確認が必要。
- AGPLv3 を選ぶ場合は、配布するバイナリに対応するソースコードを AGPLv3 で公開する必要がある（AGPLv3 の条文による。公式ページは詳細を条文に委ねている）。
- 商用ライセンスでソースを公開せずに配布する場合、配布を続ける間はライセンスを保つ必要がある（公式の FAQ）。
- スプラッシュ画面や「Made with JUCE」の表示の義務は、読んだ 2 ページには書かれていなかった。
- JUCE の利用者情報の収集について EULA 10.1 に記載がある。内容はプライバシーポリシーに委ねられており、未確認。

このプロジェクトでどちらを選ぶかは未決定（requirements.md 6.6）。

## 4. JUCE の実装の調査

`modules/juce_dsp/frequency/juce_Convolution.h` と `.cpp`（master、2026-12-02 取得）を読んだ。結果は dsp-design.md 3 節。要点:

- 既定はゼロレイテンシーの均一分割。`Latency` と `NonUniform` の構成を選べる。
- `loadImpulseResponse` は待ちなしだが、`process` と同期して呼ぶ必要がある。
- エンジンはバックグラウンドスレッドで作られ、できしだい 50 ms の直線クロスフェードで入れ替わる（`CrossoverMixer`、`smoother.reset(spec.sampleRate, 0.05)`）。
- `prepare` は、保留中の読み込みを呼び出し元のスレッドで処理し終えてから戻る。
- `Normalise::no` のときは、サンプルレートの比だけを掛ける。

タグ 9.0.6 のソースとの差分は Step 6 の前に確認する。
