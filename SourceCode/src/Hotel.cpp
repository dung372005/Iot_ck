#include <Arduino.h>
#include <ArduinoJson.h>
#include <DHTesp.h>
#include <PubSubClient.h>
#include <WiFi.h>
#include <WiFiClientSecure.h>
#include <atomic>
#include <esp_arduino_version.h>
#include <esp_system.h>
#include <math.h>
#include <time.h>
#include "Config.h"
#include "Hotel.h"
#include "BrokerCa.h"
#if __has_include("secrets/Secrets.h")
#include "secrets/Secrets.h"
#else
#include "secrets/Secrets.example.h"
#endif

namespace {
constexpr char DEVICE_TOPIC[] = "hotel/status";
constexpr char ENV_TOPIC[] = "hotel/env";
constexpr char CAGE_TOPIC[] = "hotel/cage/%u/status";
constexpr char CMD_TOPIC[] = "hotel/cage/+/cmd";
constexpr unsigned long PING_INTERVAL_MS = 70;
constexpr unsigned long ENV_INTERVAL_MS = 2500;
constexpr unsigned long REPORT_INTERVAL_MS = 5000;
constexpr unsigned long RETRY_MS = 5000;

struct CageReading {
  float cm = NAN;
  bool occupied = false;
  bool nearBowl = false;
  bool feeding = false;
  bool feedReady = false;
  bool fan = false;
  bool light = false;
  uint32_t feeds = 0;
};

struct Snapshot {
  CageReading cages[CAGE_COUNT];
  float temperature = NAN;
  float humidity = NAN;
  int mqRaw = 0;
  bool mqReady = false;
  bool mqAlarm = false;
};

struct Feeder {
  bool lastRaw = false;
  bool armed = false;
  bool hasFed = false;
  unsigned long rawChanged = 0;
  unsigned long openedAt = 0;
  unsigned long closedAt = 0;
};

struct Command {
  uint8_t cage;
  int8_t fan;
  int8_t light;
  int8_t feed;
};

Snapshot current;
Feeder feeders[CAGE_COUNT];
DHTesp dht;
QueueHandle_t reports = nullptr;
QueueHandle_t commands = nullptr;
WiFiClientSecure tls;
PubSubClient mqtt(tls);
uint32_t bootId;
unsigned long bootAt;
unsigned long lastPing;
unsigned long lastEnv;
unsigned long lastPrint;
size_t nextCage = 0;
std::atomic<int> wifiDisconnectReason{0};

void output(uint8_t pin, bool enabled, uint8_t active) {
  digitalWrite(pin, enabled ? active : !active);
}

void setCageLight(const CagePins& pins, bool enabled) {
  output(pins.light, enabled, LIGHT_ON_LEVEL);
  output(pins.extraLight, enabled, LIGHT_ON_LEVEL);
}

void servoPosition(const CagePins& pins, uint16_t pulseUs) {
  // 50 Hz, 16-bit LEDC. A frame is 20,000 microseconds.
  const uint32_t duty = (uint32_t(pulseUs) * 65536UL) / 20000UL;
#if ESP_ARDUINO_VERSION_MAJOR >= 3
  ledcWrite(pins.servo, duty);
#else
  ledcWrite(pins.pwmChannel, duty);
#endif
}

void startFeeding(size_t id, unsigned long now) {
  auto& cage = current.cages[id];
  auto& feeder = feeders[id];
  if (!ENABLE_FEEDERS || cage.feeding ||
      (feeder.hasFed && now - feeder.closedAt < FEED_COOLDOWN_MS)) return;
  const auto& pins = CAGE_PINS[id];
  servoPosition(pins, pins.openUs);
  feeder.hasFed = true;
  feeder.openedAt = now;
  cage.feeding = true;
  cage.feedReady = false;
}

void closeFeeder(size_t id, unsigned long now, bool completed) {
  const auto& pins = CAGE_PINS[id];
  auto& cage = current.cages[id];
  servoPosition(pins, pins.closedUs);
  cage.feeding = false;
  cage.feedReady = false;
  feeders[id].closedAt = now;
  if (completed) {
    ++cage.feeds;
    Serial.printf("[FEED] Cage %u, count %lu\n", unsigned(id + 1), (unsigned long)cage.feeds);
  }
}

void updateFeeder(size_t id, unsigned long now) {
  const auto& pins = CAGE_PINS[id];
  auto& cage = current.cages[id];
  auto& feeder = feeders[id];

  if (cage.feeding && now - feeder.openedAt >= FEED_OPEN_MS) {
    closeFeeder(id, now, true);
  }
  cage.feedReady = ENABLE_FEEDERS && !cage.feeding &&
                   (!feeder.hasFed || now - feeder.closedAt >= FEED_COOLDOWN_MS);

  const bool raw = digitalRead(pins.ir) == IR_ACTIVE;
  if (raw != feeder.lastRaw) {
    feeder.lastRaw = raw;
    feeder.rawChanged = now;
  }
  if (now - feeder.rawChanged < IR_DEBOUNCE_MS) return;

  cage.nearBowl = raw;
  if (!raw) {
    feeder.armed = true;
    return;
  }

  if (!feeder.armed) return;
  feeder.armed = false;
  startFeeding(id, now);
}

void measureCage(size_t id) {
  const auto& pins = CAGE_PINS[id];
  auto& cage = current.cages[id];
  digitalWrite(pins.trigger, HIGH);
  delayMicroseconds(10);
  digitalWrite(pins.trigger, LOW);
  const unsigned long echoUs = pulseIn(pins.echo, HIGH, 25000);
  const float cm = echoUs * 0.01715f;
  if (cm < 2.0f || cm > 400.0f) {
    cage.cm = NAN;
    return;
  }
  if (!isfinite(cage.cm)) cage.occupied = cm < OCCUPIED_BELOW_CM;
  if (cm < OCCUPIED_BELOW_CM) cage.occupied = true;
  if (cm >= EMPTY_AT_CM) cage.occupied = false;
  cage.cm = cm;
}

void measureEnvironment(unsigned long now) {
  const TempAndHumidity reading = dht.getTempAndHumidity();
  current.temperature = reading.temperature;
  current.humidity = reading.humidity;
  unsigned total = 0;
  for (uint8_t i = 0; i < 16; ++i) total += analogRead(MQ_PIN);
  current.mqRaw = (total + 8) / 16;
  current.mqReady = now - bootAt >= MQ_WARMUP_MS || current.mqReady;
  if (current.mqReady && MQ_THRESHOLD_RAW >= 0) {
    const int clearAt = max(0, MQ_THRESHOLD_RAW - MQ_HYSTERESIS_RAW);
    current.mqAlarm = current.mqAlarm ? current.mqRaw > clearAt : current.mqRaw >= MQ_THRESHOLD_RAW;
  }
}

void applyCommand(const Command& command) {
  const auto& pins = CAGE_PINS[command.cage];
  auto& cage = current.cages[command.cage];
  if (command.fan >= 0) {
    cage.fan = command.fan;
    output(pins.fan, cage.fan, FAN_ON_LEVEL);
  }
  if (command.light >= 0) {
    cage.light = command.light;
    setCageLight(pins, cage.light);
  }
  if (command.feed == 1) startFeeding(command.cage, millis());
  if (command.feed == 0 && cage.feeding) closeFeeder(command.cage, millis(), false);
}

int8_t readSwitch(JsonVariantConst value) {
  if (value.is<bool>()) return value.as<bool>();
  if (value.is<int>() && (value.as<int>() == 0 || value.as<int>() == 1)) return value.as<int>();
  return -1;
}

void onCommand(char* topic, byte* payload, unsigned int length) {
  uint8_t id;
  if (strcmp(topic, "hotel/cage/1/cmd") == 0) id = 0;
  else if (strcmp(topic, "hotel/cage/2/cmd") == 0) id = 1;
  else return;

  StaticJsonDocument<128> doc;
  if (deserializeJson(doc, payload, length) || !doc.is<JsonObject>()) return;
  const Command command{id, readSwitch(doc["fan"]), readSwitch(doc["light"]), readSwitch(doc["feed"])};
  if (command.fan < 0 && command.light < 0 && command.feed < 0) return;
  if (xQueueSend(commands, &command, 0) != pdTRUE) Serial.println("[MQTT] Command queue full");
}

void publish(const char* topic, const JsonDocument& doc) {
  char payload[320];
  const size_t length = serializeJson(doc, payload, sizeof(payload));
  if (!mqtt.publish(topic, reinterpret_cast<const uint8_t*>(payload), length, true)) {
    Serial.printf("[MQTT] Publish failed: %s\n", topic);
  }
}

void publishSnapshot(const Snapshot& sample, bool includeEnvironment) {
  StaticJsonDocument<320> doc;
  if (includeEnvironment) {
    doc["temperature"] = sample.temperature;
    doc["humidity"] = sample.humidity;
    doc["mq_raw"] = sample.mqRaw;
    doc["mq_ready"] = sample.mqReady;
    doc["mq_alert_enabled"] = MQ_THRESHOLD_RAW >= 0;
    doc["mq_alarm"] = sample.mqAlarm;
    publish(ENV_TOPIC, doc);
  }
  for (size_t i = 0; i < CAGE_COUNT; ++i) {
    const auto& cage = sample.cages[i];
    doc.clear();
    doc["distance_cm"] = cage.cm;
    if (isfinite(cage.cm)) doc["occupied"] = cage.occupied;
    else doc["occupied"] = nullptr;
    doc["near_bowl"] = cage.nearBowl;
    doc["feeding"] = cage.feeding;
    doc["manual_feed"] = ENABLE_FEEDERS;
    doc["feed_ready"] = cage.feedReady && !cage.feeding;
    doc["fan"] = cage.fan;
    doc["light"] = cage.light;
    doc["feed_count"] = cage.feeds;
    doc["boot_id"] = bootId;
    char topic[40];
    snprintf(topic, sizeof(topic), CAGE_TOPIC, unsigned(i + 1));
    publish(topic, doc);
  }
}

void mqttTask(void*) {
  WiFi.mode(WIFI_STA);
  WiFi.setAutoReconnect(false);
  WiFi.onEvent([](WiFiEvent_t, WiFiEventInfo_t info) {
    wifiDisconnectReason.store(info.wifi_sta_disconnected.reason);
  }, ARDUINO_EVENT_WIFI_STA_DISCONNECTED);
  Serial.println("[WiFi] Connecting...");
  WiFi.begin(WIFI_SSID, WIFI_PASSWORD);
  tls.setCACert(MQTT_CA_PEM);
  tls.setHandshakeTimeout(6);
  mqtt.setServer(MQTT_HOST, MQTT_PORT);
  mqtt.setCallback(onCommand);
  mqtt.setSocketTimeout(4);
  mqtt.setKeepAlive(15);
  mqtt.setBufferSize(512);
  char clientId[24];
  snprintf(clientId, sizeof(clientId), "hotel-%012llX", (unsigned long long)ESP.getEfuseMac());

  bool wifiConnected = false;
  bool wifiRetryPending = false;
  unsigned long wifiFailedAt = 0;
  unsigned long lastTry = millis() - RETRY_MS;
  unsigned long lastReport = 0;
  unsigned long lastNtpNotice = 0;
  Snapshot previous;
  for (;;) {
    const unsigned long now = millis();
    const int reason = wifiDisconnectReason.exchange(0);
    if (reason) {
      Serial.printf("[WiFi] Disconnect reason=%d\n", reason);
      wifiRetryPending = true;
      wifiFailedAt = now;
    }
    if (WiFi.status() == WL_CONNECTED) {
      wifiRetryPending = false;
      if (!wifiConnected) {
        wifiConnected = true;
        configTime(0, 0, "pool.ntp.org", "time.cloudflare.com");
        Serial.printf("[WiFi] IP %s\n", WiFi.localIP().toString().c_str());
      }
      if (time(nullptr) < 1704067200) {
        if (now - lastNtpNotice >= 15000) {
          lastNtpNotice = now;
          Serial.println("[NTP] Waiting for time synchronization");
        }
      } else {
        if (!mqtt.connected() && now - lastTry >= RETRY_MS) {
          const bool connected = mqtt.connect(clientId, MQTT_USERNAME, MQTT_PASSWORD,
                                              DEVICE_TOPIC, 1, true, "offline");
          lastTry = millis();
          if (connected && mqtt.subscribe(CMD_TOPIC, 1) &&
              mqtt.publish(DEVICE_TOPIC, "online", true)) {
            lastReport = millis() - REPORT_INTERVAL_MS;
            Serial.println("[MQTT] Online");
          } else if (connected) {
            tls.stop();
          } else {
            Serial.printf("[MQTT] Connection failed, state=%d\n", mqtt.state());
            if (mqtt.state() == MQTT_CONNECT_FAILED) {
              char error[160];
              if (tls.lastError(error, sizeof(error))) Serial.printf("[TLS] %s\n", error);
            }
          }
        }
        if (mqtt.connected() && mqtt.loop()) {
          Snapshot sample;
          if (xQueuePeek(reports, &sample, 0) == pdTRUE) {
            const unsigned long reportNow = millis();
            const bool periodic = reportNow - lastReport >= REPORT_INTERVAL_MS;
            bool changed = false;
            for (size_t i = 0; i < CAGE_COUNT; ++i) {
              const auto& a = sample.cages[i];
              const auto& b = previous.cages[i];
              changed |= a.fan != b.fan || a.light != b.light || a.feeding != b.feeding ||
                         a.feedReady != b.feedReady ||
                         a.feeds != b.feeds || a.occupied != b.occupied ||
                         isfinite(a.cm) != isfinite(b.cm) || a.nearBowl != b.nearBowl;
            }
            if (periodic || changed) {
              publishSnapshot(sample, periodic);
              previous = sample;
              if (periodic) lastReport = reportNow;
            }
          }
        }
      }
    } else {
      if (wifiConnected) {
        wifiConnected = false;
        tls.stop();
        Serial.println("[WiFi] Disconnected");
      }
      // Retry only after the station reports that its previous attempt ended.
      if (wifiRetryPending && now - wifiFailedAt >= RETRY_MS) {
        wifiRetryPending = false;
        Serial.println("[WiFi] Retrying...");
        WiFi.begin(WIFI_SSID, WIFI_PASSWORD);
      }
    }
    vTaskDelay(pdMS_TO_TICKS(20));
  }
}
}

void beginHotel() {
  bootAt = millis();
  bootId = esp_random();
  for (size_t i = 0; i < CAGE_COUNT; ++i) {
    const auto& pins = CAGE_PINS[i];
    pinMode(pins.trigger, OUTPUT);
    digitalWrite(pins.trigger, LOW);
    pinMode(pins.echo, INPUT);
    pinMode(pins.ir, INPUT);
    pinMode(pins.fan, OUTPUT);
    pinMode(pins.light, OUTPUT);
    pinMode(pins.extraLight, OUTPUT);
    output(pins.fan, false, FAN_ON_LEVEL);
    setCageLight(pins, false);
#if ESP_ARDUINO_VERSION_MAJOR >= 3
    if (!ledcAttach(pins.servo, 50, 16)) {
      Serial.printf("[SERVO] LEDC attach failed on GPIO %u\n", unsigned(pins.servo));
      continue;
    }
    servoPosition(pins, pins.closedUs);
#else
    ledcSetup(pins.pwmChannel, 50, 16);
    servoPosition(pins, pins.closedUs);
    ledcAttachPin(pins.servo, pins.pwmChannel);
#endif
  }
  analogReadResolution(12);
  analogSetPinAttenuation(MQ_PIN, ADC_11db);
  dht.setup(DHT_PIN, DHTesp::DHT11);
  lastEnv = bootAt;
  lastPing = bootAt;
  lastPrint = bootAt;

  if (!WIFI_SSID[0] || !MQTT_HOST[0] || !MQTT_USERNAME[0] || !MQTT_PASSWORD[0]) {
    Serial.println("[CONFIG] Fill include/secrets/Secrets.h to enable Wi-Fi and MQTT.");
    return;
  }
  reports = xQueueCreate(1, sizeof(Snapshot));
  commands = xQueueCreate(16, sizeof(Command));
  if (!reports || !commands ||
      xTaskCreatePinnedToCore(mqttTask, "hotel-mqtt", 8192, nullptr, 1, nullptr, 0) != pdPASS) {
    Serial.println("[MQTT] Could not start network task");
  }
}

void serviceHotel() {
  const unsigned long now = millis();
  for (size_t i = 0; i < CAGE_COUNT; ++i) updateFeeder(i, now);
  Command command;
  if (commands) {
    for (uint8_t i = 0; i < 4 && xQueueReceive(commands, &command, 0) == pdTRUE; ++i) {
      applyCommand(command);
    }
  }
  if (now - lastPing >= PING_INTERVAL_MS) {
    lastPing = now;
    measureCage(nextCage);
    nextCage = (nextCage + 1) % CAGE_COUNT;
  }
  if (now - lastEnv >= ENV_INTERVAL_MS) {
    lastEnv = now;
    measureEnvironment(now);
  }
  if (now - lastPrint >= REPORT_INTERVAL_MS) {
    lastPrint = now;
    Serial.printf("[SENSORS] T=%.1f RH=%.1f MQ=%d C1=%.1fcm C2=%.1fcm\n",
                  current.temperature, current.humidity, current.mqRaw,
                  current.cages[0].cm, current.cages[1].cm);
  }
  if (reports) xQueueOverwrite(reports, &current);
}
