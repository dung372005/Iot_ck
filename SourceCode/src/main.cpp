#include <Arduino.h>
#include "Config.h"
#include "Hotel.h"

void setup() {
  Serial.begin(115200);
  beginHotel();
}

void loop() {
  serviceHotel();
  vTaskDelay(pdMS_TO_TICKS(2));
}
