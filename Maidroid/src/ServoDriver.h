#pragma once

#include <Arduino.h>

// サーボドライバ抽象基底クラス
class IServoDriver {
public:
  virtual ~IServoDriver() = default;
  virtual bool begin() = 0;
  virtual void setAngle(uint8_t ch, float deg) = 0;
  virtual void setPen(bool down) = 0;
  virtual bool isPenDown() const = 0;
};

// 1. 実機サーボ未接続テスト用ダミードライバ (シリアルログ出力)
class DummyServoDriver : public IServoDriver {
public:
  bool begin() override;
  void setAngle(uint8_t ch, float deg) override;
  void setPen(bool down) override;
  bool isPenDown() const override { return _penDown; }

private:
  bool     _penDown       = false;
  uint32_t _lastLogMs     = 0;
  float    _lastAngles[3] = {90.0f, 90.0f, 172.0f};
};

// 2. I2Cサーボドライバ (M5Stack Core2 Port.A: Wire GPIO32/33 専用)
//    ※デフォルトは M5Stack Unit 8Servos (0x25) プロトコル実装
class I2CServoDriver : public IServoDriver {
public:
  bool begin() override;
  void setAngle(uint8_t ch, float deg) override;
  void setPen(bool down) override;
  bool isPenDown() const override { return _penDown; }

private:
  bool _ready   = false;
  bool _penDown = false;
  bool writeRegister8(uint8_t reg, uint8_t val);
  bool writeRegisters(uint8_t reg, const uint8_t* data, size_t len);
  bool readRegisters(uint8_t reg, uint8_t* data, size_t len);
  void logDiagnostics(const char* tag);
};

// 3. Direct PWM サーボドライバ (M-BUS空きGPIO + 外部5V電源用，I2S非競合LEDC)
class PwmServoDriver : public IServoDriver {
public:
  bool begin() override;
  void setAngle(uint8_t ch, float deg) override;
  void setPen(bool down) override;
  bool isPenDown() const override { return _penDown; }

private:
  bool     _penDown = false;
  uint32_t degToDuty(float deg) const;
};

// ビルドフラグに応じたアクティブドライバ取得ファクトリ
IServoDriver* createActiveServoDriver();