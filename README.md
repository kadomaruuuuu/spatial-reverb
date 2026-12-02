# Spatial Reverb（仮称）

部屋の形、材質、音源と聴取者の位置から残響を計算して鳴らす、物理音響シミュレーション型のリバーブプラグイン。

録音されたインパルス応答を読み込むのではなく、画面上で作った直方体の部屋について、鏡像音源法（初期反射）と確率的音響レイトレーシング（後期残響）でインパルス応答を計算し、コンボリューションで畳み込む。

## 現在の状態

**Step 0（要件定義と基本設計）が終わり、設計レビュー待ち。** 製品のコードはまだない。ビルドできるものもない。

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
| [docs/performance.md](docs/performance.md) | 計測環境、試算、計測計画 |
| [docs/development-plan.md](docs/development-plan.md) | Step の一覧、Step 1 の計画、技術的リスク |
| [docs/known-limitations.md](docs/known-limitations.md) | モデルの限界と近似 |
| [docs/references.md](docs/references.md) | 出典、ライセンス |

レビューでは、まず requirements.md の 6 節（仕様への指摘）と development-plan.md の 4 節（リスク）を見てほしい。

## 技術構成（予定）

C++20、JUCE 9.0.6、CMake、Catch2 v3。VST3 と Standalone。Linux、Windows、macOS。

## ライセンス

配布しない方針（[docs/requirements.md](docs/requirements.md) の 6.6 節）。リポジトリは非公開。
