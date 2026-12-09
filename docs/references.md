# 参考資料と出典

状態: Step 5b 時点（R5 と 2 節の材質データを Step 2 で、R1 を Step 3 で、R2、R3、R4 の実装を Step 4 で確かめた。Step 5 では R3 の後期残響の手順との違いを決め、R20 を足した。Step 5b で HRTF のデータ R21 と、それを取り出す h5dump を足した。R6 と R8 は照合していない。LF-Step 0 で、低域の波動音響シミュレーションの設計のために R22〜R37 を足した（5 節）。LF-Step 1 で、剛壁の FDTD に R22、R23、R25〜R27、R29、R30 の式を使った（5.1 節）。LF-Step 2 で吸音の壁に R25、R36 の式を使い（5.2 節）、LF-Step 3 で低域 IR の生成にこの設計で導いた式と広く知られた方法を使った（5.3 節）。LF-Step 2b で、壁の当てはめの解を選ぶ制約のために R38 を足した（5.2b 節）。依存は足していない）。「確認の状況」の列に、原文を読んで確かめたものと、まだ確かめていないものを分けて書く。

## 1. 音響モデル

| 番号 | 資料 | 使っている箇所 | 確認の状況 |
|---|---|---|---|
| R1 | J. B. Allen, D. A. Berkley, "Image method for efficiently simulating small-room acoustics," J. Acoust. Soc. Am. 65(4), 943–950, 1979 | 直方体の鏡像音源の列挙（acoustic-model.md 4.2 節） | Step 3 で照合した。著者のサイトの PDF（https://jontalle.web.engr.illinois.edu/Public/Allen-pdf/AllenBerkley79.pdf 、2026-12-02 取得。本文は画像で、ページを画像として読んだ）で、式 (7)〜(11)、II 節、付録 B の FORTRAN を読んだ。結果は 1.1 節 |
| R2 | M. Vorländer, "Auralization: Fundamentals of Acoustics, Modelling, Simulation, Algorithms and Acoustic Virtual Reality," Springer, 2008（第 2 版 2020） | レイトレーシング、受音球、ヒストグラムから IR への変換、材質データの表（付録） | Step 4 で照合した。所有者が Google Play ブックスで借りた第 1 版（2008）を、2026-12-02 にブラウザで開き、ページを画像として読んだ。読んだのは 179〜200 ページ（11.1.2 節〜11.3 節の始め）、207〜214 ページ（11.3 節の終わり、11.4 節、11.5 節の始め）、217〜226 ページ（11.6、11.7 節）、275〜278 ページ（15.2.3、15.3 節）、303〜314 ページ（付録の吸音率、空気の減衰係数、散乱係数の表）。結果は 1.4 節と 2.5 節。第 2 版は読んでいない |
| R3 | D. Schröder, "Physically Based Real-Time Auralization of Interactive Virtual Environments," 学位論文, RWTH Aachen, 2011（Aachener Beiträge zur Technischen Akustik 11）。https://publications.rwth-aachen.de/record/50580 | ハイブリッド方式（ISM＋レイトレーシング）、拡散レイン、ポアソン分布のパルス列による後期残響の合成 | Step 4 で照合した。所有者が入手した公開版の PDF（Logos Verlag、ISBN 978-3-8325-3031-0、231 ページ。https://www.logos-verlag.de/cgi-bin/buch/isbn/3031 ）で、2.3 節、5.3 節、5.4 節、9.2 節、10.1 節、11.3 節を読んだ。結果は 1.2 節。書誌の記録は https://publications.rwth-aachen.de/record/50580 |
| R4 | R. Scheibler, E. Bezzam, I. Dokmanić, "Pyroomacoustics: A Python package for audio room simulations and array processing algorithms," ICASSP 2018（arXiv:1710.04196）と、同ソフトウェアのドキュメント https://pyroomacoustics.readthedocs.io/ | ISM＋レイトレーシングのハイブリッドの実装例。数値の照合用の参照実装の候補 | ハイブリッド方式を持つこと、レイ数・散乱係数・エネルギー閾値・受音球半径が設定項目であることをドキュメントで確認。Step 4 で、GitHub の LCAV/pyroomacoustics のコミット `28e505d` の `pyroomacoustics/libroom_src/room.cpp` と `constants.hpp` を読んだ（読んだだけで、コンパイルも実行もしていない）。結果は 1.3 節。Step 10 で、PyPI の 0.10.1 を実行し、同じ部屋の結果を比べた（validation.md） |
| R5 | ISO 9613-1:1993, "Acoustics — Attenuation of sound during propagation outdoors — Part 1: Calculation of the absorption of sound by the atmosphere" | 空気吸収の式（acoustic-model.md 2.2 節） | Step 2 で照合した。iTeh が公開している仏語版の見本（https://cdn.standards.iteh.ai/samples/17426/b58ecdaddfba40deb2e07b35737ecd6f/ISO-9613-1-1993.pdf 、2026-12-02 取得）で、式 (3)〜(5)、6.4 節の注 5（表 1 は厳密な中心周波数で計算）、7.1 節の精度、表 1 の −20〜15 ℃ を読んだ。相対湿度からモル濃度への換算（附属書 B）は見本に含まれず読んでいない。換算式を含めた計算値は表 1 と 3 桁で一致した（acoustic-model.md 2.2 節）。見本は規格の一部で、全文は読んでいない |
| R6 | H. Kuttruff, "Room Acoustics," CRC Press（第 5 版 2009、第 6 版 2016） | 反射密度 `4πc³t²/V`、Sabine 式と Eyring 式、拡散音場の 2 点間の相関（sinc 関数。元は R. K. Cook ほか, J. Acoust. Soc. Am. 27, 1072, 1955） | 式は広く知られた形を記載。Step 5 までに原文と照合する予定だったが、入手しておらず、照合していない（known-limitations.md 5 節）。反射密度の式は R3 の式 (5.44)（70 ページ）にも同じ形がある（R6 そのものは読んでいない） |
| R7 | ISO 17497-1:2004, "Acoustics — Sound-scattering properties of surfaces — Part 1: Measurement of the random-incidence scattering coefficient in a reverberation room" | 散乱係数の定義 | 規格名のみ参照 |
| R8 | M. R. Schroeder, "New method of measuring reverberation time," J. Acoust. Soc. Am. 37, 409–412, 1965。および ISO 3382-1:2009, "Acoustics — Measurement of room acoustic parameters — Part 1: Performance spaces" | EDC の逆積分、RT60（T20、T30）、EDT、C80 の定義（acoustic-model.md 6 節。Step 5 で実装） | 定義は広く知られた形を記載。Step 5 で照合する予定だったが、規格の原文も論文も入手しておらず、照合していない（known-limitations.md 5 節） |
| R9 | L. Savioja, U. P. Svensson, "Overview of geometrical room acoustic modeling techniques," J. Acoust. Soc. Am. 138(2), 708–730, 2015 | 幾何音響の手法の全体像と限界 | 未確認（概説として参照予定） |
| R10 | W. G. Gardner, "Efficient convolution without input-output delay," J. Audio Eng. Soc. 43(3), 127–136, 1995 | 不均一分割の畳み込み（自前エンジンを作る場合） | 未確認 |
| R18 | EN 12354-6:2003, "Building acoustics — Estimation of acoustic performance of buildings from the performance of elements — Part 6: Sound absorption in enclosed spaces" | 照合だけ。R2 の付録の空気の減衰係数の表の出典を確かめるのに使った（1.4 節の注 6） | 2026-12-02 に、SIS が公開しているスウェーデン版 SS-EN 12354-6:2004 の見本（https://www.sis.se/api/document/preview/35096/ 、英語の原文を含む）で、4.3 節の空気吸収の等価吸音面積の式 (2) とその説明、表 1 とその注を読んだ。見本は規格の一部で、全文は読んでいない |
| R19 | J. H. Rindel, "Air Attenuation in Octave Bands and How to Normalize Room Acoustic Measurements to a Standard Atmosphere," Applied Sciences 14(22), 10139, 2024（doi:10.3390/app142210139、CC BY） | オクターブ帯域の空気吸収の総和法（帯域の中の純音の倍率の平均。Step 4 で実装。acoustic-model.md 2.2 節）と、中心周波数の値で代表させる近似の誤差（known-limitations.md 2.1 節） | 2026-12-02 に出版社のページ（https://www.mdpi.com/2076-3417/14/22/10139 ）で全文を読んだ。図と表の中身、式の多くは画像で、本文の説明から読んだ。論文が引く ISO 9613-1 の 8 節（オクターブ帯域で中心周波数の値を使える範囲）は、R5 の見本に含まれず、原文を読んでいない |
| R20 | A. Lundeby, T. E. Vigran, H. Bietz, M. Vorländer, "Uncertainties of measurements in room acoustics," Acustica 81(4), 344–355, 1995 | インパルス応答の雑音の床と、逆積分を打ち切る時刻を求める手順（acoustic-model.md 6 節の減衰の範囲。本設計は簡単にした形） | 原文は読んでいない。書誌情報も、手順の概要（ブロックのパワー、雑音の床、後半の直線と床の交点、打ち切り後の補正）も、記憶と二次的な説明に基づく。本設計の手順は acoustic-model.md 6 節に書いた形で、原論文の手順（反復など）のとおりではない |
| R21 | RIEC HRTF データベース（東北大学 電気通信研究所 先端音情報システム研究室）の被験者 080（KEMAR のダミーヘッド）。https://www.riec.tohoku.ac.jp/pub/hrtf/index.html 。論文: K. Watanabe, Y. Iwaya, Y. Suzuki, S. Takane, S. Sato, "Dataset of head-related transfer functions measured with a circular loudspeaker array," Acoust. Sci. & Tech. 35(3), 159–165, 2014 | ヘッドホン用の HRTF（acoustic-model.md 5.3.2）と、後期残響の左右のコヒーレンス（5.4 節）。データの取得と利用条件は 3 節 | データの形（865 方向、2 耳、512 タップ、48 kHz、距離 1.5 m、方向の並び）は、SOFA ファイルの中身を h5dump で読んで確かめた（2026-12-03）。論文は読んでいない（書誌情報はデータベースのページの引用の指定による）。測定の方法と、データの単位（音圧か、自由音場での基準か）は確かめていない。本設計は拡散音場で等化するので、測定系の全体の利得は結果に影響しない |

「記憶に基づく記載」とした式と数値は、該当する Step で原文と照合し、違いがあれば設計書を直す。経路の分け方と寄与の式は R3 と（1.2 節）、レイトレーシングの手順、受音球、ヒストグラムは R2 と（1.4 節）照合した。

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

### 1.4 R2（Vorländer の本）との照合（Step 4）

読んだのは第 1 版（2008）。ページは本に印刷された番号。

| 原文の箇所 | 内容 | 本設計との対応 |
|---|---|---|
| 11.1.2、11.1.3 節（180、181 ページ） | レイトレーシングには、残響室法で測ったランダム入射の吸音率と散乱係数を使う。拡散に近い音場の後半ではよく合うが、低次の反射で入射角による違いは表せない | 本設計も同じ種類の値を、反射ごとの割合として使う（known-limitations.md 2.1 節の「吸音係数の種類」） |
| 11.2 節、式 (11.1)（182 ページ） | 一様に放射する向き。方位角を一様に取り、極角は z ∈ (0,1) から、北半球を `arccos z`、南半球を `arccos z + π/2` とする | 本設計は `z = 1 − 2·u1` を cos θ に使う（acoustic-model.md 4.3 節）。南半球の式は下の注 1 |
| 11.2 節（183、184 ページ）、11.2.5 節（193、196 ページ）、11.2.6 節（197、198 ページ） | 吸収の扱いには、重みに (1−α) を掛ける方法と、乱数で粒子を消す方法がある。数が多い極限では同じ結果になるが、計算時間と精度が違う。積分したエネルギーの誤差は、掛ける方法では消す方法の 0.7 倍（式 (11.21) と (11.28)）。IR を求めるなら掛ける方法がよいとする。掛ける方法では、最大の時間か最小のエネルギーで粒子を終える | 本設計は掛ける方法で、エネルギーの閾値、L_max、反射回数の上限で終える（acoustic-model.md 4.3、4.6 節） |
| 11.2 節、式 (11.2)〜(11.4)（185 ページ） | 散乱するかを乱数と散乱係数で決める。散乱するなら、新しい向きをランバート分布 `cosθ/π` から `θ = arccos sqrt(z1)`、`φ = 2π·z2` で選ぶ | 本設計の `sin θ = sqrt(u1)`（acoustic-model.md 4.3 節）は `cos θ = sqrt(1 − u1)` で、1 − u1 も一様なので同じ分布。散乱を選ぶ条件の書き方は下の注 2 |
| 11.2.2 節、式 (11.5)（185、186 ページ） | 受音器は球で、断面積 `πr_d²` は入射の向きによらない。レイの直線と球の中心の距離が r_d より小さければ当たったとし、当たるたびに粒子のエネルギーを足す | 本設計の受音球は、球の中の経路長を体積で割る（acoustic-model.md 4.4 節）。一様な場では球の弦の長さの平均が `4r/3` なので、`経路長 / 体積` と `当たった回数 / 断面積` の期待値は同じになる。点音源の鏡像からの値を中心の値に合わせる補正（1/g）は R2 にない |
| 11.2.3 節（186 ページ） | 当たるたびに、エネルギー、到達時刻、到達方向をヒストグラムに記録する。時間の分解能は ms の桁がよい。音声の標本化周波数の分解能は、要るレイの数から無理とする | 本設計は 1 ms のビン（acoustic-model.md 4.5 節）。到達方向は左右の重みとしてだけ記録する（5.3 節） |
| 11.2.5 節、式 (11.7)〜(11.18)（190〜192 ページ） | 当たる回数はポアソン分布に従う。掛ける方法の相対誤差は `sqrt(V / (N·π·r_d²·c·Δt))`（式 (11.18)）で、時間によらず、分散は r_d² とレイ数に反比例する | 本設計で測った受音球のばらつき（acoustic-model.md 4.4 節の表）も、分散が r_eff² とレイ数に反比例した。値を比べた結果は下の注 5。式 (11.15) は下の注 3 |
| 11.2.5 節、式 (11.25)（195 ページ） | 消す方法で当たる回数の期待値 | 本設計は使わない。指数の係数は下の注 4 |
| 11.4 節、図 11.27（210〜212 ページ） | 決定論的なレイトレーシング（ハイブリッドの鏡像法）。鏡面反射だけのレイが受音器に当たったら、対応する鏡像が聞こえるとみなし、エネルギーは鏡像の式（`1/r²`）で決める。同じ反射の並びのレイが何本も当たるので、面の番号の並びを確かめて、鏡像を 1 回だけ数える | 本設計は、鏡面反射だけで反射回数が N_ism 以下の経路を ISM で 1 回だけ数え、レイでは数えない（acoustic-model.md 4.4 節の数え方の規則）。N_ism を超える鏡面反射だけの経路はレイで数え、1/g の補正で期待値を鏡像の点の値（`1/r²`）に合わせる。鏡面反射の経路の値を鏡像で決めるという点で、R2 と同じ考え方 |
| 11.6.1 節、図 11.38（217〜221 ページ） | 市販のソフトウェアの例。CATT は、直接音、1 次の鏡面と拡散、2 次の鏡面だけの経路を決定論的に計算し、それより高次を帯域ごとのレイ（またはコーン）で計算する。鏡面か拡散かは散乱係数を使って乱数で選ぶ。EASE の CAESAR は鏡像法とレイトレーシングを並べて動かし、拡散の分を「拡散レイン」（Heinz 1993、Schröder ほか 2007）で受音器に届ける。CAESAR は、切り替える次数を決めなくてよいとする | 本設計は経路の種類で ISM とレイに分け、切り替える次数 N_ism を決める（acoustic-model.md 4 節の冒頭）。この点は CATT に近い。拡散の分は衝突点から聴取点へ直接足す（4.4 節の寄与 1）。この点は拡散レインと同じ考え方。1 次の拡散反射は、CATT と違いレイで数える |
| 11.7 節、式 (11.50)、(11.51)（222〜226 ページ） | 両耳の IR は、反射ごとのスペクトル（距離、音源の指向性、空気吸収、頭部伝達関数、面の反射係数の積）を足して作る。帯域のデータは補間して使い、粗い補間は時間軸で鳴きを生む。位相は最小位相か直線位相を付ければよく、選び方が効くのは焦点のような少ない場合だけとする（Mommertz 1996）。後期は、確率的な方法で求めた包絡に細かい構造を足す。時間の区間ごとに、反射の振幅の二乗と密度の積が包絡のエネルギーに等しければよい（式 (11.51)） | 初期反射は、帯域の振幅を最小位相の FIR にし、分数遅延の FIR と畳み込む（acoustic-model.md 5.2 節）。後期残響は、方法 B のパルス列のゲインを区間のエネルギーに合わせる（5.4 節の手順 4。Step 5 で実装する）。どちらも R2 と同じ考え方。頭部伝達関数は使わない（known-limitations.md 2 節） |
| 15.2.3、15.3 節、図 15.5（275〜278 ページ） | レイトレーシングなどは後期の包絡を求めるのに向き、畳み込みに要るサンプル単位の細かい構造は後処理で作る。拡散音場の反射密度は t² で増える。図 15.5 の例では、細かい構造をポアソン過程のパルスで作り、受音球を向きのグループに分けて、グループと帯域ごとに減衰のヒストグラムを持つ（Schröder ほか 2007） | 本設計の方法 B（acoustic-model.md 5.4 節）と同じ考え方。向きは左右の重みだけで、向きのグループは持たない |
| 付録（303〜314 ページ） | ランダム入射の吸音率、空気の減衰係数、散乱係数の表 | 2.5 節と下の注 6 |

注 1（式 (11.1) の南半球）: z を (0,1) の一様乱数とすると、`arccos z + π/2` の cos は `−sqrt(1 − z²)` で、南半球の上で一様にならない。一様にするには `π − arccos z`（cos が −z）とする。本設計はこの式を使わない。

注 2（散乱を選ぶ条件）: 185 ページは、乱数が散乱係数を超えたときに散乱するとしている。文字どおりに読むと散乱する確率は 1 − s で、散乱係数の定義（反射したエネルギーのうち散乱する割合。R3 の式 (2.9)、acoustic-model.md 4.1 節）と逆になる。本設計は確率 s で拡散を選ぶ。

注 3（式 (11.15)）: 191 ページの式 (11.15) は、平方根の中の分子に N がある。式 (11.9) と (11.12) から求めると N は分母に来て、`sqrt(V / (N·π·r_d²·c·Δt))` になる。続く式 (11.18) も N を分母に持つ。誤植と見られる。

注 4（式 (11.25)）: 指数の係数が 13.9 で、式 (11.13)、(11.14)、(11.27) の 13.8（6·ln 10 ≈ 13.82）と違う。

注 5（受音球のばらつきの値）: acoustic-model.md 4.4 節の表の条件（V = 105 m³、c = 343.2 m/s、Δt = 1 ms、N = 4,096）を式 (11.18) に入れると、相対誤差は r = 0.3 m で 0.51、0.1 m で 1.54 になる。測った受音球だけの値は 0.67 と 2.13 で、式より大きい。本設計の受音球は、直前の反射が鏡面の区間だけを数える（散乱係数 0.3 なので、当たる回数はおよそ 0.7 倍）。また、弦の長さで重みを付ける（一様な場で、弦の長さの二乗の平均は平均の二乗の 9/8 倍）。この 2 つを入れると、式の値は 0.3 m で 0.65、0.1 m で 1.95 になる。残りの差（レイの重みのばらつきなど）は調べていない。

注 6（空気の減衰係数の表）: 付録の表（310 ページ）は、10 ℃ と 20 ℃ の、相対湿度の 3 つの範囲（30〜50、50〜70、70〜90 %）ごとに、単位 10⁻³ m⁻¹ の値を載せる。これをエネルギーの減衰 `exp(−m·d)` の m とみて、本設計の ISO 9613-1 の値（acoustic-model.md 2.2 節。`m = α_air / (10·log10 e)`）と比べた。2〜8 kHz では、どの行も、同じ気温と湿度の範囲での本設計の最小値より小さかった（最小値に対する比 0.74〜0.89）。例えば 20 ℃、50〜70 % の 8 kHz は、表が 13.5、本設計が 17.6〜23.9。125〜500 Hz では、表の値と本設計の範囲の差は 0.06 以下（表の値は小数第 1 位まで）。1 kHz では、表の値は範囲の中か、最小値の 0.85 倍までだった。本設計の 10 ℃ の値は ISO 9613-1 の表 1 と 3 桁で一致している（acoustic-model.md 2.2 節）。付録の表には出典が書かれていない。本文の空気吸収の説明（3.6 節、49〜50 ページ）は、m をエネルギーの減衰係数（強さが `exp(−m·x)` で減る）と定義し、吸収の仕組みを Bass ほか（1995）に拠って説明するが、付録の表には触れない。m の読み方は本設計と同じである。

注 6 の続き（食い違いの原因。所有者の依頼で調べた）: 付録の表は、EN 12354-6:2003 [R18] の表 1 と、42 個の値がすべて同じだった（気温と湿度の 6 行、単位 10⁻³ Np/m）。R18 の表 1 の注は、作り方を次のように書いている。ISO 9613-1 の 1/3 オクターブの表の値（dB/km）を 4.343 で割る。1 kHz より下は帯域の中心の 1/3 オクターブ、1 kHz より上は帯域のいちばん下の 1/3 オクターブ（4 kHz の帯域なら 3,150 Hz）の値を使う。湿度の範囲の中で平均する。本設計の式で、この作り方（湿度は ISO の表の 10 % ごとの列の平均）をたどると、125〜500 Hz と 2〜8 kHz の 36 個のうち 32 個が小数第 1 位まで一致した。残る 4 個の差は、125〜500 Hz の 2 個が 0.06 以下、10 ℃ の 8 kHz の 2 個が 1 % 以下だった。1 kHz の 6 個は、800 Hz と 1 kHz のどちらの値でも一致しなかったが、6 個とも 2 つの値の間にあった（R18 の注は 1 kHz の帯域をどちらで扱うかを書いていない）。したがって、2〜8 kHz の食い違いは、R18 が帯域の中心より 1/3 オクターブ低い周波数の値を使ったためである。ISO 9613-1 の値そのものの違いではない。

この 2 つの近似（帯域の中心周波数の値を使う本設計と、1/3 オクターブ低い値を使う R18）がどれだけ正しいかは、Rindel [R19] が調べている。R19 によると、帯域の中で平坦なスペクトル（ピンクノイズのような）の音は、伝わるうちに高い側から先に減り、帯域の減衰は経路の長さに比例しなくなる。帯域の中の複数の周波数で減衰を平均する方法（総和法）が正確で、中心周波数の値は減衰が約 15 dB までなら使える。R19 はこれを ISO 9613-1 の 8 節の記述と合うとしている。経路がそれより長いと、帯域の減衰の傾きは 1/3 オクターブ低い周波数の値に近づく。ただし R18 のように最初からその値を使う方法は正確でないと結論している。本設計は、所有者の判断で Step 4 のうちに総和法に替えた（acoustic-model.md 2.2 節）。替える前の値との差は known-limitations.md 2.1 節に書いた。

## 2. 材質データ（Step 2）

### 2.1 使った資料

| 番号 | 資料 | 使っている箇所 | 確認の状況 |
|---|---|---|---|
| PTB | Physikalisch-Technische Bundesanstalt（ドイツ物理工学研究所）の吸音率データベース。ページ https://www.ptb.de/cms/en/ptb/fachabteilungen/abt1/fb-16/ag-163/absorption-coefficient-database.html 、ファイル https://www.ptb.de/cms/fileadmin/internet/fachabteilungen/abteilung_1/1.6_schall/1.63/abstab_wf.zip | プリセットの吸音率（125〜4000 Hz） | 2026-12-02 に取得して読んだ。zip の SHA-256 は `d40814d54b90ed6cd22bb4a7584cef082b758ec01faa6cabf05493da06fe92fe`、中身は `abstab_wf.xls`（2012-05-30 付、2,574 行）。ページには、PTB が室内音響の研究をやめるまで更新していたこと、データは “can be downloaded and used as you like” と書かれている。リポジトリにはデータを入れず、使う 9 行の値だけを書き写した |
| Harris | C. M. Harris (ed.), "Handbook of Acoustical Measurements and Noise Control," 3rd ed., McGraw-Hill, 1991 | 使った 9 行はすべて、PTB の表の出典の列がこの本を指す | 本そのものは読んでいない。表の番号とページは確かめていない。値は PTB の表から書き写したもので、本との照合はしていない |
| ZCR2006-T5 | X. Zeng, C. L. Christensen, J. H. Rindel, "Practical methods to define scattering coefficients in a room acoustics computer model," Applied Acoustics 67 (2006) 771–786。表 5 "Recommended surface scattering coefficients"。https://odeon.dk/pdf/A15-ApplAc_2006_Zeng_Lynge_Rindel.pdf | プリセットの散乱係数（推定の根拠） | 2026-12-02 に全文を読んだ。表 5 は中音域の目安で、ODEON の散乱モデルのうち表面の散乱の分だけを指す（端の回折による散乱はプログラムが別に計算する）。測定値ではない |
| pyroomacoustics | R4 のソフトウェアの `materials.json`（MIT License） | 照合用だけ。値は使っていない | 同じ材料の値が PTB の行と合うかを見るために使った。そのデータは Vorländer の本（R2）の付録を出典としている。R2 の付録は Step 2 では入手できず、Step 4 で読んだ（2.5 節） |

R2（Vorländer）の付録は、Step 2 では出版社のページが自動取得を受け付けず、手に入らなかった（ほかの代替の経路は使っていない）。Step 4 で、所有者が借りた本で読み、プリセットの値と比べた（2.5 節）。Kuttruff（R6）、Cox と D'Antonio の本は読んでいない。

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
| R15 | J. W. Cooley, J. W. Tukey, "An algorithm for the machine calculation of complex Fourier series," Mathematics of Computation 19(90), 297–301, 1965 | 基数 2 の FFT（`core/include/spatial/Fft.h`） | 広く知られた方法を記載。原文との照合はしていない。テストで、定義どおりに足した DFT と照合した（1〜1024 点）。Step 10 で、大きな変換のバタフライの順序をキャッシュに合わせて変えた（同じ演算なので結果はビット単位で同じ。テストで 1〜2^21 点を前の実装と照合した。performance.md 15 節） |
| R16 | T. I. Laakso, V. Välimäki, M. Karjalainen, U. K. Laine, "Splitting the unit delay: Tools for fractional delay filter design," IEEE Signal Processing Magazine 13(1), 30–60, 1996 | 分数遅延の FIR を、遅延の位置に合わせた窓で切り出す設計（acoustic-model.md 5.2 節） | 書誌情報だけを検索で確認。原文は読めていない（公開の写しが見つからなかった）。テストで、遅延、位相、振幅特性を確かめた |
| R17 | A. V. Oppenheim, R. W. Schafer, "Discrete-Time Signal Processing," 3rd ed., Pearson, 2010。13 章 "Cepstrum Analysis and Homomorphic Deconvolution" | 振幅特性から実数ケプストラムで最小位相 FIR を作る方法（acoustic-model.md 5.2 節） | 書誌情報と 13 章の題は出版社のページで確認（https://pearson.com/us/higher-education/program/Oppenheim-Discrete-Time-Signal-Processing-3rd-Edition/PGM212808.html 、2026-12-02）。本文は読んでいない。方法は広く知られた形を記載。テストで、振幅特性と、整数サンプルの位置で到達より前に音がないことを確かめた |

### 2.5 R2 の付録との比較（Step 4）

R2 の付録（303 ページ）は、吸音率の表の大半を、PTB の室内音響シミュレーションのラウンドロビンで Ingolf Bork が作ったデータベースから取ったと書く。付録の 13 行を、Step 2 で取得した PTB の表（2.1 節）で探すと、11 行に同じ値の行があった（PTB の 30、49、53、57、158、159、207、343、420、616、723 行。49、53、420、616 行は PTB の側に 8 kHz の値がなく、125〜4,000 Hz で一致）。"Rockwool thickness = 50 mm, 80 kg/m³" は PTB の 725 行と 250 Hz だけ違い（付録 0.6、PTB 0.65）、"Marble floor" は同じ値の行が見つからなかった。PTB の表では、これらの行の出典は ODEON、CATT、RAMSETE のデータで、プリセットが使った Harris の 9 行とは別の行である。プリセットの 9 行と同じ記述の行は、付録にない。

| 識別子 | プリセット（PTB の行） | 付録の近い行 | 比べた結果 |
|---|---|---|---|
| `concrete` | 9 | Smooth unpainted concrete（PTB の 30 行）、Concrete floor（57 行） | 125〜4,000 Hz の差は最大で 0.03（4 kHz、Smooth unpainted concrete）と 0.035（500 Hz、Concrete floor）。付録の 8 kHz は 0.05 と 0.02（プリセットは外挿の 0.02） |
| `brick` | 5 | Brick wall, stuccoed with a rough finish（49 行） | 125〜4,000 Hz が同じ値（0.03 / 0.03 / 0.03 / 0.04 / 0.05 / 0.07）。付録の 8 kHz は 0.07 で、プリセットの外挿と同じ。記述（素焼きのれんがと、粗い仕上げのしっくい塗りのれんが壁）は違う |
| `marble` | 10 | Marble floor | 1 kHz だけ違う（プリセット 0.01、付録 0.02）。8 kHz は同じ 0.02 |
| `wood` | 352 | Wood, 1.6 cm thick, on 4 cm wooden planks と 16 mm wood on 40 mm studs（同じ値。後者は 420 行） | 差は最大で 0.03（125 Hz）。8 kHz は同じ 0.07 |
| `plasterboard` | 274 | 2*13 mm plasterboard on steel frame, 50 mm mineral wool in cavity, surface painted（343 行） | 構造が違う（12.7 mm 1 枚と、13 mm 2 枚＋鉱物繊維）。125 Hz で 0.29 と 0.15、4 kHz で 0.09 と 0.05 |
| `glass` | 192 | 同じ記述の行はない。Single pane of glass, 3 mm（207 行） | 125 Hz で 0.18 と 0.08。250 Hz 以上の差は 0.02 以下。8 kHz は同じ 0.02 |
| `carpet` | 116 | 同じ記述の行はない。Thin carpet, cemented to concrete と 9 mm tufted pile carpet on felt underlay（158 行） | プリセットの値は、どの帯域でもこの 2 行の値の間（125 Hz は Thin carpet と同じ 0.02） |
| `curtain` | 128 | 同じ記述の行はない | 付録のカーテンの 11 行は、取り付け方で値が大きく違う（1 kHz で 0.27〜1.0。プリセットは 0.75） |
| `absorber_panel` | 222 | Rockwool thickness = 50 mm, 40 kg/m³（723 行） | 差は最大で 0.06（125 Hz、500 Hz、4 kHz）。付録の 8 kHz は 0.86（印刷は "086" で、PTB の 723 行は 0.86）、プリセットの外挿は 0.80 |

- プリセットの値は変えない。出典は PTB の表の Harris の行のままにする。付録の近い行との差は、`plasterboard` と `glass` の 125 Hz と、同じ記述の行がない `carpet` と `curtain` を除けば、125〜4,000 Hz で 0.06 以下だった。
- 8 kHz: 付録の吸音率の表で 8 kHz の値がある行は、目視で数えて 47 行で、そのうち 44 行が 4 kHz と同じ値だった（違ったのは Rough lime wash、Wooden lining、Cotton carpet）。プリセットの外挿（4 kHz の値を使う）と同じ形の行が多い。付録の説明（303 ページ）には、8 kHz の値の求め方は書かれていない。
- 散乱係数: 付録の表（311〜314 ページ）は、凹凸の寸法と波長の比 a/λ ごとの値で、平らな材質の行はない。311 ページは、a/λ が 0.125 より小さいと散乱係数はふつう 0.05 より小さいとする。プリセットの散乱係数（0.02〜0.10。ZCR2006-T5 からの推定）と直接比べられる値はないので、変えない。
- 空気の減衰係数（310 ページ）は 1.4 節の注 6。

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
| FFmpeg（`ffmpeg`、`ffprobe`） | 9.0.2（開発機の OS のパッケージ 2:9.0.2-2。2026-12-03 に確認。版はこのリポジトリでは固定しない） | GPL-3.0-only（このパッケージのビルド） | パッケージの表示と、`ffmpeg -L` の表示で確認した。`scripts/render-listening-irs.sh --sound` だけが、外部のコマンドとして呼ぶ（音源の読み込み、畳み込み、音量）。製品にもテストにもリンクせず、CI でも使わない |
| HDF5 の `h5dump` | 2.2.0（開発機と CI のランナーの OS のパッケージ hdf5 2.2.0-1。2026-12-03 に確認。版はこのリポジトリでは固定しない） | BSD-3-Clause | パッケージの表示（BSD-3-Clause）と `/usr/share/licenses/hdf5/LICENSE` の冒頭で確認した。構成のときに外部のコマンドとして呼び、SOFA ファイル（HDF5 形式）から 3 つのデータセットを取り出す（`cmake/SpatialHrtf.cmake`）。製品にもテストにもリンクしない。取り出したバイト列の SHA-256 を確かめるので、h5dump の版が変わって中身が変われば構成が止まる |
| pyroomacoustics | 0.10.1（PyPI。`scripts/validation-requirements.txt` で固定。Step 10） | MIT | PyPI のパッケージ情報のライセンスの欄（MIT の本文）と、インストールしたパッケージの `LICENSE`（Copyright (c) 2014-2017 EPFL-LCAV、MIT の本文）で確認した（2026-12-04）。別の実装との比較（`scripts/compare-pyroomacoustics.py`、validation.md）だけで使う。製品にもテストにもリンクせず、CI でも使わない |
| NumPy、SciPy、Cython | 2.5.5、1.18.1、3.3.2（PyPI。同じファイルで固定。Cython は pyroomacoustics が求める） | NumPy は BSD-3-Clause AND 0BSD AND MIT AND Zlib AND CC0-1.0（同梱の部品を含む）、SciPy は BSD-3-Clause の形の BSD、Cython は Apache-2.0 | インストールしたパッケージの情報（NumPy と Cython は License-Expression、SciPy は `LICENSE.txt` の 3 条項の本文）で確認した（2026-12-04）。上と同じく比較のスクリプトだけで使う |
| PFFDTD（R40） | コミット `aa319f6c86517cb95aabfae8656277da62c3ead5`（2021-07-25。LF-Step 8。取得はスクリプトの外で行い、リポジトリには入れない） | MIT | 取得したリポジトリの `LICENSE`（MIT License、Copyright (c) 2021 bsxfun）と README の License の節を読んだ（2026-12-09）。README によれば、`data/models` の SketchUp のモデルは別のライセンスだが、比較では使っていない。別の実装との比較（`scripts/compare-pffdtd.py`、wave-acoustics-validation.md 8.3 節）だけで使う。製品にもテストにもリンクせず、CI でも使わない。CPU の倍精度のエンジンは、開発機の GCC 16.2.1 と OS の HDF5 2.3.0（パッケージ hdf5 2.3.0-1）でリポジトリの外にビルドした |
| PFFDTD の Python の側（h5py、llvmlite、memory-profiler、numba、NumPy、psutil、SciPy、tqdm） | 3.6.0、0.38.1、0.61.0、0.55.2、1.21.6、6.1.1、1.7.3、4.67.1（PyPI。`scripts/pffdtd-requirements.txt` で固定。Python 3.9.25。LF-Step 8） | psutil は BSD-3-Clause、tqdm は MPL-2.0 AND MIT、ほかは BSD（パッケージの情報の欄） | 専用の仮想環境に入れたパッケージの `METADATA` のライセンスの欄で確認した（2026-12-09）。PFFDTD のコミット `aa319f6` は、NumPy 1.24 で消えた `np.float` を使うので、いまの版では動かない。Python 3.10.22 と NumPy 1.23.5 では、ボクセル化の途中で止まった（`BufferError`）。2021〜2022 年のこの版の組で動いた。比較だけで使う |
| RIEC HRTF データベースの被験者 080（R21） | SOFA ファイル `RIEC_hrir_subject_080.sofa`（下の表） | データの利用条件（下） | 2026-12-03 に、データベースのページ（https://www.riec.tohoku.ac.jp/pub/hrtf/index.html ）の条件を読んだ。所有者が、自分で使うことは条件に合うと確かめた（2026-12-03） |

### 依存の固定と取得（Step 1）

| ファイル | 取得元 | SHA-256 |
|---|---|---|
| `JUCE-9.0.6.tar.gz` | https://github.com/juce-framework/JUCE/archive/refs/tags/9.0.6.tar.gz | `103e6c9d5f17f19bc7b5485a890573609d326513aad4db6b045181f4936ef424` |
| `Catch2-3.16.1.tar.gz` | https://github.com/catchorg/Catch2/archive/refs/tags/v3.16.1.tar.gz | `d16bd1b8b2364918bd472cb216394acb93bde6784890df0d91bccfb3f28d777d` |
| `pluginval-1.0.4-Linux.zip` | https://github.com/Tracktion/pluginval/releases/download/v1.0.4/pluginval_Linux.zip | `c01c49d8063965c4c2dea8324468336768f5c9139e0b1caebde14c2400b55352` |
| `RIEC_hrir_subject_080.sofa`（4,792,286 バイト。Step 5b） | https://www.riec.tohoku.ac.jp/pub/hrtf/data/RIEC_hrir_subject_080.sofa | `bb79c206c6b1a607bd7e5b1482660b44b307f9146e9a18da4dd51926c6f4f1e9` |

- JUCE と Catch2 は `cmake/SpatialDependencies.cmake` が、pluginval は `scripts/run-pluginval.sh` が、SOFA ファイルは `cmake/SpatialHrtf.cmake` が取得する。SHA-256 が合わなければ止まる。
- 手元の SOFA ファイルを使うときは `-DSPATIAL_HRTF_SOFA_SOURCE=<パス>` を付ける。同じ SHA-256 を確かめ、その場所のまま読むので、ダウンロードもダウンロードの置き場への複写もしない（JUCE と Catch2 の `FETCHCONTENT_SOURCE_DIR_<名前>` と同じ扱い。`scripts/check-local-sources.sh` で確かめる）。
- SOFA ファイルから h5dump で取り出したデータセットも、SHA-256 を確かめる（`-d /<名前> -b LE -o <ファイル>`。リトルエンディアンの生のバイト列）。

  | データセット | 取り出したファイル | SHA-256 |
  |---|---|---|
  | `Data.IR`（865 × 2 × 512、64 bit 浮動小数点） | `ir.bin` | `dcd558d6035cf97d2e4d9dc5a387740f6ff216b4443afca109c6999078849928` |
  | `SourcePosition`（865 × 3、方位角 °、仰角 °、距離 m） | `source-position.bin` | `eb842a3a86d47bc436be35d3758b11809e142bcc11dcdb767284dc0a304082aa` |
  | `Data.SamplingRate`（1、Hz） | `sampling-rate.bin` | `785be3e3bbebb8cf9742b0c7eea63698a3640f7145c9052648f83d54b4c3b6ab` |

  取り出したファイルはビルドのフォルダ（`build/<構成>/hrtf-data/`）に置き、ライブラリ `spatial_hrtf_data`（`hrtf/`）にバイト列として埋め込む。SOFA ファイル、取り出したファイル、埋め込んだライブラリは、どれもリポジトリに入れない（`.cache/` と `build/` は Git の管理の外）。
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

### RIEC HRTF データベースの利用条件（Step 5b）

データベースのページ（https://www.riec.tohoku.ac.jp/pub/hrtf/index.html 、2026-12-03 に読んだ）の記載の要点。法的な判断ではない。

- 著作権は東北大学 電気通信研究所 先端音情報システム研究室にある（2013 年）。
- 研究、学術、教育の活動での利用に限り、利用に制限なく無料で使える。トップページには、非営利の学術目的で自由にダウンロードできるとある。
- 条件は 2 つ。データベースのページと Watanabe ほか 2014 の論文（R21）を引用すること。どんな形でも手を加えたあとのデータを、他人に公開してはならないこと。

本設計の扱い:

- 所有者は、このプロジェクトでの自分の利用が条件に合うと確かめた（2026-12-03）。
- 埋め込むデータは、左耳から右耳を作り、拡散音場で等化し、遅れを除いて切ったもの（acoustic-model.md 5.3.2）で、手を加えたデータに当たる。そのため、データを含むビルドは他人に渡さない（requirements.md 6.6 節）。いまデータを含むのは `spatial_cli`、`spatial_hrtf_tests`、`spatial_core_bench` と、Step 6 からはプラグイン（VST3、Standalone）、`spatial_plugin_tests`、`spatial_plugin_bench`。
- データと、データから作った表は Git に入れない。構成のときに取得して SHA-256 を確かめる（上の表）。
- 引用は、この節と R21、acoustic-model.md 5.3.2 で行う。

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

## 5. 低域の波動音響シミュレーション（LF-Step 0〜4、2b）

低域の FDTD（wave-acoustics-design.md）の設計で使った資料。LF-Step 1 で剛壁の FDTD を、LF-Step 2 で吸音の壁を実装し、使った式を acoustic-model.md 8 節に書いた（5.1、5.2 節）。ほかの式は、実装する LF-Step で原文ともう一度照合し、式、単位、出典を acoustic-model.md に書く。

読み方の決まり:

- 「確認の状況」には、読んだ版（出版社の版か、著者の最終原稿か）と、読んだ範囲を書く。読んでいない節の内容は、設計の根拠にしていない。
- 著者の最終原稿は、出版された版と式の番号や表の値が違うことがある。式の番号は、読んだ版のものである。
- 要旨だけを読んだもの、ほかの文献の引用を通してだけ知ったものは、そう書く。その内容を、原文に書いてあることとして扱わない。

| # | 資料 | 何に使うか | 確認の状況 |
|---|---|---|---|
| R22 | K. Kowalczyk, M. van Walstijn, "Room acoustics simulation using 3-D compact explicit FDTD schemes," IEEE Trans. Audio, Speech, Lang. Process. 19(1), 34–46, 2011（DOI 10.1109/TASL.2010.2045179） | 7 点の標準のスキーム（SLF）の更新式、安定条件、分散関係、コンパクト陽的スキームとの比較（fdtd-numerical-scheme.md 3〜5、10 節）。局所反応の境界の式と、デジタルインピーダンスフィルターの境界（acoustic-boundary-conditions.md 2、4 節） | 著者の最終原稿（https://pureadmin.qub.ac.uk/ws/files/12979832/double.pdf ）の II 節と III 節を読んだ（2026-12-05）。同じ著者の発表原稿 3 つも読んだ: Forum Acusticum 2011（https://pureadmin.qub.ac.uk/ws/files/827217/000165.pdf ）、ICASSP 2010（https://pureadmin.qub.ac.uk/ws/files/2151793/icassp10.pdf ）、ISCCSP 2010（https://pureadmin.qub.ac.uk/ws/files/2151799/cyprus.pdf ）。原稿の表 I には、式 (9) と合わない欄が 4 つあった（出版された版では確かめていない）。IV 節以降は読んでいない |
| R23 | K. Kowalczyk, M. van Walstijn, "Formulation of locally reacting surfaces in FDTD/K-DWM modelling of acoustic spaces," Acta Acustica united with Acustica 94(6), 891–906, 2008 | 局所反応の面の境界条件、反射率の式、仮想点を消す境界の作り方、長時間の計算での安定性の報告（acoustic-boundary-conditions.md 2、4、8 節） | 著者の最終原稿（https://pureadmin.qub.ac.uk/ws/files/12979841/aca08_short.pdf ）を読んだ（2026-12-05）。巻、号、ページは記憶による書誌情報で、原稿では確かめていない |
| R24 | K. Kowalczyk, M. van Walstijn, "Modeling frequency-dependent boundaries as digital impedance filters in FDTD and K-DWM room acoustics simulations," J. Audio Eng. Soc. 56(7/8), 569–583, 2008 | デジタルインピーダンスフィルターの境界の元の論文（acoustic-boundary-conditions.md 4 節の案 B） | **本文は読めていない（要旨だけ）。** 内容は、R22 と、R22 の行に挙げた同じ著者の発表原稿 3 つに書かれた範囲でだけ知っている。この設計は案 B を採用していないので、この論文の式は使っていない |
| R25 | S. Bilbao, B. Hamilton, J. Botts, L. Savioja, "Finite volume time domain room acoustics simulation under general impedance boundary conditions," IEEE/ACM Trans. Audio, Speech, Lang. Process. 24(1), 161–173, 2016（DOI 10.1109/TASLP.2015.2500018） | 有限体積法の定式化、直列 RLC の並列で表す受動的な境界、台形則による離散化、離散のエネルギーによる安定性の証明、係数の当てはめ方（fdtd-numerical-scheme.md 3、4 節、acoustic-boundary-conditions.md 3、6 節） | 著者の最終原稿（https://www.pure.ed.ac.uk/ws/files/22154168/fv_genimp_final_r3.pdf ）を全文読んだ（2026-12-05）。3〜7 ページと 11 ページの式は、文字の抽出だけでなく、ページの画像でも確かめた |
| R26 | B. Hamilton, "Finite Difference and Finite Volume Methods for Wave-based Modelling of Room Acoustics," PhD thesis, University of Edinburgh, 2016（https://era.ed.ac.uk/handle/1842/22940 ） | 直交格子での更新式、エネルギーによる安定性、抵抗性と周波数依存の境界の直交格子での形、分散の誤差と 1 波長あたりの点数、1 次元でクーラン数 1 のときの厳密性（fdtd-numerical-scheme.md 3〜5 節、acoustic-boundary-conditions.md 3 節、wave-acoustics-validation.md 1 節） | 2.1.1〜2.1.3 節、3.1〜3.2 節、5.1 節、5.2.2 節、5.3.1〜5.3.2 節、6.5.1 節、6.7.2〜6.8 節を読んだ（2026-12-05）。4 章、付録、ほかの節は読んでいない。表紙に、長く引用しないようにという注意があるので、式の番号と短い言い換えだけを書いた |
| R27 | J. Sheaffer, M. van Walstijn, B. Fazenda, "Physical and numerical constraints in source modeling for finite difference simulation of room acoustics," J. Acoust. Soc. Am. 135(1), 251–261, 2014（DOI 10.1121/1.4836355） | 音源が満たすべき条件（自由音場の大きさ、格子への非依存、直流）、体積速度と音源の項の関係、ハード音源とソフト音源と透過音源の比較（fdtd-numerical-scheme.md 6 節） | 著者の最終原稿（https://pureadmin.qub.ac.uk/ws/files/13059539/pcs_jasa_IQC1.pdf ）を全文読んだ（2026-12-05）。この論文が提案する音源（機械系のフィルターを通す）は、この設計では使わない |
| R28 | D. T. Murphy, A. Southern, L. Savioja, "Source excitation strategies for obtaining impulse responses in finite difference time domain room acoustics simulation," Applied Acoustics 82, 6–14, 2014（DOI 10.1016/j.apacoust.2014.02.010） | 励振の入れ方の比較（ハード、加算、透過）、閉じた空間での解の増大、単精度と倍精度の雑音の底（fdtd-numerical-scheme.md 6、9 節） | 出版社の版（CC BY。https://acris.aalto.fi/ws/portalfiles/portal/11718530/1_s2.0_S0003682X14000401_main.pdf ）を全文読んだ（2026-12-05） |
| R29 | S. Bilbao, B. Hamilton, "Directional sources in wave-based acoustic simulation," IEEE/ACM Trans. Audio, Speech, Lang. Process. 27(2), 415–428, 2019（DOI 10.1109/TASLP.2018.2881336） | 点音源の式、格子に乗らない音源を近くの格子点に配る重みと、その整合性の条件、配り方による誤差の比較（fdtd-numerical-scheme.md 6 節） | 著者の最終原稿（https://www.pure.ed.ac.uk/ws/files/76957104/directional_aam.pdf ）の II〜V 節と VI-A 節を読んだ（2026-12-05）。VI-B 節以降と付録は読んでいない |
| R30 | S. Bilbao, J. Ahrens, B. Hamilton, "Incorporating source directivity in wave-based virtual acoustics: Time-domain models and fitting to measured data," J. Acoust. Soc. Am. 146(4), 2692–2703, 2019（DOI 10.1121/1.5130194） | 単極の音源を持つ波動方程式と、格子上のデルタ関数による離散化（fdtd-numerical-scheme.md 6 節の音源の強さの照合） | 著者の最終原稿（https://www.pure.ed.ac.uk/ws/files/114025586/JASA19_aam.pdf ）の II.A〜C 節、V 節、VI 節の冒頭〜B を読んだ（2026-12-05）。III、IV 節と付録は読んでいない |
| R31 | M. Toyoda, R. Sakayoshi, "Filter and correction for a hybrid sound field analysis of geometrical and wave-based acoustics," Acoust. Sci. & Tech. 42(4), 170–180, 2021（DOI 10.1250/ast.42.170） | FDTD と幾何音響のハイブリッドでの、線形位相 FIR と IIR のクロスオーバーの比較、自由音場の計算から求める振幅の補正比と逆フィルター、細かい FDTD を基準にした検証（hybrid-ir-design.md 2、5 節、wave-acoustics-validation.md 1、6 節） | 全文を読んだ（2026-12-05。https://www.jstage.jst.go.jp/article/ast/42/4/42_E2111/_pdf/-char/en ）。この論文の FDTD はスタガード格子で、吸音は垂直入射吸音率と実数のインピーダンスによる。この設計のスキームと境界とは違うので、数値は引用していない |
| R32 | A. G. Prinn, "A review of finite element methods for room acoustics," Acoustics 5(2), 367–395, 2023（DOI 10.3390/acoustics5020022） | FEM と FDTD の比較（wave-acoustics-design.md 3.1 節）、境界のデータの問題（局所反応の前提、インピーダンスの虚部、残響室法の吸音率。acoustic-boundary-conditions.md 5、9 節） | 出版社の版（CC BY）の本文を、Internet Archive に保存された写しで読んだ（2026-12-05。出版社のサイトは自動の取得を拒んだ）。この総説が引く個々の論文（Vorländer、Murillo ほか、Saarelma と Savioja など）は読んでいない。それらの内容は「R32 が引く」と書いた |
| R33 | M. Aretz, "Combined Wave And Ray Based Room Acoustic Simulations Of Small Rooms," 学位論文, RWTH Aachen University, 2012（Aachener Beiträge zur Technischen Akustik 12、Logos Verlag） | 波動（FEM）と幾何音響のハイブリッドでの、周波数領域の合成、カットオフで −3 dB のフィルター、Butterworth とゼロ位相の比較、絶対的な校正、遷移周波数と上限周波数の余裕、シュレーダー周波数の式（hybrid-ir-design.md 2、5、6 節） | Internet Archive に保存された写しで、次の節を読んだ（2026-12-05）: 1.1、3.1、3.3.1、3.3.3 の末尾、4.1.2、4.1.3、4.2.2 の末尾、4.2.4、4.3、6.1.1 の一部、7.2.5、8.2、8.6、8.7、9.5、9.7 の一部。ほかは読んでいない。波動の計算は FEM で、FDTD ではない。クロスオーバーのフィルターの詳細は、この論文が参照する別の修士論文にあり、読めていない。R31 は「Aretz は Linkwitz-Riley と最小位相を試した」と書いているが、読んだ範囲と全文の語の検索では見つからなかった |
| R34 | A. Southern, S. Siltanen, D. T. Murphy, L. Savioja, "Room impulse response synthesis and validation using a hybrid acoustic model," IEEE Trans. Audio, Speech, Lang. Process. 21(9), 1940–1952, 2013（DOI 10.1109/TASL.2013.2263139） | FDTD と幾何音響のハイブリッドの先行研究（hybrid-ir-design.md 2.1 節） | **本文は読めていない（要旨だけ）。** 関連する S. Siltanen ほかの ICASSP 2013 の発表も要旨だけ。振幅を合わせる係数の式は、R31、Oxnard と Murphy（2014）、Rougier の修士論文（2018）の引用を通してだけ知っており、3 つの説明は互いに食い違う。この設計では使わない |
| R35 | C.-H. Jeong, "Absorption and impedance boundary conditions for phased geometrical-acoustics methods," J. Acoust. Soc. Am. 132(4), 2347–2358, 2012（DOI 10.1121/1.4740494） | 垂直入射とランダム入射の吸音率の式、実数のインピーダンスとランダム入射吸音率の対応表、同じ吸音率を与えるインピーダンスが無数にあること（acoustic-boundary-conditions.md 2、5、6 節） | 出版社の版（https://backend.orbit.dtu.dk/ws/files/12334708/2012_JASA_Jeong_boundary_conditions.pdf ）の I〜III.C 節と、IV.C 節の該当の箇所を読んだ（2026-12-05）。この論文の対象は位相つきの幾何音響で、FDTD ではない |
| R36 | M. Meissner, T. G. Zieliński, "Analysis of sound absorption performance of acoustic absorbers made of fibrous materials," Vibrations in Physical Systems 33(2), 2022205, 2022（DOI 10.21008/j.0860-6897.2022.2.05） | 局所反応の面の拡散入射の吸音率の閉じた式（実数のインピーダンスの式 (2)、複素数の式 (9)。acoustic-boundary-conditions.md 5、6 節） | 2〜4 ページを読んだ（2026-12-05。CC BY。https://www.ippt.pan.pl/repository/open/o8049.pdf ）。この論文は、2 つの式の出典を R6（Kuttruff の本）としている。R6 は読んでいないので、式は R36 に書かれた形をそのまま使い、R35 の表 I の値と数値で照合した。この式を「Paris の式」と呼ぶことは、Prislan と Svenšek のプレプリント（arXiv:1705.03825）の式 (4) の前後だけで確かめた。実数のインピーダンスでの最大値（約 0.951）は、この設計で式から計算した値で、文献では確かめていない |
| R37 | M. R. Schroeder, K. H. Kuttruff, "On frequency response curves in rooms. Comparison of experimental, theoretical, and Monte Carlo results for the average frequency spacing between maxima," J. Acoust. Soc. Am. 34(1), 76–80, 1962 | シュレーダー周波数 `2000·sqrt(T60/V)`（hybrid-ir-design.md 6 節） | **原文は読んでいない。** 式と、係数の経緯（1954 年の 4000、1962 年の 2000、モードの重なり 10 と 3）は、M. Skålevik の Forum Acusticum 2011 の発表の予稿（http://www.akutek.info/Papers/MS_Schroeder_Revisited.pdf ）と、R33 の式 (3.20) による。題名と号は記憶による書誌情報で、確かめていない。M. R. Schroeder の 1996 年の短報（J. Acoust. Soc. Am. 99(5), 3240–3241）は要旨だけを読み、要旨に式はなかった。係数を 2100 とする導出もある（講義資料のプレプリント arXiv:2111.01900）。「シュレーダー周波数の 1〜4 倍が遷移域」という説明は、出典のない二次的な説明でしか見つからなかった |
| R38 | B. Mondet, J. Brunskog, C.-H. Jeong, J. H. Rindel, "Retrieving complex surface impedances from statistical absorption coefficients," Proceedings of INTER-NOISE 2017, Hong Kong, 27–30 August 2017 | 統計吸音率から複素インピーダンスを求める問題で、解が一意に決まらないこと、受動性と因果性の制約、吸音体の種類による硬い・柔らかいの制約（acoustic-boundary-conditions.md 6.3 節。LF-Step 2b） | 会議録の論文の PDF（https://odeon.dk/pdf/BorisMondet_Internoise2017.pdf ）の本文を、文字の抽出で読んだ（2026-12-06）。書誌は DTU Orbit の記録（https://orbit.dtu.dk/en/publications/retrieving-complex-surface-impedances-from-statistical-absorption/ ）で確かめた。読んだ内容: 同じ統計吸音率を与えるインピーダンスが無数にあること（図 1。Rindel の 2011 年の指摘として）。実部が正であること（式 (3)）と因果性（式 (4)、(5)。モデルの関数で自動的に満たす）。吸音体の種類による制約（式 (22): 柔らかい材料は抵抗を `2ρ₀c₀` 以下、硬い材料は `ρ₀c₀` 以上。`ρ₀c₀`〜`2ρ₀c₀` は吸音率が最大になる値と重なるので両方に含める。式 (23)、(24): 多孔質ではリアクタンスが負、2、4 kHz の帯域で抵抗が `2ρ₀c₀` 以下）。硬い制約は膜の吸音体、微細穿孔板、流れ抵抗の高い厚い多孔質に、柔らかい制約は穿孔板と流れ抵抗の低い薄い多孔質に当てる、との記述。探索の始点 `Z = 1.6`。膜の吸音体ではよく合わなかったこと（表 3）。多孔質と穿孔板のインピーダンスは、吸音率が最大になる点の近くにあり、抵抗とリアクタンスがそれより大きいことも小さいこともある、との記述（2 節）。式 (18)〜(26) の式そのものは、抽出した文字に出ず、ページの画像では見ていない（上の内容は本文の説明から読んだ）。雑誌の版（Applied Acoustics）があるかは確かめていない |
| R39 | SciPy の `scipy.signal.peak_prominences` の説明（SciPy v1.18.0 Manual、https://docs.scipy.org/doc/scipy/reference/generated/scipy.signal.peak_prominences.html） | スペクトルのピークの山の高さ（topographic prominence）の定義（acoustic-model.md 8.13 節の 5） | 2026-12-08 に読んだ（説明の本文と、定義の手順。手順は、ピークから左右に、より高い点か窓の端まで進み、それぞれの区間の最小を基準にして、高いほうの基準からの差を山の高さにする）。説明が挙げる出典（Wikipedia の「Topographic prominence」）は読んでいない。SciPy は使っておらず、依存も足していない。定義を写しただけで、SciPy の結果との突き合わせはしていない（テストは手で作ったスペクトルで行った） |
| R40 | B. Hamilton, "PFFDTD Software," 2021（https://github.com/bsxfun/pffdtd 。MIT License。README の引用の形に従った） | 別の実装との比較（LF-Step 8。wave-acoustics-validation.md 8.3 節）。直交格子の 7 点のスキーム、実数のインピーダンスの壁、表面積の補正 | コミット `aa319f6c86517cb95aabfae8656277da62c3ead5`（2021-07-25）を取得し、CPU の倍精度のエンジン（`c_cuda/fdtd_main.c`）をビルドして動かした。読んだのは、比べるのに要った部分（`python/sim_setup.py` が呼ぶ準備の関数、`python/fdtd/sim_consts.py` のクーラン数、`python/voxelizer/` の表面積の補正、`python/materials/adm_funcs.py` の周波数によらない材質、エンジンの更新と境界の式）。FCC のスキーム、周波数による材質、GPU と単精度のエンジンは読んでいない |

設計で使ったが、文献で確かめていない一般的な知識:

- Linkwitz-Riley のクロスオーバーの性質（低域通過と高域通過が同相で、和が全域通過になる）。hybrid-ir-design.md 5.1 節の案 C の説明に使った。採用する案ではない。
- 頭があるときの低域の両耳間の時間差が、頭のない 2 点の時間差より大きいこと（hybrid-ir-design.md 8.2 節）。
- CPU のメモリの帯域がスレッドの伸びを制限すること（wave-acoustics-benchmark.md 2 節の推定）。

文献にない式（この設計で導いたもの）は、fdtd-numerical-scheme.md 12 節と acoustic-boundary-conditions.md 10 節にまとめた。

### 5.1 LF-Step 1 で実装に使った式（2026-12-05）

LF-Step 1 では原文を読み直していない。LF-Step 0 で読んだ範囲（上の表の「確認の状況」）の式を、fdtd-numerical-scheme.md の形のまま実装した。式が正しいことは、文献との照合ではなく、別の計算との一致と解析解で確かめた（wave-acoustics-validation.md 2.1、3.1 節）。

| 式（acoustic-model.md 8 節） | 出典 | 製品のコードでの確かめ方 |
|---|---|---|
| 7 点のリープフロッグ、剛壁（8.2 節） | R23 の式 (8)、R26 の式 (3.16)、R30 の式 (39)（立方体のセル）。軸ごとの間隔は R25 の有限体積の形 | テスト用のスタガード格子、離散系のモードの和と、最大値の `10⁻⁹` 以内で一致。1 次元・クーラン数 1 で厳密な答えと `10⁻¹²` 以内 |
| 安定条件（8.1 節） | R25 の式 (38) に直方体のセルを入れた形（この設計で導いた） | 離散のエネルギーが一定、10.5 秒で増えない |
| 音源の係数 `4πc²Δt²/V`（8.3 節） | R30 の式 (47)、R27 の式 (7)、(14) | 自由音場の振幅が `s(t − r/c)/r` と 0.1 dB 以内（1 波長 40 点以上） |
| 線形補間の重み（8.3、8.4 節） | R29 の式 (37)、IV-D 節、V-C 節 | 重みの和が 1、1 次の場を正確に再現、壁の近くの鏡像、セルの中での位置による幅 |
| 離散系と連続系の固有周波数（8.6 節） | R26 の式 (2.41)、(5.30)、(5.130)、R25 の式 (42) | シミュレーションのピークが離散系の値と 0.005 Hz 以内 |
| 分散関係（8.7 節） | R22 の式 (23)、R26 の式 (3.61) を軸ごとに一般化 | 自由音場の位相速度が予測の 15 % 以内（軸方向） |
| 直流のない励振の条件（8.3 節） | R27 の式 (15) | 部屋の平均の音圧が最大の `10⁻⁸` 以下 |

ほかに使った、広く知られた方法（原文とは照合していない）: Kaiser 窓（仮の励振。Step 5b の HRTF の変換と同じ窓）、Hann 窓とゼロ詰めの FFT（R15）、黄金分割の探索（R14 の 10.2 節にある）、テスト用の DCT-II の基底（剛壁でセル中心の格子の固有ベクトル。テストの中で、離散系の固有周波数の式と一致することを確かめる）。

### 5.2 LF-Step 2 で実装に使った式（2026-12-05）

LF-Step 2 では、R25 と R36 を読み直した。R25 は著者の最終原稿の式 (10)、(11a)〜(11c)、(28)、(29a)〜(29c)、(39)〜(41)、(43) と VI 節の当てはめの説明を文字の抽出で読み、式 (43) はページの画像でも確かめた。R36 は式 (2)、(8)、(9) を文字の抽出で読んだ。R35 は読み直していない（LF-Step 0 で読んだ範囲の表 I の値を、テストの基準に使った）。

| 式（acoustic-model.md 8 節） | 出典 | 製品のコードでの確かめ方 |
|---|---|---|
| 枝の回路、台形則による壁の離散化、壁に接するセルの更新、枝の状態の更新（8.9 節） | R25 の式 (10)、(11a)〜(11c)、(28)、(29a)〜(29c)、(39)〜(41)。直方体のセル、`u = ρc·v`、`g₀` の項の形はこの設計で導いた | 管の反射率が、この設計で導いた離散系の反射率と、抵抗の壁で `2 × 10⁻¹²`、周波数に依存する壁で `9 × 10⁻⁹` 以内（20〜400 Hz。許容差 `10⁻⁴`）。損失のない枝だけの壁で、全体のエネルギーの変化が相対 `5 × 10⁻¹³`（許容差 `10⁻¹⁰`） |
| 壁に蓄えたエネルギーと、エネルギーが増えないこと（8.9 節） | R25 の式 (31)〜(34)、V 節の考え方をこの形で書いた | 6 種類の材質、極端な値、乱数の初期値で、どのステップでも増えない（wave-acoustics-validation.md 4.1 節の 8） |
| 離散の反射率 `R_d`、1 次の誤差の見積もり、部屋のモードの 1 次の減衰率（8.9 節） | この設計で導いた（acoustic-boundary-conditions.md 10 節）。文献の式ではない | 管（垂直と斜め）の測定、部屋の減衰（4.1 節の 1、2、4） |
| 軸モードの減衰時間 `T = 3·L·ln10/(c·ln(1/R))`（8.9 節） | 1 往復で 2 回反射することから導いた。R25 の式 (43) はこの 2 倍（下） | 6 m の部屋の軸モードで、7 つの条件とも 0.51 % 以内（4.1 節の 5） |
| 拡散入射の吸音率（8.10 節） | R36 の式 (9)（実数で式 (2)）。定義の積分は R35 の式 (3)、(4) | 角度の数値積分と `10⁻⁹`、R35 の表 I の 4 つの値と 0.005 |
| 係数が 0 以上で受動的（8.9 節） | R25 V 節 | 出荷時の 9 材質の係数が 0 以上で有限 |
| 制約つきの Nelder–Mead 法による当てはめ（8.10 節） | R25 VI 節の方法にならった。目標（吸音率）と選び方はこの設計で決めた | 同じ入力で同じ結果。出荷時の材質の誤差を記録 |

R25 の式 (43) について: 向かい合う 2 面だけが比アドミタンス `α`（R25 の記号）の抵抗の壁である箱の軸モードの減衰時間を、原文は `τ_q = 6·L_x·ln(10)/(c·ln|(1 + α)/(1 − α)|)` としている（ページの画像で確かめた）。数値の例（`c = 340 m/s`、`α = 0.05`、`L_x = 4√5 m` で 3.63 秒）はこの式と合う。一方、1 次元の連続系の固有値を解くと、振幅の減衰率は `(c/L)·ln((1 + α)/(1 − α))` で、60 dB の減衰時間は `3·L·ln10/(c·ln((1 + α)/(1 − α)))`、原文の半分になる。製品のコードの測定（wave-acoustics-validation.md 4.1 節の 5）は半分の方と 0.51 % 以内で合った（原文の式とは約 2 倍違う）。原文の `τ` の定義の違いなど、原因は確かめていない。この設計は原文の式 (43) を使わない。

ほかに使った、広く知られた方法（原文とは照合していない）: Nelder–Mead 法（反射、拡大、収縮、縮小の標準の係数 1、2、0.5、0.5）、二分法、双一次変換の周波数の歪み `ω_a = (2/Δt)·tan(ωΔt/2)`（台形則の性質）。

### 5.2b LF-Step 2b で実装に使った式（2026-12-06）

LF-Step 2b では、R38 を新しく読んだ（上の表）。当てはめの式そのもの（8.10 節）は LF-Step 2 と同じで、変えたのは使う帯域、角周波数、解を選ぶ制約である。

| 式（acoustic-model.md 8 節） | 出典 | 製品のコードでの確かめ方 |
|---|---|---|
| アドミタンスの大きさの制約 `|γ(jω)| ≤ 1/ξ_max`（8.10 節） | 同じ吸音率を与える解が一意でないこと、吸音体の種類で制約を選ぶことは R38。大きさで制約すること、`ξ_max` を境にすることはこの設計で決めた（所有者の決定、2026-12-06）。R38 は実部で制約する | 9 材質と 6 つのカスタム材質で、20〜1414 Hz の 1/96 オクターブおきに満たす（相対 `10⁻⁹`。wave-acoustics-validation.md 4.3 節の 3） |
| 十分条件 `g₀ + Σ 1/r_m ≤ 1/ξ_max`（`|γ_m(jω)| = 1/|r_m + j(l_m·ω − k_m/ω)| ≤ 1/r_m`） | この設計で導いた（acoustic-boundary-conditions.md 10 節） | 同じテストで、和そのものも上限以下 |
| 複素数のインピーダンスでも拡散入射の吸音率が `ξ_max` での値を超えないこと | R36 の式 (9) を数値で調べた（この設計） | 抵抗 0.01〜100、リアクタンス ±0.01〜±100 の格子で超えない（4.3 節） |
| 台形則の歪み `γ_d(f) = γ(j·(2/Δt)·tan(πfΔt))` の大きさ | 5.2 節の双一次変換の性質。当てはめからは外した | 9 材質、ブースの格子の上限 160 Hz〜2 kHz で、拡散入射の吸音率の相対差が平らな帯域で 3 %、上限まで 4 % 以内（4.3 節の 4） |
| 一様な圧力が壁から漏れる極 `s ≈ −(cS/V)·g₀/(1 + (cS/V)·Σ 1/k_m)`（8.11 節の直流） | この設計で導いた（一様な圧力の式 `s² + (cS/V)·γ(s)·s = 0` を `s` の小さいところで解いた）。文献の式ではない | 使い捨ての計算: 5×4×3 m・石膏ボードの部屋で、処理した時系列の和が 1 秒ごとに 0.138 倍になった（`1.98 /s`。式は `1.99 /s`） |

### 5.3 LF-Step 3 で実装に使った式（2026-12-06）

LF-Step 3 では原文を読み直していない。新しい文献も足していない。使った式は、この設計で導いたものと、広く知られた信号処理の方法である。式が正しいことは、文献との照合ではなく、テストと計測で確かめた（wave-acoustics-validation.md 5.1 節、wave-acoustics-benchmark.md 8 節）。

| 式（acoustic-model.md 8 節） | 出典 | 製品のコードでの確かめ方 |
|---|---|---|
| 群速度 `∂ω/∂k_a`（8.7 節） | R22 の式 (23)、R26 の式 (3.61) の分散関係（軸ごとに一般化したもの）を、この設計で波数について微分した（fdtd-numerical-scheme.md 5.5 節） | 分散関係の数値微分と相対 `10⁻⁶`、5.5 節の表と 0.0005、軸の向きが最も遅いこと（`2·f_max` まで） |
| 参照解の長さ `T_ref`、`T_tail`、領域、余白のセル（8.8 節） | この設計で決めた（hybrid-ir-design.md 4.2、4.3 節）。文献の式ではない | 参照解の長さの収束（96 の条件）、余白で参照解が変わらないこと |
| 励振の除去 `Y = X·W_top·W_hp/S`（8.11 節） | この設計（fdtd-numerical-scheme.md 6.5 節）。既知の励振のスペクトルで割る。R31 は自由音場の計算から逆フィルターを求めるが、この設計は使わない | 励振を変えても結果が `10⁻⁹` 以内で同じ、割り算そのものが `10⁻⁶` 以内 |
| 直流の近くの因数分解 `W_hp/S = b0/(A·Λ)`（8.11 節） | この設計で導いた | 計算を延ばしても IR が変わらない（直流のビンが長さによらない） |
| ホストのレートへの変換の係数 `fs/fs_host` と、`f_max ≤ fs_host/2` の条件（8.11 節の 5。PR #18 のレビューのあとで足した） | 標本化した列の離散時間フーリエ変換と、連続の信号のフーリエ変換の関係（広く知られた標本化の関係。原文とは照合していない） | 遅らせて `a` 倍した励振が、6 つのサンプルレートで `a·W_top·W_hp·e^{−j2πfτ}` に `a` の `10⁻⁴` 以内で戻ること。上限がナイキスト周波数を超える設定を受け付けないこと |
| 自由音場の帯域制限の応答 `r·h(t + r/c) − w(t)` の上限（テストの式） | この設計で導いた（`(2/fs)·∫|W|·|A − 1| df`。wave-acoustics-validation.md 5.1 節） | テストの許容差に使った |

ほかに使った、広く知られた方法（原文とは照合していない）: Kaiser 窓の sinc と Kaiser の長さの式 `M = (A − 7.95)/(2.285·Δω)`、`A = β/0.1102 + 8.7`（`W_top`）、周波数を前もって歪ませた双一次変換による 2 次の Butterworth の高域通過（`W_hp`）、Kaiser 窓の sinc による帯域制限の補間（表引き）、半コサインのフェード（既存の IR の末尾と同じ形）。

### 5.4 LF-Step 4 で実装に使った式（2026-12-06）

LF-Step 4 では原文を読み直していない。新しい文献も足していない。合成の形は LF-Step 0 の設計（hybrid-ir-design.md 5〜7 節。R31、R33 の記述を参考にした）のとおりで、式が正しいことは、文献との照合ではなく、テストと計測で確かめた（wave-acoustics-validation.md 6.1 節、wave-acoustics-benchmark.md 9 節）。

| 式（acoustic-model.md 8.12 節） | 出典 | 製品のコードでの確かめ方 |
|---|---|---|
| 差の形の合成 `h_geo + ℓ ⊛ (h_wave − h_geo)` と、Early と Late への配分 | この設計（hybrid-ir-design.md 5.2、7 節）。ゼロ位相の重みを使うことは R33 の記述、同じ遅延の線形位相 FIR で同じ信号の和が平らになることは R31 の記述による（hybrid-ir-design.md 5.1 節） | 同じ IR を入れて元に戻ること、切る前の信号で遷移域の下が低域 IR、上が幾何音響の IR になること、各部分が式どおりであること（テスト 1、5、6、12） |
| クロスオーバーの重み `ℓ`（Kaiser 窓の sinc、`A = 82 dB`、`Δf = (2√2 − 2)·f_c`） | Kaiser 窓の sinc と Kaiser の長さの式（広く知られた形。原文とは照合していない）。遷移域と `A` はこの設計で決めた | 和が 1（`10⁻¹²`）、通過域と阻止域が `10⁻⁴` 以内、対称、長さが式どおり（テスト 2） |
| 切断とフェードのあとの変化の上限 `(10⁻⁴·‖d‖ + √(E_cut + E_tail + E_fade))²` | この設計で導いた（acoustic-model.md 8.12 節の 7）。文献の式ではない | 4 つの場面とチャンネルで、和、early、late の高域と、和の低域が上限以下（テスト 15） |
| シュレーダー周波数 `f_S = 2000·sqrt(T60/V)` と `f_c = clamp(m·f_S, 80, 500)` | R37（原文は読んでいない。上の表の R37 の行）。`m` と範囲はこの設計で決めた（所有者の決定、2026-12-06） | 5×4×3 m・0.5 秒で 182.57 Hz（`0.005`）、範囲への収め方、3 つの部屋の Auto の値 |
| 合成を受け付ける上限周波数の下限 `f_max ≥ √2·2^(1/3)·f_c` | この設計で導いた（遷移域の上端 `√2·f_c` が、低域 IR の平らな帯域の上端 `f_max·2^(−1/3)` に入る条件） | 下限ちょうどの `f_max` を受け付け、少し小さい値を断る（テスト 14） |

ほかに使った、広く知られた方法（原文とは照合していない）: FFT による畳み込みと、巡回の回り込みを避ける 0 詰め、実数の列 2 つを 1 つの複素数の列にまとめて FFT する方法、半コサインの窓（Early と Late の窓。既存の IR の末尾のフェードと同じ形）。

### 5.5 LF-Step 7 で実装に使った式（2026-12-08）

LF-Step 7 で足した式は、表示のためのもの（acoustic-model.md 8.13 節）で、IR は変えない。

| 式（acoustic-model.md 8.13 節） | 出典 | 製品のコードでの確かめ方 |
|---|---|---|
| 窓なし、0 詰めの DFT のレベル `20·log10|X[k]|`（`Δf ≤ 1 Hz`） | 広く知られた DFT の定義（原文とは照合していない） | 単位インパルスがどの周波数でも 0 dB、ビンの間隔が 1 Hz 以下、長い信号での長さ（`ModalSpectrumTests.cpp`） |
| 表示の点のパワーの平均 | この設計で決めた（区間の端を隣の点との幾何平均にする） | 平らなスペクトルで同じ値、区間に入るビンの平均（`WavePanelTests.cpp`） |
| 剛壁の連続のモード `f_m` と種類 | 8.6 節の連続系（R26、R25）。種類の分け方は広く使われるもの（原文とは照合していない） | 総当たりとの一致、400 Hz までの低い 200 個と全体の数、種類（`ModalSpectrumTests.cpp`） |
| ピークの山の高さ | R39（SciPy の定義を、窓を範囲全体にして写した） | 3 dB ちょうどは残し 2.999 dB は捨てる、左右の基準、範囲の端、平らな山（`ModalSpectrumTests.cpp`） |
| 放物線の頂点 | 広く知られた方法（原文とは照合していない） | 減衰する 2 つのモードの和で、頂点が DTFT を直接計算した最大と `Δf/10` 以内、レベルが 0.05 dB 以内（`ModalSpectrumTests.cpp`） |

依存は足していない。

### 5.6 LF-Step 7b で実装に使った式（2026-12-08）

LF-Step 7b で足した式は、聴き比べで鳴らす IR と、表示のための低域の減衰（acoustic-model.md 8.14 節）。新しい出典はない。

| 式（acoustic-model.md 8.14 節） | 出典 | 製品のコードでの確かめ方 |
|---|---|---|
| 低域だけの IR `w_e·x`、`(1 − w_e)·x` | 8.12 節の窓と低域の入力（この設計で決めた形。クロスオーバーの重みを掛けない、時刻 0 より前を捨てる、個別に正規化しない、は所有者の決定 2026-12-08） | 各部分の式（`float` の丸めの範囲）、60 ms までと 100 ms より後のビット単位の一致、チャンネルと時間の枠、断る条件（`HybridIrTests.cpp`）、プラグインで渡す IR との一致（`WaveAcousticsPluginTests.cpp`） |
| 低域の減衰の帯域（`f_m = 1000·10^(3k/10)`、`k = −5 … −1`。境 `f_m·10^(±0.15)`） | acoustic-model.md 2.2 節と 6 節の帯域の系列を下に延ばしたもの。重なりの形は 6 節の `analysisBandWeights`（この設計で決めた形） | 重みの二乗の和が 1、250 Hz と 500 Hz が 6 節の帯域とビット単位で同じ、125 Hz が 100 Hz より上で同じで 79 Hz より下で 0、表示する帯域の数（`AcousticAnalyzerTests.cpp`） |
| 減衰の EDC、T30、T20、EDT | R8、R20（6 節と同じ手順。照合していないことも同じ） | 指数減衰する雑音の 5 帯域で RT60 と合うこと、帯域の数を絞っても同じ値、途中で止まること（`AcousticAnalyzerTests.cpp`） |

依存は足していない。

### 5.7 LF-Step 7c で実装に使った式（2026-12-08）

LF-Step 7c で足した式は、表示のための音場の断面の記録（acoustic-model.md 8.15 節）で、IR は変えない。新しい出典はない。

| 式（acoustic-model.md 8.15 節） | 出典 | 製品のコードでの確かめ方 |
|---|---|---|
| ブロックの平均、断面、フレームのステップ | この設計で決めた（上限の値は所有者の決定 2026-12-08） | 計算をやり直して読んだ場との比較、上限とブロックの大きさ（`WaveFieldSliceTests.cpp`） |
| 連続の μ 則（`μ = 255`、0 の両側 127 段） | 広く知られた形（原文とは照合していない。ITU-T G.711 の折れ線の近似ではない）。しきい値の形と誤差の上限は、この設計で式から導いた | しきい値の前後、曲線にいちばん近い整数、誤差の上限、まとめて符号にする関数との一致（`WaveFieldSliceTests.cpp`） |
| 離散時間フーリエ変換の比 `L(f)` と、1 m の自由音場の基準 | 広く知られた DTFT の定義（原文とは照合していない）。基準は 8.3 節の自由音場の応答（R30、R27） | 毎ステップの和との比較（吸音の壁の部屋で 0.01 dB 未満）、剛壁の (1, 0, 0) のモードの節（`WaveFieldSliceTests.cpp`） |
| `D` ステップおきの和と `D` の選び方 | 標本化で周波数が重なる、広く知られた性質（原文とは照合していない）。`2.2·f_max` は 8.3 節の励振の阻止域 | `D` の値と、毎ステップの和との比較（`WaveFieldSliceTests.cpp`） |
| 最後の 1/10 の半周期の余弦のフェード | この設計で決めた形（フェードの効果は、剛壁の部屋の使い捨ての計測で確かめた。acoustic-model.md 8.15 節の 4） | 毎ステップの和（同じフェード）との比較（`WaveFieldSliceTests.cpp`） |
| 断面の周波数（モード 16 個と 1/6 オクターブの系列） | 8.13 節の 4 の連続のモード。系列はこの設計で決めた（所有者の決定 2026-12-08） | 系列とモードの値、立方体の重なり、モードの一覧との一致、上限を下げても前の部分が同じ（`WaveFieldSliceTests.cpp`） |

依存は足していない。
