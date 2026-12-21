#include <LCD_I2C.h>
#include <WiFi.h>
#include <WiFiClientSecure.h>
#include <HTTPClient.h>
#include <math.h>
#include <stdlib.h>
#include <vector>

LCD_I2C lcd(0x27, 16, 2);

const int thermistorPin = 34;
const float seriesResistor = 10000.0;
const float nominalResistance = 10000.0;
const float nominalTempK = 25.0 + 273.15;
const float betaCoefficient = 3470.0;
const float supplyVoltage = 5.0;

const int redPin = 25;
const int greenPin = 26;
const int bluePin = 27;

const bool isCommonAnode = false;

const char* ssid = "*************"; //removed for repositry
const char* password = "********"; //removed for repositry

const char* scriptURL = "https://script.google.com/macros/s/AKfycbzaOh8cx1aC4QwSYrREIE8xu34vO-b9NqWO3t-BBfneqRGMpx3wCbbuxuJjRKz8SHNn4g/exec";

const char* nodeID = "Node1";

const unsigned long sensorInterval = 1000;
const unsigned long uploadInterval = 30000;
const unsigned long retrievalInterval = 3000;
const unsigned long lcdCycleInterval = 5000;
const unsigned long staleThresholdSeconds = 90;

unsigned long lastSensorRead = 0;
unsigned long lastUpload = 0;
unsigned long lastRetrieval = 0;
unsigned long lastLCDCycle = 0;

bool firstSensorRead = true;
bool firstUpload = true;
bool firstRetrieval = true;

float currentTempC = NAN;
float currentTempF = NAN;
bool sensorValid = false;

struct RemoteNode {
  String id;
  float temperatureF;
  unsigned long ageSeconds;
  unsigned long receivedAtMs;
};

std::vector<RemoteNode> remoteNodes;

size_t currentDisplayIndex = 0;
bool remoteLinkOK = false;

void setColor(int r, int g, int b) {

  if (isCommonAnode) {
    r = 255 - r;
    g = 255 - g;
    b = 255 - b;
  }

  analogWrite(redPin, r);
  analogWrite(greenPin, g);
  analogWrite(bluePin, b);
}

void updateLedForTemp(float tempF) {

  if (tempF < 63.0) {
    setColor(0, 0, 255);
  }

  else if (tempF <= 67.0) {
    setColor(255, 65, 0);
  }

  else if (tempF <= 73.0) {
    setColor(0, 255, 0);
  }

  else if (tempF <= 79.0) {
    setColor(255, 65, 0);
  }

  else {
    setColor(255, 0, 0);
  }
}

bool readTemperature() {

  uint32_t millivolts = analogReadMilliVolts(thermistorPin);

  float VT = millivolts / 1000.0;

  if (VT <= 0.05 ||
      VT >= (supplyVoltage - 0.05)) {

    Serial.println("Sensor Error!");

    sensorValid = false;
    currentTempC = NAN;
    currentTempF = NAN;

    setColor(0, 0, 0);

    return false;
  }

  float RT = seriesResistor * (VT / (supplyVoltage - VT));

  float steinhart = log(RT / nominalResistance) / betaCoefficient;

  steinhart += 1.0 / nominalTempK;

  float tempK = 1.0 / steinhart;

  currentTempC = tempK - 273.15;
  currentTempF = (currentTempC * 1.8) + 29.0;

  if (!isfinite(currentTempC) ||
      !isfinite(currentTempF)) {

    sensorValid = false;
    setColor(0, 0, 0);

    return false;
  }

  sensorValid = true;

  return true;
}

bool isNodeStale(const RemoteNode& node) {

  unsigned long elapsedSeconds =
    (millis() - node.receivedAtMs) / 1000;

  if (node.ageSeconds > staleThresholdSeconds) {
    return true;
  }

  return elapsedSeconds >
    staleThresholdSeconds - node.ageSeconds;
}

void updateLocalDisplay() {

 String localLine;

  if (sensorValid) {

    updateLedForTemp(currentTempF);

    localLine = "Local: " + String(currentTempF, 1) + " F";

  } else {

    setColor(0, 0, 0);
    localLine = "Sensor Error!";
  }

  while (localLine.length() < 16) {
    localLine += " ";
  }

  lcd.setCursor(0, 0);
  lcd.print(localLine.substring(0, 16));

  String remoteLine;

  if (!remoteLinkOK) {

    remoteLine = "Cloud: No Link";

  } else if (remoteNodes.empty()) {

    remoteLine = "No Other Nodes";

  } else {

    if (currentDisplayIndex >= remoteNodes.size()) {
      currentDisplayIndex = 0;
    }

    const RemoteNode& node = remoteNodes[currentDisplayIndex];

    remoteLine = node.id + ": " + String(node.temperatureF, 1);

    if (isNodeStale(node)) {

      remoteLine += " OLD";

    } else {

      remoteLine += " F";
    }
  }

  while (remoteLine.length() < 16) {
    remoteLine += " ";
  }

  lcd.setCursor(0, 1);
  lcd.print(remoteLine.substring(0, 16));
}

bool uploadTemperature(float tempF) {

  if (WiFi.status() != WL_CONNECTED) {

    Serial.println("Upload failed: Wi-Fi disconnected.");

    WiFi.reconnect();

    return false;
  }

  WiFiClientSecure client;
  client.setInsecure();

  HTTPClient http;

  String url = String(scriptURL) + "?action=upload" + "&node=" + String(nodeID) + "&tempF=" + String(tempF, 2);

  Serial.println("------------------------------");
  Serial.print("Uploading ");
  Serial.print(nodeID);
  Serial.print(": ");
  Serial.println(tempF, 2);

  http.setFollowRedirects(HTTPC_STRICT_FOLLOW_REDIRECTS);
  http.setTimeout(10000);

  bool success = false;

  if (http.begin(client, url)) {

    int httpCode = http.GET();

    Serial.print("Upload HTTP code: ");
    Serial.println(httpCode);

    if (httpCode == 200) {

      String response = http.getString();
      response.trim();

      Serial.print("Cloud response: ");
      Serial.println(response);

      if (response == "SAVED") {

        success = true;

        Serial.println("Upload successful!");

      } else {

        Serial.println("Upload not confirmed.");
      }

    } else if (httpCode < 0) {

      Serial.println(http.errorToString(httpCode));
    }

    http.end();

  } else {

    Serial.println("Could not start HTTPS connection.");
  }

  Serial.println("------------------------------");

  return success;
}

bool getAllRemoteTemperatures() {

  if (WiFi.status() != WL_CONNECTED) {

    Serial.println("Wi-Fi disconnected.");

    WiFi.reconnect();

    remoteLinkOK = false;

    return false;
  }

  WiFiClientSecure client;
  client.setInsecure();

  HTTPClient http;

  String url = String(scriptURL) + "?action=all" + "&node=" + String(nodeID);

  http.setFollowRedirects(HTTPC_STRICT_FOLLOW_REDIRECTS);
  http.setTimeout(10000);

  bool success = false;

  Serial.println("------------------------------");
  Serial.println("Retrieving all remote nodes");

  if (http.begin(client, url)) {

    int httpCode = http.GET();

    Serial.print("Retrieval HTTP code: ");
    Serial.println(httpCode);

    if (httpCode == 200) {

      String response = http.getString();
      response.trim();

      Serial.print("Cloud response: ");
      Serial.println(response);

      if (response == "NO_DATA") {

        remoteNodes.clear();

        currentDisplayIndex = 0;

        success = true;

      } else if (!response.startsWith("ERROR:")) {

        String displayedNodeID = "";

        if (currentDisplayIndex < remoteNodes.size()) {

          displayedNodeID = remoteNodes[currentDisplayIndex].id;
        }

        std::vector<RemoteNode> newNodes;

        int start = 0;

        unsigned long receivedAt = millis();

        bool validResponse = true;

        while (start < response.length()) {

          int separator = response.indexOf('|', start);

          if (separator == -1) {
            separator = response.length();
          }

          String entry = response.substring(start, separator);

          int comma1 = entry.indexOf(',');
          int comma2 = entry.indexOf(',', comma1 + 1);

          if (comma1 <= 0 ||
              comma2 <= comma1 + 1) {

            validResponse = false;

            break;
          }

          String remoteID = entry.substring(0, comma1);

          String tempText = entry.substring(comma1 + 1, comma2);

          String ageText = entry.substring(comma2 + 1);

          char* tempEnd = nullptr;
          char* ageEnd = nullptr;

          float tempF = strtof(tempText.c_str(), &tempEnd);

          unsigned long age = strtoul(ageText.c_str(), &ageEnd, 10);

          bool validTemp =
            tempEnd != tempText.c_str() &&
            *tempEnd == '\0' &&
            isfinite(tempF) &&
            tempF >= -100.0 &&
            tempF <= 200.0;

          bool validAge =
            ageText.length() > 0 &&
            ageText.charAt(0) != '-' &&
            ageEnd != ageText.c_str() &&
            *ageEnd == '\0';

          if (!validTemp ||
              !validAge ||
              remoteID.length() == 0) {

            validResponse = false;

            break;
          }

          if (remoteID != nodeID) {

            RemoteNode newNode;

            newNode.id = remoteID;
            newNode.temperatureF = tempF;
            newNode.ageSeconds = age;
            newNode.receivedAtMs = receivedAt;

            newNodes.push_back(newNode);

            Serial.print(remoteID);
            Serial.print(": ");
            Serial.print(tempF, 2);
            Serial.print(" F, Age: ");
            Serial.print(age);
            Serial.println(" seconds");
          }

          start = separator + 1;
        }

        if (validResponse && !newNodes.empty()) {

          bool wasEmpty = remoteNodes.empty();

          remoteNodes = newNodes;

          currentDisplayIndex = 0;

          for (size_t i = 0; i < remoteNodes.size(); i++) {

            if (remoteNodes[i].id == displayedNodeID) {

              currentDisplayIndex = i;

              break;
            }
          }

          if (wasEmpty) {
            lastLCDCycle = millis();
          }

          success = true;
        }
      }

    } else {

      Serial.print("Retrieval failed: ");
      Serial.println(httpCode);
    }

    http.end();

  } else {

    Serial.println("Could not start HTTPS connection.");
  }

  remoteLinkOK = success;

  Serial.print("Registered remote nodes: ");
  Serial.println(remoteNodes.size());

  Serial.println("------------------------------");

  return success;
}

void setup() {

  Serial.begin(115200);

  analogReadResolution(12);

  analogSetPinAttenuation(thermistorPin, ADC_11db);

  pinMode(redPin, OUTPUT);
  pinMode(greenPin, OUTPUT);
  pinMode(bluePin, OUTPUT);

  setColor(0, 0, 0);

  lcd.begin(21, 22);
  lcd.backlight();

  lcd.setCursor(0, 0);
  lcd.print("EasyTemp ");
  lcd.print(nodeID);

  lcd.setCursor(0, 1);
  lcd.print("Starting...");

  WiFi.mode(WIFI_STA);
  WiFi.begin(ssid, password);

  Serial.print("Connecting to Wi-Fi");

  unsigned long startTime = millis();

  while (WiFi.status() != WL_CONNECTED && millis() - startTime < 15000) {

    delay(500);

    Serial.print(".");
  }

  if (WiFi.status() == WL_CONNECTED) {

    Serial.println("\nWi-Fi connected!");

    Serial.print("ESP32 IP address: ");
    Serial.println(WiFi.localIP());

  } else {

    Serial.println("\nWi-Fi unavailable.");
    Serial.println("Local sensing will continue.");
  }

  lcd.clear();
}

void loop() {

  if (firstSensorRead ||
      millis() - lastSensorRead >= sensorInterval) {

    firstSensorRead = false;
    lastSensorRead = millis();

    readTemperature();

    updateLocalDisplay();

    if (sensorValid) {

      Serial.print("Local: ");
      Serial.print(currentTempF, 2);
      Serial.println(" F");
    }
  }

  if (firstUpload ||
      millis() - lastUpload >= uploadInterval) {

    firstUpload = false;
    lastUpload = millis();

    if (sensorValid) {

      uploadTemperature(currentTempF);

    } else {

      Serial.println("Upload skipped: Invalid sensor.");
    }
  }

  if (firstRetrieval ||
      millis() - lastRetrieval >= retrievalInterval) {

    firstRetrieval = false;
    lastRetrieval = millis();

    getAllRemoteTemperatures();

    updateLocalDisplay();
  }

  if (millis() - lastLCDCycle >= lcdCycleInterval) {

    lastLCDCycle = millis();

    if (!remoteNodes.empty()) {

      currentDisplayIndex = (currentDisplayIndex + 1) % remoteNodes.size();

      updateLocalDisplay();
    }
  }
}

if temp >= 0

  LEDstadus(on)

  
