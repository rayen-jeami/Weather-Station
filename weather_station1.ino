// ESP32 weather station - always-on version
// Sensors: DHT11, LM35, LDR, 1 water level sensor, RTC (DS1302)
// Output : active buzzer, Telegram (alerts, /status, /alert, daily summary), web dashboard
// Libraries: "DHT sensor library" + "Adafruit Unified Sensor" (Adafruit),
//            "UniversalTelegramBot" (Brian Lough), "ArduinoJson" (6.21.x),
//            "Rtc" by Michael C. Miller (DS1302, includes ThreeWire)
// Board: "ESP32 Dev Module"

#include <WiFi.h>
#include <WiFiClientSecure.h>
#include <WebServer.h>
#include <UniversalTelegramBot.h>
#include <DHT.h>
#include <ThreeWire.h>
#include <RtcDS1302.h>

// ---------- CONFIG ----------
const char* WIFI_SSID = "Topnet";
const char* WIFI_PASS = "rayenjemai2006";
const char* BOT_TOKEN = "9082487385:AAHF2iJvk7HEmR5Z2aL4_9IrMzXak9EfrXE";
const char* CHAT_ID   = "1767037307";    // digits only, YOUR id (not the bot's)

// ---------- PINS (all on the 3V3 side of the board) ----------
#define DHT_PIN    13
#define LDR_PIN    35
#define LM35_PIN   36        // labeled VP on the board
#define BUZZER_PIN 14
#define RTC_CLK    27
#define RTC_DAT    26
#define RTC_RST    33
const int WATER_ADC[3] = {32, 39, 34};   // you use only the first one (GPIO32)
const int WATER_PWR[3] = {25, 25, 25};   // shared power pin (GPIO25)

// ---------- RTC (DS1302) ----------
const bool FORCE_SET_TIME = false;   // true for ONE upload to set the clock to PC time

// ---------- TUNING ----------
const int  WET_THRESHOLD    = 1000;  // calibrate: dry vs wet
const int  VOTES_NEEDED     = 1;     // you have 1 water sensor
const int  WATER_COUNT      = 1;     // number of water sensors wired (1 to 3)
const int  WET_READS_NEEDED = 2;     // 2 reads in a row (10 s) to start rain
const int  DRY_READS_NEEDED = 6;     // 6 reads in a row (30 s) to stop rain
const bool LDR_INVERTED     = true;  // true: 3V3 -> 10K -> GPIO35 -> LDR -> GND
const int  SUMMARY_HOUR     = 20;    // daily summary at 20:00
const unsigned long ALERT_MS = 5000; // /alert buzzer duration
const unsigned long READ_MS = 5000;
const unsigned long POLL_MS = 3000;

ThreeWire rtcWire(RTC_DAT, RTC_CLK, RTC_RST);   // IO, SCLK, CE
RtcDS1302<ThreeWire> rtc(rtcWire);

DHT dht(DHT_PIN, DHT11);
WebServer server(80);
WiFiClientSecure secureClient;
UniversalTelegramBot bot(BOT_TOKEN, secureClient);

int   waterVal[3] = {0, 0, 0};
int   lightPct = 0;
float tempDHT = NAN, hum = NAN, tempLM35 = NAN;
bool  raining = false;
int   wetStreak = 0, dryStreak = 0;
bool  buzzerOn = true;
bool  rtcOK = false;

float dayMin = 999, dayMax = -999;
unsigned long rainSeconds = 0;
int   statsDay = -1;
bool  summarySent = true;

bool  alertOn = false;
unsigned long alertUntil = 0;
long  lastUpdateHandled = 0;

unsigned long lastRead = 0, lastPoll = 0, lastWifiTry = 0;

// ---------- helpers ----------
int readWater(int i) {
  digitalWrite(WATER_PWR[i], HIGH);
  delay(20);
  int v = analogRead(WATER_ADC[i]);
  digitalWrite(WATER_PWR[i], LOW);
  return v;
}

float readLM35() {
  long sum = 0;
  for (int i = 0; i < 16; i++) { sum += analogReadMilliVolts(LM35_PIN); delay(2); }
  return (sum / 16.0) / 10.0;          // 10 mV per degree C
}

float bestTemp() {                      // average of both sensors when both look valid
  bool a = !isnan(tempDHT);
  bool b = !isnan(tempLM35) && tempLM35 > -20 && tempLM35 < 80;
  if (a && b) return (tempDHT + tempLM35) / 2.0;
  if (b) return tempLM35;
  return tempDHT;
}

String lightLabel() {
  if (lightPct < 15) return "Dark";
  if (lightPct < 50) return "Dim";
  return "Bright";
}

String nowString() {
  if (!rtcOK) return "no RTC";
  RtcDateTime n = rtc.GetDateTime();
  char b[24];
  snprintf(b, sizeof(b), "%02d:%02d %02d/%02d/%04d",
           n.Hour(), n.Minute(), n.Day(), n.Month(), n.Year());
  return String(b);
}

String numJson(float v, int dec) {
  return isnan(v) ? String("null") : String(v, dec);
}

void beep(int times) {
  if (!buzzerOn) return;
  for (int i = 0; i < times; i++) {
    digitalWrite(BUZZER_PIN, HIGH); delay(150);
    digitalWrite(BUZZER_PIN, LOW);  delay(150);
  }
}

void tg(const String& m) {
  if (WiFi.status() == WL_CONNECTED) bot.sendMessage(CHAT_ID, m, "");
}

String dashboardLink() {
  return "Dashboard: http://" + WiFi.localIP().toString();
}

String statusText() {
  String s = "Temp (DHT11): " + String(tempDHT, 1) + " C\n";
  s += "Temp (LM35): " + String(tempLM35, 1) + " C\n";
  s += "Humidity: " + String(hum, 0) + " %\n";
  s += "Light: " + lightLabel() + " (" + String(lightPct) + "%)\n";
  s += raining ? "Rain: YES" : "Rain: no";
  if (rtcOK) s += "\nTime: " + nowString();
  return s;
}

// exactly 2 messages: the report, then the link
void sendReport() {
  tg(statusText());
  tg(dashboardLink());
}

// ---------- /alert buzzer ----------
void startAlert() {
  alertOn = true;
  alertUntil = millis() + ALERT_MS;
  digitalWrite(BUZZER_PIN, HIGH);
}

void stopAlert() {
  alertOn = false;
  digitalWrite(BUZZER_PIN, LOW);
}

void toggleAlert() {
  if (alertOn) { stopAlert(); tg("Alert stopped."); }
  else         { startAlert(); tg("ALERT: buzzer on for 5 s. Send /alert again to stop it early."); }
}

// ---------- rain events ----------
void onRainStart() {
  Serial.println("RAIN START");
  tg("Rain detected!\n" + statusText());
  beep(3);
}

void onRainStop() {
  Serial.println("RAIN STOP");
  tg("Rain stopped.\n" + statusText());
}

// ---------- reading ----------
void readAll() {
  int votes = 0;
  for (int i = 0; i < WATER_COUNT; i++) {
    waterVal[i] = readWater(i);
    if (waterVal[i] > WET_THRESHOLD) votes++;
  }
  bool instant = (votes >= VOTES_NEEDED);
  if (instant) { wetStreak++; dryStreak = 0; }
  else         { dryStreak++; wetStreak = 0; }

  bool prev = raining;
  if (!raining && wetStreak >= WET_READS_NEEDED) raining = true;
  if (raining && dryStreak >= DRY_READS_NEEDED)  raining = false;

  int raw = analogRead(LDR_PIN);
  lightPct = map(raw, 0, 4095, 0, 100);
  if (LDR_INVERTED) lightPct = 100 - lightPct;

  float t = dht.readTemperature();
  float h = dht.readHumidity();
  if (!isnan(t)) tempDHT = t;
  if (!isnan(h)) hum = h;
  tempLM35 = readLM35();

  if (!isnan(tempDHT)) {
    if (tempDHT < dayMin) dayMin = tempDHT;
    if (tempDHT > dayMax) dayMax = tempDHT;
  }
  if (raining) rainSeconds += READ_MS / 1000;

  Serial.printf("W: %d | rain=%d | light=%d%% | DHT=%.1f LM35=%.1f H=%.0f | %s\n",
                waterVal[0], raining, lightPct,
                tempDHT, tempLM35, hum, nowString().c_str());

  if (raining && !prev) onRainStart();
  if (!raining && prev) onRainStop();
}

// ---------- daily summary ----------
void sendSummary() {
  String s = "Daily summary\n";
  if (dayMin < 900) s += "Temp min/max: " + String(dayMin, 1) + " / " + String(dayMax, 1) + " C\n";
  else              s += "Temp: n/a\n";
  s += "Rain: " + String(rainSeconds / 60) + " min";
  tg(s);
}

void dailyTasks() {
  if (!rtcOK) return;
  RtcDateTime n = rtc.GetDateTime();
  if (n.Day() != statsDay) {
    statsDay = n.Day();
    dayMin = 999; dayMax = -999; rainSeconds = 0;
    summarySent = false;
  }
  if (!summarySent && n.Hour() >= SUMMARY_HOUR) {
    sendSummary();
    summarySent = true;
  }
}

// ---------- telegram commands ----------
void handleTelegram() {
  int n = bot.getUpdates(bot.last_message_received + 1);
  while (n) {
    for (int i = 0; i < n; i++) {
      if (bot.messages[i].update_id <= lastUpdateHandled) continue;   // never answer twice
      lastUpdateHandled = bot.messages[i].update_id;
      if (bot.messages[i].chat_id != String(CHAT_ID)) continue;       // only you
      String t = bot.messages[i].text;
      t.trim();
      int at = t.indexOf('@');
      if (at > 0) t = t.substring(0, at);                             // "/status@bot"
      if (t == "/status" || t == "/start") sendReport();
      else if (t == "/alert")  toggleAlert();
      else if (t == "/mute")   { buzzerOn = false; tg("Rain beeps muted."); }
      else if (t == "/unmute") { buzzerOn = true;  tg("Rain beeps on."); }
      else tg("Commands: /status /alert /mute /unmute");
    }
    n = bot.getUpdates(bot.last_message_received + 1);
  }
}

void flushTelegram() {                 // ignore messages sent while the board was off
  int n = bot.getUpdates(bot.last_message_received + 1);
  while (n) {
    for (int i = 0; i < n; i++) lastUpdateHandled = bot.messages[i].update_id;
    n = bot.getUpdates(bot.last_message_received + 1);
  }
}

void deleteWebhook() {                 // a webhook blocks getUpdates
  WiFiClientSecure c;
  c.setInsecure();
  if (!c.connect("api.telegram.org", 443)) return;
  c.print(String("GET /bot") + BOT_TOKEN +
          "/deleteWebhook HTTP/1.1\r\nHost: api.telegram.org\r\nConnection: close\r\n\r\n");
  unsigned long t = millis();
  while ((c.connected() || c.available()) && millis() - t < 5000) {
    while (c.available()) c.read();
  }
}

// ---------- "is it good to..." advice ----------
String verdict(const char* level, const char* msg) {
  return String("{\"l\":\"") + level + "\",\"m\":\"" + msg + "\"}";
}

String runVerdict() {
  float t = bestTemp();
  if (raining)                       return verdict("bad", "Raining now. Wait or train indoors.");
  if (!isnan(t) && t >= 34)          return verdict("bad", "Too hot. Skip it or run at night.");
  if (!isnan(t) && t <= 0)           return verdict("bad", "Freezing. Ice risk, train indoors.");
  if (!isnan(t) && t >= 28)          return verdict("ok",  "Hot. Go easy and drink water.");
  if (!isnan(t) && t <= 8)           return verdict("ok",  "Cold. Warm up well first.");
  if (!isnan(hum) && hum >= 85 && !isnan(t) && t >= 22)
                                     return verdict("ok",  "Very humid. It will feel heavier.");
  if (lightPct < 15)                 return verdict("ok",  "Dark. Wear a light or reflective gear.");
  return verdict("good", "Good conditions for a run.");
}

String campVerdict() {
  float t = bestTemp();
  if (raining)                       return verdict("bad", "Rain. Tents and gear get wet.");
  if (!isnan(t) && t <= 5)           return verdict("ok",  "Cold. Bring a warm sleeping bag.");
  if (!isnan(t) && t >= 35)          return verdict("ok",  "Very hot. Find shade and water.");
  return verdict("good", "Good for camping outside.");
}

String dryVerdict() {
  float t = bestTemp();
  if (raining)                       return verdict("bad", "Not now. Clothes would get wet.");
  if (!isnan(hum) && hum >= 75)      return verdict("ok",  "Humid. Clothes dry slowly.");
  if (!isnan(t) && t >= 18 && !isnan(hum) && hum < 65)
                                     return verdict("good", "Great drying weather.");
  return verdict("ok", "It will dry, but slowly.");
}

// ---------- web dashboard ----------
const char PAGE[] PROGMEM = R"rawliteral(
<!DOCTYPE html><html><head><meta charset="utf-8">
<meta name="viewport" content="width=device-width,initial-scale=1">
<title>Weather Station</title>
<style>
:root{--bg:#0b1220;--card:#131c2e;--text:#e8eefc;--mute:#8fa0c2;--good:#34d399;--ok:#fbbf24;--bad:#f87171;--blue:#60a5fa}
*{box-sizing:border-box}
body{margin:0;font-family:system-ui,Segoe UI,Roboto,sans-serif;color:var(--text);min-height:100vh;
background:radial-gradient(1100px 560px at 15% -10%,#1b2b52,transparent),var(--bg)}
.wrap{max-width:760px;margin:0 auto;padding:18px}
.top{display:flex;justify-content:space-between;align-items:center;margin-bottom:14px}
h1{font-size:20px;margin:0}
.sub{color:var(--mute);font-size:13px}
.hero{background:linear-gradient(135deg,#1d3a8a,#0e7490);border-radius:22px;padding:22px;
display:flex;justify-content:space-between;align-items:center;gap:12px}
.temp{font-size:64px;font-weight:700;line-height:1}
.badge{padding:9px 16px;border-radius:999px;font-weight:600;font-size:14px;background:rgba(255,255,255,.18);white-space:nowrap}
.badge.rain{background:#2563eb}.badge.dry{background:#059669}
.grid{display:grid;grid-template-columns:repeat(2,1fr);gap:12px;margin-top:12px}
.stack{display:grid;gap:12px}
.card{background:var(--card);border-radius:18px;padding:16px}
.lbl{color:var(--mute);font-size:12px;text-transform:uppercase;letter-spacing:.06em}
.val{font-size:26px;font-weight:600;margin-top:6px}
.bar{height:8px;background:#233252;border-radius:99px;margin-top:10px;overflow:hidden}
.bar>i{display:block;height:100%;background:var(--blue);border-radius:99px;width:0;transition:width .6s}
.v{display:flex;gap:12px;align-items:flex-start}
.dot{width:12px;height:12px;border-radius:50%;margin-top:5px;flex:none;background:var(--mute)}
.good .dot{background:var(--good)}.ok .dot{background:var(--ok)}.bad .dot{background:var(--bad)}
.vt{font-weight:600}.vm{color:var(--mute);font-size:14px;margin-top:2px}
h2{font-size:13px;color:var(--mute);margin:22px 0 10px;text-transform:uppercase;letter-spacing:.06em}
footer{color:var(--mute);font-size:12px;text-align:center;margin:22px 0 6px}
@media(max-width:480px){.temp{font-size:52px}}
</style></head><body><div class="wrap">
<div class="top"><div><h1>Weather Station</h1><div class="sub" id="time">--</div></div><div class="sub" id="st">connecting...</div></div>
<div class="hero"><div><div class="temp" id="t">--</div>
<div class="sub" style="color:#cfe3ff">DHT11 <span id="td">--</span> &middot; LM35 <span id="tl">--</span></div></div>
<div class="badge" id="rain">--</div></div>
<div class="grid">
<div class="card"><div class="lbl">Humidity</div><div class="val" id="h">--</div><div class="bar"><i id="hb"></i></div></div>
<div class="card"><div class="lbl">Light</div><div class="val" id="ll">--</div><div class="bar"><i id="lb"></i></div></div>
<div class="card"><div class="lbl">Today min / max</div><div class="val" id="mm">--</div></div>
<div class="card"><div class="lbl">Rain today</div><div class="val" id="rm">--</div></div>
</div>
<h2>Is it good to...</h2>
<div class="stack">
<div class="card v" id="run"><div class="dot"></div><div><div class="vt">Run</div><div class="vm">--</div></div></div>
<div class="card v" id="camp"><div class="dot"></div><div><div class="vt">Camp outside</div><div class="vm">--</div></div></div>
<div class="card v" id="dry"><div class="dot"></div><div><div class="vt">Dry laundry</div><div class="vm">--</div></div></div>
</div>
<footer>Updates every 5 seconds</footer>
</div>
<script>
const $=id=>document.getElementById(id);
const f=(v,d)=>v==null?'--':v.toFixed(d);
function verdict(id,v){const e=$(id);e.className='card v '+v.l;e.querySelector('.vm').textContent=v.m;}
async function load(){
 try{
  const d=await (await fetch('/data')).json();
  $('t').textContent=f(d.t,1)+'\u00b0';
  $('td').textContent=f(d.td,1)+'\u00b0';
  $('tl').textContent=f(d.tl,1)+'\u00b0';
  $('h').textContent=d.h==null?'--':d.h+' %';
  $('hb').style.width=(d.h==null?0:d.h)+'%';
  $('ll').textContent=d.ll+' ('+d.light+'%)';
  $('lb').style.width=d.light+'%';
  $('mm').textContent=f(d.min,1)+'\u00b0 / '+f(d.max,1)+'\u00b0';
  $('rm').textContent=d.rainmin+' min';
  $('time').textContent=d.time;
  const r=$('rain');r.textContent=d.rain?'Raining':'Dry';r.className='badge '+(d.rain?'rain':'dry');
  verdict('run',d.run);verdict('camp',d.camp);verdict('dry',d.dry);
  $('st').textContent='online';
 }catch(e){$('st').textContent='offline';}
}
load();setInterval(load,5000);
</script></body></html>
)rawliteral";

void handleRoot() {
  server.send_P(200, "text/html", PAGE);
}

void handleData() {
  String j = "{";
  j += "\"t\":"  + numJson(bestTemp(), 1);
  j += ",\"td\":" + numJson(tempDHT, 1);
  j += ",\"tl\":" + numJson(tempLM35, 1);
  j += ",\"h\":"  + numJson(hum, 0);
  j += ",\"light\":" + String(lightPct);
  j += ",\"ll\":\"" + lightLabel() + "\"";
  j += ",\"rain\":" + String(raining ? "true" : "false");
  j += ",\"water\":" + String(waterVal[0]);
  j += ",\"time\":\"" + nowString() + "\"";
  j += ",\"min\":" + numJson(dayMin < 900 ? dayMin : NAN, 1);
  j += ",\"max\":" + numJson(dayMax > -900 ? dayMax : NAN, 1);
  j += ",\"rainmin\":" + String(rainSeconds / 60);
  j += ",\"run\":"  + runVerdict();
  j += ",\"camp\":" + campVerdict();
  j += ",\"dry\":"  + dryVerdict();
  j += "}";
  server.send(200, "application/json", j);
}

// ---------- setup / loop ----------
void setup() {
  Serial.begin(115200);
  dht.begin();
  pinMode(BUZZER_PIN, OUTPUT);
  digitalWrite(BUZZER_PIN, LOW);
  for (int i = 0; i < WATER_COUNT; i++) {
    pinMode(WATER_PWR[i], OUTPUT);
    digitalWrite(WATER_PWR[i], LOW);
  }
  analogReadResolution(12);
  analogSetPinAttenuation(LM35_PIN, ADC_0db);   // best accuracy for 0-1 V

  rtc.Begin();
  RtcDateTime compiled(__DATE__, __TIME__);
  if (rtc.GetIsWriteProtected()) rtc.SetIsWriteProtected(false);
  if (!rtc.GetIsRunning()) rtc.SetIsRunning(true);
  if (FORCE_SET_TIME || !rtc.IsDateTimeValid()) rtc.SetDateTime(compiled);
  RtcDateTime n0 = rtc.GetDateTime();
  if (n0 < compiled) { rtc.SetDateTime(compiled); n0 = compiled; }   // first use: chip starts in year 2000
  rtcOK = (n0.Year() >= 2024 && n0.Year() < 2100);   // sanity check: DS1302 has no presence detect
  if (rtcOK) {
    statsDay = n0.Day();
    summarySent = (n0.Hour() >= SUMMARY_HOUR);   // don't send an empty summary at boot
  } else {
    Serial.println("RTC looks wrong (check CLK/DAT/RST wiring)");
  }

  WiFi.mode(WIFI_STA);
  WiFi.begin(WIFI_SSID, WIFI_PASS);
  unsigned long s = millis();
  while (WiFi.status() != WL_CONNECTED && millis() - s < 20000) delay(300);

  if (WiFi.status() == WL_CONNECTED) {
    Serial.println(WiFi.localIP());
    secureClient.setInsecure();
    deleteWebhook();
    flushTelegram();
    tg("Weather station online.\n" + dashboardLink());
  } else {
    Serial.println("WiFi failed, will keep retrying");
  }

  server.on("/", handleRoot);
  server.on("/data", handleData);
  server.begin();
  beep(1);
}

void loop() {
  server.handleClient();
  unsigned long now = millis();

  if (alertOn && now >= alertUntil) stopAlert();

  if (now - lastRead >= READ_MS) {
    lastRead = now;
    readAll();
    dailyTasks();
  }
  if (now - lastPoll >= POLL_MS) {
    lastPoll = now;
    if (WiFi.status() == WL_CONNECTED) handleTelegram();
  }
  if (WiFi.status() != WL_CONNECTED && now - lastWifiTry > 15000) {
    lastWifiTry = now;
    WiFi.reconnect();
  }
}