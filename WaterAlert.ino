
#include <ESP8266WiFi.h>
#include <ESP8266WebServer.h>
#include <LittleFS.h>
#include <ArduinoJson.h>
#include <WiFiClientSecure.h>
#include <UniversalTelegramBot.h>
#include <time.h>

void startWiFiConnection();
bool mockRequested = false;

// =====================================================
// PIN CONFIGURATION
// =====================================================

#define FLOW_PIN D5
#define BUZZER_PIN D6
#define CONFIG_BTN D7

// =====================================================
// WEB SERVER AND TELEGRAM
// =====================================================

ESP8266WebServer server(80);
WiFiClientSecure client;
UniversalTelegramBot *bot = nullptr;

const char *AP_SSID = "WaterAlertSetup";
const char *AP_PASSWORD = "1234567891";

// =====================================================
// CONFIGURATION VARIABLES
// =====================================================

String config_ssid;
String config_pass;
String config_token;
String config_chatid;

bool enableTelegram = false;
bool configServerStarted = false;
bool wifiConnecting = false;

unsigned long wifiConnectStart = 0;

// =====================================================
// FLOW SENSOR SETTINGS
// =====================================================

volatile unsigned long pulseCount = 0;
volatile unsigned long lastPulseMicros = 0;

const unsigned long PULSE_DEBOUNCE_US = 5000;
const unsigned long START_CONFIRM_MS = 5000;
const unsigned long ACTIVE_PULSE_TIMEOUT_MS = 10000;
const unsigned long WATER_ALERT_DELAY_MS = 60000;
const unsigned long STOP_CONFIRM_MS = 180000;

const unsigned long MIN_START_PULSES = 3;

// =====================================================
// FLOW TRACKING
// =====================================================

bool waterDetected = false;
bool flowCandidate = false;

bool availabilityAlertSent = false;
bool stopAlertSent = false;

unsigned long candidateStartTime = 0;
unsigned long candidatePulseCount = 0;

unsigned long confirmedFlowStartTime = 0;
unsigned long lastValidPulseTime = 0;
unsigned long lastProcessedPulseCount = 0;

// =====================================================
// SERIAL LOG BUFFER
// =====================================================

#define LOG_BUFFER_SIZE 15
#define LOG_LINE_SIZE 120

String logBuffer[LOG_BUFFER_SIZE];

int logIndex = 0;
int logCount = 0;

unsigned long systemStartTime = 0;

void addLog(String message) {

  String timestamp = String(millis() / 1000) + "s";

  time_t t = time(nullptr);
  if (t > 1600000000) {   // true once the clock is set
    char buf[20];
    strftime(buf, sizeof(buf), "%d-%b %H:%M:%S", localtime(&t));
    timestamp = buf;
  }

  String entry = "[" + timestamp + "] " + message;

  Serial.println(entry);

  logBuffer[logIndex] = entry;

  logIndex++;

  if (logIndex >= LOG_BUFFER_SIZE) {
    logIndex = 0;
  }

  if (logCount < LOG_BUFFER_SIZE) {
    logCount++;
  }
}

// =====================================================
// BUZZER
// =====================================================

void beep(int count) {

  for (int i = 0; i < count; i++) {

    digitalWrite(BUZZER_PIN, HIGH);
    delay(100);

    digitalWrite(BUZZER_PIN, LOW);
    delay(100);
  }
}

// =====================================================
// FLOW SENSOR INTERRUPT
// =====================================================

ICACHE_RAM_ATTR void flowISR() {

  unsigned long now = micros();

  if ((unsigned long)(now - lastPulseMicros) >= PULSE_DEBOUNCE_US) {

    pulseCount++;

    lastPulseMicros = now;
  }
}

// =====================================================
// HTML ESCAPING
// =====================================================

String htmlEscape(String value) {

  value.replace("&", "&amp;");
  value.replace("<", "&lt;");
  value.replace(">", "&gt;");
  value.replace("\"", "&quot;");
  value.replace("'", "&#39;");

  return value;
}

// =====================================================
// WIFI SCANNING
// =====================================================

String wifiOptions() {

  String html = "";

  int n = WiFi.scanNetworks();

  if (n <= 0) {
    html += "<option value=''>No networks found</option>";
  }

  for (int i = 0; i < n; i++) {

    String ssid = WiFi.SSID(i);

    html += "<option value='" + htmlEscape(ssid) + "'";

    if (ssid == config_ssid) {
      html += " selected";
    }

    html += ">";
    html += htmlEscape(ssid);
    html += "</option>";
  }

  WiFi.scanDelete();

  return html;
}

// =====================================================
// CONFIGURATION PAGE
// =====================================================

String configPage() {

  String html = F(R"rawliteral(
<!DOCTYPE html>
<html>
<head>

<meta name="viewport" content="width=device-width, initial-scale=1">

<title>TMC Water Alert</title>

<style>

body {
  font-family: Arial;
  background: #f2f4f7;
  margin: 0;
  padding: 15px;
}

.container {
  max-width: 500px;
  margin: auto;
  background: white;
  padding: 20px;
  border-radius: 10px;
  box-shadow: 0 2px 10px #ccc;
}

h2 {
  color: #1565c0;
  text-align: center;
}

h3 {
  color: #1565c0;
  border-bottom: 1px solid #ddd;
  padding-bottom: 8px;
}

label {
  display: block;
  margin-top: 14px;
  font-weight: bold;
}

input, select {
  width: 100%;
  padding: 12px;
  margin-top: 6px;
  box-sizing: border-box;
  border: 1px solid #ccc;
  border-radius: 5px;
}

button {
  width: 100%;
  padding: 13px;
  margin-top: 15px;
  border: none;
  border-radius: 5px;
  background: #1565c0;
  color: white;
  font-size: 16px;
}

.test {
  background: #388e3c;
}

.nav {
  display: block;
  padding: 13px;
  margin-top: 10px;
  text-align: center;
  background: #444;
  color: white;
  text-decoration: none;
  border-radius: 5px;
}

.info {
  color: #555;
  font-size: 13px;
  line-height: 1.5;
}

</style>
</head>

<body>

<div class="container">

<h2>TMC WATER ALERT</h2>

<p class="info">
ESP8266 Water Monitoring System
</p>

<form action="/save" method="POST">

<h3>WiFi Settings</h3>

<label>WiFi Network</label>

<select name="ssid">
)rawliteral");

  html += wifiOptions();

  html += F(R"rawliteral(
</select>

<label>WiFi Password</label>

<input
type="password"
name="password"
placeholder="Leave blank to retain saved password">

<h3>Telegram Settings</h3>

<label>Telegram Bot Token</label>

<input
type="text"
name="token"
value=")rawliteral");

  html += htmlEscape(config_token);

  html += F(R"rawliteral("
placeholder="Bot Token">

<label>Telegram Chat ID</label>

<input
type="text"
name="chat"
value=")rawliteral");

  html += htmlEscape(config_chatid);

  html += F(R"rawliteral("
placeholder="Chat ID">

<button type="submit">
Save Configuration
</button>

</form>

<form action="/test" method="POST">

<button class="test" type="submit">
Test Telegram Notification
</button>

</form>

<a class="nav" href="/status">
Device Status
</a>
<a class="nav" href="/mock">
Run Mock Water Test
</a>

<a class="nav" href="/logs">
Serial Monitor
</a>

</div>

</body>
</html>
)rawliteral");

  return html;
}

// =====================================================
// SAVE CONFIGURATION
// =====================================================

void saveConfig() {

  addLog("Saving configuration");

  String newSSID = server.arg("ssid");
  String newPassword = server.arg("password");
  String newToken = server.arg("token");
  String newChat = server.arg("chat");

  if (newSSID.length() == 0 ||
      newToken.length() == 0 ||
      newChat.length() == 0) {

    server.send(
      400,
      "text/html",
      "<h2>Missing required settings</h2><a href='/'>Back</a>"
    );

    return;
  }

  // Keep old password if password field is blank.
  if (newPassword.length() == 0) {
    newPassword = config_pass;
  }

  DynamicJsonDocument doc(768);

  doc["configured"] = true;
  doc["ssid"] = newSSID;
  doc["password"] = newPassword;
  doc["telegramToken"] = newToken;
  doc["telegramChatId"] = newChat;

  File file = LittleFS.open("/config.json", "w");

  if (!file) {

    addLog("Configuration file write failed");

    server.send(500, "text/html",
      "<h2>Configuration save failed</h2><a href='/'>Back</a>");

    return;
  }

  serializeJsonPretty(doc, file);
  file.close();

  config_ssid = newSSID;
  config_pass = newPassword;
  config_token = newToken;
  config_chatid = newChat;

  enableTelegram = false;

  if (bot != nullptr) {
    delete bot;
    bot = nullptr;
  }

  addLog("Configuration saved successfully");

  server.send(
    200,
    "text/html",
    "<h2>Configuration Saved</h2>"
    "<p>WiFi reconnection started.</p>"
    "<a href='/'>Back to Configuration</a>"
    "<script>setTimeout(()=>location.href='/status',2500);</script>"
  );

  startWiFiConnection();
}

// =====================================================
// LOAD CONFIGURATION
// =====================================================

bool loadConfig() {

  addLog("Loading configuration");

  if (!LittleFS.exists("/config.json")) {

    addLog("Configuration file not found");

    return false;
  }

  File file = LittleFS.open("/config.json", "r");

  if (!file) {
    return false;
  }

  DynamicJsonDocument doc(768);

  DeserializationError error = deserializeJson(doc, file);

  file.close();

  if (error) {

    addLog("Configuration JSON error");

    return false;
  }

  config_ssid = doc["ssid"].as<String>();
  config_pass = doc["password"].as<String>();
  config_token = doc["telegramToken"].as<String>();
  config_chatid = doc["telegramChatId"].as<String>();

  enableTelegram = false;

  addLog("Configuration loaded");

  return true;
}

// =====================================================
// START WIFI CONNECTION - NON BLOCKING
// =====================================================

void startWiFiConnection() {

  if (config_ssid.length() == 0) {

    addLog("WiFi SSID missing");

    return;
  }

  addLog("Starting WiFi connection");

  WiFi.mode(WIFI_AP_STA);

  WiFi.begin(
    config_ssid.c_str(),
    config_pass.c_str()
  );

  wifiConnecting = true;

  wifiConnectStart = millis();

  enableTelegram = false;
}

// =====================================================
// CHECK WIFI CONNECTION
// =====================================================

void checkWiFiConnection() {

  static bool wasConnected = false;
  static unsigned long lastRetry = 0;

  if (WiFi.status() == WL_CONNECTED) {

    wifiConnecting = false;

    if (!wasConnected) {
      wasConnected = true;
      addLog("WiFi Connected, IP: " + WiFi.localIP().toString());
    }

    if (bot == nullptr &&
        config_token.length() > 0 &&
        config_chatid.length() > 0) {

      client.setInsecure();
      client.setBufferSizes(4096, 1024); 
      bot = new UniversalTelegramBot(config_token, client);
      addLog("Telegram client initialized");
      beep(2);
    }

    enableTelegram = (bot != nullptr);
    return;
  }

  // Not connected
  if (wasConnected) {
    wasConnected = false;
    lastRetry = millis();
    addLog("WiFi lost, status: " + String(WiFi.status()));
  }

  if (wifiConnecting && millis() - wifiConnectStart >= 20000) {
    wifiConnecting = false;
    lastRetry = millis();
    addLog("WiFi Connection Timeout");
  }

  if (!wifiConnecting &&
      config_ssid.length() > 0 &&
      millis() - lastRetry >= 60000) {

    lastRetry = millis();
    startWiFiConnection();
  }
}

// =====================================================
// TELEGRAM NOTIFICATION
// =====================================================

bool sendTelegram(String message) {

  if (!enableTelegram || bot == nullptr) {

    addLog("Telegram unavailable");

    return false;
  }

  if (WiFi.status() != WL_CONNECTED) {

    addLog("Telegram failed: WiFi disconnected");

    return false;
  }

  addLog("Sending Telegram message");

  bool result = bot->sendMessage(
    config_chatid,
    message,
    ""
  );

  if (result) {

    addLog("Telegram message sent");

  } else {

    addLog("Telegram message failed");
  }

  return result;
}

// =====================================================
// NOTIFICATION HANDLER
// =====================================================

void sendNotification(String message) {

  addLog("WATER ALERT: " + message);

  sendTelegram(message);
}

// =====================================================
// TELEGRAM TEST PAGE
// =====================================================

void testTelegram() {

  if (WiFi.status() != WL_CONNECTED ||
      bot == nullptr ||
      !enableTelegram) {

    server.send(
      503,
      "text/html",
      "<h2>Telegram unavailable</h2>"
      "<p>Check WiFi and Telegram settings.</p>"
      "<a href='/'>Back</a>"
    );

    return;
  }

  bool result = sendTelegram(
    "TEST ALERT - TMC Water Alert System"
  );

  if (result) {

    server.send(
      200,
      "text/html",
      "<h2>Telegram Test Successful</h2>"
      "<p>Check your Telegram chat.</p>"
      "<a href='/'>Back</a>"
    );

  } else {

    server.send(
      500,
      "text/html",
      "<h2>Telegram Test Failed</h2>"
      "<p>Check bot token and chat ID.</p>"
      "<a href='/'>Back</a>"
    );
  }
}

// =====================================================
// DEVICE STATUS API
// =====================================================

void handleStatusAPI() {

  DynamicJsonDocument doc(768);

  doc["wifiConnected"] =
    WiFi.status() == WL_CONNECTED;

  doc["wifiIP"] =
    WiFi.status() == WL_CONNECTED ?
    WiFi.localIP().toString() : "Disconnected";

  doc["apIP"] =
    WiFi.softAPIP().toString();

  doc["telegramEnabled"] = enableTelegram;

  doc["telegramStatus"] =
    enableTelegram ? "Ready" : "Not Ready";

  doc["waterDetected"] = waterDetected;

  doc["flowCandidate"] = flowCandidate;

  doc["availabilityAlertSent"] =
    availabilityAlertSent;

  doc["stopAlertSent"] = stopAlertSent;

  unsigned long pulses;

  noInterrupts();
  pulses = pulseCount;
  interrupts();

  doc["pulseCount"] = pulses;

  doc["uptime"] = millis() / 1000;

  doc["lastPulseAgo"] =
    lastValidPulseTime == 0 ? 0 :
    (millis() - lastValidPulseTime) / 1000;

  doc["wifiConnecting"] = wifiConnecting;

  String response;

  serializeJson(doc, response);

  server.send(
    200,
    "application/json",
    response
  );
}

// =====================================================
// DEVICE STATUS PAGE
// =====================================================

String statusPage() {

  return R"rawliteral(
<!DOCTYPE html>
<html>
<head>

<meta name="viewport" content="width=device-width, initial-scale=1">

<title>Device Status</title>

<style>

body {
  font-family: Arial;
  background: #f2f4f7;
  padding: 15px;
}

.container {
  max-width: 550px;
  margin: auto;
}

.card {
  background: white;
  padding: 15px;
  margin-bottom: 12px;
  border-radius: 8px;
  box-shadow: 0 1px 5px #ccc;
}

h2 {
  color: #1565c0;
}

.value {
  font-size: 20px;
  font-weight: bold;
  margin-top: 8px;
}

a {
  display: block;
  background: #1565c0;
  color: white;
  text-align: center;
  padding: 12px;
  margin-top: 10px;
  text-decoration: none;
  border-radius: 5px;
}

</style>

</head>

<body>

<div class="container">

<h2>TMC Water Alert Status</h2>

<div class="card">
WiFi Status
<div class="value" id="wifi">Loading...</div>
</div>

<div class="card">
WiFi IP
<div class="value" id="ip">---</div>
</div>

<div class="card">
Telegram
<div class="value" id="telegram">---</div>
</div>

<div class="card">
Water Flow
<div class="value" id="water">---</div>
</div>

<div class="card">
Flow Candidate
<div class="value" id="candidate">---</div>
</div>

<div class="card">
Pulse Count
<div class="value" id="pulses">---</div>
</div>

<div class="card">
Availability Alert
<div class="value" id="available">---</div>
</div>

<div class="card">
Stop Alert
<div class="value" id="stopped">---</div>
</div>

<div class="card">
Last Pulse Ago
<div class="value" id="lastpulse">---</div>
</div>

<div class="card">
Device Uptime
<div class="value" id="uptime">---</div>
</div>

<a href="/">Configuration</a>
<a href="/logs">Serial Monitor</a>

</div>

<script>

async function updateStatus() {

  try {

    const response = await fetch('/api/status');

    const d = await response.json();

    document.getElementById('wifi').innerText =
      d.wifiConnected ? 'CONNECTED' :
      (d.wifiConnecting ? 'CONNECTING' : 'DISCONNECTED');

    document.getElementById('ip').innerText =
      d.wifiIP;

    document.getElementById('telegram').innerText =
      d.telegramStatus;

    document.getElementById('water').innerText =
      d.waterDetected ? 'FLOW DETECTED' : 'NO FLOW';

    document.getElementById('candidate').innerText =
      d.flowCandidate ? 'YES' : 'NO';

    document.getElementById('pulses').innerText =
      d.pulseCount;

    document.getElementById('available').innerText =
      d.availabilityAlertSent ? 'SENT' : 'NOT SENT';

    document.getElementById('stopped').innerText =
      d.stopAlertSent ? 'SENT' : 'NOT SENT';

    document.getElementById('lastpulse').innerText =
      d.lastPulseAgo + ' seconds';

    document.getElementById('uptime').innerText =
      d.uptime + ' seconds';

  } catch(e) {

    console.log(e);
  }
}

setInterval(updateStatus, 2000);

updateStatus();

</script>

</body>
</html>
)rawliteral";
}

// =====================================================
// SERIAL LOG API
// =====================================================

void handleLogsAPI() {

  String response = "{\"logs\":[";

  int start =
    (logIndex - logCount + LOG_BUFFER_SIZE)
    % LOG_BUFFER_SIZE;

  for (int i = 0; i < logCount; i++) {

    int index =
      (start + i) % LOG_BUFFER_SIZE;

    String line = logBuffer[index];

    line.replace("\\", "\\\\");
    line.replace("\"", "\\\"");
    line.replace("\n", "\\n");
    line.replace("\r", "");

    response += "\"";
    response += line;
    response += "\"";

    if (i < logCount - 1) {
      response += ",";
    }
  }

  response += "]}";

  server.send(
    200,
    "application/json",
    response
  );
}

// =====================================================
// SERIAL MONITOR PAGE
// =====================================================

String logsPage() {

  return R"rawliteral(
<!DOCTYPE html>
<html>

<head>

<meta name="viewport" content="width=device-width, initial-scale=1">

<title>Serial Monitor</title>

<style>

body {
  font-family: Arial;
  background: #e9edf2;
  padding: 10px;
}

.container {
  max-width: 700px;
  margin: auto;
}

h2 {
  color: #1565c0;
}

.terminal {
  background: #101820;
  color: #7CFC98;
  padding: 15px;
  height: 65vh;
  overflow-y: auto;
  border-radius: 8px;
  font-family: monospace;
  font-size: 13px;
  white-space: pre-wrap;
  overflow-wrap: anywhere;
}

button, a {
  display: block;
  width: 100%;
  box-sizing: border-box;
  padding: 12px;
  margin-top: 10px;
  border: none;
  background: #1565c0;
  color: white;
  text-align: center;
  text-decoration: none;
  border-radius: 5px;
}

</style>

</head>

<body>

<div class="container">

<h2>ESP8266 Serial Monitor</h2>

<div class="terminal" id="terminal">
Waiting for logs...
</div>

<button onclick="clearScreen()">
Clear Screen
</button>

<a href="/status">Device Status</a>

<a href="/">Configuration</a>

</div>

<script>

let previousLogs = "";

async function updateLogs() {

  try {

    const response = await fetch('/api/logs');

    const data = await response.json();

    const content = data.logs.join('\n');

    if (content !== previousLogs) {

      const terminal =
        document.getElementById('terminal');

      const atBottom =
        terminal.scrollHeight -
        terminal.scrollTop -
        terminal.clientHeight < 40;

      terminal.textContent = content;

      if (atBottom) {
        terminal.scrollTop = terminal.scrollHeight;
      }

      previousLogs = content;
    }

  } catch(e) {

    console.log(e);
  }
}

function clearScreen() {

  document.getElementById('terminal').textContent = '';

  previousLogs = '';
}

setInterval(updateLogs, 1000);

updateLogs();

</script>

</body>
</html>
)rawliteral";
}

// =====================================================
// START CONFIGURATION PORTAL
// =====================================================

void startConfigPortal() {

  WiFi.mode(WIFI_AP_STA);

  WiFi.softAP(
    AP_SSID,
    AP_PASSWORD
  );

  addLog("Configuration portal started");

  addLog("AP SSID: WaterAlertSetup");

  addLog("AP IP: " + WiFi.softAPIP().toString());

  if (configServerStarted) {
    return;
  }

  // Main configuration page
  server.on("/", HTTP_GET, []() {

    server.send(
      200,
      "text/html",
      configPage()
    );
  });

  // Save configuration
  server.on("/save", HTTP_POST, []() {

    saveConfig();
  });

  // Telegram test
  server.on("/test", HTTP_POST, []() {

    testTelegram();
  });

  // Device status
  server.on("/status", HTTP_GET, []() {

    server.send(
      200,
      "text/html",
      statusPage()
    );
  });
  

  // Device status API
  server.on("/api/status", HTTP_GET, []() {

    handleStatusAPI();
  });

  // Serial monitor
  server.on("/logs", HTTP_GET, []() {

    server.send(
      200,
      "text/html",
      logsPage()
    );
  });

  // Serial log API
  server.on("/api/logs", HTTP_GET, []() {

    handleLogsAPI();
  });

  // Mock water test
  server.on("/mock", HTTP_GET, []() {
    mockRequested = true;
    server.send(200, "text/html",
      "<h2>Mock test requested</h2>"
      "<a href='/logs'>Serial Monitor</a><br><br>"
      "<a href='/'>Back</a>");
  });

  // Not found
  server.onNotFound([]() {

    server.sendHeader("Location", "/");

    server.send(302, "text/plain", "");
  });

  server.begin();

  configServerStarted = true;

  addLog("Web server started on port 80");
}

// =====================================================
// SETUP
// =====================================================

void setup() {

  configTime(19800, 0, "pool.ntp.org", "time.google.com");

  Serial.begin(115200);
  delay(200);

  systemStartTime = millis();

  pinMode(FLOW_PIN, INPUT_PULLUP);

  pinMode(BUZZER_PIN, OUTPUT);

  pinMode(CONFIG_BTN, INPUT_PULLUP);

  digitalWrite(BUZZER_PIN, LOW);

  beep(1);

  addLog("==============================");
  addLog("TMC WATER ALERT SYSTEM");
  addLog("==============================");

  // Mount LittleFS
  if (!LittleFS.begin()) {

    addLog("LittleFS Mount Failed");

  } else {

    addLog("LittleFS Mounted");
  }

  // Attach flow sensor interrupt
  attachInterrupt(
    digitalPinToInterrupt(FLOW_PIN),
    flowISR,
    FALLING
  );

  addLog("Flow sensor interrupt attached");

  // Start portal regardless of configuration.
  startConfigPortal();

  // Load saved configuration
  if (loadConfig()) {

    startWiFiConnection();

  } else {

    addLog("No saved configuration");
    addLog("Configure using WaterAlertSetup");
    beep(3);
  }

  beep(2);

  addLog("System Ready");
}
// =====================================================
// Mock Flow For Testing
// =====================================================
void handleMockFlow() {
  static bool mocking = false;
  static unsigned long startedAt = 0;
  static unsigned long lastFake = 0;

  bool typed = Serial.available() && Serial.read() == 't';

  if ((typed || mockRequested) && !mocking) {
    mocking = true;
    startedAt = millis();
    addLog("MOCK flow started");
  }
  mockRequested = false;

  if (!mocking) return;

  if (millis() - startedAt >= 90000) {
    mocking = false;
    addLog("MOCK flow ended");
    return;
  }

  if (millis() - lastFake >= 500) {
    lastFake = millis();
    noInterrupts();
    pulseCount++;
    interrupts();
  }
}

// =====================================================
// MAIN LOOP
// =====================================================

void loop() {

  unsigned long now = millis();

  // ---------------------------------------------------
  // 1. HANDLE WEB REQUESTS
  // ---------------------------------------------------

  server.handleClient();

  // ---------------------------------------------------
  // 2. WIFI CONNECTION MANAGEMENT
  // ---------------------------------------------------

  checkWiFiConnection();
  // testing water flow and message 
  handleMockFlow();

  // ---------------------------------------------------
  // 3. HEALTH CHECK, every 10 minutes
  // ---------------------------------------------------
  static unsigned long lastDebug = 0;

  if (now - lastDebug >= 600000UL) {
    lastDebug = now;

    noInterrupts();
    unsigned long pulses = pulseCount;
    interrupts();

    addLog("OK | Pulses: " + String(pulses) +
           " Heap: " + String(ESP.getFreeHeap()) +
           " WiFi: " + String(WiFi.status()));
  }

  // ---------------------------------------------------
  // 4. CONFIGURATION BUTTON
  // ---------------------------------------------------

  static unsigned long buttonPressStart = 0;

  static bool configTriggered = false;

  if (digitalRead(CONFIG_BTN) == LOW) {

    if (buttonPressStart == 0) {

      buttonPressStart = now;
    }

    if (!configTriggered &&
        now - buttonPressStart >= 5000) {

      configTriggered = true;

      addLog("Configuration button pressed");

      // Portal is already running.
      beep(3);
    }

  } else {

    buttonPressStart = 0;

    configTriggered = false;
  }

  // ---------------------------------------------------
  // 5. READ FLOW SENSOR PULSES
  // ---------------------------------------------------

  unsigned long currentPulseCount;

  noInterrupts();

  currentPulseCount = pulseCount;

  interrupts();

  if (currentPulseCount != lastProcessedPulseCount) {

    unsigned long newPulses =
      currentPulseCount - lastProcessedPulseCount;

    lastProcessedPulseCount = currentPulseCount;

    lastValidPulseTime = now;

    if (!waterDetected && !flowCandidate) {

      flowCandidate = true;

      candidateStartTime = now;

      candidatePulseCount = newPulses;

      addLog("Possible water flow detected");

      beep(1);

    } else if (flowCandidate && !waterDetected) {

      candidatePulseCount += newPulses;
    }
  }

  // ---------------------------------------------------
  // 6. CONFIRM WATER FLOW
  // ---------------------------------------------------

  if (flowCandidate && !waterDetected) {

    bool enoughPulses =
      candidatePulseCount >= MIN_START_PULSES;

    bool enoughTime =
      now - candidateStartTime >= START_CONFIRM_MS;

    bool pulseRecentlySeen =
      now - lastValidPulseTime <= ACTIVE_PULSE_TIMEOUT_MS;

    if (enoughPulses &&
        enoughTime &&
        pulseRecentlySeen) {

      waterDetected = true;

      confirmedFlowStartTime = now;

      availabilityAlertSent = false;

      stopAlertSent = false;

      addLog("Water flow confirmed");

      beep(2);
    }

    // Cancel false flow candidate
    if (now - lastValidPulseTime >= STOP_CONFIRM_MS) {

      addLog("False flow candidate discarded");

      flowCandidate = false;

      candidatePulseCount = 0;
    }
  }

  // ---------------------------------------------------
  // 7. WATER AVAILABLE ALERT
  // ---------------------------------------------------

  if (waterDetected &&
      !availabilityAlertSent &&
      now - confirmedFlowStartTime >= WATER_ALERT_DELAY_MS &&
      now - lastValidPulseTime <= ACTIVE_PULSE_TIMEOUT_MS) {

    addLog("Water availability confirmed");

    // Mark before sending to avoid repeated attempts.
    availabilityAlertSent = true;

    sendNotification(
      "🚰 TMC Water Available"
    );

    beep(3);
  }

  // ---------------------------------------------------
  // 8. WATER STOPPED DETECTION
  // ---------------------------------------------------

  if (waterDetected &&
      now - lastValidPulseTime >= STOP_CONFIRM_MS) {

    addLog("Water flow stopped");

    if (availabilityAlertSent && !stopAlertSent) {

      stopAlertSent = true;

      sendNotification(
        "🚰 TMC Water Stopped"
      );

      beep(5);
    }

    // Reset monitoring state
    waterDetected = false;

    flowCandidate = false;

    availabilityAlertSent = false;

    stopAlertSent = false;

    candidatePulseCount = 0;

    confirmedFlowStartTime = 0;

    candidateStartTime = 0;

    addLog("Ready for next water detection");
  }

  static bool bootSent = false;
  static unsigned long lastBootTry = 0;

  if (!bootSent && enableTelegram && millis() - lastBootTry >= 60000) {
    lastBootTry = millis();
    bootSent = sendTelegram("Device started. Reason: " + ESP.getResetReason() +
                            " IP: " + WiFi.localIP().toString());
  }

  yield();
}