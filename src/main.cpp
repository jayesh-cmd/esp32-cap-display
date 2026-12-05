#include <Arduino.h>
#include <WiFi.h>
#include <WebServer.h>
#include <DNSServer.h>
#include <Preferences.h>
#include <TFT_eSPI.h>
#include "busy_glyphs.h"

TFT_eSPI tft = TFT_eSPI();
TFT_eSprite frame = TFT_eSprite(&tft);
WebServer server(80);
DNSServer dnsServer;
Preferences prefs;

static const char *AP_SSID = "ESP32-Card";
static const IPAddress AP_IP(192, 168, 4, 1);
static const IPAddress AP_NETMASK(255, 255, 255, 0);
static const byte DNS_PORT = 53;

static const int CHAR_SPACING_PX = 14;
static const int SPACE_WIDTH_PX = 38;
static const int STREAM_GAP_PX = 76;
static const size_t MAX_TEXT_LEN = 64;

struct ColorTheme {
  const char *name;
  uint16_t bg;
  uint16_t fg;
};

static const ColorTheme THEMES[] = {
  {"Red / Black",   TFT_RED,    TFT_BLACK},
  {"Black / Red",   TFT_BLACK,  TFT_RED},
  {"Yellow / Black", TFT_YELLOW, TFT_BLACK},
  {"White / Black", TFT_WHITE,  TFT_BLACK},
  {"Black / White", TFT_BLACK,  TFT_WHITE},
};
static const int THEME_COUNT = sizeof(THEMES) / sizeof(THEMES[0]);

static String currentText = "BUSY";
static float scrollSpeedPxS = 115.0f;
static int fontSizePct = 100;
static int currentThemeIdx = 0;

static inline int scaleDim(int px) {
  int v = (px * fontSizePct + 50) / 100;
  return (px > 0 && v < 1) ? 1 : v;
}

static inline uint8_t readGlyphAlpha(const BusyGlyph &g, int x, int y) {
  int idx = y * g.width + x;
  uint8_t packed = pgm_read_byte(&g.data[idx >> 1]);
  return (idx & 1) ? (packed & 0x0F) : (packed >> 4);
}

static uint16_t colorLut[16];
static int wordWidthPx = 0;
static int streamStride = 0;
static float scrollOffset = 0.0f;
static uint32_t lastFrameMs = 0;

static void buildColorLut(uint16_t bg565, uint16_t fg565) {
  int bgR = (bg565 >> 11) & 0x1F;
  int bgG = (bg565 >> 5)  & 0x3F;
  int bgB = bg565 & 0x1F;

  int fgR = (fg565 >> 11) & 0x1F;
  int fgG = (fg565 >> 5)  & 0x3F;
  int fgB = fg565 & 0x1F;

  for (int a = 0; a < 16; ++a) {
    int r = (bgR * (15 - a) + fgR * a + 7) / 15;
    int g = (bgG * (15 - a) + fgG * a + 7) / 15;
    int b = (bgB * (15 - a) + fgB * a + 7) / 15;
    colorLut[a] = (uint16_t)((r << 11) | (g << 5) | b);
  }
}

static int measureTextWidth(const String &text) {
  int total = 0;
  int count = 0;
  const int spacing = scaleDim(CHAR_SPACING_PX);
  const int spaceW = scaleDim(SPACE_WIDTH_PX);
  for (size_t i = 0; i < text.length(); ++i) {
    char c = text[i];
    if (c == ' ') {
      total += spaceW;
      ++count;
      continue;
    }
    const BusyGlyph *g = findBusyGlyph(c);
    if (g) {
      if (count > 0) total += spacing;
      total += scaleDim(g->width);
      ++count;
    }
  }
  return total;
}

static void updateLayoutMetrics(bool resetScroll) {
  wordWidthPx = measureTextWidth(currentText);
  if (wordWidthPx <= 0) {
    currentText = "BUSY";
    wordWidthPx = measureTextWidth(currentText);
  }
  streamStride = wordWidthPx + STREAM_GAP_PX;
  if (resetScroll) {
    scrollOffset = 0.0f;
  } else {
    while (scrollOffset >= streamStride) {
      scrollOffset -= streamStride;
    }
  }
}

static void drawGlyph(int startX, int refTopY, const BusyGlyph &g) {
  const int screenW = frame.width();
  const int screenH = frame.height();
  const int dstW = (fontSizePct == 100) ? g.width : scaleDim(g.width);
  const int dstH = (fontSizePct == 100) ? g.height : scaleDim(g.height);
  const int yOff = (g.yOffset * fontSizePct) / 100;
  const int startY = refTopY + yOff;

  const int x0 = (startX < 0) ? -startX : 0;
  const int x1 = (startX + dstW > screenW) ? (screenW - startX) : dstW;
  if (x0 >= x1) return;

  const int y0 = (startY < 0) ? -startY : 0;
  const int y1 = (startY + dstH > screenH) ? (screenH - startY) : dstH;
  if (y0 >= y1) return;

  if (fontSizePct == 100) {
    for (int gy = y0; gy < y1; ++gy) {
      const int py = startY + gy;
      const int rowBase = gy * g.width;
      for (int gx = x0; gx < x1; ++gx) {
        int idx = rowBase + gx;
        uint8_t packed = pgm_read_byte(&g.data[idx >> 1]);
        uint8_t alpha = (idx & 1) ? (packed & 0x0F) : (packed >> 4);
        if (alpha > 0) {
          frame.drawPixel(startX + gx, py, colorLut[alpha]);
        }
      }
    }
    return;
  }

  const uint32_t stepX = (dstW > 1) ? (((uint32_t)(g.width - 1) << 8) / (dstW - 1)) : 0;
  const uint32_t stepY = (dstH > 1) ? (((uint32_t)(g.height - 1) << 8) / (dstH - 1)) : 0;

  for (int gy = y0; gy < y1; ++gy) {
    const int py = startY + gy;
    const uint32_t syFp = (uint32_t)gy * stepY;
    int sy0 = syFp >> 8;
    int fy = syFp & 0xFF;
    if (sy0 >= g.height - 1) {
      sy0 = g.height - 1;
      fy = 0;
    }
    const int sy1 = (sy0 + 1 < g.height) ? (sy0 + 1) : sy0;

    for (int gx = x0; gx < x1; ++gx) {
      const uint32_t sxFp = (uint32_t)gx * stepX;
      int sx0 = sxFp >> 8;
      int fx = sxFp & 0xFF;
      if (sx0 >= g.width - 1) {
        sx0 = g.width - 1;
        fx = 0;
      }
      const int sx1 = (sx0 + 1 < g.width) ? (sx0 + 1) : sx0;

      const int a00 = readGlyphAlpha(g, sx0, sy0);
      const int a10 = readGlyphAlpha(g, sx1, sy0);
      const int a01 = readGlyphAlpha(g, sx0, sy1);
      const int a11 = readGlyphAlpha(g, sx1, sy1);

      const int top = a00 * (256 - fx) + a10 * fx;
      const int bot = a01 * (256 - fx) + a11 * fx;
      const uint8_t alpha = (uint8_t)((top * (256 - fy) + bot * fy + 32768) >> 16);

      if (alpha > 0) {
        frame.drawPixel(startX + gx, py, colorLut[alpha]);
      }
    }
  }
}

static void drawWord(int startX, int centerY) {
  const int refCapH = (fontSizePct == 100) ? REF_CAP_HEIGHT : scaleDim(REF_CAP_HEIGHT);
  const int refTopY = centerY - (refCapH / 2);
  const int spacing = scaleDim(CHAR_SPACING_PX);
  const int spaceW = scaleDim(SPACE_WIDTH_PX);
  int cursorX = startX;
  bool firstVisible = true;

  for (size_t i = 0; i < currentText.length(); ++i) {
    char c = currentText[i];
    if (c == ' ') {
      cursorX += spaceW;
      firstVisible = true;
      continue;
    }
    const BusyGlyph *g = findBusyGlyph(c);
    if (!g) continue;

    if (!firstVisible) {
      cursorX += spacing;
    }
    drawGlyph(cursorX, refTopY, *g);
    cursorX += scaleDim(g->width);
    firstVisible = false;
  }
}

static String htmlEscape(const String &s) {
  String out;
  out.reserve(s.length());
  for (size_t i = 0; i < s.length(); ++i) {
    char c = s[i];
    if (c == '&') out += "&amp;";
    else if (c == '<') out += "&lt;";
    else if (c == '>') out += "&gt;";
    else if (c == '"') out += "&quot;";
    else out += c;
  }
  return out;
}

static const char INDEX_HTML[] PROGMEM = R"rawliteral(<!doctype html>
<html lang="en">
<head>
<meta charset="utf-8">
<meta name="viewport" content="width=device-width,initial-scale=1,maximum-scale=1">
<title>ESP32 Card</title>
<style>
  * { box-sizing: border-box; font-family: -apple-system, BlinkMacSystemFont, "Segoe UI", Roboto, sans-serif; }
  body { margin: 0; background: #121214; color: #f4f4f5; min-height: 100vh; display: flex; align-items: center; justify-content: center; padding: 16px; }
  .card { width: 100%; max-width: 400px; background: #1c1c20; border: 1px solid #2e2e34; border-radius: 16px; padding: 20px; box-shadow: 0 12px 32px rgba(0,0,0,0.45); }
  h1 { margin: 0 0 4px; font-size: 20px; }
  p.sub { margin: 0 0 18px; color: #a1a1aa; font-size: 13px; }
  label { display: block; font-size: 13px; font-weight: 600; margin: 14px 0 6px; color: #d4d4d8; }
  input[type=text], select { width: 100%; padding: 12px 14px; border-radius: 10px; border: 1px solid #3f3f46; background: #09090b; color: #fff; font-size: 16px; }
  input[type=range] { width: 100%; accent-color: #ef4444; }
  .presets { display: flex; flex-wrap: wrap; gap: 8px; margin-top: 10px; }
  .chip { background: #27272a; color: #e4e4e7; border: 1px solid #3f3f46; border-radius: 999px; padding: 7px 12px; font-size: 12px; cursor: pointer; }
  .chip:active { background: #ef4444; color: #000; border-color: #ef4444; }
  button.primary { width: 100%; margin-top: 18px; padding: 14px; border: 0; border-radius: 12px; background: #ef4444; color: #000; font-size: 16px; font-weight: 800; cursor: pointer; }
  .status { margin-top: 12px; font-size: 13px; min-height: 18px; color: #4ade80; text-align: center; }
</style>
</head>
<body>
<div class="card">
  <h1>ESP32 Card Display</h1>
  <p class="sub">Type text to scroll on the screen</p>
  <form id="f" action="/set" method="POST">
    <label for="txt">Message</label>
    <input id="txt" name="text" type="text" maxlength="64" required value="__TEXT__" placeholder="BUSY">
    <div class="presets">
      <button type="button" class="chip" onclick="setMsg('BUSY')">BUSY</button>
      <button type="button" class="chip" onclick="setMsg('IN A MEETING')">IN A MEETING</button>
      <button type="button" class="chip" onclick="setMsg('ON A CALL')">ON A CALL</button>
      <button type="button" class="chip" onclick="setMsg('DO NOT DISTURB')">DO NOT DISTURB</button>
      <button type="button" class="chip" onclick="setMsg('BRB')">BRB</button>
    </div>
    <label for="fsize">Font Size: <span id="fsizeVal">__SIZE__</span>%</label>
    <input id="fsize" name="size" type="range" min="40" max="140" step="5" value="__SIZE__" oninput="fsizeVal.textContent=this.value" onchange="sendUpdate()">
    <label for="spd">Scroll Speed: <span id="spdVal">__SPEED__</span> px/s</label>
    <input id="spd" name="speed" type="range" min="40" max="220" step="5" value="__SPEED__" oninput="spdVal.textContent=this.value" onchange="sendUpdate()">
    <label for="thm">Colors</label>
    <select id="thm" name="theme" onchange="sendUpdate()">__THEMES__</select>
    <button class="primary" type="submit">Update Screen</button>
    <div class="status" id="st"></div>
  </form>
</div>
<script>
function setMsg(v){ document.getElementById('txt').value=v; sendUpdate(); }
function sendUpdate(){
  var f=document.getElementById('f');
  var body=new URLSearchParams(new FormData(f)).toString()+'&ajax=1';
  fetch('/set',{method:'POST',headers:{'Content-Type':'application/x-www-form-urlencoded'},body:body})
    .then(r=>{ if(!r.ok) throw 0; document.getElementById('st').textContent='Updated!'; setTimeout(()=>{document.getElementById('st').textContent='';},2000); })
    .catch(()=>{ f.submit(); });
}
document.getElementById('f').addEventListener('submit', function(e){ e.preventDefault(); sendUpdate(); });
</script>
</body>
</html>)rawliteral";

static String renderIndexHtml() {
  String page = FPSTR(INDEX_HTML);
  page.replace("__TEXT__", htmlEscape(currentText));
  page.replace("__SIZE__", String(fontSizePct));
  page.replace("__SPEED__", String((int)scrollSpeedPxS));

  String opts;
  for (int i = 0; i < THEME_COUNT; ++i) {
    opts += "<option value=\"";
    opts += String(i);
    opts += "\"";
    if (i == currentThemeIdx) opts += " selected";
    opts += ">";
    opts += THEMES[i].name;
    opts += "</option>";
  }
  page.replace("__THEMES__", opts);
  return page;
}

static void handleRoot() {
  server.send(200, "text/html", renderIndexHtml());
}

static void handleSet() {
  if (server.hasArg("text")) {
    String next = server.arg("text");
    next.trim();
    if (next.length() > MAX_TEXT_LEN) {
      next = next.substring(0, MAX_TEXT_LEN);
    }
    if (next.length() > 0 && measureTextWidth(next) > 0) {
      currentText = next;
      prefs.putString("text", currentText);
      updateLayoutMetrics(true);
    }
  }

  if (server.hasArg("size")) {
    int sz = server.arg("size").toInt();
    if (sz >= 40 && sz <= 140 && sz != fontSizePct) {
      fontSizePct = sz;
      prefs.putInt("size", fontSizePct);
      updateLayoutMetrics(false);
    }
  }

  if (server.hasArg("speed")) {
    int spd = server.arg("speed").toInt();
    if (spd >= 40 && spd <= 220) {
      scrollSpeedPxS = (float)spd;
      prefs.putFloat("speed", scrollSpeedPxS);
    }
  }

  if (server.hasArg("theme")) {
    int thm = server.arg("theme").toInt();
    if (thm >= 0 && thm < THEME_COUNT) {
      currentThemeIdx = thm;
      prefs.putInt("theme", currentThemeIdx);
      buildColorLut(THEMES[currentThemeIdx].bg, THEMES[currentThemeIdx].fg);
    }
  }

  Serial.printf("Updated: text=\"%s\", size=%d%%, speed=%.0f, theme=%s\n",
                currentText.c_str(), fontSizePct, scrollSpeedPxS, THEMES[currentThemeIdx].name);

  if (server.hasArg("ajax")) {
    server.send(200, "text/plain", "OK");
  } else {
    server.sendHeader("Location", "/");
    server.send(303, "text/plain", "");
  }
}

void setup() {
  Serial.begin(115200);
  delay(100);
  Serial.println("ESP32 Card starting...");

  prefs.begin("esp32-card", false);
  currentText = prefs.getString("text", "BUSY");
  fontSizePct = prefs.getInt("size", 100);
  if (fontSizePct < 40 || fontSizePct > 140) fontSizePct = 100;
  scrollSpeedPxS = prefs.getFloat("speed", 115.0f);
  currentThemeIdx = prefs.getInt("theme", 0);
  if (currentThemeIdx < 0 || currentThemeIdx >= THEME_COUNT) currentThemeIdx = 0;

  buildColorLut(THEMES[currentThemeIdx].bg, THEMES[currentThemeIdx].fg);
  updateLayoutMetrics(true);

  tft.init();
  tft.setRotation(1);
  tft.fillScreen(THEMES[currentThemeIdx].bg);

  frame.setColorDepth(16);
  if (!frame.createSprite(tft.width(), tft.height())) {
    Serial.println("ERROR: Failed to allocate sprite!");
  }

  WiFi.mode(WIFI_AP);
  WiFi.softAPConfig(AP_IP, AP_IP, AP_NETMASK);
  WiFi.softAP(AP_SSID);
  dnsServer.start(DNS_PORT, "*", AP_IP);

  server.on("/", HTTP_GET, handleRoot);
  server.on("/set", HTTP_POST, handleSet);
  server.on("/set", HTTP_GET, handleSet);
  server.onNotFound(handleRoot);
  server.begin();

  lastFrameMs = millis();
  Serial.printf("AP \"%s\" ready at http://%s | text=\"%s\"\n",
                AP_SSID, WiFi.softAPIP().toString().c_str(), currentText.c_str());
}

void loop() {
  dnsServer.processNextRequest();
  server.handleClient();

  uint32_t now = millis();
  uint32_t dtMs = now - lastFrameMs;
  if (dtMs < 16) {
    delay(1);
    return;
  }
  lastFrameMs = now;

  scrollOffset += (scrollSpeedPxS * dtMs) / 1000.0f;
  while (scrollOffset >= streamStride) {
    scrollOffset -= streamStride;
  }

  frame.fillSprite(THEMES[currentThemeIdx].bg);

  const int screenW = frame.width();
  const int centerY = frame.height() / 2;

  int firstX = screenW - (int)scrollOffset;
  while (firstX > -wordWidthPx) {
    firstX -= streamStride;
  }

  for (int x = firstX; x < screenW; x += streamStride) {
    if (x + wordWidthPx >= 0 && x < screenW) {
      drawWord(x, centerY);
    }
  }

  frame.pushSprite(0, 0);
}
