#pragma once

#include <Arduino.h>
#include <M5Unified.h>

// =========================================================
// カラーパレット (HTML版 PALETTE 準拠 RGB888)
// =========================================================
namespace Palette {
  static constexpr uint32_t BgSkin       = 0xFAD8C0; // 肌色背景
  static constexpr uint32_t Eye          = 0x2B2B2B; // 瞳・眉・口・まつげライン
  // 頬染め: bgSkin(#FAD8C0) に rgba(255, 105, 150, 0.45) をアルファ合成した実効色
  static constexpr uint32_t CheekBlended = 0xFCA6AA;
  static constexpr uint32_t LaceWhite    = 0xFFFFFF; // カチューシャ白・ハイライト
  static constexpr uint32_t LaceShadow   = 0xE0D6D0; // フリル陰影
  static constexpr uint32_t Ribbon       = 0xFF5522; // メイドリボン
  static constexpr uint32_t MouthInner   = 0xD86C70; // 開口時の口内色
}

// =========================================================
// 表情・状態定義
// =========================================================
enum class Expression : uint8_t {
  Neutral = 0,
  Happy,
  Angry,
  Sad,
  Doubt,
  Sleepy
};

enum class BlinkState : uint8_t {
  Idle = 0,
  Closing,
  Opening
};

enum class EyelashMode : uint8_t {
  Open = 0,
  Happy,
  Closed
};

// =========================================================
// MaidAvatarRenderer (320x240 M5Canvas 描画クラス)
// =========================================================
class MaidAvatarRenderer {
public:
  Expression expression = Expression::Neutral;

  bool begin(M5GFX* display);
  void setExpression(Expression expr);
  void update(uint32_t now, bool speaking, float externalLipLevel);
  void draw(M5GFX* display);

private:
  M5Canvas   _canvas;
  bool       _spriteReady       = false;
  float      _eyeOpenRatio      = 1.0f;
  float      _mouthOpenRatio    = 0.0f;
  float      _gazeX             = 0.0f;
  float      _gazeY             = 0.0f;
  float      _targetGazeX       = 0.0f;
  float      _targetGazeY       = 0.0f;
  float      _breathOffset      = 0.0f;
  uint32_t   _nextBlinkTime     = 0;
  BlinkState _blinkState        = BlinkState::Idle;
  uint32_t   _nextSaccadeTime   = 0;
  uint32_t   _gazeOverrideUntil = 0;

  static inline bool timeReached(uint32_t now, uint32_t target) {
    return (int32_t)(now - target) >= 0;
  }

  uint16_t toColor565(uint32_t rgb888) const;
  void drawThickRoundLine(float x0, float y0, float x1, float y1, float thickness, uint32_t rgb888);
  void drawQuadraticBezier(float x0, float y0, float cx, float cy, float x1, float y1,
                           float thickness, uint32_t rgb888, int segments = 14);
  void drawThickArcRad(float cx, float cy, float radius, float startRad, float endRad,
                       float thickness, uint32_t rgb888, bool roundCaps = true);

  void drawMaidHeadband(int w, float by);
  void drawSideRibbon(float cx, float cy, float rot);
  void drawEyebrows(float by);
  void drawEyelashes(float x, float y, bool isLeft, EyelashMode mode, float openRatio);
  void drawEye(float x, float y, bool isLeft);
  void drawMouth(float x, float y);
};