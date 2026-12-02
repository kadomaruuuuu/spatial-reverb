# 参考資料と出典

状態: Step 4 時点（R5 と 2 節の材質データを Step 2 で、R1 を Step 3 で、R3 と R4 の実装を Step 4 で確かめた）。「確認の状況」の列に、原文を読んで確かめたものと、まだ確かめていないものを分けて書く。

## 1. 音響モデル

| 番号 | 資料 | 使っている箇所 | 確認の状況 |
|---|---|---|---|
| R1 | J. B. Allen, D. A. Berkley, "Image method for efficiently simulating small-room acoustics," J. Acoust. Soc. Am. 65(4), 943–950, 1979 | 直方体の鏡像音源の列挙（acoustic-model.md 4.2 節） | Step 3 で照合した。著者のサイトの PDF（https://jontalle.web.engr.illinois.edu/Public/Allen-pdf/AllenBerkley79.pdf 、2026-12-02 取得。本文は画像で、ページを画像として読んだ）で、式 (7)〜(11)、II 節、付録 B の FORTRAN を読んだ。結果は 1.1 節 |
| R2 | M. Vorländer, "Auralization: Fundamentals of Acoustics, Modelling, Simulation, Algorithms and Acoustic Virtual Reality," Springer, 2008（第 2 版 2020） | レイトレーシング、受音球、ヒストグラムから IR への変換、材質データの表（付録） | 未確認（手元に原文なし。Step 2〜4 で入手できなかった）。Step 4 の完了条件の照合をしないまま Step 5 に進むかは、所有者の判断を待っている（development-plan.md 3.4 節）。入手できれば、Step 5 の IR への変換の部分も照合する |
| R3 | D. Schröder, "Physically Based Real-Time Auralization of Interactive Virtual Environments," 学位論文, RWTH Aachen, 2011（Aachener Beiträge zur Technischen Akustik 11）。https://publications.rwth-aachen.de/record/50580 | ハイブリッド方式（ISM＋レイトレーシング）、拡散レイン、ポアソン分布のパルス列による後期残響の合成 | Step 4 で照合した。所有者が入手した公開版の PDF（Logos Verlag、ISBN 978-3-8325-3031-0、231 ページ。https://www.logos-verlag.de/cgi-bin/buch/isbn/3031 ）で、2.3 節、5.3 節、5.4 節、9.2 節、10.1 節、11.3 節を読んだ。結果は 1.2 節。書誌の記録は https://publications.rwth-aachen.de/record/50580 |
| R4 | R. Scheibler, E. Bezzam, I. Dokmanić, "Pyroomacoustics: A Python package for audio room simulations and array processing algorithms," ICASSP 2018（arXiv:1710.04196）と、同ソフトウェアのドキュメント https://pyroomacoustics.readthedocs.io/ | ISM＋レイトレーシングのハイブリッドの実装例。数値の照合用の参照実装の候補 | ハイブリッド方式を持つこと、レイ数・散乱係数・エネルギー閾値・受音球半径が設定項目であることをドキュメントで確認。Step 4 で、GitHub の LCAV/pyroomacoustics のコミット `28e505d` の `pyroomacoustics/libroom_src/room.cpp` と `constants.hpp` を読んだ（読んだだけで、コンパイルも実行もしていない）。結果は 1.3 節 |
| R5 | ISO 9613-1:1993, "Acoustics — Attenuation of sound during propagation outdoors — Part 1: Calculation of the absorption of sound by the atmosphere" | 空気吸収の式（acoustic-model.md 2.2 節） | Step 2 で照合した。iTeh が公開している仏語版の見本（https://cdn.standards.iteh.ai/samples/17426/b58ecdaddfba40deb2e07b35737ecd6f/ISO-9613-1-1993.pdf 、2026-12-02 取得）で、式 (3)〜(5)、6.4 節の注 5（表 1 は厳密な中心周波数で計算）、7.1 節の精度、表 1 の −20〜15 ℃ を読んだ。相対湿度からモル濃度への換算（附属書 B）は見本に含まれず読んでいない。換算式を含めた計算値は表 1 と 3 桁で一致した（acoustic-model.md 2.2 節）。見本は規格の一部で、全文は読んでいない |
| R6 | H. Kuttruff, "Room Acoustics," CRC Press（第 5 版 2009、第 6 版 2016） | 反射密度 `4πc³t²/V`、Sabine 式と Eyring 式、拡散音場の 2 点間の相関（sinc 関数。元は R. K. Cook ほか, J. Acoust. Soc. Am. 27, 1072, 1955） | 式は広く知られた形を記載。原文との照合は Step 5 までに行う。反射密度の式は R3 の式 (5.44)（70 ページ）にも同じ形がある（R6 そのものは読んでいない） |
| R7 | ISO 17497-1:2004, "Acoustics — Sound-scattering properties of surfaces — Part 1: Measurement of the random-incidence scattering coefficient in a reverberation room" | 散乱係数の定義 | 規格名のみ参照 |
| R8 | M. R. Schroeder, "New method of measuring reverberation time," J. Acoust. Soc. Am. 37, 409–412, 1965。および ISO 3382-1:2009, "Acoustics — Measurement of room acoustic parameters — Part 1: Performance spaces" | EDC の逆積分、RT60（T20、T30）、EDT、C80 の定義（acoustic-model.md 6 節） | 定義は広く知られた形を記載。規格との照合は Step 5 で行う |
| R9 | L. Savioja, U. P. Svensson, "Overview of geometrical room acoustic modeling techniques," J. Acoust. Soc. Am. 138(2), 708–730, 2015 | 幾何音響の手法の全体像と限界 | 未確認（概説として参照予定） |
| R10 | W. G. Gardner, "Efficient convolution without input-output delay," J. Audio Eng. Soc. 43(3), 127–136, 1995 | 不均一分割の畳み込み（自前エンジンを作る場合） | 未確認 |

「記憶に基づく記載」とした式と数値は、該当する Step で原文と照合し、違いがあれば設計書を直す。経路の分け方と寄与の式は、R3 と照合した（1.2 節）。R2 は手元になく、まだ照合していない。照合が済んだら、この表の状況を更新する。

R3 が引用していて、本設計が孫引きしている資料: [Hei94] R. Heinz, "Entwicklung und Beurteilung von computergestützten Methoden zur binauralen Raumsimulation," 学位論文, RWTH Aachen, 1994（R3 の参考文献の表記）。パルス列の密度の上限 10,000 個/s の根拠として R3 が挙げている（acoustic-model.md 5.4 節）。原文は読んでいない。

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

### 1.2 R3（Schröder の学位論文）との照合（Step 4）

読んだ PDF は、所有者が入手した公開版（2026-12-02）。ページは本に印刷された番号（PDF のページ番号から 22 を引いた値）。

| 原論文の箇所 | 内容 | 本設計との対応 |
|---|---|---|
| 2.3 節、式 (2.9)（16 ページ） | 反射したエネルギーの分け方。`Er,specular = (1−s)(1−α)Ei`、`Er,diffuse = s(1−α)Ei`、`Er = (1−α)Ei` | acoustic-model.md 4.1 節と同じ |
| 5.3.1 節（59、61 ページ） | 鏡面か拡散かを、0〜1 の乱数と散乱係数 s を比べて選ぶ。続けて「拡散なら粒子のエネルギーに s を、鏡面なら (1−s) を掛ける」と書く | 本設計は向きを確率で選ぶだけで、重みに s や (1−s) は掛けない（4.3 節）。下の注 1 |
| 5.3.1 節（61 ページ） | 時間の区切り Δt は「数 ms」。材質と空気吸収が周波数で変わるので、帯域ごとに別々に粒子を飛ばす（オクターブなら 10 回） | Δt の初期値 1 ms は、この範囲の下の端。本設計はレイ 1 本で 8 帯域を運ぶ。散乱係数が帯域によらないので、向きが帯域で共通になるため（known-limitations.md 2 節） |
| 5.3.2 節、式 (5.17)〜(5.20)（61〜64 ページ） | 拡散レイン。拡散反射のたびに、衝突点から受音器へ向けた二次放射を足す。受音器を見込む角 γ を使い `Es = EP·(1−α)·s·(1−cos(γ/2))·2·cosΘ·e^(−m·r)` | 受音器の半径を ρ、衝突点から受音器までの距離を R として、受音器が小さい極限（`1−cos(γ/2) ≈ ρ²/(2R²)`）で、下の式 (5.54) の較正と合わせると、本設計の寄与 1 `4·w·s·cosθ/R²`（acoustic-model.md 4.4 節）と一致する。原論文は見込む角を厳密に使うので、受音器の近くでも値が有限。本設計の点の値は、R が小さいと 1/R² で大きくなる（4.7 節の条件 5、known-limitations.md 2.3 節） |
| 5.4 節、式 (5.51)〜(5.54)（75 ページ） | ISM とレイトレーシングの音量を合わせる較正。自由空間の直接音で両者が等しくなるよう、粒子 1 個のエネルギーを `Ep = 2·Esource / (N·r²·(1−cos(γ/2)))` にする。受音器は、粒子が当たったかどうかで数える | 本設計の受音球は、球の中の経路長で数え、球の体積で割る（4.4 節の寄与 2）。そのままでは球の中の平均になり、点音源の鏡像からの値は中心の値の g(r/d) 倍になる。本設計は g で割って中心の値に合わせる（Step 4 のレビューで直した）。原論文は当たる確率で割る形で、数え方が違う |
| 5.4 節（75、76 ページ）と注 14 | レイトレーシングは、ISM が鏡面反射だけの経路を受け持つあいだは拡散の履歴がある経路だけを数え、ISM の次数より上では反射の種類のすべての並びを数える。注 14 は「ISM が扱わない、鏡面反射だけの経路も含む」 | acoustic-model.md 4.4 節の数え方の規則と同じ |
| 9.2 節、Listing 9.3（124 ページ） | 拡散反射（`SCATTERED()`）のあとは、次の区間での受音器の検出を禁じる。拡散レインで数えた分だから | 4.4 節の「直前の反射が拡散方向だった区間は足さない」と同じ |
| 9.2 節、Listing 9.4（124 ページ） | 回折のない経路の判定が `return (reflectionOrder > MaxISOrder);` だけで、拡散の履歴を見ない | 上の 5.4 節の本文と違う。下の注 2 |
| 9.2 節、図 9.7（125 ページ） | 拡散レインを出すのは、拡散の向きを選んだ反射だけ | 本設計は毎回の反射で、s を掛けて足す（1.3 節の pyroomacoustics も同じ）。下の注 1 |
| 9.2 節（126 ページ） | 粒子を終える条件は、エネルギーの閾値、伝搬時間（ヒストグラムの長さ）、反射回数。反射回数の上限は計算の行き詰まりを止めるためのもので、残響の後半を損なわないよう「数千の桁」にすべきとする | acoustic-model.md 4.6 節で決めた上限（1,024〜2,048）と同じ考え方 |
| 11.3 節（153 ページ） | 計算時間の計測では、エネルギーが出発時より 60 dB 下がった粒子を終える（残響時間の定義から） | 本設計の初期値は 70 dB（10⁻⁷）。4.6 節の計測では、閾値による損失は 0.00 % だった |
| 5.3.4 節、式 (5.43)〜(5.45)（70 ページ） | 後期残響のパルス列。発生率 `µ = 4πc³t²/V`。最初のパルスの時刻 `t0 = ∛(2V·ln2/(4πc³)) ≈ 0.0014·∛V`。符号は、パルスがサンプルの前半にあれば正、後半なら負（任意）で、1 サンプルに 1 個まで。µ は最大 10,000 個/s にしてよく、それで「がらがらという音（rattling）のような聴感上の不具合は出ない」とし、[Hei94] を引く | 発生率の式と上限の値は acoustic-model.md 5.4 節と同じ。上限の根拠の書き方を、この記述に合わせて直した。t0、符号の決め方、1 サンプルに 1 個の制限は、本設計にない（Step 5 で扱いを決める） |
| 5.3.4 節、式 (5.46)、(5.47)（72 ページ） | 帯域フィルタは、線形の周波数軸の上で上げ余弦（raised cosine）の形。サンプルの重みは `si = vi·sqrt(En(k)/Σvi²)·sqrt(BW/(fs/2))`。vi は帯域フィルタを通したパルス列で、分母はその二乗和 | 本設計のフィルタは対数周波数軸の余弦の重なりで、分母は帯域分割前の二乗和（5.4 節）。5.4 節に書いた「帯域別の二乗和を分母にするなら、分子に β_b を掛ける」形で、β_b を BW/(fs/2) とした場合にあたり、期待値では同じ |
| 5.3.4 節（74 ページ） | 両耳の IR は、方向ごとのヒストグラムと頭部伝達関数（HRIR）から作る。雑音を 50 % 重ねたハン窓で切り、スペクトルの包絡を掛ける | 本設計は左右の重みと相関で作り（5.3、5.4 節）、頭部伝達関数は使わない（known-limitations.md 2 節） |
| 10.1 節（130、131 ページ） | 1344 m³ の直方体、ISM 4 次、帯域あたり 25,000 粒子、受音器の半径 0.25 m で、散乱係数を変えた。散乱 1 では、500 Hz と 1 kHz の T30 が Eyring 式の値と一致した | 本設計のテストも、散乱 1 の部屋の T30 を Eyring 式と比べる（test-strategy.md 3.3 節） |

注 1（エネルギーの分け方）: 5.3.1 節を文字どおりに読み、確率 s で拡散を選んだうえで重みにも s（鏡面なら 1−s）を掛けると、反射 1 回のエネルギーの期待値は `(1−α)(s² + (1−s)²)` になる（s = 0.5 で半分）。式 (2.9) の `Er = (1−α)Ei` と合わない。同じように、図 9.7 のとおり拡散を選んだ反射だけで拡散レインを出し、そこに式 (5.17) の s も掛けると、拡散レインの期待値は s² に比例する。本設計は、エネルギーの分け方を向きの選び方で表し、重みには (1−α) だけを掛ける。拡散レインは毎回の反射で s を掛けて足す。こうすると、どちらの期待値も式 (2.9) に合う。原論文の実装（RAVEN）がどちらの意味だったのかは、原文からは決められない。

注 2（Listing 9.4 の数え方）: Listing 9.4 をそのまま使うと、反射回数が N_ism 以下で拡散の履歴がある経路のうち、「拡散 → 鏡面 → 受音器」のように最後の反射が鏡面のものが、どちらの方法でも数えられない（拡散レインは最後の反射の分しか数えず、ISM は拡散の履歴がある経路を数えない）。本設計のコードの判定だけをこの形に変えた版（製品には入れない。作業用に一時的に差し替えた）で、4.7 節の条件 2 のテスト（`tests/core/RayTracingEngineTests.cpp`）を実行すると、174 個の比較が失敗した。失敗したのは散乱 0.2 と 0.5 の、N_ism 3〜6、最初の 60 ms の区間。同じ部屋で 16,384 本のレイを使うと、散乱 0.5、N_ism 3 の最初の 20 ms は、区間のエネルギーの −17.3 %（t = −27.5）だった。本設計の規則では同じ条件で +0.39 %（t = 0.75）。Listing 9.4 は本文（5.4 節と注 14）と食い違っており、本設計は本文に合わせた。Listing 9.4 が擬似コードの省略なのか、実装がそうなっているのかは確かめていない。

### 1.3 R4（pyroomacoustics）の実装との照合（Step 4）

読んだのは GitHub の LCAV/pyroomacoustics のコミット `28e505d` の `pyroomacoustics/libroom_src/room.cpp`、`wall.hpp`、`microphone.hpp`、`constants.hpp`（2026-12-02）。読んだだけで、コンパイルも実行もしていない。

| 箇所 | 内容 | 本設計との対応 |
|---|---|---|
| `Room<D>::simul_ray` | 反射のたびに重みに `(1−α)`（`energy_reflection`）を掛け、散乱する面なら `scat_ray` で衝突点から各マイクへ拡散の寄与を足す。レイはそのままの重みで進む。次の向きは、鏡面の向きとランバート分布の向きを `average_scatter` の割合で足して長さ 1 に直したもの | 拡散の寄与を毎回の反射で足すのは本設計と同じ。本設計は向きを確率 s で選ぶ（acoustic-model.md 4.3 節）。足し合わせた向きは、鏡面と拡散のどちらの向きでもない |
| `Room<D>::scat_ray` | 拡散の寄与 = `s · transmitted · p_hit(h) · 2·abs(cosθ) / (r² · p_hit(r))`。`p_hit(x) = 1 − sqrt(1 − ρ²/x²)`（ρ はマイクの半径）、h は衝突点からマイクまでの距離、r は音源からの経路長の合計。コメントに R3 の 5.4 節、式 (5.54) を引く | `constants.hpp` の `ENERGY_0 = 2`（「ISM の尺度に合わせるのに必要」とコメント）をレイの本数で割った初期の重みで、ρ が小さい極限をとると `4·w·s·cosθ/h²` になり、本設計の寄与 1 と一致する |
| `Room<D>::simul_ray` の受音判定 | 区間がマイクの球を通れば `transmitted / (r² · p_hit(r))` を足す（当たったかどうかで数える）。判定するのは `!(is_hybrid_sim && specular_counter < ism_order)` のとき。`specular_counter` は拡散の向きを含めて反射のたびに 1 増える。拡散反射のあとの区間を除く条件はない | 本設計は球の中の経路長で数えて中心の値に補正し、直前が拡散の区間を除き、鏡面だけの経路は反射回数が N_ism 以下なら除く（4.4 節）。pyroomacoustics の Python の側が `ism_order` に何を渡すかは読んでいないので、二重計上になるかどうかは判断していない |
| `Room<D>::image_sources_dfs` と `Room<D>::image_source_shoebox` | ハイブリッドで散乱する面があるとき、鏡像の振幅に反射ごとの `sqrt(1−s)` を掛ける | 本設計の 4.2 節の `sqrt((1−α_b)·(1−s))` と同じ |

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
