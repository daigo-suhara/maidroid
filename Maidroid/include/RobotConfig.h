#pragma once

#include <Arduino.h>

// =========================================================
// 1. サーボ駆動方式の選択 (platformio.ini の build_flags からも切替可能)
//    未指定時は実機サーボ無しでテスト可能な USE_DUMMY_SERVO をデフォルトとする
// =========================================================
#if !defined(USE_DUMMY_SERVO) && !defined(USE_I2C_SERVO_UNIT) && !defined(USE_DIRECT_PWM)
  #define USE_DUMMY_SERVO
#endif

namespace RobotConfig {

// =========================================================
// 2. メカ寸法パラメータ (5節リンク / 5-bar SCARA, 単位: mm)
// =========================================================
static constexpr float L1_SERVO_DIST = 25.8f; // 左右サーボ軸間距離
static constexpr float L2_ARM1_LEN   = 60.0f; // 第1アーム長 (サーボ側)
static constexpr float L3_ARM2_LEN   = 70.0f; // 第2アーム長 (ペン側)

// =========================================================
// 3. 作業領域 安全境界 (バウンディングボックス, 単位: mm)
// =========================================================
static constexpr float WORKSPACE_MIN_X = -50.0f;
static constexpr float WORKSPACE_MAX_X =  50.0f;
static constexpr float WORKSPACE_MIN_Y =  25.0f;
static constexpr float WORKSPACE_MAX_Y = 125.0f;

// ホーム座標 (mm)
static constexpr float HOME_X = 0.0f;
static constexpr float HOME_Y = WORKSPACE_MIN_Y;

// =========================================================
// 4. ペン昇降 (Z軸) & 動作速度設定
// =========================================================
static constexpr float    LIFT_DOWN_ANGLE   = 120.0f; // ペン接地角度 (deg)
static constexpr float    LIFT_UP_ANGLE     = 172.0f; // ペン退避角度 (deg)
static constexpr uint32_t LIFT_WAIT_MS      = 300;    // 昇降後の安定待ち時間 (ms)

static constexpr float    MIN_SPEED_MMS     = 10.0f;  // 最小速度 (mm/s)
static constexpr float    MAX_SPEED_MMS     = 300.0f; // 最大速度 (mm/s)
static constexpr float    DEFAULT_SPEED_MMS = 100.0f; // デフォルト描画速度 (mm/s)
static constexpr float    INTERP_STEP_MM    = 1.0f;   // 直線補間の分割ステップ (mm)
static constexpr float    POS_TOLERANCE_MM  = 0.1f;   // 位置比較許容誤差 (mm)

// =========================================================
// 5. サーボチャンネル定義
// =========================================================
static constexpr uint8_t SERVO_CH_LEFT  = 0;
static constexpr uint8_t SERVO_CH_RIGHT = 1;
static constexpr uint8_t SERVO_CH_LIFT  = 2;

// サーボ角の安全制限 (deg)
static constexpr float SERVO_MIN_DEG = 0.0f;
static constexpr float SERVO_MAX_DEG = 180.0f;

// =========================================================
// 6. ハードウェアピン・バス設定 (M5Stack Core2)
// =========================================================
// [I2Cサーボドライバ用] 側面 赤色 Port.A (Wire) 専用
// ※内部I2C (Wire1: GPIO21/22) はシステム保護のため絶対に使用しない
static constexpr int      I2C_PORTA_SDA      = 32;
static constexpr int      I2C_PORTA_SCL      = 33;
static constexpr uint32_t I2C_PORTA_FREQ_HZ  = 100000;
static constexpr uint8_t  I2C_8SERVOS_ADDR   = 0x25; // M5Stack Unit 8Servos デフォルトアドレス

// [Direct PWM用] M-BUS空きGPIO (外部5V電源必須，I2S非競合LEDCチャンネル明示指定)
static constexpr int     PWM_PIN_LEFT        = 13;
static constexpr int     PWM_PIN_RIGHT       = 14;
static constexpr int     PWM_PIN_LIFT        = 27;
static constexpr uint8_t LEDC_CH_LEFT        = 4;    // Timer 2 使用 (I2S/画面と非競合)
static constexpr uint8_t LEDC_CH_RIGHT       = 5;
static constexpr uint8_t LEDC_CH_LIFT        = 6;
static constexpr uint32_t PWM_FREQ_HZ        = 50;
static constexpr uint8_t  PWM_RES_BITS       = 16;
static constexpr uint32_t SERVO_MIN_PULSE_US = 500;
static constexpr uint32_t SERVO_MAX_PULSE_US = 2500;

} // namespace RobotConfig
```[cite: 2]

---

### 2. `src/Kinematics.h`

```cpp
#pragma once

#include <Arduino.h>

struct Point2D {
  float x;
  float y;
};

struct ArmAngles {
  float leftDeg;
  float rightDeg;
};

class Kinematics {
public:
  // 座標が安全作業領域内かを事前判定
  static bool isWithinWorkspace(float x, float y);

  // 座標を作業領域内へクランプ
  static Point2D clampToWorkspace(float x, float y);

  // 5節リンク逆運動学 (x, y) -> (leftDeg, rightDeg)
  // 到達不能座標・NaN/Inf 発生時はエラーログを出力し false を返す（絶対にクラッシュさせない）
  static bool solveIK(float x, float y, ArmAngles& outAngles);

private:
  static float clampUnit(float v);
};