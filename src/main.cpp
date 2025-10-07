#include <Arduino.h>

#include <Adafruit_Sensor.h>
#include <Adafruit_BME280.h>

// -- LED Multi Seg Display --
#include <TM1637Display.h>

// Module connection pins (Digital Pins)
#define CLK 40
#define DIO 39

// The amount of time (in milliseconds) between tests
#define TEST_DELAY   2000
TM1637Display display(CLK, DIO);

// -- MQTT Parameters --
#include <WiFiMulti.h>
WiFiMulti wifiMulti;
#define DEVICE "ESP32"
Adafruit_BME280 bme;

// -- Influx DB Client
#include <InfluxDbClient.h>
#include <InfluxDbCloud.h>

#define WIFI_SSID "john internet 2g"
#define WIFI_PASSWORD "john password"

#define INFLUXDB_URL "https://us-east-1-1.aws.cloud2.influxdata.com"
#define INFLUXDB_TOKEN "agsz5X5gh_n-33dOE2u-bRHlMC9v1NZiMBnL_TBwQ_w0HfloR_pdgTps7qPxhdas_upsc8smMa7c7SBXpbV-4A=="
#define INFLUXDB_ORG "5d8b645177e31682"
#define INFLUXDB_BUCKET "moldbuster"
#define TZ_INFO "AEST-10AEDT,M10.1.0,M4.1.0/3"
InfluxDBClient client(INFLUXDB_URL, INFLUXDB_ORG, INFLUXDB_BUCKET, INFLUXDB_TOKEN, InfluxDbCloud2CACert);
Point sensor("liamesp32");

// Global variables for last read BME280 values
float temperature;
float humidity;
float pressure;

void displayLEDs(int8_t mode);

void setup() {
  Serial.begin(9600);
  unsigned status;
  while(!Serial); 

  uint8_t data[] = { 0xff, 0xff, 0xff, 0xff };
  display.setBrightness(0x0f);

  // All segments on
  display.setSegments(data);

  Wire.begin(19, 20);
    
  // default settings
  status = bme.begin(0x76, &Wire);  
  // You can also pass in a Wire library object like &Wire2
  // status = bme.begin(0x76, &Wire2)
  if (!status) {
    Serial.println("Could not find a valid BME280 sensor, check wiring, address, sensor ID!");
    Serial.print("SensorID was: 0x"); Serial.println(bme.sensorID(),16);
    Serial.print("        ID of 0xFF probably means a bad address, a BMP 180 or BMP 085\n");
    Serial.print("   ID of 0x56-0x58 represents a BMP 280,\n");
    Serial.print("        ID of 0x60 represents a BME 280.\n");
    Serial.print("        ID of 0x61 represents a BME 680.\n");
    while (1) delay(10);
  }
  Serial.println("Connected to BME280 sensor");
  
  WiFi.mode(WIFI_STA);
  wifiMulti.addAP(WIFI_SSID, WIFI_PASSWORD);

  Serial.print("Connecting to WiFi");
  while(wifiMulti.run() != WL_CONNECTED) {
    Serial.print(".");
    delay(100);
  }

  timeSync(TZ_INFO, "pool.ntp.org", "time.nis.gov");

  if(client.validateConnection()) {
    Serial.print("Connected to InfluxDB: ");
    Serial.println(client.getServerUrl());
  } else {
    Serial.print("InfluxDB connection failed: ");
    Serial.println(client.getLastErrorMessage());
  }

  // Add tags
  sensor.addTag("device", DEVICE);
  sensor.addTag("location", "home");
  sensor.addTag("esp32_id", String(WiFi.BSSIDstr().c_str()));
}

void loop() {
  temperature = bme.readTemperature();
  humidity = bme.readHumidity();
  pressure = bme.readPressure();
  Serial.printf("Temperature: %fC\tHumidity: %f%%RH\tPressure: %fPa\n", temperature, humidity, pressure);
  displayLEDs(1);
  delay(400);
}


void displayLEDs(int8_t mode) {
  switch(mode) {
    // Temperature
    case(0):
    {
      uint16_t temperature_int = (uint16_t)(temperature * 10);
      // Set bitmask for decimal point at second position (1 << 8 - 2)
      uint16_t dot_bitmask = 1 << (8 - 2);
      display.showNumberDecEx(temperature_int, dot_bitmask, false, 3, 0);
      display.showNumberHexEx(0xc, dot_bitmask, false, 1, 3);
      break;
    }
   case(1):
      {
        // Technically only does a truncation cast 
        uint16_t humidity_int = (uint16_t)(humidity);
        display.showNumberDecEx(humidity_int, 0, false, 2, 0);
        // (r H)
        byte segments[] = {0b01010000, 0b01110110};
        display.setSegments(segments, 2, 2);
        break;
      }
  }

}