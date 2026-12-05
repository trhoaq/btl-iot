
#include <Wire.h>
#include <BH1750.h>
#include <DHT.h>
#include <Adafruit_INA219.h>
#include <SoftwareSerial.h>

SoftwareSerial nodeSerial(2, 3);

BH1750 lightMeter;
Adafruit_INA219 ina219;

#define DHTPIN 4
#define DHTTYPE DHT22

DHT dht(DHTPIN, DHTTYPE);

bool bh1750Ready = false;
bool ina219Ready = false;

const int measurePin = A1;
const int ledPower = 5;

const unsigned int samplingTime = 280;
const unsigned int deltaTime = 40;
const unsigned int sleepTime = 9680;

const float cleanAirVoltage = 0.6;

const char nodeID[] = "edge_001";
const uint8_t version = 1;

uint32_t seq = 0;

float lux = NAN;
float temperature = NAN;
float humidity = NAN;

float voMeasured = 0;
float calcVoltage = 0;
float dustDensity = NAN;

float busVoltage = NAN;
float shuntVoltage = NAN;
float current_mA = NAN;
float power_mW = NAN;
float sourceVoltage = NAN;

const unsigned long interval = 2000;
unsigned long previousMillis = 0;

void setup() {
  Serial.begin(9600);
  nodeSerial.begin(9600);

  Wire.begin();

  bh1750Ready = lightMeter.begin(
    BH1750::CONTINUOUS_HIGH_RES_MODE
  );

  ina219Ready = ina219.begin();

  dht.begin();

  pinMode(measurePin, INPUT);
  pinMode(ledPower, OUTPUT);

  digitalWrite(ledPower, HIGH);
}

void readLight() {
  if (bh1750Ready) {
    lux = lightMeter.readLightLevel();

    if (lux < 0) {
      lux = NAN;
    }
  } else {
    lux = NAN;
  }
}

void readDHT() {
  humidity = dht.readHumidity();
  temperature = dht.readTemperature();
}

void readDust() {
  digitalWrite(ledPower, LOW);
  delayMicroseconds(samplingTime);

  voMeasured = analogRead(measurePin);

  delayMicroseconds(deltaTime);
  digitalWrite(ledPower, HIGH);
  delayMicroseconds(sleepTime);

  calcVoltage = voMeasured * (5.0 / 1024.0);

  dustDensity = 170.0 * (calcVoltage - cleanAirVoltage);

  if (dustDensity < 0) {
    dustDensity = 0;
  }
}

void readINA219() {
  if (ina219Ready) {
    busVoltage = ina219.getBusVoltage_V();
    shuntVoltage = ina219.getShuntVoltage_mV();
    current_mA = ina219.getCurrent_mA();
    power_mW = ina219.getPower_mW();

    sourceVoltage = busVoltage + shuntVoltage / 1000.0;
  } else {
    busVoltage = NAN;
    shuntVoltage = NAN;
    current_mA = NAN;
    power_mW = NAN;
    sourceVoltage = NAN;
  }
}

void printValue(Stream &port, float value, uint8_t digits) {
  if (isnan(value) || isinf(value)) {
    port.print(F("null"));
  } else {
    port.print(value, digits);
  }
}

void sendTelemetry(Stream &port, unsigned long uptime) {
  port.print(F("{\"version\":"));
  port.print(version);

  port.print(F(",\"node_id\":\""));
  port.print(nodeID);

  port.print(F("\",\"type\":\"telemetry\""));

  port.print(F(",\"seq\":"));
  port.print(seq);

  port.print(F(",\"uptime_ms\":"));
  port.print(uptime);

  port.print(F(",\"data\":{"));

  port.print(F("\"temperature\":"));
  printValue(port, temperature, 2);

  port.print(F(",\"humidity\":"));
  printValue(port, humidity, 2);

  port.print(F(",\"illuminance\":"));
  printValue(port, lux, 2);

  port.print(F(",\"dust_density\":"));
  printValue(port, dustDensity, 2);

  port.print(F(",\"voltage\":"));
  printValue(port, sourceVoltage, 3);

  port.print(F(",\"current\":"));
  printValue(port, current_mA, 2);

  port.print(F(",\"power\":"));
  printValue(port, power_mW, 2);

  port.println(F("}}"));
}

void loop() {
  unsigned long currentMillis = millis();

  if (currentMillis - previousMillis >= interval) {
    previousMillis = currentMillis;

    readLight();
    readDHT();
    readDust();
    readINA219();

    seq++;

    unsigned long uptime = millis();

    sendTelemetry(nodeSerial, uptime);
    sendTelemetry(Serial, uptime);
  }
}
