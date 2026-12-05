#include "robot/Kinematics.h"
#include "RobotConfig.h"
#include <math.h>

using namespace RobotConfig;

bool Kinematics::isWithinWorkspace(float x, float y) {
  if (isnan(x) || isinf(x) || isnan(y) || isinf(y)) {
    return false;
  }
  return (x >= WORKSPACE_MIN_X && x <= WORKSPACE_MAX_X &&
          y >= WORKSPACE_MIN_Y && y <= WORKSPACE_MAX_Y);
}

Point2D Kinematics::clampToWorkspace(float x, float y) {
  if (isnan(x) || isinf(x)) x = HOME_X;
  if (isnan(y) || isinf(y)) y = HOME_Y;

  if (x < WORKSPACE_MIN_X) x = WORKSPACE_MIN_X;
  if (x > WORKSPACE_MAX_X) x = WORKSPACE_MAX_X;
  if (y < WORKSPACE_MIN_Y) y = WORKSPACE_MIN_Y;
  if (y > WORKSPACE_MAX_Y) y = WORKSPACE_MAX_Y;
  return {x, y};
}

float Kinematics::clampUnit(float v) {
  if (v < -1.0f) return -1.0f;
  if (v >  1.0f) return  1.0f;
  return v;
}

bool Kinematics::solveIK(float x, float y, ArmAngles& outAngles) {
  // 1. 入力値および作業領域バウンディングボックスの事前ガード
  if (!isWithinWorkspace(x, y)) {
    Serial.printf("[IK Error] Target (%.2f, %.2f) out of workspace bounds.\n", x, y);
    return false;
  }

  const float halfL1 = L1_SERVO_DIST * 0.5f;
  const float maxReach = L2_ARM1_LEN + L3_ARM2_LEN;
  const float minReach = fabsf(L2_ARM1_LEN - L3_ARM2_LEN);

  // 左右サーボ軸中心からの相対ベクトル
  // 左サーボ: (-L1/2, 0), 右サーボ: (+L1/2, 0)
  const float dxL = x + halfL1;
  const float dyL = y;
  const float distL = sqrtf(dxL * dxL + dyL * dyL);

  const float dxR = x - halfL1;
  const float dyR = y;
  const float distR = sqrtf(dxR * dxR + dyR * dyR);

  // 2. 物理到達距離チェック (ゼロ除算および三角形不成立の防止)
  if (distL <= minReach + 1e-3f || distL >= maxReach - 1e-3f ||
      distR <= minReach + 1e-3f || distR >= maxReach - 1e-3f) {
    Serial.printf("[IK Error] Unreachable distance at (%.2f, %.2f): dL=%.2f, dR=%.2f (valid: %.2f..%.2f)\n",
                  x, y, distL, distR, minReach, maxReach);
    return false;
  }

  // 3. 余弦定理による角度算出 (acos 引数を [-1.0, 1.0] へ厳密クランプ)
  const float l2Sq = L2_ARM1_LEN * L2_ARM1_LEN;
  const float l3Sq = L3_ARM2_LEN * L3_ARM2_LEN;

  const float cosAlphaL = clampUnit((distL * distL + l2Sq - l3Sq) / (2.0f * distL * L2_ARM1_LEN));
  const float cosAlphaR = clampUnit((distR * distR + l2Sq - l3Sq) / (2.0f * distR * L2_ARM1_LEN));

  const float alphaL = acosf(cosAlphaL);
  const float alphaR = acosf(cosAlphaR);

  const float betaL = atan2f(dyL, dxL);
  const float betaR = atan2f(dyR, dxR);

  // 外開き肘構成 (左アームは +alphaL，右アームは -alphaR)
  const float radToDeg = 180.0f / (float)M_PI;
  const float thetaL = (betaL + alphaL) * radToDeg;
  const float thetaR = (betaR - alphaR) * radToDeg;

  // 4. NaN / Inf 最終チェック
  if (isnan(thetaL) || isinf(thetaL) || isnan(thetaR) || isinf(thetaR)) {
    Serial.printf("[IK Error] NaN/Inf detected at (%.2f, %.2f)\n", x, y);
    return false;
  }

  // 5. サーボ可動角ガード (0..180 deg)
  if (thetaL < SERVO_MIN_DEG || thetaL > SERVO_MAX_DEG ||
      thetaR < SERVO_MIN_DEG || thetaR > SERVO_MAX_DEG) {
    Serial.printf("[IK Error] Servo angle out of range at (%.2f, %.2f): L=%.2f, R=%.2f\n",
                  x, y, thetaL, thetaR);
    return false;
  }

  outAngles.leftDeg  = thetaL;
  outAngles.rightDeg = thetaR;
  return true;
}