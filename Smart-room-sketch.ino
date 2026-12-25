#include <WiFi.h>
#include <PubSubClient.h>

const char* ssid        = "mo";
const char* password    = "123456789";
const char* mqtt_server = "broker.hivemq.com";
const int   mqtt_port   = 1883;

const char* mqtt_topic  = "hu/eme014/ArduiPro";

const int ledPins[4]   = {26, 25, 33, 32};
const int motorPin     = 23;
const int btnLightsPin = 27;
const int btnFanPin    = 19;
const int trigPin      = 5;
const int echoPin      = 18;

int FAN_TARGET_PWM          = 50;
const int FAN_KICKSTART_PWM = 180;
const int FAN_KICKSTART_MS  = 150;

bool fanKickstarting = false;
unsigned long fanKickstartStart = 0;

const float MIN_DIST_CM = 2.0;
const float MAX_DIST_CM = 17.0;
const unsigned long SENSOR_INTERVAL = 100;
const unsigned long DOOR_COOLDOWN   = 2000;
const unsigned long DEBOUNCE_DELAY  = 50;

bool lightsOn = false;
bool fanOn    = false;

unsigned long lastSensorRead = 0;
unsigned long lastDoorTrigger = 0;
bool wasFarAway = false;

int lastBtnLightsState = HIGH;
int currentBtnLightsState = HIGH;
unsigned long lastDebounceLights = 0;

int lastBtnFanState = HIGH;
int currentBtnFanState = HIGH;
unsigned long lastDebounceFan = 0;

WiFiClient espClient;
PubSubClient client(espClient);

void publishMessage(const char* msg) {
  if (client.connected()) {
    client.publish(mqtt_topic, msg);
  }
}

void setLights(bool state, bool publish = true) {
  lightsOn = state;
  for (int i = 0; i < 4; i++) {
    digitalWrite(ledPins[i], lightsOn ? HIGH : LOW);
  }
  Serial.println(lightsOn ? "Lights: ON" : "Lights: OFF");
  if (publish) {
    publishMessage(lightsOn ? "STATE:LIGHTS_ON" : "STATE:LIGHTS_OFF");
  }
}

void setFan(bool state, bool publish = true) {
  fanOn = state;

  if (fanOn) {
    analogWrite(motorPin, FAN_KICKSTART_PWM);
    fanKickstarting = true;
    fanKickstartStart = millis();
    Serial.print("Fan: ON (kickstart -> target PWM ");
    Serial.print(FAN_TARGET_PWM);
    Serial.println(")");
  } else {
    fanKickstarting = false;
    analogWrite(motorPin, 0);
    Serial.println("Fan: OFF");
  }

  if (publish) {
    publishMessage(fanOn ? "STATE:FAN_ON" : "STATE:FAN_OFF");
  }
}

void updateFanPWM() {
  if (fanOn && fanKickstarting && (millis() - fanKickstartStart >= FAN_KICKSTART_MS)) {
    fanKickstarting = false;
    analogWrite(motorPin, FAN_TARGET_PWM);
    Serial.print("Fan settled at target PWM: ");
    Serial.println(FAN_TARGET_PWM);
  }
}

void turnEverythingOff() {
  if (lightsOn || fanOn) {
    Serial.println("Minifigure left room -> Turning off lights and fan!");
    setLights(false);
    setFan(false);
    publishMessage("EVENT:AUTO_OFF");
  }
}

float readDistanceCM() {
  digitalWrite(trigPin, LOW);
  delayMicroseconds(2);
  digitalWrite(trigPin, HIGH);
  delayMicroseconds(10);
  digitalWrite(trigPin, LOW);

  long duration = pulseIn(echoPin, HIGH, 20000);
  if (duration == 0) {
    return -1.0; // Out of range / no echo
  }
  return (duration * 0.0343) / 2.0;
}

void checkDoorSensor() {
  unsigned long now = millis();
  if (now - lastSensorRead < SENSOR_INTERVAL) return;
  lastSensorRead = now;

  float distance = readDistanceCM();

  bool isFarAway = (distance > MAX_DIST_CM || distance < 0.0);

  if (isFarAway && !wasFarAway && (now - lastDoorTrigger > DOOR_COOLDOWN)) {
    lastDoorTrigger = now;
    Serial.print("Minifigure left room (distance: ");
    Serial.print(distance);
    Serial.println(" cm)");

    turnEverythingOff();
  }

  wasFarAway = isFarAway;
}

void checkButtons() {
  unsigned long now = millis();

  int readingLights = digitalRead(btnLightsPin);
  if (readingLights != lastBtnLightsState) {
    lastDebounceLights = now;
  }
  if ((now - lastDebounceLights) > DEBOUNCE_DELAY) {
    if (readingLights != currentBtnLightsState) {
      currentBtnLightsState = readingLights;
      if (currentBtnLightsState == LOW) {
        setLights(!lightsOn);
      }
    }
  }
  lastBtnLightsState = readingLights;

  int readingFan = digitalRead(btnFanPin);
  if (readingFan != lastBtnFanState) {
    lastDebounceFan = now;
  }
  if ((now - lastDebounceFan) > DEBOUNCE_DELAY) {
    if (readingFan != currentBtnFanState) {
      currentBtnFanState = readingFan;
      if (currentBtnFanState == LOW) {
        setFan(!fanOn);
      }
    }
  }
  lastBtnFanState = readingFan;
}

void mqttCallback(char* topic, byte* payload, unsigned int length) {
  String message;
  for (unsigned int i = 0; i < length; i++) {
    message += (char)payload[i];
  }
  message.trim();
  message.toUpperCase();

  if (message.startsWith("STATE:") || message.startsWith("EVENT:")) {
    return;
  }

  Serial.print("MQTT CMD [");
  Serial.print(topic);
  Serial.print("]: ");
  Serial.println(message);

  if (message == "LIGHTS_ON") {
    setLights(true);
  } else if (message == "LIGHTS_OFF") {
    setLights(false);
  } else if (message == "LIGHTS_TOGGLE") {
    setLights(!lightsOn);
  } else if (message == "FAN_ON") {
    setFan(true);
  } else if (message == "FAN_OFF") {
    setFan(false);
  } else if (message == "FAN_TOGGLE") {
    setFan(!fanOn);
  } else if (message.startsWith("FAN_PWM:")) {
    int newPwm = message.substring(8).toInt();
    newPwm = constrain(newPwm, 0, 255);
    FAN_TARGET_PWM = newPwm;
    if (fanOn && !fanKickstarting) {
      analogWrite(motorPin, FAN_TARGET_PWM);
    }
    Serial.print("Updated FAN_TARGET_PWM to: ");
    Serial.println(FAN_TARGET_PWM);
    String stateMsg = "STATE:FAN_PWM=" + String(FAN_TARGET_PWM);
    publishMessage(stateMsg.c_str());
  } else if (message == "ALL_ON") {
    setLights(true);
    setFan(true);
  } else if (message == "ALL_OFF") {
    setLights(false);
    setFan(false);
  } else if (message == "STATUS") {
    publishMessage(lightsOn ? "STATE:LIGHTS_ON" : "STATE:LIGHTS_OFF");
    publishMessage(fanOn ? "STATE:FAN_ON" : "STATE:FAN_OFF");
  }
}

void setupWiFi() {
  delay(10);
  Serial.print("Connecting to WiFi: ");
  Serial.println(ssid);
  WiFi.begin(ssid, password);

  unsigned long startAttempt = millis();
  while (WiFi.status() != WL_CONNECTED && millis() - startAttempt < 10000) {
    delay(500);
    Serial.print(".");
  }

  if (WiFi.status() == WL_CONNECTED) {
    Serial.println("\nWiFi connected! IP: " + WiFi.localIP().toString());
  } else {
    Serial.println("\nWiFi connection failed. Running in offline mode.");
  }
}

void reconnectMQTT() {
  static unsigned long lastReconnectAttempt = 0;
  if (WiFi.status() != WL_CONNECTED) return;

  unsigned long now = millis();
  if (now - lastReconnectAttempt > 5000) {
    lastReconnectAttempt = now;
    String clientId = "ESP32-ArduiPro-" + String(random(0xffff), HEX);

    if (client.connect(clientId.c_str())) {
      Serial.println("MQTT connected!");
      client.subscribe(mqtt_topic);
      publishMessage("EVENT:ONLINE");
    }
  }
}

void setup() {
  Serial.begin(115200);

  for (int i = 0; i < 4; i++) {
    pinMode(ledPins[i], OUTPUT);
    digitalWrite(ledPins[i], LOW);
  }

  pinMode(motorPin, OUTPUT);
  analogWrite(motorPin, 0);

  pinMode(btnLightsPin, INPUT_PULLUP);
  pinMode(btnFanPin, INPUT_PULLUP);

  pinMode(trigPin, OUTPUT);
  pinMode(echoPin, INPUT);

  setupWiFi();
  client.setServer(mqtt_server, mqtt_port);
  client.setCallback(mqttCallback);
}

void loop() {
  if (!client.connected()) {
    reconnectMQTT();
  } else {
    client.loop();
  }

  updateFanPWM();
  checkDoorSensor();
  checkButtons();
}
