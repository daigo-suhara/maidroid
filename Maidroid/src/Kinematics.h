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