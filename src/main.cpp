#include <Arduino.h>

// ----------------------------------------------------------------------------
// Various preprocessor directives in this file are marked as
// HAS_<FEATURE>, which, if enabled, automatically tries to connect
// to the real sensor. If the define isn't active, it creates a "dummy"
// version of the sensor, outputting fake data for testing and development
// purposes.
// 
// This is intended to assist developers who do not have the physical hardware
// but can contribute to the data processing and IoT connectivity parts of this
// project.
// ----------------------------------------------------------------------------

// -- BME280 Temperature/Humidity/Pressure Sensor --
#ifdef HAS_BME280
  #include <Adafruit_Sensor.h>
  #include <Adafruit_BME280.h>
  Adafruit_BME280 bme;
#endif

// -- LED Multi Seg Display --
#ifdef HAS_LED_DISPLAY
  #include <TM1637Display.h>
  // Module connection pins (Digital Pins)
  #define CLK 40
  #define DIO 39
  TM1637Display display(CLK, DIO);
#endif

// The amount of time (in milliseconds) between tests
#define TEST_DELAY   2000

// -- MQTT Parameters --
#include <WiFiMulti.h>
WiFiMulti wifiMulti;
#define DEVICE "ESP32"

// -- Influx DB Client
#include <InfluxDbClient.h>
#include <InfluxDbCloud.h>

#define INFLUXDB_URL "https://us-east-1-1.aws.cloud2.influxdata.com"
#define INFLUXDB_TOKEN "agsz5X5gh_n-33dOE2u-bRHlMC9v1NZiMBnL_TBwQ_w0HfloR_pdgTps7qPxhdas_upsc8smMa7c7SBXpbV-4A=="
#define INFLUXDB_ORG "5d8b645177e31682"
#define INFLUXDB_BUCKET "moldbuster"
#define TZ_INFO "AEST-10AEDT,M10.1.0,M4.1.0/3"
InfluxDBClient client(INFLUXDB_URL, INFLUXDB_ORG, INFLUXDB_BUCKET, INFLUXDB_TOKEN, InfluxDbCloud2CACert);
Point sensor(PERSONAL_ESP_NAME);

// Global variables for last read BME280 values
float temperature;
float humidity;
float pressure;

void displayLEDs(int8_t mode);

void setup() {
  Serial.begin(9600);
  unsigned status;
  while(!Serial); 

#ifdef HAS_LED_DISPLAY
  uint8_t data[] = { 0xff, 0xff, 0xff, 0xff };
  display.setBrightness(0x0f);
  // All segments on
  display.setSegments(data);
#endif

#ifdef HAS_BME280 
  Wire.begin(19, 20);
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
#else
  Serial.println("[DUMMY] Connected to BME280 sensor");
#endif
  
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
#ifdef HAS_BME280
  temperature = bme.readTemperature();
  humidity = bme.readHumidity();
  pressure = bme.readPressure();
#else
  // Dummy sensor curves
  temperature = 5 * sin(millis() / (float)10000) + 20;
  humidity = 50 * cos((millis()/ (float)5000) + 50) + 50;
  pressure = 5000;
  Serial.printf("[DUMMY] ");
#endif
  Serial.printf("Temperature: %fC\tHumidity: %f%%RH\tPressure: %fPa\n", temperature, humidity, pressure);
  displayLEDs(1);
  delay(400);
}


void displayLEDs(int8_t mode) {
  switch(mode) {
    // Temperature
    case(0):
    {
#ifdef HAS_LED_DISPLAY
      uint16_t temperature_int = (uint16_t)(temperature * 10);
      // Set bitmask for decimal point at second position (1 << 8 - 2)
      uint16_t dot_bitmask = 1 << (8 - 2);
      display.showNumberDecEx(temperature_int, dot_bitmask, false, 3, 0);
      display.showNumberHexEx(0xc, dot_bitmask, false, 1, 3);
#else
      Serial.printf("[DUMMY] LED Displaying %fC\n", temperature);
#endif
      break;
    }
    // Humidity
    case(1):
    {
#ifdef HAS_LED_DISPLAY
      // Technically only does a truncation cast 
      uint16_t humidity_int = (uint16_t)(humidity);
      display.showNumberDecEx(humidity_int, 0, false, 2, 0);
      // (r H)
      byte segments[] = {0b01010000, 0b01110110};
      display.setSegments(segments, 2, 2);
#else
      Serial.printf("[DUMMY] LED Displaying %f%% RH\n", humidity);
#endif
      break;
    }
  }

}