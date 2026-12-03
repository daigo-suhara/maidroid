#include "ServoDriver.h"
#include "RobotConfig.h"
#include <Wire.h>
#include <math.h>

using namespace RobotConfig;

static float clampServoDeg(float deg) {
  if (deg < SERVO_MIN_DEG) return SERVO_MIN_DEG;
  if (deg > SERVO_MAX_DEG) return SERVO_MAX_DEG;
  return deg;
}

// =========================================================
// 1. DummyServoDriver
// =========================================================
bool DummyServoDriver::begin() {
  Serial.println("[Servo:Dummy] Initialized (No hardware required).");
  setPen(false);
  return true;
}

void DummyServoDriver::setAngle(uint8_t ch, float deg) {
  if (ch >= 3) return;
  _lastAngles[ch] = clampServoDeg(deg);

  // シリアル溢れ防止のため 200ms 間隔で間引きログ出力
  uint32_t now = millis();
  if (now - _lastLogMs >= 200) {
    _lastLogMs = now;
    Serial.printf("[Servo:Dummy] L=%.1f deg, R=%.1f deg, Pen=%s\n",
                  _lastAngles[SERVO_CH_LEFT],
                  _lastAngles[SERVO_CH_RIGHT],
                  _penDown ? "DOWN" : "UP");
  }
}

void DummyServoDriver::setPen(bool down) {
  if (_penDown == down) return;
  _penDown = down;
  float angle = down ? LIFT_DOWN_ANGLE : LIFT_UP_ANGLE;
  _lastAngles[SERVO_CH_LIFT] = angle;
  Serial.printf("[Servo:Dummy] Pen -> %s (%.1f deg)\n", down ? "DOWN" : "UP", angle);
}

// =========================================================
// 2. I2CServoDriver (Port.A: Wire GPIO32/33 専用)
// =========================================================
bool I2CServoDriver::begin() {
  // 内部I2C (Wire1) には一切触れず，Port.A (Wire) のみを初期化
  Wire.begin(I2C_PORTA_SDA, I2C_PORTA_SCL, I2C_PORTA_FREQ_HZ);

  Wire.beginTransmission(I2C_8SERVOS_ADDR);
  uint8_t err = Wire.endTransmission();
  if (err != 0) {
    Serial.printf("[Servo:I2C] Device not found at 0x%02X on Port.A (err=%u)\n",
                  I2C_8SERVOS_ADDR, err);
    _ready = false;
    return false;
  }

  // M5 Unit 8Servos: CH0..CH2 をサーボ角度モード (mode=3) に設定
  // レジスタ 0x00..0x07: 各チャンネルの動作モード設定
  for (uint8_t ch = 0; ch < 3; ++ch) {
    writeRegister8(0x00 + ch, 3);
  }

  _ready = true;
  Serial.printf("[Servo:I2C] M5 Unit 8Servos ready at 0x%02X (Port.A GPIO%d/%d)\n",
                I2C_8SERVOS_ADDR, I2C_PORTA_SDA, I2C_PORTA_SCL);
  setPen(false);
  return true;
}

bool I2CServoDriver::writeRegister8(uint8_t reg, uint8_t val) {
  Wire.beginTransmission(I2C_8SERVOS_ADDR);
  Wire.write(reg);
  Wire.write(val);
  return (Wire.endTransmission() == 0);
}

void I2CServoDriver::setAngle(uint8_t ch, float deg) {
  if (!_ready || ch >= 8) return;
  uint8_t angleByte = (uint8_t)roundf(clampServoDeg(deg));
  // M5 Unit 8Servos: 角度書き込みレジスタ 0x50 + ch (0..180)
  writeRegister8(0x50 + ch, angleByte);
}

void I2CServoDriver::setPen(bool down) {
  _penDown = down;
  setAngle(SERVO_CH_LIFT, down ? LIFT_DOWN_ANGLE : LIFT_UP_ANGLE);
}

// =========================================================
// 3. PwmServoDriver (LEDC CH4, 5, 6 / I2S非競合)
// =========================================================
bool PwmServoDriver::begin() {
#if defined(ESP_ARDUINO_VERSION_MAJOR) && (ESP_ARDUINO_VERSION_MAJOR >= 3)
  const bool okL = ledcAttachChannel(PWM_PIN_LEFT,  PWM_FREQ_HZ, PWM_RES_BITS, LEDC_CH_LEFT);
  const bool okR = ledcAttachChannel(PWM_PIN_RIGHT, PWM_FREQ_HZ, PWM_RES_BITS, LEDC_CH_RIGHT);
  const bool okZ = ledcAttachChannel(PWM_PIN_LIFT,  PWM_FREQ_HZ, PWM_RES_BITS, LEDC_CH_LIFT);
  if (!okL || !okR || !okZ) {
    Serial.printf("[Servo:PWM] Failed to attach LEDC channels (L=%d, R=%d, Z=%d)\n",
                  okL ? 1 : 0, okR ? 1 : 0, okZ ? 1 : 0);
    return false;
  }
#else
  ledcSetup(LEDC_CH_LEFT,  PWM_FREQ_HZ, PWM_RES_BITS);
  ledcSetup(LEDC_CH_RIGHT, PWM_FREQ_HZ, PWM_RES_BITS);
  ledcSetup(LEDC_CH_LIFT,  PWM_FREQ_HZ, PWM_RES_BITS);

  ledcAttachPin(PWM_PIN_LEFT,  LEDC_CH_LEFT);
  ledcAttachPin(PWM_PIN_RIGHT, LEDC_CH_RIGHT);
  ledcAttachPin(PWM_PIN_LIFT,  LEDC_CH_LIFT);
#endif

  Serial.printf("[Servo:PWM] Initialized LEDC CH %u/%u/%u on GPIO %d/%d/%d\n",
                LEDC_CH_LEFT, LEDC_CH_RIGHT, LEDC_CH_LIFT,
                PWM_PIN_LEFT, PWM_PIN_RIGHT, PWM_PIN_LIFT);
  setPen(false);
  return true;
}

uint32_t PwmServoDriver::degToDuty(float deg) const {
  float clamped = clampServoDeg(deg);
  float pulseUs = SERVO_MIN_PULSE_US +
                  (clamped / 180.0f) * (float)(SERVO_MAX_PULSE_US - SERVO_MIN_PULSE_US);
  const float periodUs = 1000000.0f / (float)PWM_FREQ_HZ; // 20000us @ 50Hz
  const uint32_t maxDuty = (1UL << PWM_RES_BITS) - 1;
  return (uint32_t)roundf((pulseUs / periodUs) * (float)maxDuty);
}

void PwmServoDriver::setAngle(uint8_t ch, float deg) {
  uint8_t ledcCh = LEDC_CH_LEFT;
  if (ch == SERVO_CH_RIGHT)     ledcCh = LEDC_CH_RIGHT;
  else if (ch == SERVO_CH_LIFT) ledcCh = LEDC_CH_LIFT;
#if defined(ESP_ARDUINO_VERSION_MAJOR) && (ESP_ARDUINO_VERSION_MAJOR >= 3)
  ledcWriteChannel(ledcCh, degToDuty(deg));
#else
  ledcWrite(ledcCh, degToDuty(deg));
#endif
}

void PwmServoDriver::setPen(bool down) {
  _penDown = down;
  setAngle(SERVO_CH_LIFT, down ? LIFT_DOWN_ANGLE : LIFT_UP_ANGLE);
}

// =========================================================
// ファクトリ関数
// =========================================================
IServoDriver* createActiveServoDriver() {
#if defined(USE_I2C_SERVO_UNIT)
  static I2CServoDriver driver;
  return &driver;
#elif defined(USE_DIRECT_PWM)
  static PwmServoDriver driver;
  return &driver;
#else
  static DummyServoDriver driver;
  return &driver;
#endif
}