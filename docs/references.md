# 参考資料と出典

状態: Step 1 時点（3 節の依存を Step 1 で確かめた）。「確認の状況」の列に、原文を読んで確かめたものと、まだ確かめていないものを分けて書く。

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

「記憶に基づく記載」とした式と数値は、該当する Step で原文と照合し、違いがあれば設計書を直す。経路の分け方と寄与の式（R2、R3）の照合は Step 4 の受け入れ条件に含める（acoustic-model.md 4.7 節）。照合が済んだら、この表の状況を更新する。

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
