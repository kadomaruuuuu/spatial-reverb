# 参考資料と出典

状態: Step 3 時点（R5 と 2 節の材質データを Step 2 で、R1 を Step 3 で確かめた）。「確認の状況」の列に、原文を読んで確かめたものと、まだ確かめていないものを分けて書く。

## 1. 音響モデル

| 番号 | 資料 | 使っている箇所 | 確認の状況 |
|---|---|---|---|
| R1 | J. B. Allen, D. A. Berkley, "Image method for efficiently simulating small-room acoustics," J. Acoust. Soc. Am. 65(4), 943–950, 1979 | 直方体の鏡像音源の列挙（acoustic-model.md 4.2 節） | Step 3 で照合した。著者のサイトの PDF（https://jontalle.web.engr.illinois.edu/Public/Allen-pdf/AllenBerkley79.pdf 、2026-12-02 取得。本文は画像で、ページを画像として読んだ）で、式 (7)〜(11)、II 節、付録 B の FORTRAN を読んだ。結果は 1.1 節 |
| R2 | M. Vorländer, "Auralization: Fundamentals of Acoustics, Modelling, Simulation, Algorithms and Acoustic Virtual Reality," Springer, 2008（第 2 版 2020） | レイトレーシング、受音球、ヒストグラムから IR への変換、材質データの表（付録） | 未確認（手元に原文なし）。Step 2 と Step 5 までに該当箇所を確認する |
| R3 | D. Schröder, "Physically Based Real-Time Auralization of Interactive Virtual Environments," 学位論文, RWTH Aachen, 2011（Aachener Beiträge zur Technischen Akustik 11）。https://publications.rwth-aachen.de/record/50580 | ハイブリッド方式（ISM＋レイトレーシング）、拡散レイン、ポアソン分布のパルス列による後期残響の合成 | 書誌情報と「RAVEN が ISM とレイトレーシングを組み合わせる」ことは検索で確認。パルス列の発生率や密度上限などの細部は記憶に基づく記載で、原文との照合は Step 5 までに行う |
| R4 | R. Scheibler, E. Bezzam, I. Dokmanić, "Pyroomacoustics: A Python package for audio room simulations and array processing algorithms," ICASSP 2018（arXiv:1710.04196）と、同ソフトウェアのドキュメント https://pyroomacoustics.readthedocs.io/ | ISM＋レイトレーシングのハイブリッドの実装例。数値の照合用の参照実装の候補 | ハイブリッド方式を持つこと、レイ数・散乱係数・エネルギー閾値・受音球半径が設定項目であることをドキュメントで確認。内部の式は未確認 |
| R5 | ISO 9613-1:1993, "Acoustics — Attenuation of sound during propagation outdoors — Part 1: Calculation of the absorption of sound by the atmosphere" | 空気吸収の式（acoustic-model.md 2.2 節） | Step 2 で照合した。iTeh が公開している仏語版の見本（https://cdn.standards.iteh.ai/samples/17426/b58ecdaddfba40deb2e07b35737ecd6f/ISO-9613-1-1993.pdf 、2026-12-02 取得）で、式 (3)〜(5)、6.4 節の注 5（表 1 は厳密な中心周波数で計算）、7.1 節の精度、表 1 の −20〜15 ℃ を読んだ。相対湿度からモル濃度への換算（附属書 B）は見本に含まれず読んでいない。換算式を含めた計算値は表 1 と 3 桁で一致した（acoustic-model.md 2.2 節）。見本は規格の一部で、全文は読んでいない |
| R6 | H. Kuttruff, "Room Acoustics," CRC Press（第 5 版 2009、第 6 版 2016） | 反射密度 `4πc³t²/V`、Sabine 式と Eyring 式、拡散音場の 2 点間の相関（sinc 関数。元は R. K. Cook ほか, J. Acoust. Soc. Am. 27, 1072, 1955） | 式は広く知られた形を記載。原文との照合は Step 5 までに行う |
| R7 | ISO 17497-1:2004, "Acoustics — Sound-scattering properties of surfaces — Part 1: Measurement of the random-incidence scattering coefficient in a reverberation room" | 散乱係数の定義 | 規格名のみ参照 |
| R8 | M. R. Schroeder, "New method of measuring reverberation time," J. Acoust. Soc. Am. 37, 409–412, 1965。および ISO 3382-1:2009, "Acoustics — Measurement of room acoustic parameters — Part 1: Performance spaces" | EDC の逆積分、RT60（T20、T30）、EDT、C80 の定義（acoustic-model.md 6 節） | 定義は広く知られた形を記載。規格との照合は Step 5 で行う |
| R9 | L. Savioja, U. P. Svensson, "Overview of geometrical room acoustic modeling techniques," J. Acoust. Soc. Am. 138(2), 708–730, 2015 | 幾何音響の手法の全体像と限界 | 未確認（概説として参照予定） |
| R10 | W. G. Gardner, "Efficient convolution without input-output delay," J. Audio Eng. Soc. 43(3), 127–136, 1995 | 不均一分割の畳み込み（自前エンジンを作る場合） | 未確認 |

「記憶に基づく記載」とした式と数値は、該当する Step で原文と照合し、違いがあれば設計書を直す。経路の分け方と寄与の式（R2、R3）の照合は Step 4 の受け入れ条件に含める（acoustic-model.md 4.7 節）。照合が済んだら、この表の状況を更新する。

### 1.1 R1（Allen と Berkley）との照合（Step 3）

読んだ範囲と結果:

| 原論文の箇所 | 内容 | 本設計との対応 |
|---|---|---|
| 式 (7)（944 ページ） | `R_r = 2(nL_x, lL_y, mL_z)`。格子の整数の組 | 4.2 節の `2·nx·W` と同じ |
| 式 (9)（944 ページ） | 一様な反射係数 β の面の吸音率は `α = 1 − β²` | 1 回の鏡面反射で振幅に `sqrt(1−α)` を掛けるのと同じ。本設計はさらに散乱の分 `(1−s)` を掛ける（4.1 節。原論文にはない） |
| 式 (10)（945 ページ） | 振幅の係数 `β_x1^|n−q| · β_x2^|n| ·（y、z も同様）`。添字 1 は原点に接する面、2 は向かいの面 | 4.2 節の反射回数（x=0 の面で `|nx − qx|`、x=W の面で `|nx|`）と同じ |
| 式 (11)（945 ページ） | `R_p = (x − x' + 2qx', …)`。x は音源、x' は受音点（式 (2)） | 下の注 |
| 付録 B の `LTHIMAGE` と `SROOM`（948〜950 ページ） | `LTHIMAGE` は鏡像までの距離を `2·RL·NR − (DR + L·DR0)`（DR は受音点、DR0 は音源、L = −1 と 1）で求める。`SROOM` は同じ順のループ（L = 0 と 1）で、係数 `BETA(1,1)**IABS(NX−L) · BETA(2,1)**IABS(NX)` を掛ける | 鏡像を音源の側で `(1 − 2q)·x_s + 2nW` と置く形と同じ。4.2 節の式はこのコードと一致する |
| II 節（945 ページ） | 到達時刻をサンプルに丸め、「帯域制限したパルスを使えば丸めの誤差はなくせる」と書く。標本化周波数の 1 % の高域通過フィルタを掛ける | 本設計は丸めず、分数遅延の FIR を使う（5.2 節）。高域通過フィルタは入れない（下の注） |
| 943 ページ | 寄与する鏡像は「音速 × 残響時間の半径の中にあるもの」 | 最大経路長 L_max で打ち切るのと同じ考え方（5.1 節） |
| 可視判定 | 原論文には可視判定の記述がない。式 (8) は剛壁の直方体の波動方程式の厳密解として、すべての鏡像を足す | 本設計も可視判定をしない（直方体は凸） |

注: 式 (11) の形（受音点の座標を折り返す）を式 (10) の指数とそのまま組み合わせると、q = 1 の鏡像で反射回数が合わない。例: q = 1、n = 1 のとき、式 (11) の距離は `|x + x' + 2L_x|` で、この経路は x 方向に 3 回反射する（x=0、x=L、x=0）。一方、式 (10) の指数の和は `|1−1| + |1| = 1` になる。付録 B のコードは音源の側を折り返しており、この食い違いはない。本設計はコードの形を使い、反射回数が「鏡像と聴取点を結ぶ線分が横切る面の数」と一致することをテストで確かめた（`tests/core/ImageSourceEngineTests.cpp`）。この食い違いが原論文の誤植なのか読み方の問題なのかは確かめていない。

高域通過フィルタを入れない理由: 原論文の注 19（950 ページ）は、0 Hz 付近のエネルギーの突出を、圧力解放のない境界条件と加速度の点音源の仮定によるものとしている。本設計の初期反射は最大 377 個のパルスの和で、後期残響は符号が ±1 のパルス列から作る（5.4 節）。低域の扱いは幾何音響の限界として known-limitations.md に書く。

## 2. 材質データ（Step 2）

### 2.1 使った資料

| 番号 | 資料 | 使っている箇所 | 確認の状況 |
|---|---|---|---|
| PTB | Physikalisch-Technische Bundesanstalt（ドイツ物理工学研究所）の吸音率データベース。ページ https://www.ptb.de/cms/en/ptb/fachabteilungen/abt1/fb-16/ag-163/absorption-coefficient-database.html 、ファイル https://www.ptb.de/cms/fileadmin/internet/fachabteilungen/abteilung_1/1.6_schall/1.63/abstab_wf.zip | プリセットの吸音率（125〜4000 Hz） | 2026-12-02 に取得して読んだ。zip の SHA-256 は `d40814d54b90ed6cd22bb4a7584cef082b758ec01faa6cabf05493da06fe92fe`、中身は `abstab_wf.xls`（2012-05-30 付、2,574 行）。ページには、PTB が室内音響の研究をやめるまで更新していたこと、データは “can be downloaded and used as you like” と書かれている。リポジトリにはデータを入れず、使う 9 行の値だけを書き写した |
| Harris | C. M. Harris (ed.), "Handbook of Acoustical Measurements and Noise Control," 3rd ed., McGraw-Hill, 1991 | 使った 9 行はすべて、PTB の表の出典の列がこの本を指す | 本そのものは読んでいない。表の番号とページは確かめていない。値は PTB の表から書き写したもので、本との照合はしていない |
| ZCR2006-T5 | X. Zeng, C. L. Christensen, J. H. Rindel, "Practical methods to define scattering coefficients in a room acoustics computer model," Applied Acoustics 67 (2006) 771–786。表 5 "Recommended surface scattering coefficients"。https://odeon.dk/pdf/A15-ApplAc_2006_Zeng_Lynge_Rindel.pdf | プリセットの散乱係数（推定の根拠） | 2026-12-02 に全文を読んだ。表 5 は中音域の目安で、ODEON の散乱モデルのうち表面の散乱の分だけを指す（端の回折による散乱はプログラムが別に計算する）。測定値ではない |
| pyroomacoustics | R4 のソフトウェアの `materials.json`（MIT License） | 照合用だけ。値は使っていない | 同じ材料の値が PTB の行と合うかを見るために使った。そのデータは Vorländer の本（R2）の付録を出典としているが、R2 の付録は入手できず読んでいない |

R2（Vorländer）の付録は、出版社のページが自動取得を受け付けず、手に入らなかった。ほかの代替の経路は使っていない。Kuttruff（R6）、Cox と D'Antonio の本も読んでいない。

### 2.2 プリセットの値

吸音率はランダム入射吸音率。8 kHz は PTB の表に列がないので 4 kHz の値を使った（外挿）。散乱係数はすべての帯域で同じ 1 つの値で、どれも推定である。

| 識別子 | 名前 | PTB の行（番号と記述） | 吸音率 125 / 250 / 500 / 1k / 2k / 4k / 8k Hz | 散乱係数 | 散乱係数の根拠 |
|---|---|---|---|---|---|
| `concrete` | Concrete | 9: Floors, Concrete or terrazzo | 0.01 / 0.01 / 0.015 / 0.02 / 0.02 / 0.02 / 0.02（外挿） | 0.02 | ZCR2006-T5 の "Smooth painted concrete" 0.005–0.02 の上端 |
| `brick` | Brick | 5: Brick, unglazed | 0.03 / 0.03 / 0.03 / 0.04 / 0.05 / 0.07 / 0.07（外挿） | 0.10 | 同 "Brickwork, filled joints but not plastered" 0.05–0.1 の上端 |
| `marble` | Marble | 10: Marble or glazed tile | 0.01 / 0.01 / 0.01 / 0.01 / 0.02 / 0.02 / 0.02（外挿） | 0.05 | 同 "Smooth surfaces, general" 0.02–0.05 の上端 |
| `wood` | Wood | 352: Floors, wood | 0.15 / 0.11 / 0.10 / 0.07 / 0.06 / 0.07 / 0.07（外挿） | 0.05 | 同上 |
| `plasterboard` | Plasterboard | 274: Gypsum board, 12.7 mm, nailed to 5.1- by 10.2-cm studs 41 cm center-to-center | 0.29 / 0.10 / 0.05 / 0.04 / 0.07 / 0.09 / 0.09（外挿） | 0.05 | 同上 |
| `glass` | Glass | 192: Glass, large panes of heavy plate glass | 0.18 / 0.06 / 0.04 / 0.03 / 0.02 / 0.02 / 0.02（外挿） | 0.05 | 同上 |
| `carpet` | Carpet | 116: Carpet heavy, on concrete | 0.02 / 0.06 / 0.14 / 0.37 / 0.60 / 0.65 / 0.65（外挿） | 0.05 | 同上 |
| `curtain` | Curtain | 128: Drapes, medium velour, draped to half area, 475 g/m² | 0.07 / 0.31 / 0.49 / 0.75 / 0.70 / 0.60 / 0.60（外挿） | 0.10 | 表 5 に当てはまる行がない。ひだのある布を、平らな面（0.02–0.05）と深さ 0.3–0.5 m の凹凸（0.4–0.5）の間と見た推定 |
| `absorber_panel` | Absorber panel | 222: Fiberglass boards and blankets, 5.1 cm glass wool, 24 to 48 kg/m³ | 0.17 / 0.55 / 0.80 / 0.90 / 0.85 / 0.80 / 0.80（外挿） | 0.05 | 同 "Smooth surfaces, general" の上端 |

- コードの出典の識別子は、吸音率が `PTB-<行番号>`、散乱係数が `ZCR2006-T5`（`core/src/AcousticMaterial.cpp`）。テスト（`tests/core/AcousticMaterialTests.cpp`）がこの表と同じ値を持つ。値を変えるときは 3 つをそろえて直す。
- 散乱係数を範囲の上端にした理由: 表 5 の値は表面の散乱の分だけで、端の回折による散乱を含まない。このプラグインは回折を別に計算しないので、範囲の中では大きめの値を選んだ。上端を選んだこと自体は推定である。
- 照合: pyroomacoustics の `materials.json` で同じ材料を探した。`carpet_thin` は PTB の 115 行（Beranek と Hidaka, JASA 1998）、`concrete_floor` は PTB の 57 行（RAMSETE）と同じ値だった。プリセットに選んだ 9 行とは別の行で、9 行の値の照合にはなっていない。

### 2.3 記録の規則

- 表にない帯域（多くは 8 kHz）を埋めた値は「外挿」と書く。コードでは `ValueBasis::extrapolated`。
- 散乱係数で、測定値でないものは「推定」と書く。コードでは `ValueBasis::estimated`。
- 出典のない数値は入れない。

### 2.4 数値計算の手法

| 番号 | 資料 | 使っている箇所 | 確認の状況 |
|---|---|---|---|
| R11 | D. Blackman, S. Vigna, "Scrambled linear pseudorandom number generators," ACM Transactions on Mathematical Software 47(4), 2021。参照コード https://prng.di.unimi.it/xoshiro256plusplus.c と https://prng.di.unimi.it/splitmix64.c（パブリックドメイン） | 乱数（xoshiro256++ と、初期値を作る SplitMix64。`core/include/spatial/RandomStream.h`） | 2026-12-02 に参照コードを読んだ。テストの期待値は、参照コードを Python に書き写して計算した（参照コードそのものはこの PC でコンパイルしていない） |
| R12 | M. Pharr, W. Jakob, G. Humphreys, "Physically Based Rendering: From Theory to Implementation," 4th ed., 2023（オンライン版 https://pbr-book.org/ ）。13.6 節 "2D Sampling with Multidimensional Transformations" | 球面上の一様な向きと、ランバート分布（余弦に比例する向き）の作り方（acoustic-model.md 4.3 節） | 式は広く知られた形を記載。原文との照合はしていない。テストで分布の平均と分散を確かめた |
| R13 | T. Duff, J. Burgess, P. Christensen, C. Hery, A. Kensler, M. Liani, R. Villemin, "Building an Orthonormal Basis, Revisited," Journal of Computer Graphics Techniques 6(1), 2017 | 法線から正規直交基底を作る式（`core/src/Reflection.cpp`） | 式は広く知られた形を記載。原文との照合はしていない。テストで、6 面の法線と斜めの法線で長さ 1 と分布を確かめた |
| R14 | W. H. Press, S. A. Teukolsky, W. T. Vetterling, B. P. Flannery, "Numerical Recipes: The Art of Scientific Computing," 3rd ed., Cambridge University Press, 2007。5.6 節 "Quadratic and Cubic Equations" | 2 次方程式の解を桁落ちなしに求める形（ドラッグの制約で、線分が球に入る点。acoustic-model.md 1.1 節） | 式は広く知られた形を記載。原文との照合はしていない。テストで、球に触れる点を手計算の値と照合した |
| R15 | J. W. Cooley, J. W. Tukey, "An algorithm for the machine calculation of complex Fourier series," Mathematics of Computation 19(90), 297–301, 1965 | 基数 2 の FFT（`core/include/spatial/Fft.h`） | 広く知られた方法を記載。原文との照合はしていない。テストで、定義どおりに足した DFT と照合した（1〜1024 点） |
| R16 | T. I. Laakso, V. Välimäki, M. Karjalainen, U. K. Laine, "Splitting the unit delay: Tools for fractional delay filter design," IEEE Signal Processing Magazine 13(1), 30–60, 1996 | 分数遅延の FIR を、遅延の位置に合わせた窓で切り出す設計（acoustic-model.md 5.2 節） | 書誌情報だけを検索で確認。原文は読めていない（公開の写しが見つからなかった）。テストで、遅延、位相、振幅特性を確かめた |
| R17 | A. V. Oppenheim, R. W. Schafer, "Discrete-Time Signal Processing," 3rd ed., Pearson, 2010。13 章 "Cepstrum Analysis and Homomorphic Deconvolution" | 振幅特性から実数ケプストラムで最小位相 FIR を作る方法（acoustic-model.md 5.2 節） | 書誌情報と 13 章の題は出版社のページで確認（https://pearson.com/us/higher-education/program/Oppenheim-Discrete-Time-Signal-Processing-3rd-Edition/PGM212808.html 、2026-12-02）。本文は読んでいない。方法は広く知られた形を記載。テストで、振幅特性と、整数サンプルの位置で到達より前に音がないことを確かめた |

## 3. ソフトウェアとライセンス

確認日: 2026-12-02。

| 依存 | 版 | ライセンス | 確認の方法 |
|---|---|---|---|
| JUCE | 9.0.6（タグ `9.0.6`、コミット `654bdbc7a9db0dae90849b44abe91f339e9f0768`） | AGPLv3 と商用ライセンス（JUCE 9 EULA）の二者択一 | リポジトリの `LICENSE.md` と https://juce.com/legal/juce-9-licence/ 、https://juce.com/get-juce/ を読んだ |
| VST3 SDK | 3.8.0（JUCE 9.0.6 に同梱） | MIT License | Step 1 で JUCE 9.0.6 の `JUCE.spdx.json` を読んだ（`VST3 SDK`、版 3.8.0、licenseConcluded と licenseDeclared がともに MIT）。Steinberg のリポジトリの master の `LICENSE.txt` も MIT。「VST」の商標・ロゴの使用条件は未確認（配布しないので、配布を決めるときに確認する） |
| Catch2 | v3.16.1（タグ `v3.16.1`、コミット `08092139210881f01a34e60c5f2fd6afa0ea4024`） | BSL-1.0 | Step 1 で取得したアーカイブの `LICENSE.txt` を読んだ。テストの実行ファイルにだけリンクする |
| pluginval | v1.0.4（タグ `v1.0.4`、コミット `ed19c2c16b57a6d94db391bea3ef4a80b769d5bf`。最新は v2.0.0-beta3 だがベータ） | GPL-3.0 | Step 1 で GitHub のライセンス情報（API が返す SPDX 識別子）を確認した。`LICENSE` の本文は読んでいない。検証に使うだけで、製品にはリンクしない |
| actions/checkout | v7.0.1（コミット `3d3c42e5aac5ba805825da76410c181273ba90b1` で固定） | MIT | GitHub のライセンス情報で確認した。CI だけで使う |
| libX11 | 1.8.14（OS のパッケージ。版はこのリポジトリでは固定しない） | MIT AND X11 | パッケージの表示と `/usr/share/licenses/libx11/COPYING` で確認した。Linux のテストのプログラムだけがリンクし、ウィンドウが表示されたかを X サーバーに問い合わせる。JUCE も実行時に読み込む |
| Xvfb、xvfb-run | xorg-server-xvfb 21.1.25（CI のランナーの OS のパッケージ。2026-12-02 に導入。版はこのリポジトリでは固定しない） | Xvfb は MIT、xvfb-run は GPL-2.0-only | パッケージの表示（MIT と GPL-2.0-only）と、`/usr/share/licenses/xorg-server-xvfb/COPYING`、`/usr/bin/xvfb-run` の冒頭の著作権表示で確認した。CI と手元でテストを動かす道具で、製品にはリンクしない |

### 依存の固定と取得（Step 1）

| ファイル | 取得元 | SHA-256 |
|---|---|---|
| `JUCE-9.0.6.tar.gz` | https://github.com/juce-framework/JUCE/archive/refs/tags/9.0.6.tar.gz | `103e6c9d5f17f19bc7b5485a890573609d326513aad4db6b045181f4936ef424` |
| `Catch2-3.16.1.tar.gz` | https://github.com/catchorg/Catch2/archive/refs/tags/v3.16.1.tar.gz | `d16bd1b8b2364918bd472cb216394acb93bde6784890df0d91bccfb3f28d777d` |
| `pluginval-1.0.4-Linux.zip` | https://github.com/Tracktion/pluginval/releases/download/v1.0.4/pluginval_Linux.zip | `c01c49d8063965c4c2dea8324468336768f5c9139e0b1caebde14c2400b55352` |

- JUCE と Catch2 は `cmake/SpatialDependencies.cmake` が、pluginval は `scripts/run-pluginval.sh` が取得する。SHA-256 が合わなければ止まる。
- JUCE と Catch2 のアーカイブは、GitHub がタグから作るものである。GitHub が作り方を変えるとハッシュが変わることがあり、そのときは取得が失敗して止まる（別の中身を黙って使うことはない）。中身がタグのコミットと同じことを確かめてから、ハッシュを更新する。
- ビルドの道具の版（開発機と CI のランナーで共通）: CMake 4.4.4、Ninja 1.13.2、GCC 16.2.1、Clang 23.1.3。

### JUCE 9 のライセンスの要点

公式ページの記載による。法的な判断ではない。

| プラン | 価格 | 収入の上限（直近 12 か月） |
|---|---|---|
| Starter | 無料 | 20,000 ドルまで |
| Indie | 月 40 ドル／人、または買い切り 800 ドル／人 | 300,000 ドルまで |
| Pro | 月 175 ドル／人（12 か月契約）、または買い切り 3,500 ドル／人 | 上限なし |
| Educational | 無料 | 教育機関と学術研究のみ。営利目的は不可 |

- 収入の上限の数え方は、個人と法人で違う（EULA 1.2.1「Annual Revenue or Funding Limit」。直近 12 か月で数える）。
  - 個人（個人と法的に分かれていない事業体を含む）: フレームワークの使用から生じた収入と資金の合計。寄付、スポンサー、広告などの間接的な収入を含む。原文は “the total revenue or funding generated by that individual or entity's use of the Framework from all sources, including donations, sponsorship, advertising, and any other indirect revenue from their use of the Framework” 。
  - 法人: フレームワークの使用と関係があるかないかを問わず、その法人と関連会社のすべての収入と資金。
  - 個人の “from all sources” をどこまで広く読むかは、条文だけでは決めきれない。法人の文にある「使用と関係があるかないかを問わず」が個人の文にないので、個人は使用から生じた分に限ると読める。適用を判断するときは EULA の原文を確認すること。
- AGPLv3 を選ぶ場合は、リポジトリを公開するだけでは足りない。バイナリを渡す相手に、対応するソースコード一式を AGPLv3 の条件で提供する必要があり、リンクするほかの依存のライセンスが AGPLv3 と両立することも要る。公式ページは詳細を AGPLv3 の条文に委ねている。条文は Step 0 では読んでいない。配布を決める前に確認する。
- 商用ライセンスでソースを公開せずに配布する場合、配布を続ける間はライセンスを保つ必要がある（公式の FAQ）。
- スプラッシュ画面や「Made with JUCE」の表示の義務は、読んだ 2 ページには書かれていなかった。
- JUCE の利用者情報の収集について EULA 10.1 に記載がある。内容はプライバシーポリシーに委ねられており、未確認。

このプロジェクトは配布しない方針で、商用ライセンスを取らずに AGPLv3 のもとで使う（2026-12-02 に決定。requirements.md 6.6）。公式の FAQ（https://juce.com/get-juce/ ）には、JUCE を含むクローズドソースのソフトウェアを組織の外へ “propagating” も “conveying” もしないなら AGPLv3 の条件の内でありうる、という趣旨の記述がある。配布する方針に変えるときは、決め直す。

## 4. JUCE の実装の調査

基準はタグ `9.0.6` の `modules/juce_dsp/frequency/juce_Convolution.h`（316 行）と `.cpp`（1,303 行）である。2026-12-02 に取得して読んだ。最初に読んだのは同日の master だったが、タグ `9.0.6` の 2 ファイルと比べて内容が同じことを確認した。設計書の記述はタグ `9.0.6` を指す。

結果は dsp-design.md 3 節。要点:

- 既定はゼロレイテンシーの均一分割。`Latency` と `NonUniform` の構成を選べる。
- `loadImpulseResponse` は待ちなしだが、`process` と同期して呼ぶ必要がある。
- エンジンはバックグラウンドスレッドで作られ、できしだい 50 ms の直線クロスフェードで入れ替わる（`CrossoverMixer`、`smoother.reset(spec.sampleRate, 0.05)`）。
- `prepare` は、保留中の読み込みを呼び出し元のスレッドで処理し終えてから戻る（`BackgroundMessageQueue::popAll`。`popMutex` で守られている）。
- キューへの追加（`BackgroundMessageQueue::push`）は、コメントに “only safe to call from a single thread at a time” とある。
- `Normalise::no` のときは、サンプルレートの比だけを掛ける。

ソースを読んだ結果であり、動かして確かめたものではない。JUCE の版を上げるときは、この 2 ファイルの差分を読み直す。
