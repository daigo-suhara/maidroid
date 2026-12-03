
SPEC.md — Maid Avatar Subsystem (M5Stack Core2 v1.3)

Version: 1.0-simplified / Target: M5Stack Core2 v1.3 (ESP32-PICO-D4) / Framework: PlatformIO + Arduino

1. 設計方針（m5stack-avatar 標準機能の活用）

元の 0.3-draft で自前実装していた「瞬き」「視線揺らぎ」「口唇同期」は、m5stack-avatar が内部タスク（drawLoop / lipSync）として標準装備しています。本仕様ではライブラリが持つ自律機能はそのまま任せ、上位アプリは「キャラクター見た目（Face）」「感情・アクション制御」「ランダム発話」の3点のみに集中します。

要素	担当レイヤ	実装方法
見た目 (Identity)	MaidFace (m5avatar::Face 継承)	標準パーツ（目・口・眉）＋ メイド用装飾（カチューシャ・リボン）の描画、カラーパレット設定
基本ふるまい (Idle)	m5stack-avatar 標準タスク	avatar.init() が自動で行うまばたき・視線移動・呼吸揺れをそのまま利用
制御可能なふるまい (Action)	MaidController	外部コマンド・タッチ・IMU（揺れ）を受け取り、setExpression() や振動・視線固定を実行
発話・ランダマイズ (Speech)	SpeechRandomizer + AquesTalkTTS	テンプレート結合による発話内容のランダム生成 ＋ 話速・アクセント記号のランダム化 ＋ 同梱 lipSync タスク


2. アーキテクチャとファイル構成

最小限のファイル構成で、ロジックと描画を綺麗に分離します。
コードを表示
図式の SVG をダウンロード

3. 依存関係（platformio.ini）

M5Unified / M5GFX は画面回転の破壊的変更を避けるため 0.2.x 系で固定し、m5stack-avatar と同梱 AquesTalk を利用します。
ini
[env:m5stack-core2]
platform  = espressif32
board     = m5stack-core2
framework = arduino
monitor_speed = 115200
board_build.partitions = huge_app.csv

lib_deps =
    m5stack/M5Unified@0.2.29
    m5stack/M5GFX@0.2.36
    https://github.com

build_flags =
    -D CORE2=1
    -std=gnu++17
コードは注意してご使用ください。

4. 各モジュールの詳細仕様


4-1. キャラクター見た目 (MaidFace)

• ベース: m5avatar::Face を継承またはコンポジション構成。
• パーツ構成:
	• 目・口・眉: m5stack-avatar 標準の EllipseEye / UShapeMouth / BowEyebrow（または GirlyFace テンプレート）をベースにサイズと位置を調整。
	• メイド装飾 (MaidHeadband Drawable): Drawable インターフェースを実装したカスタムパーツを Face に追加し、画面上部に白いフリルカチューシャとリボンを描画。
	• カラーパレット: 肌色背景（0xFAD8C0）、瞳（0x2B2B2B）、頬染め（Expression::Happy 時のみ TFT_PINK）。

4-2. 発話内容・音声ランダマイズ (SpeechRandomizer)

AquesTalk-ESP32 の音声記号列（ローマ字・ひらがな＋アクセント記号 ' ・疑問符 ? ・長音 ー）をプログラムで動かし、内容と抑揚・速さを毎回変化させます。
1. 発話内容のランダマイズ（スロット結合方式）:
	• [呼びかけ] × [メインメッセージ] × [語尾] のテーブルからランダムに1つずつ選択して結合。
	• 例：{"goshujinsama, ", "ano, ", "otsukaresamadesu, "} ＋ {"ocha o iremashouka", "kyou mo ganbarimashitane", "sukoshi kyuukei shimasenka"} ＋ {"?", "!", "."}
2. 話速のランダマイズ:
	• TTS.play(phrase, speed) の第2引数（標準 80〜100）を、感情に応じてランダム化。
	• 例：Happy 時は 95〜115（少し早口で明るく）、Sleepy 時は 65〜80（ゆっくり眠そう）、通常時は 80〜100。
3. 抑揚（アクセント・トーン）の擬似ランダマイズ:
	• AquesTalk はピッチ直接指定 API がないため、生成した音声記号列のアクセント位置（'）や語尾の上げ下げ（? / ー）を確率で変化させることで抑揚に揺らぎを出す。
4. リップシンク連動:
	• avatar.addTask(lipSync, "lipSync") を登録するだけで、TTS.play() 中の音量に応じて口が自動開閉する。

4-3. プログラム制御可能なふるまい (MaidController)

自律動作と外部からの制御を両立させるステートマシンです。
• プログラム制御API（シリアル通信 / 内部イベント共通）:
	• setMood(Expression expr, uint32_t durationMs): 指定した感情へ切り替え、一定時間後に Neutral へ自動復帰。
	• speakRandom(MoodCategory cat): カテゴリ（挨拶・喜び・困惑・独り言）に応じたランダム発話を実行。
	• reactAction(ActionType act): 視線移動（うなずき・キョロキョロ）＋ Core2内蔵バイブレーションモーター駆動の組み合わせアクション。
• 自律・センサー入力:
	• 無操作タイマー: 一定時間イベントがないと独り言をつぶやく、または Expression::Sleepy に移行。
	• 画面タッチ: 頭付近を撫でると Happy＋喜び発話、つつくと Angry または Doubt。
	• IMU（6軸センサー）: 本体を揺らすと Doubt＋驚き反応。

5. 実機到着前のPCデモキット（先行検証用）

Core2 実機が届くまでの間、この改訂版 SPEC.md の動作を Windows 11 PC 上で確認するため、以下の2つを並行して進めます。
1. PCブラウザ版シミュレータ（demo/index.html）:
	• MaidFace（カチューシャ・リボン・表情6種・自動瞬き・口パク）と SpeechRandomizer（スロット結合テキスト生成＋Web Speech API による話速・ピッチランダマイズ発話）を1つの HTML ファイルにまとめ、ブラウザを開くだけで動きと声の雰囲気をテストできるようにする。
2. PlatformIO 先行ビルド:
	• 上記 4 ファイル構成を VS Code 上に作成し、実機なしでビルド（Build: SUCCESS）まで通しておく。