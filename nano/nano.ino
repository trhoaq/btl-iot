#include <Wire.h>
#include <BH1750.h>
#include <DHT.h>
#include <Adafruit_INA219.h>
#include <SoftwareSerial.h>
#include "src/weather_protocol.h"

using namespace wn;
SoftwareSerial nodeSerial(2, 3); // RX D2 <- ESP TX7; TX D3 -> level shifter -> ESP RX8
BH1750 lightMeter;
Adafruit_INA219 ina219;
DHT dht(4, DHT22);
const uint8_t LED_POWER = 5, MEASURE_PIN = A1;
const char NODE_ID[] = "edge_001"; // Must match WEATHER_NODE_ID on ESP.
const uint32_t PERIOD_MS = 5000;
const float CLEAN_AIR_VOLTAGE = 0.6f;
bool bhReady = false, inaReady = false;
uint32_t seq = 0, lastSend = 0;

// Explicit prototypes keep Arduino's generated prototypes after these types.
void sendFrame(Type type, const void* payload, size_t size);
void readSensors(Record& record);

void sendFrame(Type type, const void* payload = nullptr, size_t size = 0) {
  Header header{0x4e57, (uint8_t)type, (uint16_t)size, 0};
  nodeSerial.write((const uint8_t*)&header, sizeof(header));
  if (size) nodeSerial.write((const uint8_t*)payload, size);
}

void readSensors(Record& record) {
  memset(&record, 0, sizeof(record));
  record.version = 1;
  strncpy(record.node, NODE_ID, sizeof(record.node) - 1);
  record.seq = ++seq;
  record.uptime_ms = millis();
  float values[7];
  values[0] = dht.readTemperature();
  values[1] = dht.readHumidity();
  values[2] = bhReady ? lightMeter.readLightLevel() : NAN;
  if (values[2] < 0) values[2] = NAN;
  digitalWrite(LED_POWER, LOW);
  delayMicroseconds(280);
  int raw = analogRead(MEASURE_PIN);
  delayMicroseconds(40);
  digitalWrite(LED_POWER, HIGH);
  delayMicroseconds(9680);
  values[3] = max(0.0f, 170.0f * (raw * (5.0f / 1024.0f) - CLEAN_AIR_VOLTAGE));
  if (inaReady) {
    values[4] = ina219.getBusVoltage_V() + ina219.getShuntVoltage_mV() / 1000.0f;
    values[5] = ina219.getCurrent_mA() / 1000.0f;
    values[6] = ina219.getPower_mW() / 1000.0f;
  } else {
    values[4] = values[5] = values[6] = NAN;
  }
  for (uint8_t i = 0; i < 7; i++) {
    if (!isnan(values[i]) && !isinf(values[i])) {
      record.valid |= 1u << i;
      record.values[i] = values[i];
    }
  }
}

void setup() {
  Serial.begin(9600);
  nodeSerial.begin(9600);
  Wire.begin();
#if defined(WIRE_HAS_TIMEOUT)
  Wire.setWireTimeout(25000, true);
#endif
  pinMode(LED_POWER, OUTPUT);
  digitalWrite(LED_POWER, HIGH);
  pinMode(MEASURE_PIN, INPUT);
  bhReady = lightMeter.begin(BH1750::CONTINUOUS_HIGH_RES_MODE);
  inaReady = ina219.begin();
  dht.begin();
  lastSend = millis() - PERIOD_MS;
  Serial.println(F("Nano edge_001: simple UART sender"));
}

void loop() {
  uint32_t now = millis();
  if (now - lastSend < PERIOD_MS) return;
  lastSend = now;
  Record record;
  readSensors(record);
  sendFrame(DATA, &record, sizeof(record));
  Serial.print(F("sent seq="));
  Serial.println(record.seq);
}
