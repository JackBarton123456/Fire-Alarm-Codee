#include <WiFiS3.h>
#include <ArduinoBLE.h>

const char* WIFI_SSID = "IphoneJb";
const char* WIFI_PASS = "123456789";
const char* THINGSPEAK_HOST = "api.thingspeak.com";
String THINGSPEAK_WRITE_KEY = "5WTW0ZHZPOYQ32S4";

const int TL_RED_PIN   = 4;
const int TL_AMBER_PIN = 3;
const int TL_GREEN_PIN = 2;

const int FLAME_PIN = 7;   
const int SMOKE_PIN = A0; 

bool FLAME_ACTIVE_LOW = true;

// ===== Edge settings =====
const unsigned long BASELINE_TIME_MS = 20000;  
const int SAMPLE_MS = 200;                      

int DELTA_WARN  = 20;
int DELTA_ALARM = 50;

int SLOPE_WARN  = 2;
int SLOPE_ALARM = 6;

int VOL_WARN    = 5;
int VOL_ALARM   = 12;


unsigned long lastSendMs = 0;
const unsigned long SEND_INTERVAL_MS = 20000;

WiFiClient client;


bool baselineReady = false;
unsigned long baselineStartMs = 0;
long baselineSum = 0;
int baselineCount = 0;
int baseline = 0;

int lastSmoke = 0;


const int WIN = 10;
int winBuf[WIN];
int winIdx = 0;
bool winFilled = false;


BLEService fireService("19B10000-E8F2-537E-4F6C-D104768A1214");


BLEIntCharacteristic smokeChar("19B10001-E8F2-537E-4F6C-D104768A1214", BLERead | BLENotify);
BLEByteCharacteristic flameChar("19B10002-E8F2-537E-4F6C-D104768A1214", BLERead | BLENotify);
BLEByteCharacteristic classChar("19B10003-E8F2-537E-4F6C-D104768A1214", BLERead | BLENotify);

void setTrafficLight(bool red, bool amber, bool green) {
  digitalWrite(TL_RED_PIN,   red   ? HIGH : LOW);
  digitalWrite(TL_AMBER_PIN, amber ? HIGH : LOW);
  digitalWrite(TL_GREEN_PIN, green ? HIGH : LOW);
}

int readFlameDetected() {
  int raw = digitalRead(FLAME_PIN);
  if (FLAME_ACTIVE_LOW) raw = !raw;
  return raw ? 1 : 0;
}


int computeVolatilityAndUpdate(int x) {
  winBuf[winIdx++] = x;
  if (winIdx >= WIN) { winIdx = 0; winFilled = true; }

  int n = winFilled ? WIN : winIdx;
  if (n < 3) return 0;

  long sum = 0;
  for (int i = 0; i < n; i++) sum += winBuf[i];
  int mean = (int)(sum / n);

  long mad = 0;
  for (int i = 0; i < n; i++) mad += abs(winBuf[i] - mean);

  return (int)(mad / n);
}

int edgeClassify(int smokeVal, int vol) {
  int delta = abs(smokeVal - baseline);
  int slope = smokeVal - lastSmoke; 


  int score = 0;

  if (delta > DELTA_WARN)  score++;
  if (delta > DELTA_ALARM) score++;

  if (slope > SLOPE_WARN)  score++;
  if (slope > SLOPE_ALARM) score++;

  if (vol > VOL_WARN)      score++;
  if (vol > VOL_ALARM)     score++;

  if (score >= 4) return 2;   // ALARM
  if (score >= 2) return 1;   // WARNING
  return 0;                   // OK
}

void connectWiFi() {
  Serial.print("Connecting to WiFi: ");
  Serial.println(WIFI_SSID);

  WiFi.begin(WIFI_SSID, WIFI_PASS);

  unsigned long start = millis();
  while (WiFi.status() != WL_CONNECTED) {
    delay(500);
    Serial.print(".");
    if (millis() - start > 20000) {
      Serial.println("\nWiFi timeout, retrying...");
      WiFi.disconnect();
      WiFi.begin(WIFI_SSID, WIFI_PASS);
      start = millis();
    }
  }

  Serial.println("\nWiFi connected!");
  Serial.print("IP: ");
  Serial.println(WiFi.localIP());
}

bool sendToThingSpeak(int smokeVal, int flameDetected, int edgeClass) {
  String url = "/update?api_key=" + THINGSPEAK_WRITE_KEY +
               "&field1=" + String(smokeVal) +
               "&field2=" + String(flameDetected) +
               "&field3=" + String(edgeClass);

  if (!client.connect(THINGSPEAK_HOST, 80)) {
    Serial.println("ThingSpeak connect failed.");
    client.stop();
    return false;
  }

  client.print(String("GET ") + url + " HTTP/1.1\r\n" +
               "Host: " + THINGSPEAK_HOST + "\r\n" +
               "Connection: close\r\n\r\n");

  unsigned long timeout = millis();
  while (client.connected() && millis() - timeout < 5000) {
    while (client.available()) {
      client.read();
      timeout = millis();
    }
  }
  client.stop();
  Serial.println("Sent to ThingSpeak.");
  return true;
}

void setupBLE() {
  if (!BLE.begin()) {
    Serial.println("BLE start failed. Check ArduinoBLE library / board support.");
    return;
  }

  BLE.setLocalName("FireAlarmNode");
  BLE.setDeviceName("FireAlarmNode");

  BLE.setAdvertisedService(fireService);
  fireService.addCharacteristic(smokeChar);
  fireService.addCharacteristic(flameChar);
  fireService.addCharacteristic(classChar);
  BLE.addService(fireService);

  smokeChar.writeValue(0);
  flameChar.writeValue((byte)0);
  classChar.writeValue((byte)0);

  BLE.advertise();
  Serial.println("BLE advertising as FireAlarmNode (M2M ready).");
}

void setup() {
  Serial.begin(9600);
  delay(1000);

  pinMode(TL_RED_PIN, OUTPUT);
  pinMode(TL_AMBER_PIN, OUTPUT);
  pinMode(TL_GREEN_PIN, OUTPUT);

  pinMode(FLAME_PIN, INPUT);

  setTrafficLight(false, false, true);

  baselineStartMs = millis();

  setupBLE();     
  connectWiFi();   

  Serial.println("Baseline learning started (20s). Keep air clean.");
}

void loop() {
  BLE.poll();

  int smokeVal = analogRead(SMOKE_PIN);
  int flameDetected = readFlameDetected();

  if (!baselineReady) {
    baselineSum += smokeVal;
    baselineCount++;

    if (millis() - baselineStartMs >= BASELINE_TIME_MS) {
      baseline = (baselineCount > 0) ? (int)(baselineSum / baselineCount) : smokeVal;
      baselineReady = true;
      lastSmoke = smokeVal;
      Serial.print("Baseline set to: ");
      Serial.println(baseline);
    }

    setTrafficLight(false, false, true);

    smokeChar.writeValue(smokeVal);
    flameChar.writeValue((byte)flameDetected);
    classChar.writeValue((byte)0);

    Serial.print("Learning... Smoke(A0): ");
    Serial.println(smokeVal);

    delay(SAMPLE_MS);
    return;
  }

  int vol = computeVolatilityAndUpdate(smokeVal);
  int edgeClass = edgeClassify(smokeVal, vol);

  if (flameDetected == 1) edgeClass = 2;

  if (edgeClass == 2)      setTrafficLight(true, false, false);   // Red
  else if (edgeClass == 1) setTrafficLight(false, true, false);   // Amber
  else                     setTrafficLight(false, false, true);   // Green

  int deltaSigned = smokeVal - baseline;
  int slope = smokeVal - lastSmoke;

  Serial.print("Smoke: "); Serial.print(smokeVal);
  Serial.print(" | Base: "); Serial.print(baseline);
  Serial.print(" | d: "); Serial.print(deltaSigned);
  Serial.print(" | slope: "); Serial.print(slope);
  Serial.print(" | vol: "); Serial.print(vol);
  Serial.print(" | Flame: "); Serial.print(flameDetected);
  Serial.print(" | EdgeClass: "); Serial.println(edgeClass);

  lastSmoke = smokeVal;

  smokeChar.writeValue(smokeVal);
  flameChar.writeValue((byte)flameDetected);
  classChar.writeValue((byte)edgeClass);

  if (millis() - lastSendMs >= SEND_INTERVAL_MS) {
    if (WiFi.status() != WL_CONNECTED) connectWiFi();
    sendToThingSpeak(smokeVal, flameDetected, edgeClass);
    lastSendMs = millis();
  }

  delay(SAMPLE_MS);
}
