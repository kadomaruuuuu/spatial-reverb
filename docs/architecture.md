# アーキテクチャ

状態: Step 0 で承認された設計（2026-12-02）。各 Step で実装したモジュールを書き足した。Step 5b でヘッドホン用の HRTF（`hrtf/`、`Hrtf`、再生の方式の切り替え）を足した。Step 6 でプラグインのコンボリューションリバーブ（3.3 節の表の上から 4 つと、`SimulationSettings`、`RayTracingPool`）を足した。Step 7 で基本の画面（`PluginEditor`、`AnalysisPanel` ほか。3.3 節）を足した。Step 8 で空間エディタ（`RoomViewport`、`RoomViewGeometry`、`DisplayPaths`。3.3 節）を足した。Step 9 でプリセットと状態の保存（`PresetManager`、`SpaceState`、`PluginState`、`PresetBar`。3.3 節、5 節）を足した。LF-Step 1 で、低域の波動音響シミュレーションの剛壁の FDTD（3.1 節の表の下の 6 つ）と、4 つ目の拡張の口（6 節）を足した。LF-Step 6 で、低域をプラグインに入れる部品（3.1 節の `WaveAcousticsEngine`、3.3 節の `WaveSimulationGate`）を足した。LF-Step 7 で、音響分析パネルの低域のタブ（`WavePanel`、`WaveDisplay`、`WaveDescription`。3.3 節）を足した。LF-Step 7c で、音場の断面の記録（`FdtdSliceRecorder`）と、空間エディタの音場（`WaveFieldView`。3.3 節）を足した。

## 1. リポジトリ構成

```
spatial-reverb/
├── CMakeLists.txt
├── CMakePresets.json
├── cmake/                  依存の取得（バージョン固定）、HRTF のデータの取得と取り出し（Step 5b）、警告設定
├── core/                   音響シミュレーションのライブラリ（JUCE に依存しない）
│   ├── include/spatial/    公開ヘッダ
│   └── src/
├── plugin/                 JUCE プラグイン（DSP、スレッド管理、GUI）
│   └── src/
├── hrtf/                   埋め込む HRTF のデータ（spatial_hrtf_data。Step 5b。データそのものは構成のときに取得し、Git には入れない）
│   ├── include/spatial/    RiecKemar080.h（埋め込んだ測定を読む関数）
│   ├── src/
│   └── tools/              バイト列を C++ の配列にする道具（EmbedBytes、標準ライブラリだけ）
├── cli/                    オフライン検証用のコマンド（core と HRTF のデータだけに依存。Step 5）
│   └── src/                オプションの読み取り（spatial_cli_options）と main
├── tests/
│   ├── core/               物理演算と音響特性のテスト
│   ├── plugin/             DSP とプラグインのテスト
│   ├── cli/                CLI のオプションのテスト
│   ├── hrtf/               埋め込んだ HRTF のデータのテスト（Step 5b）
│   ├── sanitizers/         サニタイザが働いていることの確認
│   ├── support/            テストの補助（オーディオスレッド扱いの呼び出し、X サーバーへの問い合わせ）
│   └── bench/              パフォーマンス計測
├── scripts/                補助スクリプト（pluginval の取得と実行、手元のソースの確認、試聴用の IR の書き出し）
├── presets/                出荷時の空間プリセット（JSON。9 個。プラグインに埋め込む。Step 9）
├── docs/
└── .github/workflows/
```

## 2. ビルドターゲット

| ターゲット | 種類 | 依存 |
|---|---|---|
| `spatial_core` | 静的ライブラリ | C++20 標準ライブラリのみ（LF-Step 5 から、FDTD のスレッドのために `Threads::Threads` をリンクする） |
| `SpatialReverb` | JUCE プラグイン（VST3、Standalone） | `spatial_core`、JUCE |
| `spatial_embed_bytes` | 実行ファイル（ビルドのときだけ使う道具。`hrtf/tools/EmbedBytes.cpp`） | C++20 標準ライブラリのみ |
| `spatial_hrtf_data` | 静的ライブラリ（RIEC の被験者 080 の測定をバイト列として埋め込み、`HrirMeasurement` として返す。Step 5b） | `spatial_core`。構成のときに取り出したファイル（references.md 3 節） |
| `spatial_cli_options` | 静的ライブラリ（CLI のオプションの読み取りとシーンの組み立て。テストのために分けた） | `spatial_core` |
| `spatial_cli` | 実行ファイル | `spatial_cli_options`、`spatial_hrtf_data`、スレッド（`std::thread`） |
| `spatial_core_tests` | テスト | `spatial_core`、Catch2 |
| `spatial_cli_tests` | テスト | `spatial_cli_options`、Catch2 |
| `spatial_hrtf_tests` | テスト | `spatial_hrtf_data`、Catch2 |
| `spatial_plugin_code` | INTERFACE ライブラリ（プラグインのソースの一覧。プラグインとテストが同じコードを同じ JUCE の設定でビルドするため） | `spatial_core`、`spatial_hrtf_data`（Step 6 から）、JUCE |
| `spatial_plugin_tests` | テスト | プラグインのコード、JUCE、Catch2 |
| `spatial_core_bench` | ベンチマークと計測の報告（ctest では動かさない） | `spatial_core`、`spatial_hrtf_data`、Catch2 |
| `spatial_plugin_bench` | プラグインの計測の報告（ctest では動かさない。Step 6） | プラグインのコード、JUCE、Catch2 |

`spatial_cli` と `spatial_hrtf_data` は JUCE に依存しないので、`core-only` の構成でもビルドされる。

HRTF のデータは `spatial_core` に入れない。core は測定（`HrirMeasurement`）を受け取って準備する関数だけを持ち、データを含むのは `spatial_hrtf_data` をリンクしたプログラムだけである。データを含むビルドは他人に渡さない（requirements.md 6.6 節）。プラグインは Step 6 から `spatial_hrtf_data` をリンクしている（`plugin/CMakeLists.txt`）。したがって、Step 6 からのプラグインのビルド（VST3、Standalone）は他人に渡さない。

`spatial_core` が JUCE のヘッダを含んでいないことは、JUCE なしでこのターゲットだけをビルドする CI ジョブで確かめる。

## 3. モジュール

### 3.1 core（名前空間 `spatial`）

| モジュール | 役割 | 主な入出力 |
|---|---|---|
| `Vec3` ほか数学 | ベクトル演算（`Vec3`）、レイと平面の交差（`Geometry`）、乱数（`RandomStream`。レイ番号から決まる乱数列）、帯域の定数（`FrequencyBands`）、帯域の重なり（`BandSplit`）、反射の向きとエネルギーの分け方（`Reflection`）、伝搬の時間と距離減衰（`Propagation`）、FFT（`Fft`）、IR の時間の原点と長さ（`IrTimeFrame`） | — |
| `AcousticMaterial` | 7 帯域の吸音係数、散乱係数、出典。プリセット材質の表 | — |
| `RoomModel` | 部屋の形と各面の材質。レイとの交差判定。体積、表面積 | レイ → 衝突点、面、法線 |
| `AcousticSource` | 音源の位置（向きは将来の指向性のために持つ） | — |
| `AcousticListener` | 聴取者の位置と向き（向きは `Orientation`、ヨー角とピッチ角）。到達方向 → 左右の重み（Step 4） | — |
| `Medium` | 気温と湿度 → 音速、帯域別の空気吸収（帯域の中の 32 個の純音の平均。acoustic-model.md 2.2 節）。レイトレーシング用には、経路長ごとの倍率の表 `AirAttenuationTable`（Step 4） | 経路長 → 帯域別のエネルギーの倍率 |
| `ImageSourceEngine` | 鏡像音源の列挙と、描画用の反射経路（Step 3） | 部屋、音源、聴取者 → 反射の一覧（面ごとの反射回数、経路長、時間、方向、帯域別の振幅）。鏡像 1 つ → 反射点の列 |
| `ReflectionRenderer` | 反射を分数遅延つきの FIR にして足し込む（Step 3）。左右への分け方（Step 5）。ヘッドホン用は FIR に HRIR を畳み込む（Step 5b） | 反射の一覧、サンプルレート、時間の原点と長さ（、左耳の向きと分離度。ヘッドホン用は聴取者の向きと準備した HRTF）→ 直接音／初期反射の IR（モノラル、左、右） |
| `Hrtf` | HRTF の準備（Step 5b。acoustic-model.md 5.3.2）: 測定の確かめ、左耳から右耳、立体角、拡散音場の等化、共通の遅れ、コヒーレンス、標本化周波数の変換、いちばん近い方向 | 測定（`HrirMeasurement`）、IR のサンプルレート → 準備した HRTF（`BinauralHrtf`）。到達方向 → 方向の番号 |
| `RayTracingEngine` | レイトレーシング | 同上＋設定 → エネルギーヒストグラム、描画用のレイの見本 |
| `LateReverb` | 後期残響の波形（Step 5。acoustic-model.md 5.4 節）: ポアソン分布のパルス列、帯域分割、包絡 | ヒストグラム、部屋の体積、サンプルレート、シード（、左右のエネルギーの取り方と左右の相関。Step 5b）→ 後期残響の IR（モノラル、左、右）と統計 |
| `ImpulseResponseGenerator` | 波形の生成（Step 5。鏡像音源の列挙、`ReflectionRenderer`、`LateReverb` を呼ぶ）。再生の方式（`PlaybackMode`。スピーカー用とヘッドホン用、Step 5b）で左右の作り方を選ぶ | シーン、レイトレーシングの設定とヒストグラム、サンプルレート、再生の方式と準備した HRTF → 直接音／初期反射／後期残響の IR（3 チャンネル） |
| `AcousticAnalyzer` | EDC、RT60（T30、T20）、EDT、C80、直接音と残響音の比、1/3 オクターブのスペクトル、Sabine 式と Eyring 式（Step 5） | IR → 指標（測れない値は空） |
| `SimulationScene` | 上記の入力をまとめた値型（部屋、音源、聴取者、媒質、設定）。位置の制約を守る関数。JSON との変換 | Step 2 では部屋、音源、聴取者、媒質と位置の制約まで。設定と JSON は後の Step（Step 5 の CLI はコマンドの引数でシーンを受け取り、JSON は使わない） |
| `WavWriter` | 32 bit float の WAV 書き出し（Step 5。CLI 用。数十行で書けるので外部ライブラリは使わない） | チャンネルの波形、サンプルレート → WAV のバイト列、ファイル |
| `FdtdGrid` | 低域の FDTD の格子（LF-Step 1。acoustic-model.md 8.1 節）: 軸ごとの格子数と間隔、時間刻み、安定条件、セルの中心、点を囲む 8 セルの重み（壁の外は鏡像）、分散関係からの位相速度 | 部屋の寸法、音速、上限周波数、1 波長あたりの点数（または格子数と時間刻み）→ 格子（作れなければ空） |
| `FdtdSolver` | 7 点の更新（LF-Step 1。倍精度、1 スレッド）、吸音の壁（LF-Step 2）、離散のエネルギー（壁に蓄えた分を含む）、`runFdtd`（音源を入れて受音点を記録する。中断と進捗は `RayTracingEngine` と同じ形）。LF-Step 5 からは参照実装で、テストで比べる相手（入口は `FdtdParallelSolver` を使う） | 格子、6 面のアドミタンス（既定は剛壁）、音源、受音点、ステップ数 → 受音点ごとの時系列 |
| `FdtdParallelSolver` | 入口が使うソルバー（LF-Step 5。fdtd-numerical-scheme.md 15 節）: `FdtdSolver` と同じ式で、壁のセルの並べ方とループを組み替え、計算ごとに作るスレッドで z の板と壁のセルの範囲に分けて計算する。結果は `FdtdSolver` とビット単位で同じ。`runFdtdParallel` | `FdtdSolver` と同じものとスレッドの数 → 受音点ごとの時系列 |
| `FdtdBoundaryCondition` | 吸音の壁に接するセルの更新、枝の状態、壁に蓄えたエネルギー（LF-Step 2。acoustic-model.md 8.9 節）。`FdtdSolver` の中で使う | 格子、6 面のアドミタンス、音圧の場 → 壁際のセルの音圧 |
| `AcousticImpedanceModel` | 拡散入射の吸音率、その逆算、材質の吸音率への回路の当てはめと、前提と誤差の記録（LF-Step 2。acoustic-model.md 8.10 節） | 材質の吸音率、上限周波数、時間刻み → アドミタンスと当てはめの記録（作れなければ空） |
| `AcousticExcitation` | 点音源の係数 `4πc²Δt²/V`、8 セルへの配分、励振（直流に零点を 2 つ持つ帯域制限パルス。LF-Step 3 で正式な形にした） | 格子、位置、`s^n` の列 |
| `AcousticReceiver` | 受音点の線形補間の重みと読み出し | 格子、位置、音圧の場 → 音圧 |
| `ModalAnalyzer` | 剛壁の直方体の連続系と離散系のモードの周波数、モードの一覧、スペクトルのピークの検出。LF-Step 7 で、格子なしの連続のモードの一覧（種類つき）、レベルのスペクトル、山の高さで選ぶピークを足した（画面の低域のタブ用。acoustic-model.md 8.13 節） | 格子（部屋）、モードの番号 → 周波数。時系列 → ピークの周波数 |
| `WaveField` | 低域の波動音響の入口（6 節の 4。LF-Step 1。LF-Step 2 で 6 面の材質と壁の作り方の記録を、LF-Step 3 で自由音場の参照解を足した）。LF-Step 5b で予算（`WaveFieldBudget`）と見積もり（`estimateWaveField`）を足した（wave-acoustics-design.md 6 節）。LF-Step 7c で、要求に音場の断面（`WaveFieldSliceRequest`）を、結果にその記録（`WaveFieldSlices`）を足した（acoustic-model.md 8.15 節。記録は `FdtdSliceRecorder`） | `WaveFieldRequest` → `WaveFieldResult`（作れない要求と予算を超える要求では空）。`WaveFieldRequest` → 見積もり（格子、ステップ数、更新の回数、メモリ、予算の判定） |
| `WaveImpulseResponseGenerator` | 低域 IR の生成（LF-Step 3。acoustic-model.md 8.11 節）: 受音点（中央と左右）、参照解の引き算、励振の除去と帯域の重み、時刻合わせとサンプルレートの変換、末尾の処理、結果の記録。LF-Step 5b で、キャッシュを通す `generateCachedWaveImpulseResponse` を足した | シーン、低域の設定 → 3 チャンネルの低域 IR と記録（作れなければ受け付けない） |
| `SimulationCache` | 低域の計算の結果のキャッシュ（LF-Step 5b。wave-acoustics-design.md 7 節）。要求をキーに結果を持ち、件数とバイト数の上限を超えたら、いちばん長く使っていない結果から捨てる。メモリの中だけで、ロックを持たない | 要求 → 保存済みの結果（なければ空） |
| `CrossoverFrequencyEstimator` | Auto のクロスオーバー周波数の推定と範囲（LF-Step 4）。LF-Step 5b で、予算に収まるまで 1/24 オクターブずつ下げる縮退（`fitCrossoverToBudget`）を足した | 部屋、媒質 → `f_c`。シーン、低域の設定、`f_c` → 予算に収まる `f_c`（なければ幾何音響だけ） |
| `WaveAcousticsEngine` | プラグインが使う低域の入口（LF-Step 6。wave-acoustics-design.md 4.2、8 節）: 低域の設定（`WaveAcousticsSettings`）から、Manual の予算の確認か Auto の推定と縮退で計画を立て、キャッシュを通して低域 IR を作り、幾何音響の IR と合成する。幾何音響だけに戻すときは理由を記録する（`WaveAcousticsReport`）。キャッシュを 1 つ持ち、ロックを持たない | シーン、IR の長さ、低域の設定、サンプルレート → 計画。計画、幾何音響の IR → ハイブリッド IR か幾何音響の IR と報告 |

`RoomModel` の交差判定は「レイ → 最も近い衝突（点、面の番号、法線、材質）」という関数 1 つにまとめる。ISM だけは直方体専用の列挙を使う。

進捗の通知とキャンセルは、`RayTracingEngine` などの関数に「続けてよいかを返す関数」と「進捗を受け取る関数」を引数で渡す形にする。core はスレッドの作り方を決めない（並列実行の単位＝レイのグループを計算する関数を公開し、どのスレッドで呼ぶかは呼び出し側が決める）。

例外は低域の FDTD だけである（LF-Step 5。所有者の決定、2026-12-07）。`FdtdParallelSolver` は、計算ごとに要求された数のスレッドを core の中で作り、ステップごとに待ち合わせ（`SpinYieldBarrier`。回ってから yield する。2026-12-07 に `std::barrier` から変えた。fdtd-numerical-scheme.md 15.4 節）、計算が終わるか中断されたら止める。1 ステップが短く、すべてのスレッドが毎ステップ待ち合わせる計算なので、呼び出し側のプールに仕事として渡す形にはしなかった（wave-acoustics-design.md 8 節）。スレッドの数は要求に入れ、既定は 1（呼び出したスレッドだけ）。中断と進捗の関数は、呼び出したスレッドで呼ぶ。

### 3.2 cli（Step 5）

`spatial_cli` は、コマンドの引数でシーン（部屋の寸法、6 面の材質、音源と聴取者の位置と向き、気温と湿度）と設定（品質かレイ数、反射回数の上限、ISM の次数、IR の長さ、サンプルレート、シード、再生の方式、分離度）を受け取り、IR を 32 bit float の WAV に書き、分析の結果を表で出す。使い方は `spatial_cli --help` と README。

- 位置は `applyPositionConstraints` を通す（動かしたら知らせる）。聴取者の向きを指定しなければ、音源の方を向く（水平）。
- レイトレーシングは、32 のレイのグループを `std::thread` のワーカー（既定は CPU のスレッドの数）で分けて計算し、グループごとの結果を `RayGroupAccumulator` で足す（足す順はグループの番号順なので、スレッドの数によらず同じ結果）。プラグインのスレッドプール（Step 6）とは別の、簡単な実装である。
- 再生の方式（Step 5b）: `--playback headphones`（既定）では、埋め込んだ HRTF を IR のサンプルレートで準備してから IR を作る。`--playback speakers` では HRTF を使わず、`--separation` の分離度でパンする。
- 書き出すもの: 既定は Wet（初期反射＋後期残響）のステレオ。`--direct` で直接音を含め、`--split` で直接音、初期反射、後期残響を別ファイルにし、`--mono` でモノラルにする。
- 終了コード: 0 は成功、1 は計算か書き出しの失敗、2 は引数の誤り（LF-Step 5b から、低域の計算が予算を超えたときを含む。`--wave-over-budget` で更新の回数の上限だけを外せる）。

### 3.3 plugin

| モジュール | 役割 |
|---|---|
| `PluginProcessor` | `juce::AudioProcessor`。パラメータ、状態の保存と復元、`processBlock` |
| `ConvolutionEngine` | コンボルバのスロットの管理、IR の切り替え、Early/Late のレベル（dsp-design.md） |
| `WetProcessor` | Pre-Delay、Low Cut、High Cut、Stereo Width、Mix、ゲイン |
| `SimulationManager` | 管理スレッド、スレッドプール、世代管理、キャンセル、結果の配布（threading-model.md）。LF-Step 6 から、低域の計算（順番待ちと計算の段階）と合成も行う |
| `WaveSimulationGate` | プロセスの中で低域の計算を 1 つずつにする順番待ち（LF-Step 6。threading-model.md 1 節）。頼んだ順に順番を渡し、待つ側は止める関数で列を離れられる |
| `PresetManager` | 空間プリセットとユーザープリセットの読み書き |
| `PluginEditor` | GUI 全体 |
| `RoomViewport` | 空間エディタ（疑似 3D、上面、正面、側面） |
| `AnalysisPanel` | IR 波形、EDC、指標の表示。LF-Step 7 から「音響分析 | 低域」のタブ |
| `WavePanel` | 低域のタブ（LF-Step 7。gui-design.md 12 節） |

GUI は `SimulationManager` が公開する結果（読み取り専用）と、`SimulationScene` の編集操作だけを使う。音響計算のコードを直接呼ばない。

Step 6 で作ったもの（`plugin/src/`）:

| ファイル | 内容 |
|---|---|
| `PluginProcessor.{h,cpp}` | 11 個の DSP パラメータ（dsp-design.md 5 節）、Bypass をホストのバイパスに、状態の保存と復元（パラメータだけ）、オフラインの待機の段 2 と段 3（threading-model.md 5 節）、テール = IR の長さ + Pre-Delay |
| `WetProcessor.{h,cpp}` | Input Gain から Output Gain までの流れ（dsp-design.md 1 節）。`ConvolutionEngine` を持つ |
| `ConvolutionEngine.{h,cpp}` | スロット（`juce::dsp::Convolution` の組）、受け渡し口、返却キュー、入力側クロスフェード、鳴り終わり、フェードアウト。公開のインターフェースに JUCE の型を出さない（6 節の 3） |
| `SimulationManager.{h,cpp}` | インスタンスごとの管理スレッド、世代、レイトレーシングの結果と HRTF のキャッシュ、スロットの数の上限、オフラインの待機 |
| `RayTracingPool.{h,cpp}` | プロセス全体で共有するレイトレーシング用のスレッドプール |
| `SimulationSettings.{h,cpp}` | 要求の中身（空間、品質、IR の長さ、シード、再生の方式など）、オーディオの設定、同じ内容かどうかの比較、Step 6 の固定の部屋（03 スタジオのライブルーム。Normal、IR 2 秒、ヘッドホン用。Step 7 でスピーカー用に変え、プラグインの最初の部屋になった） |
| `RealtimeUtilities.h` | ロックなしの単一生産者・単一消費者キュー、直線の平滑化 |

`PresetManager`、`RoomViewport`、`AnalysisPanel` と、エディタの中身はまだない（Step 7〜9）。エディタは Step 1 の空の画面のままなので、Step 6 ではパラメータはホストの汎用の画面（REAPER の「UI」の切り替えなど）から操作する。

Step 7 で作ったもの、変えたもの（`plugin/src/`。gui-design.md 9 節）:

| ファイル | 内容 |
|---|---|
| `PluginEditor.{h,cpp}` | エディタ全体。配置、30 Hz のタイマーで各部を読み直す、Width の注意 |
| `HeaderBar.{h,cpp}` | 品質、再生の方式、状態の表示 |
| `SpacePanel.{h,cpp}` | 空間設定（部屋、位置と向き、材質、材質の編集、空気、計算の詳細）。変更はプロセッサの `editSpaceSettings` に渡す |
| `ParameterStrip.{h,cpp}` | 下段の 11 個の DSP パラメータ（APVTS のアタッチメント） |
| `AnalysisPanel.{h,cpp}` | IR 波形、EDC、周波数特性、RT60 の棒グラフ、帯域ごとの表、全帯域の指標 |
| `AnalysisGeometry.{h,cpp}` | 値と画面の座標の対応、線の点、表の文言（JUCE の描画を使わない部分。テストで値と座標を照合する） |
| `StatusDescription.{h,cpp}` | 管理スレッドの状態から、ヘッダに出す状態の名前と詳細を決める |
| `DisplayAnalysis.{h,cpp}` | 画面に出す分析（core の分析、波形の包絡、Sabine 式と Eyring 式の値）を作る。管理スレッドで呼ぶ |
| `EditorTheme.{h,cpp}` | 色、文字の大きさ（ポイントで指定）、`LookAndFeel`、日本語の文字列を UTF-8 で作る関数 |
| `SimulationManager.{h,cpp}`（変更） | 段階 `analysis`、エラーの理由、レイトレーシングの進捗率、最後に受け渡した設定、分析の結果の公開 |
| `ConvolutionEngine.{h,cpp}`（変更） | 切り替え中の印（アトミック変数） |
| `PluginProcessor.{h,cpp}`（変更） | 空間の設定を持ち、250 ms のタイマーで要求する。エディタを作る |
| `SimulationSettings.{h,cpp}`（変更） | 詳細設定のレイ数と最大反射回数（Custom）、受音球の半径、エネルギー閾値。再生の方式の既定をスピーカーに |

GUI のコードは、core の分析の関数を呼ばない（`DisplayAnalysis` は管理スレッドから呼ぶ）。空間の設定の編集には、core の位置の制約の関数（`applyPositionConstraints`）と材質の表（`presetMaterials`、`makeCustomMaterial`）を使う。

Step 8 で作ったもの、変えたもの（`plugin/src/` と `core/`。gui-design.md 10 節、threading-model.md 2、3 節）:

| ファイル | 内容 |
|---|---|
| `RoomViewport.{h,cpp}` | 空間エディタの部品。4 つの表示、経路の表示の切り替え、描画、ドラッグ、回転と拡大、面のクリックの材質メニュー、凡例 |
| `RoomViewGeometry.{h,cpp}` | 4 つの表示の投影、逆投影、面の描く順、面の当たり判定、ドラッグの面との交点、グリッドの間隔、座標軸の向き（JUCE を使わない。テストで座標を照合する） |
| `DisplayPaths.{h,cpp}` | 描画用の経路（直接音、初期反射の上位 50 本、レイの見本）を作る。経路が、いま計算を求めている設定のものか、変更前の空間のものか、別の計算条件のものかを決める（`pathsState`）。管理スレッドで呼ぶ |
| `SimulationManager.{h,cpp}`（変更） | 要求の種類（`RequestKind`）、ドラッグの要求どうしでは計算中のジョブを止めないこと（あいだに普通の要求があれば止める）、ドラッグの要求の IR は分析しないこと、経路の公開（`latestPaths`） |
| `PluginProcessor.{h,cpp}`（変更） | ドラッグの受け口（`beginSpaceDrag`、`dragSpaceSettings`、`endSpaceDrag`）、30 ms ごとのドラッグの要求、ドラッグの要求の設定（`dragRequestSettings`） |
| `PluginEditor.{h,cpp}`（変更） | 中央に空間エディタを置き、空間設定パネルと材質メニューを結ぶ。下の行は版だけ |
| `SpacePanel.h`（変更） | 材質の選択（`chooseMaterial`）を空間エディタから呼べるようにした |
| `StatusDescription.{h,cpp}`（変更） | ドラッグ中の状態の詳細 |
| `SimulationSettings.{h,cpp}`（変更） | レイの見本を 32 本、4 回の反射まで記録する設定 |
| core `RayTracingEngine`（変更） | レイの見本の記録（`sampleRayCount`、`sampleReflectionCount`、`RayPath`。acoustic-model.md 4.3 節） |
| core `ImpulseResponseGenerator`（変更） | IR を作るのに使う鏡像音源の一覧を返す関数（`impulseResponseImageSources`）。IR 生成も同じ関数を使う |

空間エディタは、管理スレッドが公開した経路の 3D の点を写すだけで、音響計算の関数を呼ばない。ドラッグの位置は、core の `applyDragConstraints` で制約に収める。

Step 9 で作ったもの、変えたもの（`plugin/src/` と `presets/`。5 節、gui-design.md 11 節、threading-model.md 2 節）:

| ファイル | 内容 |
|---|---|
| `SpaceState.{h,cpp}` | 空間プリセット（`SpacePreset`）と空間の設定の JSON の読み書き。数値は読み戻すと同じ double になる書き方（`std::to_chars`）で書き、読むときは画面で選べる範囲に収める。プリセットの部分の置き換え（`applyPreset`）と比較（`samePresetContents`） |
| `PluginState.{h,cpp}` | プラグインの状態の XML（5.2 節）。Step 8 までの形式（パラメータだけ）と、版の番号が新しい形式も読む |
| `PresetManager.{h,cpp}` | 出荷時のプリセット（埋め込んだ JSON）、ユーザーのプリセット（フォルダの JSON）、保存、上書き、削除、書き出し、ファイルの読み込み、ファイル名の作り方 |
| `PresetBar.{h,cpp}` | ヘッダのプリセットの操作（プリセットのボタンとメニュー、◀ ▶、保存、読込、「（変更あり）」） |
| `presets/*.json` | 出荷時のプリセット 9 個（試聴用の部屋 01〜09。`juce_add_binary_data` でプラグインに埋め込む） |
| `PluginProcessor.{h,cpp}`（変更） | 状態の保存と読み込み（どのスレッドからでも）、プリセットの読み込み（`loadPreset`）、最後に読んだプリセットの名前（ユーザーのプリセットならファイル名も）と「変更あり」、空間エディタの表示の状態、読み込みの回数（エディタが読み直す合図） |
| `HeaderBar.{h,cpp}`（変更） | プリセットの操作を置く。最小の幅では製品名を出さない |
| `RoomViewport.{h,cpp}`（変更） | 表示、経路の表示、カメラをプロセッサに渡し（`setRoomViewState`）、開き直したときと状態を読み込んだときに戻す |
| `PluginEditor.{h,cpp}`（変更） | 状態かプリセットが読み込まれたら、空間設定パネルと空間エディタを読み直す |
| `RoomViewGeometry.h`（変更） | 空間エディタの表示の状態（`RoomViewState`） |

Step 10 で変えたもの（品質改善。performance.md 15 節、threading-model.md 2、3 節）:

| ファイル | 内容 |
|---|---|
| core `Fft.cpp`（変更） | 大きい変換で、互いに独立なバタフライの順序を変えてキャッシュに乗りやすくした（結果はビット単位で同じ）。ビット反転の表を作る手順も変えた（同じ表） |
| core `AcousticAnalyzer.{h,cpp}`（変更） | 途中で止められる `analyzeDecay` と `analyzeImpulseResponse`（止めるかを尋ねる関数 `AnalysisStopCheck` を受け取る。止めたら値を返さない） |
| `DisplayAnalysis.{h,cpp}`（変更） | 途中で止められる `makeDisplayAnalysis` |
| `SimulationManager.{h,cpp}`（変更） | 新しい要求が来たら分析を途中で止める（止めた IR は分析を飛ばした IR と同じに扱う）。止めた数（`stoppedAnalysisCount`）。テスト用の口（`Options::analysisStopPointHook`）。停止の合図を `std::thread` と `std::atomic<bool>` に変えた |
| `PluginProcessor.{h,cpp}`（変更） | ドラッグの要求の IR の上限をサンプル数で決める（`dragMaxIrLengthSecondsAt`。48 kHz 以下は 2 秒、96 kHz で 1 秒）。`dragRequestSettings` は標本化周波数も受け取る |
| `scripts/install-local.sh` | リリースのビルドを `~/.vst3` と `~/.local/bin` に入れる（Linux だけ。開発中のシンボリックリンクを置き換える） |
| `.github/workflows/cross-platform.yml` | Windows と macOS のビルド、テスト、pluginval（GitHub のランナー。手で始めるときだけ） |

LF-Step 7 で作ったもの、変えたもの（`plugin/src/`。gui-design.md 12 節、threading-model.md 2、3 節）:

| ファイル | 内容 |
|---|---|
| `WavePanel.{h,cpp}` | 低域のタブの中身（設定、状態、周波数特性、モードの一覧、計算の値、書き出し） |
| `WaveDisplay.{h,cpp}` | 低域の表示のデータ（3 つの周波数特性、モードの理論値とピーク、書き出し用の低域 IR、計算の報告）を作る。管理スレッドで呼ぶ。JUCE の描画を使わない |
| `WaveDescription.{h,cpp}` | 低域の状態の表示（題、詳しい文、色、出すボタン）と、数、メモリ、時間、計算の値の文を決める（部品に依存しない関数。テストで文を照合する） |
| `AnalysisPanel.{h,cpp}`（変更） | 上端の見出しを「音響分析 | 低域」のタブに替え、低域のタブを縦にスクロールする枠に入れる |
| `SimulationManager.{h,cpp}`（変更） | 低域の中止（`cancelWaveSimulation`）と再計算（`recalculateWave`）、分析の段階で表示のデータを作って公開（`latestWaveDisplay`）、段階の始まりの時刻、予算、最後の計算の速さ、テスト用の関数（合成の前の低域を変える `waveLowBandHook`） |
| `WaveSimulationGate.{h,cpp}`（変更） | プロセスで最後に終わった低域の計算の速さ（`recordSpeed`、`lastSpeed`） |
| `PluginProcessor.{h,cpp}`（変更） | 中止と再計算をメッセージスレッドから呼ぶ口 |
| `SpaceState.cpp`（変更） | 状態の `waveAcoustics.allowOverBudget` |
| core `WaveAcousticsEngine`、`WaveField`、`ModalAnalyzer`（変更） | 更新の回数の上限を外す設定、中止の理由、確かめた予算、見積もりの内部サンプルレート、モードの一覧とスペクトルとピーク |

LF-Step 7c で作ったもの、変えたもの（gui-design.md 14 節、acoustic-model.md 8.15 節、threading-model.md 2 節）:

| ファイル | 内容 |
|---|---|
| core `FdtdSliceRecorder.{h,cpp}` | 断面の計画（ブロック、フレームのステップ、和の間隔、メモリ）と、ソルバーの作業スレッドからの記録（フレーム、周波数ごとの和）。記録を終えると `WaveFieldSlices` を作る |
| core `WaveFieldSlices.cpp` | フレームの符号（μ 則）、断面の周波数の選び方、断面のバイト |
| core `WaveField`、`FdtdParallelSolver`、`WaveImpulseResponseGenerator`、`WaveAcousticsEngine`、`SimulationCache`（変更） | 入口の要求と結果の断面（`WaveFieldRequest::slices`、`WaveFieldResult::slices`）と、見積もりのメモリ。ソルバーがステップごとに記録を呼ぶ。低域 IR の要求が聴取者を通る断面を記録する。キャッシュのキーとバイトと上限（48 MiB） |
| `WaveFieldView.{h,cpp}` | 音場の選んだ値（`WaveFieldViewState`）、描かない理由、色、断面の画像、文、再生（部品に依存しない関数） |
| `RoomViewport.{h,cpp}`、`RoomViewGeometry.h`、`PluginState.cpp`（変更） | 「音場」の層（4 つ目の層。状態の属性 `field`）、断面を描く、凡例の行 |
| `WavePanel.{h,cpp}`、`WaveDisplay.{h,cpp}`、`PluginProcessor.h`、`PluginEditor.cpp`（変更） | 「音場の断面」の欄、表示のデータの断面、選んだ値をセッションのあいだ持つ、エディタのタイマーで再生を進める |

v1.1.0 のあと、メニューとダイアログをエディタの中に出す変更で変えたもの（gui-design.md 15 節）:

| ファイル | 内容 |
|---|---|
| `EditorTheme.{h,cpp}`（変更） | メニューとダイアログの親を決める関数（`popupParentFor`、`messageBoxFrom`）。`EditorLookAndFeel` がメニューの親をエディタにし、プルダウンのメニューを部品の下に開き、ダイアログの字と既定の字をエディタの字にする |
| `PluginEditor.{h,cpp}`（変更） | `EditorLookAndFeel` を開いているエディタで共有し（`juce::SharedResourcePointer`）、エディタが開いているあいだは JUCE の既定にする |
| `PresetBar.cpp`、`WavePanel.cpp`（変更） | 名前のダイアログ、確かめ、誤りの知らせ、低域 IR の上書きの確かめを、エディタの中に出す |

## 4. 依存の向き

```
PluginEditor ──▶ PluginProcessor ──▶ SimulationManager ──▶ spatial_core
     │                 │
     │                 └──▶ ConvolutionEngine / WetProcessor ──▶ JUCE DSP
     └──▶（結果の読み取り、シーンの編集）
spatial_cli ──▶ spatial_hrtf_data ──▶ spatial_core
     └──────────────────────────────▶ spatial_core
```

矢印の逆向きの依存は作らない。

## 5. 状態とプリセット

### 5.1 二種類の状態

| 種類 | 内容 | 保持の方法 |
|---|---|---|
| DSP パラメータ | Mix、ゲイン、Pre-Delay など 11 個 | `AudioProcessorValueTreeState`（ホストに公開、オートメーション対応） |
| 空間の状態 | `SimulationScene`（寸法、材質、位置、向き、気温、湿度、品質、IR の長さ、乱数シード、ISM の次数など）と、再生の方式（ヘッドホン用かスピーカー用か。Step 5b で足した項目。保存は Step 9） | プラグインの状態の中の `ValueTree`。ホストのパラメータにはしない（requirements.md 6.3 で決定） |

空間の状態はオートメーションの対象外である（2026-12-02 に決定）。DAW で部屋や位置の動きを記録して再生することはできない。ホストのプログラム（`getNumPrograms`）も 1 つのままにする。VST3 ではプログラムを 2 つ以上にするとプログラムの切り替えがオートメーションできるパラメータになり、空間の状態をオートメーションしない決定（requirements.md 6.3）と合わないため（Step 9）。

Step 6 の実装: 保存と復元はパラメータ（APVTS の XML）だけで、空間の状態は持たない（Step 9）。空間はコンストラクタで設定する固定の部屋 03 で、画面（Step 7）とプリセット（Step 9）ができるまで変えられない。

Step 9 の実装: 空間の状態（`SimulationSettings` のすべての項目）を、最後に読んだプリセットの名前と「変更あり」、空間エディタの表示の状態と一緒に、プラグインの状態に保存する（5.2 節）。保持の方法は、`ValueTree` ではなく JSON の文字列にした（数値を読み戻して同じ double にするため。5.2 節）。

再生の方式を切り替えても、レイトレーシングはやり直さない。プラグインは最後のレイトレーシングの結果（ヒストグラム）を持っておき、切り替えのときは IR だけを作り直す（Step 6。acoustic-model.md 5.3 節）。HRTF の準備（RIEC のデータで約 0.07 秒、48 kHz 以外ではさらに変換の時間。performance.md 10 節）は、サンプルレートが決まったときに 1 回だけ行う。

Step 6 の実装: 上のとおり、レイトレーシングの入力が同じ要求ではヒストグラムを使い回す（再生の方式とオーディオの設定の変更はこれに当たる。テストで確かめた）。HRTF は、ヘッドホン用の IR を初めて作るときと、サンプルレートが変わったときに、インスタンスごとに準備して持つ（インスタンスの間では共有しない）。

### 5.2 保存形式

`getStateInformation` は次の構造を XML にして書く（Step 9 で作った形。設計の段階では `Scene` の要素 1 つだった）。

```
SpatialReverbState  version="1"
├── Parameters      （APVTS の状態。11 個の DSP パラメータ）
├── Space           （空間の設定のすべてを JSON の文字列で。下の表）
├── Preset          name="…" file="…" modified="0|1"（最後に読んだプリセットの名前、ユーザーのプリセットならそのファイル名、そのあと空間を変えたか）
└── RoomView        view、direct、early、rays、azimuthDegrees、elevationDegrees、zoom（空間エディタの表示）
```

`Space` の JSON（`"format": "spatial-reverb-space-settings"`、`"version": 1`）の項目:

| 項目 | 内容 |
|---|---|
| `room` | `widthM`、`depthM`、`heightM` |
| `materials` | `left`、`right`、`front`、`back`、`floor`、`ceiling` のそれぞれに `id`、`name`、`absorption`（7 帯域）、`scattering` |
| `source`、`listener` | `positionM`（[x, y, z]）、`yawDegrees`、`pitchDegrees` |
| `air` | `temperatureC`、`humidityPercent` |
| `irLengthSeconds` | IR の長さ |
| `quality` | `draft`、`normal`、`high`、`ultra` |
| `customRayCount`、`customMaxReflections` | 詳細設定で変えたときだけ書く |
| `receiverRadiusM`、`energyThreshold`、`seed`、`imageSourceOrder` | 計算の詳細 |
| `playback` | `headphones` か `speakers` |
| `stereoSeparation` | 分離度 k |

- 項目名は、パラメータ ID や材質の識別子と同じく、公開後は変えない（CLAUDE.md）。
- 数値は、読み戻すと同じ double になる最短の文字列（`std::to_chars`）で書く。整数になる値には `.0` を付ける（`juce::JSON` は小数点のない数を整数として読み、−0.0 の符号を落とすため）。`juce::JSON` の書き出しと `XmlElement` の数値の属性は桁を落とすので使わない。そのため、保存して読み戻した空間は同じ IR と同じ出力になる（テストで、出力がビット単位で同じことを確かめた）。
- 読むときは、すべての値を画面で選べる範囲に収める（部屋 1〜100 m（高さ 1〜50 m）、係数 0〜1、気温 −20〜50 ℃、湿度 0〜100 %、方位 ±180°、仰角 ±90°、IR 0.1〜10 秒、レイ数 1〜2^24 本、最大反射回数 0〜65,536 回、受音球 0.1〜1.0 m、閾値 10^−12〜1、シード 0〜2,147,483,647、ISM の次数 0〜6、分離度 0〜1）。位置は、編集と同じく部屋の中に収める（acoustic-model.md 1.1 節）。ない項目、数でない項目、知らない名前（品質など）は、既定の部屋（Studio Live Room、Normal、スピーカー）の値にする。Custom のレイ数と最大反射回数は、書いてあるときだけ戻す。知らない項目は読み飛ばす。
- `version` は状態の形式の番号。版の番号が新しい状態も、読める項目だけ読む。
- Step 8 までの状態（`Parameters` の要素だけ）は、パラメータを戻し、空間を既定の部屋（出荷時のプリセット Studio Live Room）にする。Step 8 までのプラグインはいつもその部屋を鳴らしていたため。
- `Space` が JSON として読めない状態は、パラメータだけを戻し、空間、プリセット、空間エディタの表示を既定にする。ほかのプラグインの状態や XML でないデータは何も変えない。
- 材質は、識別子と数値の両方を保存する（Step 9 での所有者の決定）。読むときは、識別子がプリセット材質で、数値がいまの表と同じなら、そのプリセット材質にする（出典の情報も戻る）。数値が違えば（表を改訂したあとに開いた状態）、保存した数値のカスタム材質にし、名前を「Wood（保存時の値）」のようにする。これで、表を改訂しても保存した状態は保存したときと同じ音で鳴る。カスタム材質は名前と数値で戻す。
- 状態の読み書きはどのスレッドからでもよい（threading-model.md 2 節）。読み込んだ空間はその場で要求するので、読み込みの直後のオフラインの書き出しも読み込んだ空間を使う。

### 5.3 プリセットファイル

空間プリセットは `Scene` の部分だけを JSON で持つ（DSP パラメータは含めない）。出荷時のプリセットはバイナリに埋め込み、ユーザープリセットは OS ごとのユーザーデータの場所（Linux: `~/.config/SpatialReverb/presets/`）に置く。エクスポートとインポートは同じ JSON ファイルの読み書きである。

JSON の読み書きは、core 側では手書きの小さな読み書き（項目が固定で少ないため）、plugin 側では `juce::JSON` を使う。core に JSON ライブラリを足すかどうかは Step 5（CLI）で項目数を見て決める。

Step 9 の実装:

- プリセットの JSON（`"format": "spatial-reverb-space-preset"`、`"version": 1`）は、`name` と、5.2 節の表の `room`、`materials`、`source`、`listener`、`air`、`irLengthSeconds` を持つ。状態の `Space` と同じ読み書きの関数（`SpaceState`）を使う。品質、再生の方式、分離度、計算の詳細（受音球、閾値、シード、ISM の次数、Custom のレイ数と最大反射回数）は持たない。プリセットを読み込むと、プリセットの部分だけを置き換え、ほかの項目はいまの値のままにする（Step 9 での所有者の決定）。
- 読み書きは plugin の中だけで行う。書き出しは自前の小さな書き出し（数値を `std::to_chars` で書くため）、読み込みは `juce::JSON::parse`（数を `strtod` で読む）。core と CLI は JSON を読み書きしない。
- 出荷時のプリセットは `presets/` の 9 個の JSON で、`juce_add_binary_data` でプラグインに埋め込む。中身は試聴用の部屋 01〜09（`scripts/render-listening-irs.sh`）の寸法、材質、散乱係数の上書き、位置、IR の長さで、CLI と同じ作り方で部屋を作るテストで照らし合わせる（03 だけは IR を 2 秒にした。プラグインの既定の部屋と同じにするため）。JSON は、テストの中の生成の手順（`spatial_plugin_tests "[generate-presets]"`。ctest では動かさない）で作った。
- 散乱係数を上書きした部屋（03〜09）の面は、プリセット材質の名前のカスタム材質になる（画面では「カスタム（Wood）」）。
- ユーザーのプリセットは 1 個 1 ファイル（`<名前>.json`）。ファイル名は、名前からファイル名に使えない文字（`"#@,;:<>*^|?\/` と制御文字）を除き、先頭の `.` と空白を除き、60 文字までにしたもの。何も残らなければ `preset.json`。フォルダは最初の保存のときに作る。同じファイル名のプリセットがあれば、上書きの前に確かめる。
- インポートは、ファイルを読んでプリセットとして確かめ、ユーザーのプリセットに写してから読み込む。読めないファイルは理由を出し、何も変えない。1 MB を超えるファイルはプリセットとして扱わない。

## 6. 将来の拡張への配慮

過剰な抽象化を避けるため、「拡張の口」は次の 4 つだけにする（初期バージョンで 3 つ、LF-Step 1 で 4 つ目を足した）。

1. **任意形状**: レイトレーシングは `RoomModel` の交差判定関数だけを使う。三角形メッシュ＋BVH の部屋は、この関数の別実装として足せる。遮蔽判定（衝突点から聴取点が見えるか）の呼び出し口も関数にしておく（直方体では常に真）。ISM は形状ごとの実装になる。
2. **True Stereo と直接音モード**: IR 生成の出力を「音源 × チャンネルの IR の組」とし、時刻の原点を引数にする。`ConvolutionEngine` は IR の行列を受け取る。
3. **コンボルバの差し替え**: `ConvolutionEngine` の公開インターフェースに JUCE の型を出さない。
4. **低域の波動音響の入口**（LF-Step 1）: `core/include/spatial/WaveField.h` の `WaveFieldRequest`（部屋の寸法、音速、音源、受音点の列、上限周波数、1 波長あたりの点数、励振と直接音のあとに要る応答の長さ。計算の長さは入口が決める）、`WaveFieldResult`（受音点ごとの時系列、内部サンプルレート、有効帯域の上端、時刻の原点、入れた励振、格子の要約、最後まで計算したか）、関数 `simulateWaveField`。型に数値解法の名前（FDTD、格子のクラス）を出さない。`WaveField.h` は `Fdtd*.h` を読み込まない。仮想関数やインターフェースのクラスは作らない。別の数値解法（FEM、GPU の FDTD など）は、同じ型を受け取って返す別の関数として足す。LF-Step 1 では 6 面とも剛壁で、LF-Step 2 で 6 面の材質を入力に足した。LF-Step 3 で、自由音場の参照解（`freeFieldReference`。同じ格子間隔、時間刻み、励振で、壁のない場を計算する）を要求と結果に足した。LF-Step 5b で、予算（`budget`。更新の回数とメモリの上限）を要求に、ソルバーの版（`solverVersion`）を結果に、見積もりの関数 `estimateWaveField` を足した。参照解を入口の中で計算するのは、同じ離散の系を作るのに格子の詳細（セルの中での位置、格子間隔）が要り、呼ぶ側がそれを知らなくて済むようにするためである。

GPU 計算、HRTF、指向性のための仕組みは今は入れない。

4 つ目の口は、低域の波動音響シミュレーションの計画（wave-acoustics-design.md）が、波動音響の計算の入口（入力と出力の型）を数値解法から切り離すことを求めたので足した。所有者が 2026-12-05 に決め（同 11 節の 1、12 節の 1）、LF-Step 1 で実装した。計画しているほかのモジュールは同 4 節にある。LF-Step 1 で実装したのは `FdtdGrid`、`FdtdSolver`、`AcousticExcitation`、`AcousticReceiver`、`ModalAnalyzer`、`WaveField`（3.1 節）。
