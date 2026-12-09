# AGENTS.md

このリポジトリで作業するエージェント向けの案内。

作業ルールは [CLAUDE.md](CLAUDE.md) にまとめてある。内容の重複を避けるため、ここには書き写さない。作業の前に必ず読むこと。

読む順番:

1. [CLAUDE.md](CLAUDE.md) — 進め方、設計上の決まり、報告の形式
2. [docs/development-plan.md](docs/development-plan.md) — いまどの Step か、次に何をするか
3. [docs/requirements.md](docs/requirements.md) — 要件と未決事項
4. 担当する部分の設計書（`docs/acoustic-model.md`、`docs/dsp-design.md`、`docs/threading-model.md`、`docs/gui-design.md`）
5. 低域の波動音響シミュレーション（LF-Step）を担当するときは、[docs/wave-acoustics-design.md](docs/wave-acoustics-design.md) と、そこから指す 5 つの文書

Step 10（品質改善とリリース準備）まで承認された（版 1.0.0）。低域の波動音響シミュレーション（FDTD）を足す計画の LF-Step 0（現状調査と基本設計）は承認された。LF-Step 1（FDTD の参照実装。1 スレッド、剛壁）はマージされた。LF-Step 2（吸音境界）は承認された。LF-Step 3（低域 IR の生成）は承認された。LF-Step 4、4b、2b、5、5b、6、7、7b、7c はマージされた。LF-Step 8（品質の検証。版 1.1.0、タグ `v1.1.0`）はマージされた（Pull Request #31）。そのあと、メニューとダイアログをエディタの中に出す変更をした（development-plan.md 7.1 節）。現在の位置の詳細は CLAUDE.md の「現在の位置」にある。
