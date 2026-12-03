#pragma once

#include <Arduino.h>

#if !defined(USE_DUMMY_SERVO) && !defined(USE_I2C_SERVO_UNIT) && !defined(USE_DIRECT_PWM)
  #define USE_DUMMY_SERVO
#endif

namespace RobotConfig {

static constexpr float L1_SERVO_DIST = 25.8f;
static constexpr float L2_ARM1_LEN = 60.0f;
static constexpr float L3_ARM2_LEN = 70.0f;

static constexpr float WORKSPACE_MIN_X = -50.0f;
static constexpr float WORKSPACE_MAX_X = 50.0f;
static constexpr float WORKSPACE_MIN_Y = 25.0f;
static constexpr float WORKSPACE_MAX_Y = 125.0f;

static constexpr float HOME_X = 0.0f;
static constexpr float HOME_Y = WORKSPACE_MIN_Y;

static constexpr float LIFT_DOWN_ANGLE = 120.0f;
static constexpr float LIFT_UP_ANGLE = 172.0f;
static constexpr uint32_t LIFT_WAIT_MS = 300;

static constexpr float MIN_SPEED_MMS = 10.0f;
static constexpr float MAX_SPEED_MMS = 300.0f;
static constexpr float DEFAULT_SPEED_MMS = 100.0f;
static constexpr float INTERP_STEP_MM = 1.0f;
static constexpr float POS_TOLERANCE_MM = 0.1f;

static constexpr uint8_t SERVO_CH_LEFT = 0;
static constexpr uint8_t SERVO_CH_RIGHT = 1;
static constexpr uint8_t SERVO_CH_LIFT = 2;

static constexpr float SERVO_MIN_DEG = 0.0f;
static constexpr float SERVO_MAX_DEG = 180.0f;

static constexpr int I2C_PORTA_SDA = 32;
static constexpr int I2C_PORTA_SCL = 33;
static constexpr uint32_t I2C_PORTA_FREQ_HZ = 100000;
static constexpr uint8_t I2C_8SERVOS_ADDR = 0x25;

static constexpr int PWM_PIN_LEFT = 13;
static constexpr int PWM_PIN_RIGHT = 14;
static constexpr int PWM_PIN_LIFT = 27;
static constexpr uint8_t LEDC_CH_LEFT = 4;
static constexpr uint8_t LEDC_CH_RIGHT = 5;
static constexpr uint8_t LEDC_CH_LIFT = 6;
static constexpr uint32_t PWM_FREQ_HZ = 50;
static constexpr uint8_t PWM_RES_BITS = 16;
static constexpr uint32_t SERVO_MIN_PULSE_US = 500;
static constexpr uint32_t SERVO_MAX_PULSE_US = 2500;

} // namespace RobotConfig
