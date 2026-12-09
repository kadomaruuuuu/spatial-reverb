# Spatial Reverb（仮称）

部屋の形、材質、音源と聴取者の位置から残響を計算して鳴らす、物理音響シミュレーション型のリバーブプラグイン。

録音されたインパルス応答を読み込むのではなく、画面上で作った直方体の部屋について、鏡像音源法（初期反射）と確率的音響レイトレーシング（後期残響）でインパルス応答を計算し、コンボリューションで畳み込む。

## 現在の状態

**版 1.1.0（LF-Step 8 で 1.0.0 から上げた。タグ `v1.1.0` はマージのあとで付ける）。Step 10（品質改善とリリース準備）まで承認済み。低域の波動音響シミュレーション（FDTD）を足す計画（LF-Step 0〜8）を進めている。FDTD の参照実装（LF-Step 1）、吸音の壁（LF-Step 2）、低域 IR の生成（LF-Step 3。CLI の `--wave-ir` で WAV に書ける）、幾何音響の IR との合成（LF-Step 4。CLI の `--crossover`）、計算の速さ（LF-Step 5）、予算の上限と Auto の縮退とキャッシュ（LF-Step 5b）、プラグインへの統合（LF-Step 6。初期値は Off）、画面の低域のタブ（LF-Step 7。設定、状態と理由、中止と再計算、周波数特性、モードの一覧、低域 IR の書き出し）、聴き比べと低域の減衰の表示（LF-Step 7b）、空間エディタの音場の断面（LF-Step 7c）まで作った。品質の検証（LF-Step 8。pluginval、REAPER での保存と書き出し、少ない CPU での計測、別の FDTD の実装（PFFDTD）との比較、試聴の WAV）を進めている。所有者の試聴と REAPER での確認のあと、低域の初期値は Off のまま、Manual 200 Hz と Auto も今のままにした（2026-12-09）。** ビルドの仕組み、テスト、CI がある。`core/` には、音響計算の部品（Step 2）、鏡像音源法による直接音と初期反射（Step 3）、レイトレーシング（Step 4）、後期残響の波形化、3 つの IR の組み立て、IR の分析、WAV の書き出し（Step 5）、ヘッドホン用の HRTF とスピーカー用のパンの切り替え（Step 5b）がある。

プラグイン（VST3、Standalone）は、画面で設定した直方体の部屋の IR を計算して畳み込み、11 個の DSP パラメータ（Mix、Pre-Delay、Early と Late のレベル、Low Cut、High Cut、Stereo Width など）を持つ（Step 6、7）。画面（Step 7）では、部屋の寸法、音源と聴取者の位置、材質、空気、品質、再生の方式（既定はスピーカー）、計算の詳細を変えられ、IR の波形、減衰曲線、帯域ごとの RT60 などの分析と、計算の状態を見られる。中央の空間エディタ（Step 8）では、部屋を疑似 3D、上面、正面、側面で表示し、計算した直接音、初期反射の経路、レイの見本を描く。音源と聴取者はドラッグで動かせ（疑似 3D では Shift で高さ）、ドラッグ中は Draft の IR で音が付いてくる。面をクリックすると材質を選べる。ヘッダでは、出荷時の空間プリセット 9 種（Vocal Booth から Gymnasium まで。試聴用の IR の部屋 01〜09）を選び、いまの空間をユーザーのプリセットとして保存し、プリセットのファイル（JSON）を読み込める（Step 9）。最初の部屋は Studio Live Room（試聴用の 03。Normal、IR 2 秒）。DAW のプロジェクトには、DSP パラメータ、空間の設定のすべて、最後に選んだプリセット、空間エディタの表示を保存する。右の音響分析パネルの「低域」のタブでは、低域を波動音響（FDTD）で計算して合成する機能を On にし、クロスオーバー、計算の状態、周波数特性、低域の減衰、モードの一覧を見られる。鳴らす IR を、合成、幾何音響だけ、低域だけに切り替えて聴き比べられる（LF-Step 7、7b。[docs/user-guide.md](docs/user-guide.md) 3.5 節）。CLI では、任意の直方体の部屋の IR を WAV に書き出して聴ける。

使い方は [docs/user-guide.md](docs/user-guide.md) にある。

## CLI

```sh
build/release/cli/spatial_cli --room 20,14,8 --material wood --floor carpet --ceiling plasterboard \
    --scattering 0.4 --source 10,3,1.5 --listener 8,10,1.5 --length 3 --output hall.wav
```

直方体の部屋の IR（既定は初期反射＋後期残響のステレオ、48 kHz、32 bit float）を書き、帯域ごとの T30、T20、EDT、C80 などの表を出す。ステレオの既定はヘッドホン用（KEMAR のダミーヘッドの HRTF）で、`--playback speakers` でスピーカー用（時間差のないパン。分離度は `--separation`）になる。直接音を含める `--direct`、3 つを別ファイルにする `--split`、品質の `--quality draft|normal|high|ultra` などは `--help` を見る。材質の識別子は `--list-materials`。`--report-json FILE` を付けると、部屋の条件、鏡像音源の一覧、分析の値を JSON にも書く。試聴用の IR 一式は `scripts/render-listening-irs.sh` で作る。別の実装（pyroomacoustics）との比べ方と結果は [docs/validation.md](docs/validation.md)。

`--wave-ir FILE.wav` を足すと、同じ部屋の低域 IR を、FDTD（波動音響のシミュレーション）で計算してもう 1 つの WAV に書く（直接音を引いたもの。上の IR とは合成しない。チャンネル、長さ、サンプルレートは上と同じ）。帯域の上端は `--wave-max-frequency`（既定 400 Hz。サンプルレートの半分以下）、格子の細かさは `--wave-points-per-wavelength`（既定 8）で決める。既定では 1 スレッドで計算し、時間は部屋の体積と上端の 4 乗に比例して増える（既定の 10 × 8 × 4 m・400 Hz・2 秒で 5〜6 秒。[docs/performance.md](docs/performance.md) 18 節）。`--wave-threads N` で、N 本のスレッドで計算する（1〜256。結果はスレッドの数によらず同じで、時間だけが変わる）。表には、格子、参照解、壁の当てはめの誤差、時刻 0 より前に切った量、末尾の減衰（IR の長さが足りないときはその知らせ）が出る。作り方は [docs/acoustic-model.md](docs/acoustic-model.md) 8.11 節、制約は [docs/known-limitations.md](docs/known-limitations.md) 2.13 節。

`--crossover auto|HZ` を足すと、クロスオーバー周波数より下を FDTD の低域 IR、上を幾何音響の IR にした合成の IR（ハイブリッド IR）を書く。書き出す WAV（`--split` の初期反射と後期残響を含む）、分析の表、JSON が合成の IR のものになる。`auto` は部屋のシュレーダー周波数の 2 倍で、どちらも 80〜500 Hz に収める。低域 IR の上端は、`--wave-max-frequency` を付けなければクロスオーバーの 2 倍になる（クロスオーバーの 1.782 倍より低い値は受け付けない）。表には、クロスオーバー、遷移域、時刻 0 より前で切った量と末尾で落とした量、切った量の印（和の全チャンネルの最大が 1 % を超えたとき。暫定の目安）が加わる。作り方は [docs/acoustic-model.md](docs/acoustic-model.md) 8.12 節、制約は [docs/known-limitations.md](docs/known-limitations.md) 2.14 節。後期残響は、既定ではエネルギー相補の重みで合成する（所有者の決定。[docs/hybrid-ir-design.md](docs/hybrid-ir-design.md) 5.8 節）。`--late-weight amplitude` を足すと、振幅相補の重みで合成する（比較用）。試聴用のスクリプトにも `--crossover` がある（部屋ごとに、幾何音響だけと合成の 2 つを同じゲインで書く。`--amplitude-late` を足すと、後期残響を振幅相補にした合成も同じゲインで書く。`--crossover 200,auto` のようにカンマで区切ると、値ごとの合成を同じゲインで書く。`--wave-over-budget` と `--wave-threads` も渡せる）。

低域の計算は、始める前に見積もり、予算（更新の回数 3 × 10¹⁰ 回、メモリ 512 MiB）を超えるなら計算しない。`--crossover auto` は、`--wave-max-frequency` を付けなければ、予算に収まるまでクロスオーバーを 1/24 オクターブずつ 80 Hz まで下げる（下げた値と理由が表に出る。80 Hz でも収まらなければ、幾何音響だけの IR を書く）。そのほか（`--crossover HZ`、`--wave-max-frequency`、`--wave-ir` だけ）は値を変えず、見積もりを出して止まる（終了コード 2）。`--wave-over-budget` を足すと、更新の回数の上限を超えても計算する（メモリの上限は超えない）。表には見積もりと予算の行が加わる。決め方は [docs/wave-acoustics-design.md](docs/wave-acoustics-design.md) 6.2 節、制約は [docs/known-limitations.md](docs/known-limitations.md) 2.16 節。

## ドキュメント

| 文書 | 内容 |
|---|---|
| [docs/user-guide.md](docs/user-guide.md) | 使い方（入れ方、画面、プリセット、パラメータ、品質、制約） |
| [docs/requirements.md](docs/requirements.md) | 要件、Step 0 で決めたこと、仕様への指摘と未決事項 |
| [docs/architecture.md](docs/architecture.md) | リポジトリ構成、モジュール、状態とプリセット |
| [docs/acoustic-model.md](docs/acoustic-model.md) | 音響計算の方式、数式、単位、IR の作り方 |
| [docs/dsp-design.md](docs/dsp-design.md) | コンボリューション、IR の切り替え、遅延、パラメータ |
| [docs/threading-model.md](docs/threading-model.md) | スレッド、世代管理、キャンセル、ライフサイクル |
| [docs/gui-design.md](docs/gui-design.md) | 画面の構成（Step 7〜9 で作った画面の説明を含む） |
| [docs/test-strategy.md](docs/test-strategy.md) | テストの方針と項目 |
| [docs/performance.md](docs/performance.md) | 計測環境、試算、計測計画、計測結果 |
| [docs/development-plan.md](docs/development-plan.md) | Step の一覧、Step ごとの計画、技術的リスク |
| [docs/known-limitations.md](docs/known-limitations.md) | モデルの限界と近似 |
| [docs/validation.md](docs/validation.md) | 別の実装（pyroomacoustics）との比較 |
| [docs/wave-acoustics-design.md](docs/wave-acoustics-design.md) | 低域の波動音響シミュレーション（FDTD）の設計。LF-Step 7c（画面の低域のタブ、聴き比べ、低域の減衰の表示、音場の断面）まで実装した。数値スキーム、境界条件、ハイブリッド合成、検証、計算量の 5 つの文書をここから指す |
| [docs/references.md](docs/references.md) | 出典（材質データを含む）、ライセンス |

## ビルド

```sh
cmake --preset release
cmake --build --preset release
ctest --preset release
```

できるもの: `build/release/plugin/SpatialReverb_artefacts/Release/VST3/Spatial Reverb.vst3` と `build/release/plugin/SpatialReverb_artefacts/Release/Standalone/Spatial Reverb`。
必要なもの、プリセットの一覧、手元のソースを使う方法、pluginval の実行は [CLAUDE.md](CLAUDE.md) の「ビルドとテスト」にある。

## 自分の PC に入れる（Linux）

```sh
scripts/install-local.sh
```

release のビルドの VST3 を `~/.vst3/Spatial Reverb.vst3` に、Standalone を `~/.local/bin/spatial-reverb` に写す（置き場所は環境変数 `SPATIAL_VST3_DIR` と `SPATIAL_BIN_DIR` で変えられる。引数でビルドのフォルダを指定できる）。前にあったもの（開発中の `build/release` へのシンボリックリンクを含む）は置き換える。入れたあとは、ビルドし直しても DAW が読むプラグインは変わらないので、もう一度スクリプトを実行する。ビルドには RIEC の HRTF のデータが入るので、入れたファイルも他人に渡さない。構成のときに、RIEC HRTF データベースの SOFA ファイル（約 4.8 MB）を取得し、HDF5 の `h5dump` で読む（[docs/references.md](docs/references.md) の 3 節）。

## 技術構成

C++20、JUCE 9.0.6、Catch2 v3.16.1、CMake（3.25 以上）と Ninja。VST3 と Standalone。対象は Linux、Windows、macOS。Linux は自前のランナーの CI（Pull Request のたびと、手で起動したとき）で、Windows と macOS は GitHub のランナーで手で起動したときだけ、ビルドとテストをする（`.github/workflows/cross-platform.yml`）。実機の DAW で確かめたのは Linux の REAPER だけ。

## ライセンス

配布しない方針（[docs/requirements.md](docs/requirements.md) の 6.6 節）。リポジトリは非公開。ビルドには、利用条件で手を加えたデータの公開が禁じられている RIEC の HRTF のデータが入るので、ビルドしたものも他人に渡さない。
