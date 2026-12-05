# Maidroid

M5Stack Core2 で動作するメイドアバター × 5節リンク SCARA ペンプロッタ描画ロボットのファームウェアです。

- **Core 1 (UI / 演出)**: 320x240 メイドアバター描画（瞬き・視線移動・呼吸揺れ・6種表情・リップシンク）およびステートマシン制御
- **Core 0 (制御 / 音声)**: Gコード解釈・直線補間・5節リンク逆運動学 (IK)・サーボ駆動、および LittleFS 上の WAV 非同期再生とリアルタイム RMS 口パク計算

## ディレクトリ構成

```text
maidroid/
├── platformio.ini                 # PlatformIO プロジェクト設定 (m5stack-core2)
├── include/
│   ├── RobotConfig.h              # メカ寸法・作業領域・サーボCH・ピン定義
│   ├── avatar/
│   │   ├── AudioLipsync.h         # WAV 非同期再生・RMS リップシンク計算
│   │   └── MaidAvatarRenderer.h   # メイドアバター描画クラス・表情/パレット定義
│   └── robot/
│       ├── GCodeRunner.h          # Gコードキュー実行・ハート軌道生成・補間制御
│       ├── Kinematics.h           # 5節リンク SCARA 逆運動学・作業領域判定
│       └── ServoDriver.h          # サーボドライバ抽象層 (Dummy / I2C 8Servos / Direct PWM)
├── src/
│   ├── main.cpp                   # エントリポイント・ステートマシン・キャリブレーションUI
│   ├── avatar/
│   │   ├── AudioLipsync.cpp
│   │   └── MaidAvatarRenderer.cpp
│   └── robot/
│       ├── GCodeRunner.cpp
│       ├── Kinematics.cpp
│       └── ServoDriver.cpp
├── data/                          # LittleFS 書込用ボイスデータ (16kHz / 16bit / Mono WAV)
└── tools/
    └── generate_wavs.py           # VOICEVOX API による WAV 生成スクリプト
```

## ビルド・書き込み手順 (PlatformIO)

1. **ファームウェアのビルド・書き込み**
   ```bash
   pio run -t upload
   ```
2. **音声データ (`data/`) の LittleFS 書き込み**
   ```bash
   pio run -t uploadfs
   ```
3. **シリアルモニタ**
   ```bash
   pio device monitor
   ```

サーボ駆動方式は `platformio.ini` の `build_flags` で切り替えられます（デフォルト: `-DUSE_I2C_SERVO_UNIT`、未接続テスト用: `-DUSE_DUMMY_SERVO`、M-BUS 直結 PWM: `-DUSE_DIRECT_PWM`）。

## 本体ボタン・シリアル操作

### 通常モード
- **BtnA タップ**: ハート描画ジョブ開始
- **BtnA 長押し (2秒)**: 緊急停止（キュー破棄・ペンUP・ホーム復帰）
- **BtnB タップ**: アバター表情の順送り（デバッグ用）
- **BtnB 長押し (1.5秒)**: サーボキャリブレーションモードへ移行
- **BtnC タップ**: ボイスランダム単発再生（デバッグ用）

### キャリブレーションモード操作
- **BtnA タップ**: テスト角度プリセット切替（`90/90` → `120/120` → `60/60` → `HOME`）
- **BtnB タップ**: ペン UP / DOWN 切替
- **BtnC タップ**: キャリブレーション終了（ホーム復帰）

### シリアルコマンド (115200 bps)
- `cal`: キャリブレーションモード開始（90°/90° プリセット）
- `set <left_deg> <right_deg>`: 左右サーボ角を直接指定
- `pen <0|1>`: ペン UP (`0`) / DOWN (`1`) 切替
- `home`: ホーム座標へ復帰し通常モードへ戻る
