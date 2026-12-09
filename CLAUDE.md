# Spatial Reverb 開発ルール

AI エージェントと人の両方に向けた作業ルール。`AGENTS.md` も同じ内容を指す。

## 現在の位置

Step 0（設計）から Step 10（品質改善とリリース準備）までは承認された（Step 4 までは 2026-12-02、Step 5、5b、6、7 は 2026-12-03、Step 8 と 9 は 2026-12-04、Step 10 は 2026-12-05）。版 1.0.0（タグ `v1.0.0`）。
そのあと、低域の波動音響シミュレーション（FDTD）を足す計画（LF-Step 0〜8）を始めた。LF-Step 0（現状調査と基本設計）は承認された（2026-12-05、Pull Request #13）。LF-Step 1（FDTD の参照実装。1 スレッド、剛壁）はマージされた（2026-12-05、Pull Request #14）。LF-Step 2（吸音境界）は承認された（2026-12-06、Pull Request #17。吸音の壁から半セル以内の音源と受音点の誤差は、制約として受け入れ、折り返しを続ける）。LF-Step 3（低域 IR の生成）は承認された（2026-12-06、Pull Request #18。平らな帯域の上端の近くの誤差は合格の条件で保証していないので、LF-Step 4 のクロスオーバーは記録した値を引き継いで決める。`docs/hybrid-ir-design.md` 6.3 節）。LF-Step 4（ハイブリッド IR）はマージされた（2026-12-06、Pull Request #19。上限周波数の倍率と Auto の倍率は、計測と試聴の結果を見て所有者が決める）。後期の重みの既定をエネルギー相補にする変更（LF-Step 4b。所有者の決定 2026-12-06。振幅相補は比較用に残す）はマージされた（2026-12-06、Pull Request #20）。LF-Step 5 の前の LF-Step 2b（吸音の壁の当てはめの直し）は、調査の結果と許容差の案を所有者が認め（2026-12-06。125 Hz〜1 kHz の 4 帯域に固定した連続時間の当てはめと、制約 `|γ| ≤ 1/ξ_max`）、ブランチ `lf-step-2b-fixed-band-wall-fit` で実装した（Pull Request #21）。レビューで測った直流、20 Hz より下、末尾は、制約として記録し、回帰テスト 2 件を足した（所有者の決定 2026-12-07。`docs/development-plan.md` 6.6 節）。Pull Request #21 はマージされた（2026-12-07）。LF-Step 5 は 2 つに分けた（所有者の決定 2026-12-07）。LF-Step 5（更新の組み替え、計算ごとのスレッドでの並列化、計測。結果は参照実装とビット単位で同じ）はマージされた（2026-12-07、Pull Request #22）。LF-Step 5b（予算の見積もりと上限、Auto の縮退、`SimulationCache`）は、計画と値を所有者が認め（2026-12-07。更新の回数 3 × 10¹⁰ 回、メモリ 512 MiB、キャッシュ 4 件と 32 MiB、縮退の刻み 1/24 オクターブ）、ブランチ `lf-step-5b-budget-cache` で実装した（Pull Request #24。2026-12-07 にマージされた）。macOS の CI でスレッドのテストが ctest の上限を超えたので、LF-Step 6 より先に、スレッドの数ごとの 1 ステップの時間を macOS で測った（所有者の決定、2026-12-07。ブランチ `macos-thread-step-time`、Pull Request #25）。その結果から、ソルバーの待ち合わせを `std::barrier` から回ってから yield する形（`SpinYieldBarrier`）に変えた（所有者の決定、2026-12-07。ブランチ `fdtd-spin-yield-barrier`、Pull Request #26）。LF-Step 6（プラグインへの統合）は、8 つの推す案を所有者が認め（2026-12-07。スレッドの数 `clamp(論理コア数 / 2, 1, 8)`、プロセスで 1 つずつの計算、ドラッグ中は低域なしで指を離したあと 1 回だけ切り替える、初期値 Off、状態の `waveAcoustics`（形式の版は 1 のまま、プリセットには入れない）、Manual の予算の超過は値を変えずに幾何音響だけに戻し Auto は 80 Hz まで下げる、サンプルレートの前にも計算してキャッシュに入れる、低域だけの失敗は幾何音響だけに戻しメモリの確保の失敗は `outOfMemory`。`docs/development-plan.md` 6.9 節）、ブランチ `lf-step-6-plugin-integration` で実装した（Pull Request #27。2026-12-07 にマージされた）。LF-Step 7（GUI の低域のタブ）は、6 つの推す案を所有者が認め（2026-12-07。音場の断面、聴き比べ、低域の減衰の表示は LF-Step 7b に分ける、音響分析パネルに「音響分析 | 低域」のタブ、Manual の予算の超過は理由と見積もりを出し、更新の回数の上限だけを外す設定 `waveAcoustics.allowOverBudget` を状態に保存する、時間の目標は置かず進捗と推定時間を出す、点数と上限周波数と長さは固定のまま、少ない CPU での計測は LF-Step 8。`docs/development-plan.md` 6.10 節）、ブランチ `lf-step-7-wave-acoustics-panel` で実装した（Pull Request #28。2026-12-08 にマージされた）。LF-Step 7b（聴き比べと低域の減衰の表示）は、推す案をすべて所有者が認め（2026-12-08。音場の断面は LF-Step 7c に分ける、聴き比べは合成、幾何音響だけ、低域だけの 3 つで保存しない、低域だけは書き出す低域 IR を 60〜100 ms の窓で Early と Late に分けクロスオーバーの重みも正規化もしない、幾何音響だけでも低域を計算する、減衰の帯域は分析の帯域を下へ延ばした 31.5〜500 Hz。`docs/development-plan.md` 6.11 節）、ブランチ `lf-step-7b-audition-decay` で実装した（Pull Request #29。2026-12-08 にマージされた）。LF-Step 7c（音場の断面）は、8 つの推す案を所有者が認め（2026-12-08。周波数ごとのレベルと時間の動きの両方、聴取者のセルを通る 3 つの断面を上面、正面、側面の図に描く、周波数は剛壁のモード 16 個と 20 Hz から `f_c` までの 1/6 オクターブ、時間は 200 ms まで 1 ms ごと、低域を計算するときはいつも記録してメモリは見積もりに入れ時間の増え方が 10 % を超えたら問い直す、1 件の上限はフレーム 6 MiB とレベル 2 MiB でキャッシュは 48 MiB、「音場」のボタンは状態に保存し選んだ値は保存しない、設定が違う音場は描かない。`docs/development-plan.md` 6.12 節）、ブランチ `lf-step-7c-wave-field` で実装した（Pull Request #30。2026-12-08 にマージされた）。LF-Step 8（品質の検証）は、7 つの推す案を所有者が認め（2026-12-09。少ない CPU の計測はその数の CPU の機械が選ぶスレッドの数と既定の数の両方、pluginval は低域の初期値を On にした使い捨てのビルドでも動かす、試聴の WAV は幾何音響だけと Manual 200 Hz と Auto、PFFDTD との比較を合否でなく報告にする、品質の段階と推定時間の出し方は変えない、版を 1.1.0 に上げる、低域の初期値は試聴と計測のあとで決める。`docs/development-plan.md` 6.13 節）、ブランチ `lf-step-8-quality-validation` で実装した（Pull Request #31。2026-12-09 にマージされ、タグ `v1.1.0` を付けた）。試聴と REAPER での確認のあと、所有者は低域の初期値を Off のまま、Manual 200 Hz と Auto も今のままにすると決めた（2026-12-09）。CPU を絞った Linux の環境のスレッドの数（`processBlock` が締め切りを超えた）は直さず、制約として残す（所有者の決定、2026-12-09。`docs/known-limitations.md` 2.21 節）。設計は `docs/wave-acoustics-design.md` から読む。
そのあと、Wine の上の Ableton Live 11 でプリセットのメニューがぼけて読めなかったので、メニューとダイアログをエディタの中に出すようにした（所有者の決定、2026-12-09。ブランチ `plugin-popups-in-editor`。`docs/development-plan.md` 7.1 節）。
進み具合は `docs/development-plan.md` を見る（LF-Step は 6 節、そのほかの変更は 7 節）。

## 進め方

- 一度に 1 つの Step だけを実装する。1 Step = 1 Pull Request（ブランチ `step-N-説明`。低域の計画は `lf-step-N-説明`）。
- Step を始める前に実装計画を示す。
- その Step のテストを同じ Pull Request に入れる。テストが失敗したまま次へ進まない。
- 既存のテストを消したり無効にしたりして問題を避けない。
- 実装していない機能を実装済みと報告しない。測っていない性能を書かない。
- 近似や妥協をしたら `docs/known-limitations.md` に書く。
- 物理の式を足したり変えたりしたら、式、単位、出典を `docs/acoustic-model.md` と `docs/references.md` に書く。
- 依存を足すときは、理由と版とライセンスを `docs/references.md` に書く。版は固定する。
- 材質の数値は出典のあるものだけを入れる。外挿と推定はそう明記する。
- HRTF のデータ（RIEC HRTF データベース）と、そこから作った表やファイルは Git に入れない。構成のときに取得し、SHA-256 を確かめる。データの利用条件により、データを含むビルド（`spatial_hrtf_data` をリンクしたもの）は他人に渡さない（`docs/requirements.md` 6.6 節、`docs/references.md` 3 節）。

## Step 完了時の報告

1. 実装内容
2. 変更ファイル
3. テスト結果
4. ビルド結果
5. パフォーマンス計測結果
6. 技術的な制約と未解決事項
7. 次の Step の実施計画

## 設計上の決まり

- `core/` は JUCE に依存しない（C++20 標準ライブラリだけ）。GUI や DSP のコードを含めない。
- GUI は音響計算を直接呼ばない。`SimulationManager` の結果を読むだけにする。
- オーディオスレッド（`processBlock`）では、メモリの確保と解放、ブロックするロック、ファイル I/O、シミュレーション、IR 生成、GUI の更新をしない。待つこともしない。
  - 例外は 1 つだけ: `isNonRealtime()` が真（オフラインレンダリング）で、まだ IR がないとき、IR の準備が終わるまで `processBlock` で待ってよい（`docs/threading-model.md` 5 節）。同じく `isNonRealtime()` が真のときは、待つ前に、まだ要求していない画面の変更を要求してよい（ロックと設定の写しを伴う。threading-model.md 5 節の「書き出しの直前の変更」）。リアルタイム再生中には適用しない。例外を増やすときは、設計書とこのファイルの両方に書く。
- IR をピークで正規化しない。`juce::dsp::Convolution` は `Normalise::no`、`Trim::no` で使う。
- パラメータ ID、材質の識別子、状態データの項目名は、公開後に変えない。
- エディタのメニューとダイアログは、エディタの中に子の部品として出す（`EditorTheme.h` の `popupParentFor` と `messageBoxFrom`、`EditorLookAndFeel::getParentComponentForMenuOptions`。`docs/gui-design.md` 15 節）。JUCE の非同期のダイアログには `messageBoxFrom` を通した設定を渡す。
- 必要になるまで抽象化しない。拡張の口は `docs/architecture.md` 6 節の 4 つだけ（4 つ目は低域の波動音響の入口 `WaveField.h`。入力と出力の型を数値解法から切り離す。所有者の決定 2026-12-05、LF-Step 1 で実装）。

## 書き方

- ドキュメントとコミットメッセージは日本語。ソースコードの識別子は英語。
- 座標と単位は `docs/acoustic-model.md` 1 節に従う（右手系、z が上、m、s、Hz、℃）。
- 長さや時間を表す変数名には単位を付ける（例: `distanceM`、`delaySeconds`、`delaySamples`）。

## ビルドとテスト

必要なもの: CMake 3.25 以上、Ninja、C++20 の GCC か Clang（`rtsan` の構成だけは Clang 20 以上）、HDF5 の `h5dump`（構成のときに HRTF のデータを取り出す。見つからなければ構成が止まる。別の場所なら `-DSPATIAL_H5DUMP=<パス>`）。Linux では JUCE が使うパッケージ（X11、Xi、FreeType、fontconfig、ALSA など）。

```sh
cmake --preset debug          # 構成。初回は JUCE、Catch2、HRTF のデータを取得し、SHA-256 を確かめる
cmake --build --preset debug  # ビルド
ctest --preset debug          # テスト（8 件ずつ同時に動かす）
scripts/run-pluginval.sh "build/debug/plugin/SpatialReverb_artefacts/Debug/VST3/Spatial Reverb.vst3" 5
```

- プリセット: `debug`、`release`、`asan`（AddressSanitizer＋UndefinedBehaviorSanitizer）、`tsan`（ThreadSanitizer）、`rtsan`（Clang の RealtimeSanitizer）、`core-only`（JUCE なしで `spatial_core`、`spatial_hrtf_data`、`spatial_cli` とそれらのテストだけ）。
- CI と同じく警告をエラーにするには、構成のときに `-DSPATIAL_WARNINGS_AS_ERRORS=ON` を付ける。
- 取得したアーカイブは `.cache/downloads/` に置いて使い回す（環境変数 `SPATIAL_DOWNLOAD_CACHE` で場所を変えられる）。手元のソースを使うときは `-DFETCHCONTENT_SOURCE_DIR_JUCE=<パス>` か `-DFETCHCONTENT_SOURCE_DIR_CATCH2=<パス>` を付ける。そのときアーカイブはダウンロードしない。HRTF の SOFA ファイルは、手元の写しを `-DSPATIAL_HRTF_SOFA_SOURCE=<パス>` で指定できる（SHA-256 は同じく確かめ、ダウンロードも置き場への複写もしない）。`scripts/check-local-sources.sh --hrtf <SOFA ファイル> <Catch2 のソース> [<JUCE のソース>]` で確かめられる（CI の `release` の構成で実行）。
- JUCE は Linux では X11 だけを使う（Wayland のデスクトップでは XWayland 経由）。`DISPLAY` がないと、ウィンドウを開くテスト（`[gui]`）はスキップになり、pluginval は GUI のテストを省く。`DISPLAY` があるのに X サーバーに接続できないときは、テストは失敗し、pluginval のスクリプトは止まる。画面のない環境では `xvfb-run -a ctest --preset debug` のように Xvfb の仮想の画面を使える。`SPATIAL_REQUIRE_DISPLAY=1` にすると、`DISPLAY` がないときもスキップせずに失敗にする（CI で使う）。
- `spatial_core` の部品の速さは `build/release/tests/spatial_core_bench "[!benchmark]"` で測る（ctest では動かさない。結果は `docs/performance.md` 6、7 節）。低域の FDTD のソルバーの速さ（参照実装と製品のソルバーのスレッド数ごとの 1 ステップの速さ、低域 IR の段階ごとの時間とメモリ、同時に 4 つの計算、中断の応答、部屋と参照解を同時に動かす案）は `spatial_core_bench "[report][wave-speed]"` で出す（約 15 分。スレッド数は `SPATIAL_BENCH_THREADS=1,4` のように絞れる。`docs/wave-acoustics-benchmark.md` 10 節）。低域の計算の予算（メモリの見積もりとヒープの比較、Auto の縮退の選び方と時間、縮退の候補ごとの費用）と、キャッシュから低域 IR を作る時間は `spatial_core_bench "[report][wave-budget]"` で出す（約 3.5 分。`docs/wave-acoustics-benchmark.md` 11 節）。計測の報告の低域の要求は、予算をなくして動かす（`WaveFieldBudget::unlimited()`）。スレッドの数ごとの 1 ステップの時間と、待ち合わせだけの時間（ソルバーの `SpinYieldBarrier` と、比べる `std::barrier`、mutex と condition_variable）は `spatial_core_bench "[report][wave-threads]"` で出す（約 20 秒。`docs/wave-acoustics-benchmark.md` 12 節）。macOS では `.github/workflows/macos-measure.yml` が動かす。低域の FDTD の更新の速さ、格子の収束、補間の幅、吸音の壁の速さ、材質の壁の当てはめ（制約と台形則による歪みを含む）、壁の当てはめが上限周波数によらないこと、格子ごとの壁の反射率、吸音の壁の部屋の減衰、吸音の壁の近くの補間の誤差、低域 IR の参照解の長さの収束（約 5 分）、下端の 3 案、補間の精度、時間とメモリ、左右を足したときの減り方は `spatial_core_bench "[report][fdtd]"` で出す（`docs/wave-acoustics-benchmark.md` 7、7.1、8 節、`docs/fdtd-numerical-scheme.md` 14 節、`docs/acoustic-boundary-conditions.md` 6.1、6.3、7.3 節、`docs/wave-acoustics-validation.md` 4.2、4.3、5.1 節）。ハイブリッド IR のクロスオーバーの重み、部屋ごとの切断、末尾、前鳴り、中高域の差、遷移域の谷、細かい FDTD との比較（約 4 分）、テスト 16 の当初の条件、合成の時間、後期のエネルギー相補（既定）の重みの設計と振幅相補との部屋ごとの比較（約 4.5 分）、直流と 20 Hz より下と末尾（約 8 分。この 1 つだけなら `spatial_core_bench "Hybrid IR DC sub-low and tail report"`）は `spatial_core_bench "[report][hybrid]"` で出す（エネルギー相補の 2 つと直流の 1 つを除いて約 9 分。`docs/wave-acoustics-benchmark.md` 9 節）。初期反射の FIR の帯域ごとの誤差の表は `spatial_core_bench "[report][early]"` で出す（`docs/known-limitations.md` 2.2 節）。レイトレーシングの計算時間、打ち切りによる損失、壁際のばらつきは `spatial_core_bench "[raytracing]"` で出す（`docs/performance.md` 8 節）。レイの見本を記録したときのレイトレーシングの時間は `spatial_core_bench "[report][paths]"`（13 節）。出荷時の空間プリセット 9 種での品質ごとのレイトレーシングの時間と打ち切りによる損失は `spatial_core_bench "[report][presets]"`（14 節）。IR 生成の時間は `spatial_core_bench "[report][ir]"`（9、10 節）、HRTF の準備の時間は `spatial_core_bench "[report][hrtf]"`（10 節）、後期残響の再分析の条件 5、6、8 のシードごとの値は `spatial_core_bench "[report][late]"`（`docs/acoustic-model.md` 5.4 節）。
- プラグインの計測は `build/release/tests/spatial_plugin_bench_artefacts/Release/spatial_plugin_bench` で行う（Linux だけで作る。ctest では動かさない。結果は `docs/performance.md` 11〜14 節）。`"[report][presets]"` が出荷時の空間プリセットと品質ごとの IR が届くまでの時間、`"[report][state]"` が状態とプリセットの大きさ、保存と読み込みの時間（14 節）。`"[report][drag]"` がドラッグ中の IR の更新の間隔と要求から受け渡しまでの時間、`"[report][roomview]"` が描画用の経路を作る時間と空間エディタの描画の時間（13 節。`xvfb-run` の下で動かす）。`"[report][analysis]"` が画面の分析の時間とメモリ、もとの IR のメモリ、描画の時間（12 節。画像に描くので `xvfb-run` の下で動かす）。`"[report][wave]"` が低域の計算（出荷時の 9 部屋の Off、Manual 200 Hz、Auto で IR が届くまでの時間、キャッシュからほかのサンプルレートの IR を作る時間、計算中の `processBlock` とプロセスの CPU、複数のインスタンス、生存通知の間隔。約 1 分 30 秒。`xvfb-run` の下で動かす。`docs/wave-acoustics-benchmark.md` 13 節）、`"[report][wave-display]"` が低域のタブ（出荷時の 9 部屋の Manual 200 Hz と Auto で、表示のデータを作る時間、モードの一覧の行、減衰の帯域、メモリ、断面のバイト、Auto の 9 部屋での聴き比べの切り替えの時間、タブを描く時間、部屋の図に音場を描く時間。約 1 分。`xvfb-run` の下で動かす。`docs/wave-acoustics-benchmark.md` 14〜16 節）、`"[report][wave-slices]"` が音場の断面の記録で増える時間とメモリ（出荷時の 9 部屋の Manual 200 Hz と Auto で、記録しない要求とする要求を 5 回ずつ交互に動かす。5 分以上かかる。`docs/wave-acoustics-benchmark.md` 16.1 節）、`"[report][wave-cpus]"` が少ない CPU での `processBlock`（48 kHz、512 と 128 サンプルで、低域だけを計算し直すあいだ、部屋を変えて全部を計算し直すあいだ、低域を Off にして部屋を変えるあいだ。スレッドの数は、その数の CPU の機械が選ぶ数と既定の数の 2 通り。`taskset -c 0,2` のように CPU を絞って動かす。`docs/wave-acoustics-benchmark.md` 17 節）、`"[report][convolution]"` がコンボルバの headSize と準備の時間、`"[report][processor]"` が `processBlock` の時間の分布、メモリ、IR が届くまでの時間、インスタンスの数ごとのスレッドと負荷（`processBlock` の表だけで約 40 分かかる。`SPATIAL_BENCH_RATE`、`SPATIAL_BENCH_IR`、`SPATIAL_BENCH_BLOCK` でその行だけに絞れる）。ほかの重い処理を止めた状態で測る。
- 出荷時の空間プリセット（`presets/*.json`）は、試聴用の部屋（`scripts/render-listening-irs.sh`）から `SPATIAL_PRESET_OUTPUT=$PWD/presets build/debug/tests/spatial_plugin_tests_artefacts/Debug/spatial_plugin_tests "[generate-presets]"` で作る（ctest では動かさない）。テストが、JSON が試聴用の部屋と同じことを確かめる。
- 管理スレッドのテストの上限時間は `tests/plugin/TestTimeLimits.h` にある。短い上限は、上限そのものを確かめるテストだけで使い、ほかのテストは 120 秒にする（サニタイザの構成で、正常な処理が短い上限を超えるため）。
- `build/release/cli/spatial_cli` は、引数で指定した直方体の部屋の IR を 32 bit float の WAV に書き、分析の表を出す（`--help`、README）。試聴用の IR は `scripts/render-listening-irs.sh` で作る（既定の書き出し先 `listening/step-5/` は Git の管理の外）。`--sound FILE` を付けると、その音源を各部屋に通した WAV を作る（ffmpeg が必要。development-plan.md 3.5 節）。`--playback headphones|speakers` で再生の方式を選ぶ（既定はヘッドホン。プラグインの既定は Step 7 からスピーカー）。`--wave-ir FILE` を付けると、FDTD の低域 IR（直接音を引いたもの。合成はしない）も WAV に書く（`--wave-max-frequency`、`--wave-points-per-wavelength`。`docs/acoustic-model.md` 8.11 節）。`--crossover auto|HZ` を付けると、書き出す IR と分析が、低域 IR と合成したハイブリッド IR になる（`docs/acoustic-model.md` 8.12 節）。低域の計算は予算（更新の回数 3 × 10¹⁰ 回、メモリ 512 MiB）を超えると計算しない。`--crossover auto` は 80 Hz まで下げて収め、そのほかは見積もりを出して止まる（終了コード 2）。`--wave-over-budget` で更新の回数の上限だけを外す（`docs/wave-acoustics-design.md` 6.2 節）。`--wave-threads N` で低域の計算のスレッドの数を決める（既定 1。結果はスレッドの数によらない）。`--late-weight amplitude` で、後期残響を振幅相補の重みにする（比較用。既定はエネルギー相補。`docs/hybrid-ir-design.md` 5.8 節）。`scripts/render-listening-irs.sh` は、`--crossover` を付けると部屋ごとに幾何音響だけと合成の 2 つを同じゲインで書き（`--amplitude-late` を足すと、振幅相補の合成も同じゲインで書く）、`--downmix` でステレオの音をモノラルにしてから通す。`--crossover 200,auto` のようにカンマで区切ると、値ごとの合成を `部屋-hybrid-値` の名前で同じゲインで書く（値が 1 つなら名前は `部屋-hybrid` のまま）。`--wave-over-budget` は Hz の値の合成だけに渡し（`auto` は予算に収める）、`--wave-threads N` は合成のすべてに渡す（LF-Step 8）。
- 別の実装（pyroomacoustics）との比較は `scripts/compare-pyroomacoustics.py` で行う（CI では動かさない。専用の Python の仮想環境に `scripts/validation-requirements.txt` の版を入れる。手順と結果は `docs/validation.md`）。`spatial_cli --report-json FILE` が、部屋の条件、鏡像音源、分析を JSON に書き、スクリプトはそれを pyroomacoustics に渡す。
- 低域の FDTD と別の実装（PFFDTD、コミット `aa319f6`）との比較は `scripts/compare-pffdtd.py` で行う（CI では動かさない。合否でなく報告。PFFDTD はリポジトリの外に取得してエンジンをビルドし、Python 3.9 の専用の仮想環境に `scripts/pffdtd-requirements.txt` の版を入れる。こちらの信号は `spatial_core_bench "[report][pffdtd]"` が書く。手順はスクリプトの冒頭、結果は `docs/wave-acoustics-validation.md` 8.3.1 節）。
- テストの実行中に JUCE のアサーション（`jassert`）が 1 回でも出たら、テストのプログラムは失敗で終わる（`tests/plugin/TestMain.cpp`）。
- テストの名前（`TEST_CASE` の 1 つ目の引数）は ASCII の字だけで書く。Windows の ctest は、名前の ASCII でない字を「?」に替えてテストのプログラムに渡すので、テストが見つからずに失敗する（Step 10）。
- オーディオスレッドで呼ばれるコードをテストするときは、呼び出しを `spatial::test::runAsAudioThread` で包む。`rtsan` の構成では、その中でメモリの確保やブロックするロックが起きるとテストが止まる。
- CI（`.github/workflows/ci.yml`）は組織の自前のランナー（ラベル `fast`）で、Linux の 5 構成（`core-only`、`release`＋pluginval＋手元のソースの確認、`asan`、`tsan`、`rtsan`）を動かす。テストと pluginval は Xvfb の仮想の画面の上で、GUI のテストも含めて動かす。Pull Request のたびと、Actions の「Run workflow」で手で起動したときに動く。Pull Request をマージしたあとの main では動かさない（所有者の決定、2026-12-05。requirements.md 6.7 節）。
- Windows と macOS は、GitHub のランナーで手で起動したときだけ確かめる（`.github/workflows/cross-platform.yml`。release のビルド、ctest、pluginval の strictness 10）。Pull Request にラベル `windows-macos` を付けると動く（もう一度動かすには、外して付け直す）。main に入ったあとは「Run workflow」でも動かせる。成果物はアップロードせず、キャッシュも使わない（HRTF のデータが入るため）。macOS の計測（`.github/workflows/macos-measure.yml`。JUCE を使わない release の構成で `spatial_core_bench "[report][wave-threads]"` だけを動かし、結果はログに出る）は、ラベル `macos-measure` で動く（所有者の決定、2026-12-07）。2 つのラベルは、片方の実行が終わってから付ける。ラベルを 1 つ付けると両方のワークフローが起動する。ラベルの合わないほうはジョブを飛ばして終わるが、そのとき、同じ Pull Request で実行中の同じワークフローの実行を止める（どちらも `concurrency` の `cancel-in-progress` が真で、組は Pull Request ごと。2026-12-07 に PR #26 で起きた）。
- ctest は、テストのプリセットの設定（`CMakePresets.json` の `jobs`）で 8 件ずつ同時に動かす（所有者の決定、2026-12-05。並列数は計測で決めた。test-strategy.md 2 節）。テストは、ほかのテストと同時に動いても結果が変わらないように書く。ファイルやフォルダを決まった名前で作らず、`tests/plugin/TestTemporaryFolder.h` のように毎回別の名前で作る。1 件ずつ動かすときは `--parallel 1` を付ける（`cross-platform.yml` はそうしている）。
- 版は `CMakeLists.txt` の `project(... VERSION ...)`（いまは 1.1.0。LF-Step 8 で上げた。タグ `v1.1.0` はマージのあと）。`scripts/install-local.sh` が、release のビルドの VST3 を `~/.vst3`、Standalone を `~/.local/bin/spatial-reverb` に写す（Linux だけ。開発中のシンボリックリンクも置き換えるので、ビルドし直したら実行し直す）。入れたものも他人に渡さない。
