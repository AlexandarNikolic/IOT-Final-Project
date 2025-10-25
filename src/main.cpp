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
  #define BME280_SDA 19
  #define BME280_SCL 20
  #define BME280_ADDR 0x76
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

#ifdef HAS_RGB_LEDS
  #include <Adafruit_NeoPixel.h>
  #define RGB_LED_PIN 38
  #define NUM_PIXELS 13
  Adafruit_NeoPixel pixels(NUM_PIXELS, RGB_LED_PIN, NEO_GRB + NEO_KHZ800);
#endif

// -- MQTT Parameters --
#include <WiFiMulti.h>
WiFiMulti wifiMulti;
#define DEVICE "ESP32"

// -- Influx DB Client
#include <InfluxDbClient.h>
#include <InfluxDbCloud.h>

// -- IR Sender Details
#include <IRsend.h>
#define IR_PIN 4
IRsend irsend(IR_PIN);

#define INFLUXDB_URL "https://us-east-1-1.aws.cloud2.influxdata.com"
#define INFLUXDB_BUCKET "moldbuster"
#define TZ_INFO "AEST-10AEDT,M10.1.0,M4.1.0/3"
InfluxDBClient client(INFLUXDB_URL, INFLUXDB_ORG, INFLUXDB_BUCKET, INFLUXDB_TOKEN, InfluxDbCloud2CACert);

// Set web server port to
WiFiServer server(80);

// Variable to store the HTTP request
String header;

// Previous time
uint32_t previous_client_time = 0;
// Define timeout time in milliseconds
const uint32_t client_timeout = 5000;

// Constant commands for controlling aircon
// Note signals are little endian
#define NEC_ADDR 0xE710
const uint32_t cmd_power = irsend.encodeNEC(NEC_ADDR, 0xFF00);
const uint32_t cmd_high = irsend.encodeNEC(NEC_ADDR, 0xE916);
const uint32_t cmd_dry = irsend.encodeNEC(NEC_ADDR, 0xF30C);

// How long between sending commands?
#define IR_SEND_WAIT_TIME 500
TaskHandle_t rgb_led_task;

// --- RGB LEDs Config ---
#define LED_SPEED 10

// Enum for updating LED actions
enum LED_ACTION {
  NONE,
  AIRCON_TURNED_ON,
  AIRCON_TURNED_OFF
};

// Volatile var for tracking recent LED actions.
// - Updated by main thread tasks.
// - Consumed by subthread LED tasks (i.e. set back to `NONE`).
volatile LED_ACTION recent_action = NONE;

// How long between uploading data to InfluxDB?
#define DATA_UPLOAD_INTERVAL 5000

// Last sensor capture time
uint32_t last_sensor_capture = 0;

// Global variables for last read BME280 values
float temperature;
float humidity;
float pressure;

// Lower and upper humidity levels.
float low_humidity_thres = 35;
float high_humidity_thres = 60;

// Initial state of aircon.
// We'll need to keep track of this as this is stateless from our end.
// - i.e. our `cmd_power` command is identical for ON and OFF.
bool isAirconOn = false;
// Prevent turning on or off the aircon within some time of the last action.
// Will prevent lockup states from doing undefined actions.
#define AIRCON_COOLDOWN_TIME (5 * 1000)
uint32_t last_aircon_change = 0;

void displayLEDs(int8_t mode);
void displayRGB(void * parameter);
void airconLogic();
void webServer();
void captureSensorData();

void setup() {
  Serial.begin(9600);
  unsigned status;
  while(!Serial); 

  // Begin sending over IR
  irsend.begin();

#ifdef HAS_LED_DISPLAY
  uint8_t data[] = { 0xff, 0xff, 0xff, 0xff };
  display.setBrightness(0x0f);
  // All segments on
  display.setSegments(data);
#endif

#ifdef HAS_RGB_LEDS
  pixels.begin();
  pixels.setBrightness(20);
  pixels.clear();
  pixels.show();
  xTaskCreatePinnedToCore(
    displayRGB,
    "RGB LED Task",
    10000,
    NULL,
    1,
    &rgb_led_task,
    0
  );
#endif

#ifdef HAS_BME280 
  Wire.begin(BME280_SDA, BME280_SCL);
  status = bme.begin(BME280_ADDR, &Wire);  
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

  Serial.println("WiFi connected.");
  Serial.println("IP address: ");
  Serial.println(WiFi.localIP());
  server.begin();

  timeSync(TZ_INFO, "pool.ntp.org", "time.nis.gov");

  if(client.validateConnection()) {
    Serial.print("Connected to InfluxDB: ");
    Serial.println(client.getServerUrl());
  } else {
    Serial.print("InfluxDB connection failed: ");
    Serial.println(client.getLastErrorMessage());
  }
}

void loop() {
  // Do we need to upload sensor data?
  if(millis() - last_sensor_capture >= DATA_UPLOAD_INTERVAL) {
    captureSensorData();
    // Last sensor capture is updated after routine
    // as it takes a little while to run.
    last_sensor_capture = millis();
  }
  displayLEDs(1);
  // No aircon logic for the moment
  //airconLogic();

  webServer();
}

// Handles turning on and off aircon for bang-bang control.
// Diagram of bang-bang control algorithm:
// Aircon    |  OFF  | ON | OFF |
// ----------|-------|----|-----| <= Upper Humidity Threshold
//           |       --   |    -|
// Humidity  |     --| -  |  -- |
//           |   --  |  - |--   |
//           | --    |   --     | <= Lower Humidity Threshold
//           |_____ TIME >> ____|

void airconLogic() {
  // Only process further logic if we have finished the cooldown.
  if(millis() - last_aircon_change < AIRCON_COOLDOWN_TIME) {
    Serial.println(last_aircon_change);
    return;
  }
  // If humidity is lower than threshold,
  // and aircon is currently ON.
  if(humidity <= low_humidity_thres && isAirconOn) {
    last_aircon_change = millis();
    recent_action = AIRCON_TURNED_OFF;
    isAirconOn = false;
    // turn off aircon
    Serial.println("Turning off aircon...");
    irsend.sendNEC(cmd_power); 
  }
  // If humidity is higher than threshold,
  // and aircon is currently OFF
  if(humidity >= high_humidity_thres && !isAirconOn) {
    last_aircon_change = millis();
    isAirconOn = true;
    recent_action = AIRCON_TURNED_ON;
    // turn on aircon
    Serial.println("Turning on aircon...");
    irsend.sendNEC(cmd_power); 
    // Delay before sending more commands 
    delay(IR_SEND_WAIT_TIME);
    irsend.sendNEC(cmd_dry);
    delay(IR_SEND_WAIT_TIME);
    irsend.sendNEC(cmd_high);
    return;
  }
}

void captureSensorData() {
#ifdef HAS_BME280
  temperature = bme.readTemperature();
  humidity = bme.readHumidity();
  pressure = bme.readPressure();
#else
  // Dummy sensor curves
  temperature = 5 * sin(millis() / (float)10000) + 20;
  humidity = 50 * cos((millis()/ (float)5000) + 50) + 50;
  pressure = 100000;
  Serial.printf("[DUMMY] ");
#endif
  Serial.printf("Temperature: %fC\tHumidity: %f%%RH\tPressure: %fPa\n", temperature, humidity, pressure);
  // Post to InfluxDB
  Point point(PERSONAL_ESP_NAME);
  point.addField("humidity", humidity);
  point.addField("temperature", temperature);
  point.addField("pressure", pressure);
  Serial.println(point.toLineProtocol());
  client.writePoint(point);
  Serial.println(client.getLastErrorMessage());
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

void displayRGB(void *parameter) {
  while(true) {
    // First, let's check if we need to display a recent LED event.
    switch(recent_action) {
      case(AIRCON_TURNED_ON):
      case(AIRCON_TURNED_OFF):
        // Green or red flashing depending on whether aircon was turned on or off.
        uint32_t color = pixels.Color(
          recent_action == AIRCON_TURNED_OFF ? 255 : 0,
          recent_action == AIRCON_TURNED_ON ? 255 : 0,
          0
        );
        for(uint16_t i = 0; i < 5; i++) {
          pixels.fill(pixels.Color(0, 255, 0));
          pixels.show();
          delay(300);
          pixels.clear();
          pixels.show();
          delay(300);
        } 
        break;
    }
    recent_action = NONE;
    // Wrapping hue pattern.
    // No need for mod as 16-bit Hue values will wrap automatically.
    uint16_t hue = (millis() * LED_SPEED);
    uint32_t fill_col = pixels.ColorHSV(hue, 255, 255);
    pixels.fill(fill_col);
    pixels.show();
  }
}

void webServer() {
  WiFiClient client = server.available();

  if (client) {
    uint32_t currentTime = millis();
    previous_client_time = currentTime;
    Serial.println("New Client.");
    String currentLine = "";

    while (client.connected() && currentTime - previous_client_time <= client_timeout) {
      currentTime = millis();
      if (client.available()) {
        char c = client.read();
        header += c;
        if (c == '\n') {
          if (currentLine.length() == 0) {
            // --- JSON endpoint for live data ---
            if (header.indexOf("GET /data") >= 0) {
              client.println("HTTP/1.1 200 OK");
              client.println("Content-Type: application/json");
              client.println("Connection: close");
              client.println();
              client.printf("{\"temperature\":%.2f,\"humidity\":%.2f,\"pressure\":%.2f}",
                            temperature, humidity, pressure);
              break;
            }

            // --- Main HTML page ---
            client.println("HTTP/1.1 200 OK");
            client.println("Content-type:text/html;charset=utf-8");
            client.println("Connection: close");
            client.println();

            if (header.indexOf("GET /aircon/on") >= 0) {
              Serial.println("Aircon on");
              // turn on aircon
              isAirconOn = true;
              Serial.println("Turning on aircon...");
              irsend.sendNEC(cmd_power);
            } else if (header.indexOf("GET /aircon/off") >= 0) {
              // turn off aircon
              isAirconOn = false;
              Serial.println("Turning off aircon...");
              irsend.sendNEC(cmd_power);
            }

            client.println("<!DOCTYPE html><html><head>");
            client.println("<meta charset='UTF-8'><meta name='viewport' content='width=device-width, initial-scale=1'>");
            client.println("<title>ESP32 Live Sensors</title>");
            client.println("<style>");
            client.println("html{font-family:Helvetica;text-align:center;background:#f7f7f7;}");
            client.println(".value{font-size:24px;margin:5px;}");
            client.println(".button{background-color:#4CAF50;border:none;color:white;padding:10px 30px;font-size:20px;cursor:pointer;}");
            client.println(".buttonTurnOff{background-color:#C1121F;}");
            client.println("</style>");
            client.println("</head><body><h1>ESP32 Live Sensors</h1>");

            // If the Aircon is off, it displays the ON button
            client.println("<p>Aircon is <span id='airconState'>" + String(isAirconOn ? "ON" : "OFF") + "</span></p>");
            client.println("<p><button id='airconBtn' class='button " + String(isAirconOn ? "buttonTurnOff" : "") + "'>");
            client.println(isAirconOn ? "TURN OFF" : "TURN ON");
            client.println("</button></p>");

            // Sensor data + graphs
            client.println("<p>Temperature: <span id='temp' class='value'>--</span></p>");
            client.println("<canvas id='tempChart' width='200' height='50'></canvas>");

            client.println("<p>Humidity: <span id='hum' class='value'>--</span></p>");
            client.println("<canvas id='humChart' width='200' height='50'></canvas>");

            client.println("<p>Pressure: <span id='pres' class='value'>--</span></p>");
            client.println("<canvas id='presChart' width='200' height='50'></canvas>");

            // Load Chart.js from CDN
            client.println("<script src='https://cdn.jsdelivr.net/npm/chart.js'></script>");

            // JavaScript logic
            client.println("<script>");
            client.println("let tempData=[],humData=[],presData=[],labels=[];");
            client.println("const tempChart=new Chart(document.getElementById('tempChart'),{type:'line',data:{labels:labels,datasets:[{label:'Temperature (°C)',data:tempData,borderColor:'red',fill:false}]},options:{animation:false,scales:{y:{beginAtZero:false}}}});");
            client.println("const humChart=new Chart(document.getElementById('humChart'),{type:'line',data:{labels:labels,datasets:[{label:'Humidity (%)',data:humData,borderColor:'blue',fill:false}]},options:{animation:false,scales:{y:{beginAtZero:false}}}});");
            client.println("const presChart=new Chart(document.getElementById('presChart'),{type:'line',data:{labels:labels,datasets:[{label:'Pressure (Pa)',data:presData,borderColor:'green',fill:false}]},options:{animation:false,scales:{y:{beginAtZero:false}}}});");

            client.println("async function updateData(){");
            client.println("const res=await fetch('/data');");
            client.println("const d=await res.json();");
            client.println("document.getElementById('temp').innerText=d.temperature.toFixed(2)+' °C';");
            client.println("document.getElementById('hum').innerText=d.humidity.toFixed(2)+' %';");
            client.println("document.getElementById('pres').innerText=d.pressure.toFixed(2)+' Pa';");
            client.println("const now=new Date().toLocaleTimeString();");
            client.println("if(labels.length>30){labels.shift();tempData.shift();humData.shift();presData.shift();}");
            client.println("labels.push(now);tempData.push(d.temperature);humData.push(d.humidity);presData.push(d.pressure);");
            client.println("tempChart.update();humChart.update();presChart.update();");
            client.println("}");

            client.println("document.getElementById('airconBtn').addEventListener('click', async ()=>{");
            client.println("const action = document.getElementById('airconState').innerText === 'ON' ? 'off' : 'on';");
            client.println("await fetch('/aircon/' + action);"); // background request to ESP32
            client.println("document.getElementById('airconState').innerText = action === 'on' ? 'ON' : 'OFF';");
            client.println("const btn=document.getElementById('airconBtn');");
            client.println("btn.innerText = action === 'on' ? 'TURN OFF' : 'TURN ON';");
            client.println("btn.classList.toggle('buttonTurnOff');");
            client.println("});");

            client.println("setInterval(updateData,2000); window.onload=updateData;");
            client.println("</script>");
            client.println("</body></html>");
            client.println();
            break;
          } else {
            currentLine = "";
          }
        } else if (c != '\r') {
          currentLine += c;
        }
      }
    }
    header = "";
    client.stop();
    Serial.println("Client disconnected.");
  }
}
