# Fincept Terminal: ブルームバーグ端末の代替になる無料のオープンソース金融ターミナル

**Fincept Terminal** は、Windows、macOS、Linux で使える無料のオープンソース金融ターミナルです。株の分析、AI リサーチ、バックテスト、ペーパートレードとライブ取引、オプション価格の計算、ポートフォリオのリスク管理、経済データを、1 つのデスクトップアプリにまとめています。

[**ダウンロード**](https://github.com/Fincept-Corporation/FinceptTerminal/releases/latest) · [インストールガイド](../guides/install-fincept-terminal-windows-mac-linux.md) · [Enterprise](https://finceptterminal.ai/enterprise) · [Discord](https://discord.gg/ae87a8ygbN) · [English](../../README.md)

![無料で使える株の分析ソフト Fincept Terminal のダッシュボード画面](../../images/Dashboard.png)

## このソフトでできること

| やりたいこと | 主な機能 | ガイド |
|---|---|---|
| 株の分析 | 企業の財務データ、DCF 法による企業価値評価、株のスクリーニング、チャート、ニュース | [Bloomberg Terminal alternative](../guides/bloomberg-terminal-alternative.md) |
| AI による株式分析 | 37 の AI エージェント、チャット、自分の LLM キーまたは Ollama 経由のローカルモデル | [AI stock analysis](../guides/ai-stock-analysis-agents.md) |
| 株の自動売買 (アルゴ取引) | コード不要のストラテジービルダー、スキャナー、証券会社の API | [Algo trading software](../guides/algorithmic-trading-software-broker-api.md) |
| バックテストとペーパートレード | 5 つのエンジン、ウォークフォワードテスト、モンテカルロ法、仮想資金の口座 | [Backtesting software](../guides/backtesting-paper-trading-software.md) |
| オプションとポートフォリオ | オプション価格の計算、グリークス、ボラティリティ・サーフェス、VaR、ポートフォリオ最適化 | [Options pricing and DCF](../guides/options-pricing-dcf-portfolio-optimization.md) |
| 暗号資産 | 14 の取引所、板情報、Polymarket と Kalshi | [Crypto trading terminal](../guides/crypto-trading-terminal-prediction-markets.md) |
| 市場データと経済データ | 204 のコネクタ (うち 145 は API キー不要) | [Stock data](../guides/free-stock-market-data-api-python.md) · [Economic data](../guides/free-economic-data-api-fred-imf-world-bank.md) |
| Claude Code、Codex、Cursor との連携 | 自分のパソコンで動く MCP サーバーを内蔵 | [MCP server](../guides/mcp-server-stock-market-data.md) |

<sub>各ガイドは英語です。</sub>

## 日本の投資家の方へ

- 東証の銘柄は、コードの後ろに `.T` を付けます (例: `7203.T`)。
- 公的データは、e-Stat (ご自身の API キーが必要です) と日本銀行に対応しています。
- 日本の証券会社との接続はありません。調査、バックテスト、ペーパートレード (仮想資金での模擬売買) は利用できます。
- 米国株は、お持ちの口座に応じて Alpaca または Interactive Brokers を通じて取引できます。米国株の分析ツールとしても使えます。

## インストール

| OS | ファイル |
|---|---|
| Windows 10 / 11 (x64) | `.exe` |
| macOS (Apple シリコン) | `.dmg` |
| Ubuntu 22.04 以降、Debian 12 以降 | `.deb` |
| その他の Linux ディストリビューション | Flatpak |

すべてのファイルは[リリースページ](https://github.com/Fincept-Corporation/FinceptTerminal/releases/latest)にあります。初回起動時に無料の Fincept アカウントを作成してサインインすると、アプリが専用の Python を自動でインストールします。ソースからビルドしたい開発者の方は [GETTING_STARTED.md](../GETTING_STARTED.md) をご覧ください。

## オープンソース版と Enterprise 版の違い

このリポジトリは、AGPL-3.0 で公開している無料版です。学習、個人利用、学術研究向けで、リリースは月 1 回です。[Fincept Terminal Enterprise](https://finceptterminal.ai/enterprise) は企業やプロの方向けの非公開版で、独自のデータ、AI クレジット、優先サポートが付きます。現在の料金は[料金ページ](https://finceptterminal.ai/pricing)でご確認ください。

## よくある質問

**Fincept Terminal は無料ですか。**
はい。費用がかかるのは、ご自身で選んで接続するデータや AI サービスの分だけです。

**本物のブルームバーグ端末ですか。**
いいえ。独立したプロジェクトです。Bloomberg のデータやチャットはありませんが、調査、分析、取引に使えます。

**プログラミングは必要ですか。**
いいえ。Python がわかる方は、自分のスクリプトを追加できます。

**バックテスト ツールとしても使えますか。**
はい。5 つのエンジン、ウォークフォワードテスト、モンテカルロ法、仮想資金の口座を備えています。

## データの出どころ

**Fincept が所有するのはこのリポジトリのコードであり、それを使って閲覧する市場データではありません。** ターミナルはお使いのコンピューター上で動くソフトウェアです。Fincept はこれを通じて取引所の価格データを提供・販売・再販売していません。

- **価格データはご自身のソースから取得されます。** 気配値、チャート、板情報、オプションチェーン（NSE、BSE、その他あらゆる取引所）は、ターミナルがお使いのマシン上で、選択したソース（ご自身の証券口座、取引所の公開フィード、Yahoo Finance などのプロバイダー）から、ご自身のログインまたは API キーを使って直接取得します。
- **各ソースのデータには、そのソースのルールが適用されます。** 取引所や証券会社は通常、データを本人の利用に限って許可しています。公開表示や第三者への提供には、通常、取引所のライセンスが必要です（NSE の場合は NSE Data & Analytics）。Kite Connect などの証券会社 API は個人利用向けです。
- **Fincept アカウントの機能**（サインイン、Fincept クレジットによる AI、そして有効にした場合のご自身のウォッチリストとポートフォリオの同期）は Fincept のサーバーを利用します。

## ライセンス

**AGPL-3.0-or-later**。全文は [LICENSE](https://github.com/Fincept-Corporation/FinceptTerminal/blob/main/LICENSE) にあります。

個人利用、学習、学術研究には無償です。AGPL-3.0 は**寛容型ではなく、強いコピーレフト**です。改変したビルドを配布する場合、あるいは他者がアクセスするサービスとして稼働させる場合、改変内容を同じライセンスで公開しなければなりません。多くの法務部門にとって議論はこの一点で決着します。だからこそ企業は、プロプライエタリで管理すべきコピーレフト義務のない **[Enterprise](https://finceptterminal.ai/enterprise)** を選びます。配布を伴わない個人利用には義務は生じません。

Fincept は本リポジトリについて、個別の商用ライセンスや学術ライセンスの販売を終了しました。商用・法人・大学の用途は、**[Fincept Terminal Enterprise](https://finceptterminal.ai/enterprise)** が対応します。

**商標。** 「Fincept」「Fincept Terminal」および Fincept ロゴは Fincept Corporation の商標です。フォーク、派生物、リブランド製品、商用製品での使用には事前の書面による許可が必要です。

<sub>Bloomberg および Bloomberg Terminal は Bloomberg Finance L.P. の商標です。Fincept は Bloomberg と提携関係にありません。本ページの内容は投資助言ではありません。 · 英語原文: [README.md](../../README.md)</sub>
