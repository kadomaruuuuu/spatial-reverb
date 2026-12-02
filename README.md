# Spatial Reverb（仮称）

部屋の形、材質、音源と聴取者の位置から残響を計算して鳴らす、物理音響シミュレーション型のリバーブプラグイン。

録音されたインパルス応答を読み込むのではなく、画面上で作った直方体の部屋について、鏡像音源法（初期反射）と確率的音響レイトレーシング（後期残響）でインパルス応答を計算し、コンボリューションで畳み込む。

## 現在の状態

**Step 2（音響シミュレーション基盤）まで承認済み。Step 3（初期反射エンジン）はレビュー待ち。** ビルドの仕組み、テスト、CI と、入力をそのまま出すだけのプラグイン（VST3、Standalone）がある。Step 2 で、音響計算の部品（部屋と交差判定、出典つきの材質表、空気の音速と吸収、反射、乱数、位置の制約）を `core/` に入れた。Step 3 で、鏡像音源法による直接音と初期反射の計算と、初期反射のインパルス応答（モノラル）の生成を入れた。後期残響（レイトレーシング）と、プラグインでの畳み込みはまだない。

## ドキュメント

| 文書 | 内容 |
|---|---|
| [docs/requirements.md](docs/requirements.md) | 要件、Step 0 で決めたこと、仕様への指摘と未決事項 |
| [docs/architecture.md](docs/architecture.md) | リポジトリ構成、モジュール、状態とプリセット |
| [docs/acoustic-model.md](docs/acoustic-model.md) | 音響計算の方式、数式、単位、IR の作り方 |
| [docs/dsp-design.md](docs/dsp-design.md) | コンボリューション、IR の切り替え、遅延、パラメータ |
| [docs/threading-model.md](docs/threading-model.md) | スレッド、世代管理、キャンセル、ライフサイクル |
| [docs/gui-design.md](docs/gui-design.md) | 画面の構成 |
| [docs/test-strategy.md](docs/test-strategy.md) | テストの方針と項目 |
| [docs/performance.md](docs/performance.md) | 計測環境、試算、計測計画、計測結果 |
| [docs/development-plan.md](docs/development-plan.md) | Step の一覧、Step ごとの計画、技術的リスク |
| [docs/known-limitations.md](docs/known-limitations.md) | モデルの限界と近似 |
| [docs/references.md](docs/references.md) | 出典（材質データを含む）、ライセンス |

## ビルド

```sh
cmake --preset release
cmake --build --preset release
ctest --preset release
```

できるもの: `build/release/plugin/SpatialReverb_artefacts/Release/VST3/Spatial Reverb.vst3` と `build/release/plugin/SpatialReverb_artefacts/Release/Standalone/Spatial Reverb`。
必要なもの、プリセットの一覧、手元のソースを使う方法、pluginval の実行は [CLAUDE.md](CLAUDE.md) の「ビルドとテスト」にある。

## 技術構成

C++20、JUCE 9.0.6、Catch2 v3.16.1、CMake（3.25 以上）と Ninja。VST3 と Standalone。対象は Linux、Windows、macOS で、いまビルドとテストをしているのは Linux だけ。

## ライセンス

配布しない方針（[docs/requirements.md](docs/requirements.md) の 6.6 節）。リポジトリは非公開。
