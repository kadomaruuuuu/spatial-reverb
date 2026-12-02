# アーキテクチャ

状態: Step 0 で承認された設計（2026-12-02）。

## 1. リポジトリ構成

```
spatial-reverb/
├── CMakeLists.txt
├── CMakePresets.json
├── cmake/                  依存の取得（バージョン固定）、警告設定
├── core/                   音響シミュレーションのライブラリ（JUCE に依存しない）
│   ├── include/spatial/    公開ヘッダ
│   └── src/
├── plugin/                 JUCE プラグイン（DSP、スレッド管理、GUI）
│   └── src/
├── cli/                    オフライン検証用のコマンド（core だけに依存。Step 5）
├── tests/
│   ├── core/               物理演算と音響特性のテスト
│   ├── plugin/             DSP とプラグインのテスト
│   ├── sanitizers/         サニタイザが働いていることの確認
│   ├── support/            テストの補助（オーディオスレッド扱いの呼び出し、X サーバーへの問い合わせ）
│   └── bench/              パフォーマンス計測
├── scripts/                補助スクリプト（pluginval の取得と実行）
├── presets/                空間プリセット（JSON）
├── docs/
└── .github/workflows/
```

## 2. ビルドターゲット

| ターゲット | 種類 | 依存 |
|---|---|---|
| `spatial_core` | 静的ライブラリ | C++20 標準ライブラリのみ |
| `SpatialReverb` | JUCE プラグイン（VST3、Standalone） | `spatial_core`、JUCE |
| `spatial_cli` | 実行ファイル | `spatial_core` |
| `spatial_core_tests` | テスト | `spatial_core`、Catch2 |
| `spatial_plugin_tests` | テスト | プラグインのコード、JUCE、Catch2 |
| `spatial_bench` | ベンチマーク | 上記すべて |

`spatial_core` が JUCE のヘッダを含んでいないことは、JUCE なしでこのターゲットだけをビルドする CI ジョブで確かめる。

## 3. モジュール

### 3.1 core（名前空間 `spatial`）

| モジュール | 役割 | 主な入出力 |
|---|---|---|
| `Vec3` ほか数学 | ベクトル演算（`Vec3`）、レイと平面の交差（`Geometry`）、乱数（`RandomStream`。レイ番号から決まる乱数列）、帯域の定数（`FrequencyBands`）、帯域の重なり（`BandSplit`）、反射の向きとエネルギーの分け方（`Reflection`）、伝搬の時間と距離減衰（`Propagation`）、FFT（`Fft`）、IR の時間の原点と長さ（`IrTimeFrame`） | — |
| `AcousticMaterial` | 7 帯域の吸音係数、散乱係数、出典。プリセット材質の表 | — |
| `RoomModel` | 部屋の形と各面の材質。レイとの交差判定。体積、表面積 | レイ → 衝突点、面、法線 |
| `AcousticSource` | 音源の位置（向きは将来の指向性のために持つ） | — |
| `AcousticListener` | 聴取者の位置と向き（向きは `Orientation`、ヨー角とピッチ角）。到達方向 → 左右の重み（Step 5） | — |
| `Medium` | 気温と湿度 → 音速、帯域別の空気吸収（帯域の中の 32 個の純音の平均。acoustic-model.md 2.2 節）。レイトレーシング用には、経路長ごとの倍率の表 `AirAttenuationTable`（Step 4） | 経路長 → 帯域別のエネルギーの倍率 |
| `ImageSourceEngine` | 鏡像音源の列挙と、描画用の反射経路（Step 3） | 部屋、音源、聴取者 → 反射の一覧（面ごとの反射回数、経路長、時間、方向、帯域別の振幅）。鏡像 1 つ → 反射点の列 |
| `ReflectionRenderer` | 反射を分数遅延つきの FIR にして足し込む（Step 3。Step 5 で `ImpulseResponseGenerator` が使う） | 反射の一覧、サンプルレート、時間の原点と長さ → 直接音／初期反射の IR（モノラル） |
| `RayTracingEngine` | レイトレーシング | 同上＋設定 → エネルギーヒストグラム、描画用のレイの見本 |
| `ImpulseResponseGenerator` | 波形の生成 | 反射の一覧、ヒストグラム、サンプルレート → 直接音／初期反射／後期残響の IR |
| `AcousticAnalyzer` | EDC、RT60、EDT、C80 など | IR → 指標と信頼性の印 |
| `SimulationScene` | 上記の入力をまとめた値型（部屋、音源、聴取者、媒質、設定）。位置の制約を守る関数。JSON との変換 | Step 2 では部屋、音源、聴取者、媒質と位置の制約まで。設定と JSON は後の Step |
| `WavWriter` | 32 bit float の WAV 書き出し（CLI 用。数十行で書けるので外部ライブラリは使わない） | — |

`RoomModel` の交差判定は「レイ → 最も近い衝突（点、面の番号、法線、材質）」という関数 1 つにまとめる。ISM だけは直方体専用の列挙を使う。

進捗の通知とキャンセルは、`RayTracingEngine` などの関数に「続けてよいかを返す関数」と「進捗を受け取る関数」を引数で渡す形にする。core はスレッドの作り方を決めない（並列実行の単位＝レイのグループを計算する関数を公開し、どのスレッドで呼ぶかは呼び出し側が決める）。

### 3.2 plugin

| モジュール | 役割 |
|---|---|
| `PluginProcessor` | `juce::AudioProcessor`。パラメータ、状態の保存と復元、`processBlock` |
| `ConvolutionEngine` | コンボルバのスロットの管理、IR の切り替え、Early/Late のレベル（dsp-design.md） |
| `WetProcessor` | Pre-Delay、Low Cut、High Cut、Stereo Width、Mix、ゲイン |
| `SimulationManager` | 管理スレッド、スレッドプール、世代管理、キャンセル、結果の配布（threading-model.md） |
| `PresetManager` | 空間プリセットとユーザープリセットの読み書き |
| `PluginEditor` | GUI 全体 |
| `RoomViewport` | 空間エディタ（疑似 3D、上面、正面、側面） |
| `AnalysisPanel` | IR 波形、EDC、指標の表示 |

GUI は `SimulationManager` が公開する結果（読み取り専用）と、`SimulationScene` の編集操作だけを使う。音響計算のコードを直接呼ばない。

## 4. 依存の向き

```
PluginEditor ──▶ PluginProcessor ──▶ SimulationManager ──▶ spatial_core
     │                 │
     │                 └──▶ ConvolutionEngine / WetProcessor ──▶ JUCE DSP
     └──▶（結果の読み取り、シーンの編集）
spatial_cli ──▶ spatial_core
```

矢印の逆向きの依存は作らない。

## 5. 状態とプリセット

### 5.1 二種類の状態

| 種類 | 内容 | 保持の方法 |
|---|---|---|
| DSP パラメータ | Mix、ゲイン、Pre-Delay など 11 個 | `AudioProcessorValueTreeState`（ホストに公開、オートメーション対応） |
| 空間の状態 | `SimulationScene`（寸法、材質、位置、向き、気温、湿度、品質、IR の長さ、乱数シード、ISM の次数など） | プラグインの状態の中の `ValueTree`。ホストのパラメータにはしない（requirements.md 6.3 で決定） |

空間の状態はオートメーションの対象外である（2026-12-02 に決定）。DAW で部屋や位置の動きを記録して再生することはできない。

### 5.2 保存形式

`getStateInformation` は次の構造を XML にして書く。

```
SpatialReverbState  version="1"
├── Parameters      （APVTS の状態）
└── Scene           （SimulationScene。カスタム材質の数値も含む）
```

- `version` は状態の形式の番号。読み込み時に古い番号なら変換する。知らない新しい番号なら、読める項目だけ読んで残りは既定値にする。
- 材質は「プリセット材質の識別子」または「カスタム材質の数値一式」で保存する。プリセット材質の数値表を将来改訂しても、識別子で保存した状態は新しい表で鳴る。この挙動でよいかは Step 9 で決める（保存時の数値も併せて持つ案がある）。
- パラメータ ID と材質の識別子は英小文字とアンダースコアの固定文字列で、公開後は変えない。

### 5.3 プリセットファイル

空間プリセットは `Scene` の部分だけを JSON で持つ（DSP パラメータは含めない）。出荷時のプリセットはバイナリに埋め込み、ユーザープリセットは OS ごとのユーザーデータの場所（Linux: `~/.config/SpatialReverb/presets/`）に置く。エクスポートとインポートは同じ JSON ファイルの読み書きである。

JSON の読み書きは、core 側では手書きの小さな読み書き（項目が固定で少ないため）、plugin 側では `juce::JSON` を使う。core に JSON ライブラリを足すかどうかは Step 5（CLI）で項目数を見て決める。

## 6. 将来の拡張への配慮

過剰な抽象化を避けるため、初期バージョンで入れる「拡張の口」は次の 3 つだけにする。

1. **任意形状**: レイトレーシングは `RoomModel` の交差判定関数だけを使う。三角形メッシュ＋BVH の部屋は、この関数の別実装として足せる。遮蔽判定（衝突点から聴取点が見えるか）の呼び出し口も関数にしておく（直方体では常に真）。ISM は形状ごとの実装になる。
2. **True Stereo と直接音モード**: IR 生成の出力を「音源 × チャンネルの IR の組」とし、時刻の原点を引数にする。`ConvolutionEngine` は IR の行列を受け取る。
3. **コンボルバの差し替え**: `ConvolutionEngine` の公開インターフェースに JUCE の型を出さない。

GPU 計算、HRTF、指向性のための仕組みは今は入れない。
