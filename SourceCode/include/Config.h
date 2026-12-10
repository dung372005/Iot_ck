#pragma once

constexpr uint16_t MQTT_PORT = 8883;

constexpr uint8_t DHT_PIN = 4;
constexpr uint8_t MQ_PIN = 36;
constexpr int MQ_THRESHOLD_RAW = -1;  // Set after calibration. -1 disables alerts.
constexpr int MQ_HYSTERESIS_RAW = 50;
constexpr unsigned long MQ_WARMUP_MS = 180000;
constexpr unsigned long FEED_OPEN_MS = 1500;
constexpr unsigned long FEED_COOLDOWN_MS = 60000;
constexpr unsigned long IR_DEBOUNCE_MS = 150;
constexpr float OCCUPIED_BELOW_CM = 45.0f;
constexpr float EMPTY_AT_CM = 47.0f;
constexpr bool ENABLE_FEEDERS = true;
constexpr uint8_t IR_ACTIVE = LOW;
constexpr uint8_t FAN_ON_LEVEL = HIGH;
constexpr uint8_t LIGHT_ON_LEVEL = HIGH;

struct CagePins {
  uint8_t trigger, echo, ir, servo, fan, light, extraLight, pwmChannel;
  uint16_t closedUs, openUs;
};

constexpr CagePins CAGE_PINS[] = {
    {26, 25, 34, 13, 27, 16, 21, 0, 1000, 1600},
    {33, 32, 35, 14, 12, 17, 19, 1, 1000, 1600}
};
constexpr size_t CAGE_COUNT = sizeof(CAGE_PINS) / sizeof(CAGE_PINS[0]);
