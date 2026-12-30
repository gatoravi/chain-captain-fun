// KidGames for M5Stack Chain Captain: launcher with Tilt Maze, Star Catcher, Road Racer, Sky Flyer, Echo, Parrot and TV Remote.
// Buttons (as printed on the case): OK (G1) = select, PREV (G4) / NEXT (G5) = choose / option.
// Hold PREV+NEXT together: in a game = back to menu, on the launcher = sleep. 2 min idle on battery = sleep.
// Any front button wakes it. The red button is NOT used by this code: on the Captain, holding it
// makes the M5PM1 enter download mode (black screen, green LED), so kids should never need it.
#include <M5Unified.h>
#include <Preferences.h>
#include <SkyFlyer.h>   // lib/sky-flyer (git submodule)
#include <driver/rmt_tx.h>
#include <driver/rmt_rx.h>
#include <esp_partition.h>
#include <vector>
#include <DevLab_LibHelix.h>   // Helix AAC decoder (Parrot clips); we call its C API directly
#include <miniz.h>             // the ESP32-S3 ROM's inflate (Parrot cards are zlib-compressed)
#include <WiFi.h>              // Speaker tile only: Wi-Fi is off everywhere else
#include <ESPmDNS.h>
#include <esp_wifi.h>
#include <lwip/sockets.h>

// M5Unified maps G1->BtnA, G4->BtnB, G5->BtnC on the Chain Captain.
#define BtnOk   M5.BtnA
#define BtnPrev M5.BtnB
#define BtnNext M5.BtnC

static M5Canvas canvas(&M5.Display);
static int W, H;

// ---------- shared helpers ----------
static void beep(float freq, uint32_t ms) { M5.Speaker.tone(freq, ms); }

static void readAccel(float &x, float &y, float &z) {
  if (!M5.Imu.getAccel(&x, &y, &z)) { x = y = 0; z = 1; }
}

#include <driver/rtc_io.h>

// IR LED + receiver supply (M5IOE1 GPIO2). Off whenever the TV Remote isn't open, to save battery.
static void irPower(bool on) {
  auto &ioe = M5.getIOExpander(0);
  ioe.setHighImpedance(1 /* M5IOE1 GPIO2 */, false);
  ioe.setDirection(1 /* M5IOE1 GPIO2 */, true);
  ioe.digitalWrite(1 /* M5IOE1 GPIO2 */, on);
  if (on) delay(10);
}


static const uint32_t IDLE_SLEEP_MS = 120000;  // 2 minutes with no buttons and no movement
static uint32_t lastActivity = 0;

static bool comboHeld() { return BtnPrev.pressedFor(500) && BtnNext.pressedFor(500); }

// Everything that draws power, off: IR LED supply, audio, screen, the 5 V booster and the power LED.
static void quietPeripherals() {
  irPower(false);
  M5.Mic.end();
  M5.Speaker.end();
  M5.Display.setBrightness(0);
  M5.Display.sleep();
  M5.Power.setExtOutput(false);
  M5.Power.setLed(0);
}

// Deep sleep that any front button (G1/G4/G5, active low) wakes; waking restarts into the launcher.
static void deepSleepButtons(bool offTimer) {
  quietPeripherals();
  const uint64_t mask = (1ULL << GPIO_NUM_1) | (1ULL << GPIO_NUM_4) | (1ULL << GPIO_NUM_5);
  for (gpio_num_t g : {GPIO_NUM_1, GPIO_NUM_4, GPIO_NUM_5}) { rtc_gpio_pullup_en(g); rtc_gpio_pulldown_dis(g); }
  esp_sleep_enable_ext1_wakeup(mask, ESP_EXT1_WAKEUP_ANY_LOW);
  (void)offTimer;                                  // no timed power-off any more (see powerDownNow)
  esp_deep_sleep_start();
}

// "Power off" = deep sleep with everything else off; any front button wakes it.
// We never send the M5PM1 software shutdown (SYS_CMD 0xA1, also what M5.Power.powerOff() does):
// on USB it can't cut power and left the screen supply off (dark screen, solid green LED), and on
// battery the Captain then wouldn't start again with the red button (only a long press, which enters
// download mode). Deep sleep with the peripherals off always wakes reliably.
static void powerDownNow() {
  deepSleepButtons(false);
}

// Deep sleep with the screen off; any of the three front buttons (active low) wakes it.
// Waking restarts the sketch, so it comes back to the launcher.
static void goSleep() {
  canvas.fillScreen(TFT_BLACK);
  canvas.setTextDatum(middle_center);
  canvas.setFont(&fonts::FreeSansBold18pt7b);
  canvas.setTextColor(TFT_SKYBLUE);
  canvas.drawString("Zzz...", W / 2, H / 2 - 15);
  canvas.setFont(&fonts::FreeSans9pt7b);
  canvas.setTextColor(TFT_WHITE);
  canvas.drawString("Press a button to wake", W / 2, H / 2 + 25);
  canvas.pushSprite(0, 0);
  M5.Speaker.tone(660, 80); delay(100); M5.Speaker.tone(440, 160); delay(1200);
  // must be released first, or the held button would wake it straight away
  do { M5.update(); delay(10); } while (BtnPrev.isPressed() || BtnOk.isPressed() || BtnNext.isPressed());
  deepSleepButtons(true);
}

// Called every frame by the launcher and games: tracks activity, handles auto-sleep,
// and returns true when the player wants to leave the game (PREV+NEXT held).
static bool holdBack() {
  static float px, py, pz;
  float x, y, z;
  readAccel(x, y, z);
  bool moved = fabsf(x - px) + fabsf(y - py) + fabsf(z - pz) > 0.08f;
  px = x; py = y; pz = z;
  if (moved || BtnOk.isPressed() || BtnPrev.isPressed() || BtnNext.isPressed()) lastActivity = millis();
  // No auto-sleep on USB power: deep sleep drops the USB port, which also blocks flashing.
  static uint32_t lastVbusCheck = 0; static bool onUsb = false;
  if (millis() - lastVbusCheck > 5000) { onUsb = M5.Power.getVBUSVoltage() > 4000; lastVbusCheck = millis(); }
  if (!onUsb && millis() - lastActivity > IDLE_SLEEP_MS) goSleep();
  if (comboHeld()) { beep(500, 60); return true; }
  return false;
}

static void waitRelease() {
  do { M5.update(); delay(10); } while (BtnPrev.isPressed() || BtnOk.isPressed() || BtnNext.isPressed());
}

// ---------- Tilt Maze ----------
static const int MAXT = 25;          // max tiles per side (2*cells+1)
static uint8_t wall[MAXT][MAXT];
static int tiles, tile, ox, oy;

static void genMaze(int cells) {
  tiles = cells * 2 + 1;
  tile = min(W, H) / tiles;
  ox = (W - tile * tiles) / 2;
  oy = (H - tile * tiles) / 2;
  for (int y = 0; y < tiles; y++) for (int x = 0; x < tiles; x++) wall[y][x] = 1;
  // iterative recursive-backtracker
  static int stack[MAXT * MAXT];
  int sp = 0;
  wall[1][1] = 0;
  stack[sp++] = 0;
  while (sp) {
    int c = stack[sp - 1], cx = c % cells, cy = c / cells;
    int dirs[4], nd = 0;
    const int dx[] = {1, -1, 0, 0}, dy[] = {0, 0, 1, -1};
    for (int d = 0; d < 4; d++) {
      int nx = cx + dx[d], ny = cy + dy[d];
      if (nx >= 0 && ny >= 0 && nx < cells && ny < cells && wall[ny * 2 + 1][nx * 2 + 1]) dirs[nd++] = d;
    }
    if (!nd) { sp--; continue; }
    int d = dirs[esp_random() % nd];
    int nx = cx + dx[d], ny = cy + dy[d];
    wall[cy * 2 + 1 + dy[d]][cx * 2 + 1 + dx[d]] = 0;
    wall[ny * 2 + 1][nx * 2 + 1] = 0;
    stack[sp++] = ny * cells + nx;
  }
}

static bool hitsWall(float px, float py, float r) {
  int x0 = (int)floorf((px - r - ox) / tile), x1 = (int)floorf((px + r - ox) / tile);
  int y0 = (int)floorf((py - r - oy) / tile), y1 = (int)floorf((py + r - oy) / tile);
  for (int ty = y0; ty <= y1; ty++)
    for (int tx = x0; tx <= x1; tx++)
      if (tx < 0 || ty < 0 || tx >= tiles || ty >= tiles || wall[ty][tx]) return true;
  return false;
}

static void drawMaze(float bx, float by, float r, int level) {
  canvas.fillScreen(TFT_NAVY);
  for (int y = 0; y < tiles; y++)
    for (int x = 0; x < tiles; x++)
      if (wall[y][x]) canvas.fillRect(ox + x * tile, oy + y * tile, tile, tile, TFT_SKYBLUE);
  int gx = ox + (tiles - 2) * tile, gy = oy + (tiles - 2) * tile;
  canvas.fillRect(gx, gy, tile, tile, TFT_GOLD);  // goal
  canvas.fillCircle((int)bx, (int)by, (int)r, TFT_RED);
  canvas.fillCircle((int)(bx - r / 3), (int)(by - r / 3), max(1, (int)(r / 3)), TFT_PINK);
  canvas.setTextDatum(top_left);
  canvas.setTextColor(TFT_WHITE);
  canvas.setFont(&fonts::Font0);
  canvas.drawString(String("L") + level, 2, 1);
  canvas.pushSprite(0, 0);
}

static void celebrate(int level) {
  for (int i = 0; i < 40; i++) {  // confetti
    canvas.fillCircle(esp_random() % W, esp_random() % H, 3 + esp_random() % 5, esp_random() & 0xFFFF);
    if (i % 8 == 0) canvas.pushSprite(0, 0);
  }
  canvas.setTextDatum(middle_center);
  canvas.setFont(&fonts::FreeSansBold18pt7b);
  canvas.setTextColor(TFT_WHITE, TFT_BLACK);
  canvas.drawString("You did it!", W / 2, H / 2);
  canvas.setFont(&fonts::FreeSans9pt7b);
  canvas.drawString(String("Next: level ") + (level + 1), W / 2, H / 2 + 30);
  canvas.pushSprite(0, 0);
  const float notes[] = {523, 659, 784, 1046};
  for (float f : notes) { beep(f, 120); delay(140); }
  delay(1200);
}

static void runMaze() {
  int level = 1;
  waitRelease();
  while (true) {
    int cells = min(4 + level, (MAXT - 1) / 2);  // level 1 = 5x5, grows to 12x12
    genMaze(cells);
    float r = tile * 0.32f;
    float bx = ox + 1.5f * tile, by = oy + 1.5f * tile, vx = 0, vy = 0;
    // The way it is held when a level starts counts as "flat", so any comfortable angle works.
    float nx, ny, nz;
    readAccel(nx, ny, nz);
    uint32_t lastBump = 0;
    while (true) {
      M5.update();
      if (holdBack()) { waitRelease(); return; }
      if (BtnPrev.wasClicked() || BtnNext.wasClicked()) {  // re-level: hold it how you like, press PREV or NEXT
        readAccel(nx, ny, nz);
        beep(660, 40);
      }
      float ax, ay, az;
      readAccel(ax, ay, az);
      // Axis signs: flip these if the ball rolls the wrong way on your unit.
      vx += (ax - nx) * -0.9f;
      vy += (ay - ny) * 0.9f;
      vx *= 0.96f; vy *= 0.96f;
      float vmax = r * 0.9f;  // never move more than ~1 radius per step: no tunnelling through walls
      vx = constrain(vx, -vmax, vmax);
      vy = constrain(vy, -vmax, vmax);
      bool bumped = false;
      if (!hitsWall(bx + vx, by, r)) bx += vx; else { bumped = fabsf(vx) > 1.2f; vx *= -0.3f; }
      if (!hitsWall(bx, by + vy, r)) by += vy; else { bumped |= fabsf(vy) > 1.2f; vy *= -0.3f; }
      if (bumped && millis() - lastBump > 120) { beep(180, 20); lastBump = millis(); }
      drawMaze(bx, by, r, level);
      int tx = (int)((bx - ox) / tile), ty = (int)((by - oy) / tile);
      if (tx == tiles - 2 && ty == tiles - 2) { celebrate(level); level++; break; }
      delay(16);
    }
  }
}

// ---------- Star Catcher ----------
struct Faller { float x, y, v; uint8_t kind; bool live; };  // kind: 0 star, 1 gold star, 2 rock

static void drawStar(int cx, int cy, int r, uint16_t c) {
  for (int i = 0; i < 5; i++) {  // 5 triangles from the centre to each tip
    float a = -PI / 2 + i * 2 * PI / 5, b1 = a - PI / 5, b2 = a + PI / 5;
    canvas.fillTriangle(cx + r * cosf(a), cy + r * sinf(a),
                        cx + r * 0.45f * cosf(b1), cy + r * 0.45f * sinf(b1),
                        cx + r * 0.45f * cosf(b2), cy + r * 0.45f * sinf(b2), c);
  }
  canvas.fillCircle(cx, cy, r * 0.45f, c);
}

static void runStars() {
  Preferences prefs;
  prefs.begin("kidgames");
  int best = prefs.getInt("stars_best", 0);
  waitRelease();
  while (true) {  // one game per loop
    const int N = 12, BW = 50, BY = H - 22;
    Faller f[N] = {};
    float basket = W / 2;
    int score = 0, lives = 3;
    uint32_t start = millis(), nextSpawn = 0, hurtUntil = 0;
    float nx, ny, nz;
    readAccel(nx, ny, nz);
    while (lives > 0) {
      M5.update();
      if (holdBack()) { waitRelease(); prefs.end(); return; }
      if (BtnPrev.wasClicked() || BtnNext.wasClicked()) { readAccel(nx, ny, nz); beep(660, 40); }
      float ax, ay, az;
      readAccel(ax, ay, az);
      // Tilt sets where the basket goes (about 35 degrees reaches the edge); smoothing stops jitter.
      float target = W / 2 + (ax - nx) * -1.8f * (W / 2);  // same sign convention as the maze
      basket += (constrain(target, BW / 2, W - BW / 2) - basket) * 0.25f;

      float speedUp = 1.0f + (millis() - start) / 30000.0f;  // a bit faster every 30 s
      if (millis() > nextSpawn) {
        for (auto &o : f) if (!o.live) {
          uint32_t roll = esp_random() % 100;
          o = {(float)(15 + esp_random() % (W - 30)), -12.0f,
               (1.2f + (esp_random() % 100) / 80.0f) * speedUp,
               (uint8_t)(roll < 8 ? 1 : roll < 30 ? 2 : 0), true};
          break;
        }
        nextSpawn = millis() + (uint32_t)(700 / speedUp);
      }

      canvas.fillScreen(0x0008);  // night sky
      for (int i = 0; i < 25; i++) canvas.drawPixel((i * 97) % W, (i * 57) % (H - 30), TFT_DARKGREY);
      for (auto &o : f) {
        if (!o.live) continue;
        o.y += o.v;
        bool caught = o.y > BY - 10 && o.y < BY + 6 && fabsf(o.x - basket) < BW / 2 + 4;
        if (caught) {
          o.live = false;
          if (o.kind == 2) { lives--; hurtUntil = millis() + 300; beep(120, 200); }
          else { score += o.kind == 1 ? 5 : 1; beep(o.kind == 1 ? 1568 : 1046, 50); }
          continue;
        }
        if (o.y > H + 12) { o.live = false; continue; }
        if (o.kind == 2) {
          canvas.fillCircle(o.x, o.y, 9, TFT_BROWN);
          canvas.fillCircle(o.x - 3, o.y - 2, 3, 0x8410);
        } else {
          drawStar(o.x, o.y, o.kind == 1 ? 13 : 10, o.kind == 1 ? TFT_GOLD : TFT_YELLOW);
        }
      }
      uint16_t bc = millis() < hurtUntil ? TFT_RED : TFT_GREEN;
      canvas.fillRoundRect(basket - BW / 2, BY, BW, 14, 5, bc);
      canvas.drawFastHLine(basket - BW / 2 - 3, BY, BW + 6, TFT_WHITE);
      canvas.setFont(&fonts::FreeSansBold9pt7b);
      canvas.setTextColor(TFT_WHITE);
      canvas.setTextDatum(top_left);
      canvas.drawString(String(score), 6, 4);
      for (int i = 0; i < lives; i++) canvas.fillCircle(W - 12 - i * 16, 12, 5, TFT_RED);
      canvas.pushSprite(0, 0);
      delay(16);
    }
    // game over
    bool record = score > best;
    if (record) { best = score; prefs.putInt("stars_best", best); }
    canvas.fillScreen(TFT_BLACK);
    canvas.setTextDatum(middle_center);
    canvas.setFont(&fonts::FreeSansBold18pt7b);
    canvas.setTextColor(record ? TFT_GOLD : TFT_WHITE);
    canvas.drawString(record ? "NEW RECORD!" : "Game over", W / 2, H / 2 - 40);
    canvas.setFont(&fonts::FreeSansBold12pt7b);
    canvas.setTextColor(TFT_WHITE);
    canvas.drawString(String("Stars: ") + score, W / 2, H / 2 + 5);
    canvas.setFont(&fonts::FreeSans9pt7b);
    canvas.drawString(String("Best: ") + best, W / 2, H / 2 + 35);
    canvas.drawString("OK: again   hold < + >: menu", W / 2, H - 20);
    canvas.pushSprite(0, 0);
    if (record) { const float n[] = {784, 988, 1175, 1568}; for (float x : n) { beep(x, 110); delay(130); } }
    else { beep(392, 150); delay(170); beep(262, 300); }
    waitRelease();
    while (true) {  // OK = again, hold OK = menu
      M5.update();
      if (holdBack()) { waitRelease(); prefs.end(); return; }
      if (BtnOk.wasReleased()) break;
      delay(10);
    }
  }
}

// ---------- Road Racer (pseudo-3D road, tilt = analog steering wheel) ----------
// Each screen row below the horizon is one slice of road: p = 0 at the horizon, 1 at the bottom.
// Road width scales with p, curves bend the far rows more, and objects use the same p from their depth.
static const int HORIZON = 92;
struct RaceObj { float z, x; uint8_t kind; uint16_t color; };  // kind 0 = car, 1 = star
static const float Z_NEAR = 1.0f, Z_FAR = 12.0f;               // z = distance ahead; p = Z_NEAR / z

static float roadHalf(float p) { return 6 + p * W * 0.55f; }
static float roadCenter(float p, float curve, float px) {
  return W / 2 + curve * (1 - p) * (1 - p) * W * 0.7f - px * roadHalf(p);
}

static void drawCar(int cx, int by, float sc, uint16_t body, float lean) {  // by = bottom y, sc = size
  int w = (int)(56 * sc), h = (int)(30 * sc), l = (int)(lean * 6 * sc);
  if (w < 4) return;
  canvas.fillRoundRect(cx - w / 2 - w / 10, by - h / 3, w / 5, h / 3, 2, TFT_BLACK);         // wheels
  canvas.fillRoundRect(cx + w / 2 - w / 10, by - h / 3, w / 5, h / 3, 2, TFT_BLACK);
  canvas.fillRoundRect(cx - w / 2, by - h * 2 / 3, w, h / 2, max(1, w / 10), body);           // body
  canvas.fillRoundRect(cx - w / 3 + l, by - h, w * 2 / 3, h / 2, max(1, w / 8), body);         // roof
  canvas.fillRect(cx - w / 4 + l, by - h + h / 8, w / 2, h / 4, 0x7DFF);                        // rear window
  canvas.fillRect(cx - w / 2 + 2, by - h / 2, max(2, w / 8), max(2, h / 8), TFT_RED);           // tail lights
  canvas.fillRect(cx + w / 2 - 2 - max(2, w / 8), by - h / 2, max(2, w / 8), max(2, h / 8), TFT_RED);
}

static void runRace() {
  Preferences prefs;
  prefs.begin("kidgames");
  int best = prefs.getInt("race_best", 0);
  waitRelease();
  // track = list of (length, curve) sections, looped
  const float track[][2] = {{40, 0}, {30, 0.6f}, {20, 0}, {35, -0.8f}, {25, 0.3f}, {30, -0.3f}, {20, 1.0f}, {40, 0}, {25, -1.0f}};
  const int NT = sizeof track / sizeof track[0];
  const uint16_t carColors[] = {TFT_BLUE, TFT_YELLOW, TFT_PURPLE, TFT_ORANGE, TFT_CYAN, TFT_WHITE};
  while (true) {
    float speed = 0, px = 0, curve = 0, dist = 0, bg = 0, secLeft = track[0][0];
    int sec = 0, lives = 3, bonus = 0;
    uint32_t hurtUntil = 0, start = millis();
    RaceObj obj[5];
    for (int i = 0; i < 5; i++) obj[i] = {Z_FAR * (0.4f + i * 0.35f), (float)((int)(esp_random() % 3) - 1) * 0.55f, (uint8_t)(i == 4), carColors[i]};
    float nx, ny, nz;
    readAccel(nx, ny, nz);
    while (lives > 0) {
      M5.update();
      if (holdBack()) { waitRelease(); prefs.end(); return; }
      if (BtnOk.wasPressed()) { beep(440, 90); }                        // honk!
      if (BtnPrev.wasClicked() || BtnNext.wasClicked()) { readAccel(nx, ny, nz); beep(660, 40); }  // re-centre wheel
      float ax, ay, az;
      readAccel(ax, ay, az);
      float steer = constrain((ax - nx) * -2.2f, -1.0f, 1.0f);          // same sign convention as the maze

      float maxSpeed = 1.0f + (millis() - start) / 90000.0f;            // a little faster as you go
      bool offRoad = fabsf(px) > 1.0f;
      speed += offRoad ? -0.02f : 0.006f;
      speed = constrain(speed, offRoad ? 0.25f : 0.0f, maxSpeed);
      if (millis() < hurtUntil) speed = min(speed, 0.3f);
      px += steer * 0.05f * (0.3f + speed);                              // analog: more tilt = sharper turn
      px -= curve * speed * 0.022f;                                      // curves push you outwards
      px = constrain(px, -2.0f, 2.0f);

      float step = speed * 0.12f;
      dist += step;
      secLeft -= step;
      if (secLeft <= 0) { sec = (sec + 1) % NT; secLeft = track[sec][0]; }
      curve += (track[sec][1] - curve) * 0.02f;                          // ease into bends
      bg += curve * speed * 1.2f;

      // traffic and stars move towards you at the speed difference
      for (auto &o : obj) {
        o.z -= step * (o.kind ? 1.0f : 0.55f);
        if (o.z < Z_NEAR * 1.35f && o.z > Z_NEAR * 1.0f && fabsf(o.x - px) < (o.kind ? 0.35f : 0.42f)) {
          if (o.kind) { bonus += 25; beep(1568, 60); o.z = 0; }
          else if (millis() > hurtUntil) { lives--; hurtUntil = millis() + 1200; speed = 0.15f; beep(110, 300); }
        }
        if (o.z < Z_NEAR * 0.8f) {                                       // passed: respawn far away
          if (!o.kind && o.z > 0.01f) bonus += 5;
          o.z = Z_FAR + (esp_random() % 100) / 25.0f;
          o.x = (float)((int)(esp_random() % 3) - 1) * 0.55f;
          if (!o.kind) o.color = carColors[esp_random() % 6];
        }
      }

      // --- draw: sky, mountains, road rows, objects (far first), player ---
      for (int y = 0; y < HORIZON; y++) canvas.drawFastHLine(0, y, W, canvas.color565(90 + y, 160 + y / 2, 255));
      canvas.fillCircle(190, 28, 14, TFT_YELLOW);
      for (int i = 0; i < 6; i++) {
        int mx = (int)fmodf(i * 70 - bg + 6000, W + 140) - 70;
        int mh = 22 + (i * 37) % 25;
        canvas.fillTriangle(mx - 50, HORIZON, mx, HORIZON - mh, mx + 50, HORIZON, i % 2 ? 0x4A8A : 0x3A6A);
      }
      for (int y = HORIZON; y < H; y++) {
        float p = (y - HORIZON + 1) / (float)(H - HORIZON);
        float c = roadCenter(p, curve, px), hw = roadHalf(p), rw = hw * 0.12f;
        bool stripe = fmodf(Z_NEAR / p * 3.0f + dist * 3.0f, 2.0f) < 1.0f;
        canvas.drawFastHLine(0, y, W, stripe ? 0x2E05 : 0x3666);                         // grass
        canvas.drawFastHLine((int)(c - hw - rw), y, (int)(rw), stripe ? TFT_RED : TFT_WHITE);  // kerbs
        canvas.drawFastHLine((int)(c + hw), y, (int)(rw) + 1, stripe ? TFT_RED : TFT_WHITE);
        canvas.drawFastHLine((int)(c - hw), y, (int)(2 * hw), stripe ? 0x6B4D : 0x738E);   // tarmac
        if (stripe) canvas.drawFastHLine((int)(c - hw * 0.02f), y, max(1, (int)(hw * 0.04f)), TFT_WHITE);
      }
      int order[5] = {0, 1, 2, 3, 4};
      std::sort(order, order + 5, [&](int a, int b) { return obj[a].z > obj[b].z; });
      for (int k : order) {
        auto &o = obj[k];
        if (o.z < Z_NEAR * 0.8f || o.z > Z_FAR + 4) continue;
        float p = Z_NEAR / o.z;
        if (p > 1.1f) continue;
        int y = HORIZON + (int)(p * (H - HORIZON));
        int x = (int)(roadCenter(min(p, 1.0f), curve, px) + o.x * roadHalf(p));
        if (o.kind) drawStar(x, y - (int)(14 * p), max(2, (int)(14 * p)), TFT_GOLD);
        else drawCar(x, y, p, o.color, 0);
      }
      bool blink = millis() < hurtUntil && (millis() / 100) % 2;
      int shake = offRoad ? (int)(esp_random() % 3) - 1 : 0;
      if (!blink) drawCar(W / 2, H - 6 + shake, 1.15f, TFT_RED, steer);

      int score = (int)(dist * 2) + bonus;
      canvas.setFont(&fonts::FreeSansBold9pt7b);
      canvas.setTextDatum(top_left);
      canvas.setTextColor(TFT_WHITE);
      canvas.drawString(String(score), 6, 4);
      for (int i = 0; i < lives; i++) canvas.fillCircle(W - 12 - i * 16, 12, 5, TFT_RED);
      canvas.fillRect(6, 26, 50, 5, 0x4208);                                   // speedometer bar
      canvas.fillRect(6, 26, (int)(50 * min(speed / 1.6f, 1.0f)), 5, offRoad ? TFT_ORANGE : TFT_GREEN);
      canvas.pushSprite(0, 0);
      delay(10);
      if (lives == 0) {
        bool record = score > best;
        if (record) { best = score; prefs.putInt("race_best", best); }
        canvas.fillScreen(TFT_BLACK);
        canvas.setTextDatum(middle_center);
        canvas.setFont(&fonts::FreeSansBold18pt7b);
        canvas.setTextColor(record ? TFT_GOLD : TFT_WHITE);
        canvas.drawString(record ? "NEW RECORD!" : "Game over", W / 2, H / 2 - 40);
        canvas.setFont(&fonts::FreeSansBold12pt7b);
        canvas.setTextColor(TFT_WHITE);
        canvas.drawString(String("Score: ") + score, W / 2, H / 2 + 5);
        canvas.setFont(&fonts::FreeSans9pt7b);
        canvas.drawString(String("Best: ") + best, W / 2, H / 2 + 35);
        canvas.drawString("OK: again   hold < + >: menu", W / 2, H - 20);
        canvas.pushSprite(0, 0);
        if (record) { const float n[] = {784, 988, 1175, 1568}; for (float f : n) { beep(f, 110); delay(130); } }
        else { beep(392, 150); delay(170); beep(262, 300); }
      }
    }
    waitRelease();
    while (true) {
      M5.update();
      if (holdBack()) { waitRelease(); prefs.end(); return; }
      if (BtnOk.wasReleased()) break;
      delay(10);
    }
  }
}

// ---------- Sky Flyer (github.com/gatoravi/sky-flyer, in lib/sky-flyer as a git submodule) ----------
// New York and San Francisco Bay Area maps, map picker, speed/altitude dials, mini-map, engine sound.
static void runPlane() {
  static const SkyHost host = {&canvas, &BtnOk, &BtnPrev, &BtnNext, holdBack, waitRelease, beep, readAccel, "kidgames"};
  skyFlyerRun(host);
}

// ---------- Echo (voice changer) ----------
// Mic and speaker share the ES8311 codec, so only one can be running at a time.
static const uint32_t REC_RATE = 16000, REC_SECS = 3, REC_LEN = REC_RATE * REC_SECS;
// Each voice = playback speed (changes pitch and tempo together) + an effect run on the recording.
enum Fx { FX_NONE, FX_REVERSE, FX_GIANT };
struct Voice { const char *name; float speed; Fx fx; uint16_t color; };
// Kept to the cleanest-sounding voices: plain speed changes, reverse, and a slow voice with echo.
static const Voice voices[] = {
  {"Normal", 1.0f, FX_NONE, TFT_DARKGREEN},
  {"Chipmunk", 1.6f, FX_NONE, TFT_MAGENTA},
  {"Monster", 0.65f, FX_NONE, TFT_MAROON},
  {"Giant", 0.55f, FX_GIANT, 0x8200},
  {"Backwards", 1.0f, FX_REVERSE, TFT_NAVY},
};
static const int NVOICES = sizeof voices / sizeof voices[0];
static const size_t FX_CAP = REC_LEN * 2;  // room for echo tails

static const float FS = (float)REC_RATE;
static size_t fxEcho(float *f, size_t n, float ms, float fb, int repeats) {  // feedback delay, grows the buffer
  size_t d = (size_t)(ms * FS / 1000), len = min<size_t>(FX_CAP, n + d * repeats);
  for (size_t i = n; i < len; i++) f[i] = 0;
  for (size_t i = d; i < len; i++) f[i] += f[i - d] * fb;
  return len;
}

// Runs the voice's effect on the recording; returns the output length (echo tails make it longer).
static size_t applyFx(const int16_t *rec, size_t n, float *f, int16_t *out, int fx) {  // int, not Fx: Arduino puts auto-prototypes above the enum
  for (size_t i = 0; i < n; i++) f[i] = rec[i];
  size_t len = n;
  switch ((Fx)fx) {
    case FX_NONE: break;
    case FX_REVERSE: for (size_t i = 0; i < n / 2; i++) std::swap(f[i], f[n - 1 - i]); break;
    case FX_GIANT: len = fxEcho(f, n, 110, 0.35f, 4); break;
  }
  // Gentle normalise: ~60% full scale, at most 3x. (90%/8x boosted hiss and clipped the little speaker.)
  float peak = 1;
  for (size_t i = 0; i < len; i++) peak = max(peak, fabsf(f[i]));
  float g = min(3.0f, 20000.0f / peak);
  for (size_t i = 0; i < len; i++) out[i] = (int16_t)constrain(f[i] * g, -32767.0f, 32767.0f);
  return len;
}

// Live voice meter (Echo and Parrot): segments go green -> yellow -> red on a log (dB) scale, so quiet
// talking still moves it. thr > 0 draws a white tick: how loud you have to be for Parrot to start listening.
static float micLevel(float rms) { return constrain((20 * log10f(max(rms, 1.0f)) - 30) / 48, 0.0f, 1.0f); }  // ~30..78 dB
static void drawVoiceMeter(int x, int y, int w, int h, float rms, float thr) {
  const int n = max(8, w / 10), gap = 2, sw = max(1, (w - gap * (n - 1)) / n);
  int lit = (int)(micLevel(rms) * n + 0.5f);
  for (int i = 0; i < n; i++) {
    uint32_t c = i >= lit ? 0x3A3A3A : i < n * 0.6f ? 0x7ED957 : i < n * 0.85f ? 0xFFD23F : 0xFF5A5A;
    canvas.fillRect(x + i * (sw + gap), y, sw, h, c);
  }
  if (thr > 0) {
    int tx = x + (int)(micLevel(thr) * (n * (sw + gap) - gap));
    canvas.fillRect(tx - 1, y - 3, 3, h + 6, TFT_WHITE);
  }
}

static void echoScreen(int v, const char *msg, float level = -1, float rms = -1) {
  canvas.fillScreen(voices[v].color);
  canvas.setTextColor(TFT_WHITE);
  canvas.setTextDatum(top_center);
  canvas.setFont(&fonts::FreeSansBold18pt7b);
  if (canvas.textWidth(voices[v].name) > W - 16) canvas.setFont(&fonts::FreeSansBold12pt7b);
  if (canvas.textWidth(voices[v].name) > W - 16) canvas.setFont(&fonts::FreeSansBold9pt7b);
  canvas.drawString(voices[v].name, W / 2, 30);
  canvas.setFont(&fonts::FreeSans9pt7b);
  canvas.drawString(String("< voice ") + (v + 1) + " of " + NVOICES + " >", W / 2, 72);
  canvas.setTextDatum(middle_center);
  canvas.setFont(&fonts::FreeSansBold12pt7b);
  canvas.drawString(msg, W / 2, 140);
  if (level >= 0) {  // recording progress bar
    canvas.drawRoundRect(20, 170, W - 40, 22, 8, TFT_WHITE);
    canvas.fillRoundRect(22, 172, (int)((W - 44) * level), 18, 6, TFT_RED);
  }
  if (rms >= 0) drawVoiceMeter(20, 202, W - 40, 12, rms, 0);  // how loud the mic hears you
  canvas.setFont(&fonts::Font0);
  canvas.setTextDatum(bottom_center);
  canvas.drawString("OK: record   hold < + >: exit", W / 2, H - 4);
  canvas.pushSprite(0, 0);
}

// Run once on each new recording: 80 Hz high-pass (removes rumble / DC offset) and a soft noise gate
// that fades the mic hiss between words. Gate threshold is relative to the loudest part of the take.
static void cleanRecording(int16_t *x, size_t n) {
  float lp = 0, peak = 1;
  const float a = 1.0f - expf(-2.0f * PI * 80 / FS);
  for (size_t i = 0; i < n; i++) { lp += a * (x[i] - lp); float v = x[i] - lp; x[i] = (int16_t)v; peak = max(peak, fabsf(v)); }
  float env = 0, gain = 0, thr = peak * 0.06f;
  for (size_t i = 0; i < n; i++) {
    float v = fabsf((float)x[i]);
    env += (v > env ? 0.05f : 0.0015f) * (v - env);       // fast attack, slow release
    float target = env > thr ? 1.0f : (env > thr * 0.5f ? (env - thr * 0.5f) / (thr * 0.5f) : 0.0f);
    gain += (target > gain ? 0.01f : 0.0008f) * (target - gain);  // smooth so it doesn't click
    x[i] = (int16_t)(x[i] * (0.08f + 0.92f * gain));      // never fully silent: keeps it natural
  }
}

// Non-blocking: renders the voice and starts it, then returns so the buttons keep working.
// playRaw plays straight from `out` (no copy), so always stop() before rendering into it again.
static void playVoice(const int16_t *rec, int16_t *out, float *work, size_t n, int v) {
  M5.Speaker.stop();
  size_t len = applyFx(rec, n, work, out, voices[v].fx);
  // Speed changes pitch and tempo together.
  M5.Speaker.playRaw(out, len, (uint32_t)(REC_RATE * voices[v].speed), false, 1, 0, true);
}
static void runEcho() {
  int16_t *rec = (int16_t *)ps_malloc(REC_LEN * sizeof(int16_t));
  int16_t *tmp = (int16_t *)ps_malloc(FX_CAP * sizeof(int16_t));
  float *work = (float *)ps_malloc(FX_CAP * sizeof(float));  // ~380 KB, PSRAM has 8 MB
  if (!rec || !tmp || !work) { free(rec); free(tmp); free(work); return; }
  size_t recorded = 0;
  int v = 1;
  echoScreen(v, "Press OK & talk!");
  waitRelease();
  bool wasPlaying = false;
  while (true) {
    M5.update();
    if (holdBack()) break;
    bool playing = M5.Speaker.isPlaying();
    if (wasPlaying && !playing) echoScreen(v, "< > try other voices");
    wasPlaying = playing;
    if (BtnPrev.wasClicked() || BtnNext.wasClicked()) {  // works mid-playback: cuts to the next voice
      v = (v + (BtnNext.wasClicked() ? 1 : NVOICES - 1)) % NVOICES;
      if (recorded) { M5.Speaker.stop(); echoScreen(v, "Playing..."); playVoice(rec, tmp, work, recorded, v); }
      else echoScreen(v, "Press OK & talk!");
    }
    if (BtnOk.wasClicked()) {
      M5.Speaker.stop();
      beep(880, 80); delay(150);
      while (M5.Speaker.isPlaying()) delay(5);
      M5.Speaker.end();
      M5.Mic.begin();
      const size_t CHUNK = 800;  // 50 ms per chunk, so the bar moves smoothly
      float meter = 0;
      for (recorded = 0; recorded < REC_LEN; recorded += CHUNK) {
        if (recorded) {                                   // loudness of the chunk just recorded
          const int16_t *c = rec + recorded - CHUNK;
          int32_t mean = 0; for (size_t i = 0; i < CHUNK; i++) mean += c[i];
          mean /= (int32_t)CHUNK;
          float acc = 0; for (size_t i = 0; i < CHUNK; i++) { float d = c[i] - mean; acc += d * d; }
          meter = max(sqrtf(acc / CHUNK), meter * 0.7f);
        }
        echoScreen(v, "Listening...", (float)recorded / REC_LEN, meter);
        M5.Mic.record(rec + recorded, CHUNK, REC_RATE);
        while (M5.Mic.isRecording()) delay(1);
      }
      recorded = REC_LEN;
      M5.Mic.end();
      cleanRecording(rec, recorded);
      M5.Speaker.begin();
      echoScreen(v, "Playing...");
      playVoice(rec, tmp, work, recorded, v);
    }
    delay(10);
  }
  M5.Speaker.stop();
  M5.Mic.end();
  M5.Speaker.begin();
  free(rec); free(tmp); free(work);
  waitRelease();
}

// ---------- TV Remote (learns codes from any IR remote, replays them) ----------
// IR LED on G48, XL-IRM0038D receiver on G47 (active low, so the RMT input is inverted), both powered
// through M5IOE1 GPIO2 (pins from the factory UserDemo, main/hal/hal_ir.cpp). Codes are stored raw
// (alternating mark/space microseconds), so any TV protocol works. OK = Power, ◀ = Vol -, ▶ = Vol +.
static rmt_channel_handle_t irTx = nullptr, irRx = nullptr;
static rmt_encoder_handle_t irEnc = nullptr;
static rmt_symbol_word_t irRxBuf[128];
static volatile size_t irRxCount = 0;
static volatile bool irRxDone = false;
static const int IR_MAX_PULSES = 240;
static const char *const IR_KEYS[3] = {"ir_pwr", "ir_vdn", "ir_vup"};
static const char *const IR_NAMES[3] = {"Power", "Volume -", "Volume +"};

static bool irRxCallback(rmt_channel_handle_t, const rmt_rx_done_event_data_t *e, void *) {
  irRxCount = e->num_symbols; irRxDone = true; return false;
}

static bool irBegin() {
  irPower(true);
  if (!irTx) {
    rmt_tx_channel_config_t c = {};
    c.gpio_num = GPIO_NUM_48; c.clk_src = RMT_CLK_SRC_DEFAULT; c.resolution_hz = 1000000;
    c.mem_block_symbols = 64; c.trans_queue_depth = 2;
    if (rmt_new_tx_channel(&c, &irTx) != ESP_OK) { irTx = nullptr; return false; }
    rmt_carrier_config_t cc = {}; cc.frequency_hz = 38000; cc.duty_cycle = 0.33f;
    rmt_apply_carrier(irTx, &cc);
    rmt_copy_encoder_config_t ec = {};
    rmt_new_copy_encoder(&ec, &irEnc);
    rmt_enable(irTx);
  }
  if (!irRx) {
    rmt_rx_channel_config_t c = {};
    c.gpio_num = GPIO_NUM_47; c.clk_src = RMT_CLK_SRC_DEFAULT; c.resolution_hz = 1000000;
    c.mem_block_symbols = 64; c.flags.invert_in = true;
    if (rmt_new_rx_channel(&c, &irRx) != ESP_OK) { irRx = nullptr; return false; }
    rmt_rx_event_callbacks_t cb = {}; cb.on_recv_done = irRxCallback;
    rmt_rx_register_event_callbacks(irRx, &cb, nullptr);
    rmt_enable(irRx);
  }
  return true;
}
static void irEnd() {
  if (irRx) { rmt_disable(irRx); rmt_del_channel(irRx); irRx = nullptr; }
  if (irTx) { rmt_disable(irTx); rmt_del_channel(irTx); irTx = nullptr; }
  if (irEnc) { rmt_del_encoder(irEnc); irEnc = nullptr; }
  irPower(false);
}

// Waits up to timeoutMs for one remote press; fills pulses (mark first). Returns the count, 0 on failure.
static int irLearn(uint16_t *pulses, uint32_t timeoutMs) {
  rmt_receive_config_t rc = {}; rc.signal_range_min_ns = 1250; rc.signal_range_max_ns = 12000000;
  uint32_t t0 = millis();
  while (millis() - t0 < timeoutMs) {
    irRxDone = false;
    if (rmt_receive(irRx, irRxBuf, sizeof irRxBuf, &rc) != ESP_OK) return 0;
    while (!irRxDone && millis() - t0 < timeoutMs) {
      M5.update();
      if (comboHeld()) { rmt_disable(irRx); rmt_enable(irRx); return 0; }
      delay(5);
    }
    if (!irRxDone) { rmt_disable(irRx); rmt_enable(irRx); return 0; }
    int n = 0;
    for (size_t i = 0; i < irRxCount && n < IR_MAX_PULSES; i++) {
      const rmt_symbol_word_t &s = irRxBuf[i];
      uint16_t d[2] = {(uint16_t)s.duration0, (uint16_t)s.duration1};
      bool lv[2] = {s.level0 != 0, s.level1 != 0};
      for (int h = 0; h < 2 && n < IR_MAX_PULSES; h++) {
        if (!d[h]) continue;
        bool mark = (n % 2) == 0;                 // even index = mark (carrier on)
        if (n == 0 && !lv[h]) continue;           // skip a leading space
        if (lv[h] == mark) pulses[n++] = d[h];
        else if (n) pulses[n - 1] += d[h];        // same level twice: merge
      }
    }
    if (n % 2 == 0 && n) n--;                     // end on a mark
    if (n >= 7) return n;                         // real remotes send dozens; ignore glitches
  }
  return 0;
}

static bool irSend(const uint16_t *pulses, int n) {
  if (!irTx || n < 1) return false;
  rmt_symbol_word_t syms[IR_MAX_PULSES / 2 + 1];
  int k = 0;
  for (int i = 0; i < n; i += 2) {
    syms[k].level0 = 1; syms[k].duration0 = pulses[i];
    syms[k].level1 = 0; syms[k].duration1 = (i + 1 < n) ? pulses[i + 1] : 1000;
    k++;
  }
  rmt_transmit_config_t tc = {}; tc.loop_count = 0;
  if (rmt_transmit(irTx, irEnc, syms, k * sizeof(rmt_symbol_word_t), &tc) != ESP_OK) return false;
  return rmt_tx_wait_all_done(irTx, 300) == ESP_OK;
}

static void drawTvRemote(const bool *learned, const char *msg, uint16_t msgColor) {
  canvas.fillScreen((uint32_t)0x1B1F3B);
  canvas.setTextDatum(top_center);
  canvas.setFont(&fonts::FreeSansBold12pt7b);
  canvas.setTextColor(TFT_WHITE);
  canvas.drawString("TV Remote", W / 2, 8);
  const char *btn[3] = {"OK", "<", ">"};
  for (int i = 0; i < 3; i++) {
    int y = 44 + i * 44;
    canvas.fillSmoothRoundRect(14, y, W - 28, 38, 10, learned[i] ? (uint32_t)0x2E7D32 : (uint32_t)0x4A4F6A);
    canvas.setTextDatum(middle_left);
    canvas.setFont(&fonts::FreeSansBold12pt7b);
    canvas.drawString(btn[i], 26, y + 19);
    canvas.drawString(IR_NAMES[i], 72, y + 19);
    canvas.setTextDatum(middle_right);
    canvas.setFont(&fonts::FreeSans9pt7b);
    canvas.drawString(learned[i] ? "ready" : "not set", W - 24, y + 19);
  }
  canvas.setTextDatum(middle_center);
  canvas.setFont(&fonts::FreeSans9pt7b);
  canvas.setTextColor(msgColor);
  canvas.drawString(msg, W / 2, 190);
  canvas.setTextColor(TFT_WHITE);
  canvas.setFont(&fonts::Font0);
  canvas.setTextDatum(bottom_center);
  canvas.drawString("press: send   hold 2s: learn   hold < + >: exit", W / 2, H - 4);
  canvas.pushSprite(0, 0);
}

static void runTvRemote() {
  Preferences prefs;
  prefs.begin("kidgames");
  static uint16_t codes[3][IR_MAX_PULSES];
  int lens[3]; bool learned[3];
  for (int i = 0; i < 3; i++) {
    lens[i] = prefs.getBytes(IR_KEYS[i], codes[i], sizeof codes[i]) / 2;
    learned[i] = lens[i] > 0;
  }
  waitRelease();
  bool ok = irBegin();
  drawTvRemote(learned, ok ? (learned[0] ? "Point me at the TV" : "Hold OK 2 s to teach Power") : "IR not available", TFT_WHITE);
  bool longDone[3] = {false, false, false};
  while (true) {
    M5.update();
    if (holdBack()) break;
    m5::Button_Class *b[3] = {&BtnOk, &BtnPrev, &BtnNext};
    for (int i = 0; i < 3 && ok; i++) {
      bool others = b[(i + 1) % 3]->isPressed() || b[(i + 2) % 3]->isPressed();
      if (b[i]->pressedFor(2000) && !others && !longDone[i]) {      // learn
        longDone[i] = true;
        beep(880, 60);
        drawTvRemote(learned, (String("Point remote at me, press ") + IR_NAMES[i]).c_str(), TFT_YELLOW);
        waitRelease();
        int n = irLearn(codes[i], 10000);
        if (n) {
          lens[i] = n; learned[i] = true;
          prefs.putBytes(IR_KEYS[i], codes[i], n * 2);
          beep(1319, 60); delay(40); beep(1760, 90);
          drawTvRemote(learned, (String("Learned ") + IR_NAMES[i] + "!").c_str(), TFT_GREEN);
        } else {
          beep(220, 200);
          drawTvRemote(learned, "Didn't catch it - try again", TFT_ORANGE);
        }
      }
      if (b[i]->wasReleased()) {
        if (longDone[i]) { longDone[i] = false; continue; }
        if (others) continue;                                       // part of the exit combo
        if (!learned[i]) { drawTvRemote(learned, (String("Hold 2 s to teach ") + IR_NAMES[i]).c_str(), TFT_ORANGE); continue; }
        bool sent = irSend(codes[i], lens[i]);
        beep(sent ? 1046 : 220, 50);
        drawTvRemote(learned, sent ? (String("Sent ") + IR_NAMES[i]).c_str() : "Send failed", sent ? TFT_GREEN : TFT_ORANGE);
      }
    }
    delay(10);
  }
  irEnd();
  prefs.end();
  waitRelease();
}

// ---------- Parrot (talk to it; it answers with a random phrase in a random language) ----------
// Hands-free: an energy VAD waits for you to talk and stop, then a random language (French, Japanese, Italian,
// Hindi, Chinese, Spanish, Russian, English) and phrase is spoken. The screen shows the language, its flag, the phrase in its own script,
// a pronunciation guide and the English meaning. Clips and text cards come from build/phrases.bin
// (tools/phrases/make_phrases.py), flashed into the ffat partition by ./build.sh data.
// Buttons: OK = new phrase, hold OK = choose a language (or Random), < = say it again, > = slowly, hold < + > = exit.
struct __attribute__((packed)) PrtEntry {
  uint8_t lang, nNormal; uint16_t rate;                  // rate: v2 sample rate (v1: 0 = 16 kHz)
  uint16_t natW, natH; uint32_t natOff;
  uint16_t enW, enH; uint32_t enOff;
  uint32_t clipOff[3], clipN[3], codec;                  // v3: 2 bits per clip (0 ADPCM, 1 mu-law, 2 AAC); v2: 1 bit (mu-law)
};
static_assert(sizeof(PrtEntry) == 48, "PrtEntry must match make_phrases.py");
static const int PRT_NLANG = 8;                          // must match DEVICE_LANGS in make_phrases.py
static const char *const PRT_LANG[PRT_NLANG] = {"French", "Japanese", "Italian", "Hindi", "Chinese", "Spanish", "Russian",
                                                "English"};
static const uint32_t PRT_BG[PRT_NLANG] = {0x0B2A66, 0x3A3A44, 0x005A2E, 0x8A4A00, 0x8A0E0E, 0x9A1B12, 0x1C3A78, 0x3B2F6B};
static const uint8_t PRT_VOLUME = 204;                   // Parrot plays at 80% (other games use 70)
static const uint32_t PRT_GUESS_BG = 0x3C1E5A;

static const int16_t ADPCM_STEP[89] = {7, 8, 9, 10, 11, 12, 13, 14, 16, 17, 19, 21, 23, 25, 28, 31, 34, 37, 41, 45, 50,
  55, 60, 66, 73, 80, 88, 97, 107, 118, 130, 143, 157, 173, 190, 209, 230, 253, 279, 307, 337, 371, 408, 449, 494,
  544, 598, 658, 724, 796, 876, 963, 1060, 1166, 1282, 1411, 1552, 1707, 1878, 2066, 2272, 2499, 2749, 3024, 3327,
  3660, 4026, 4428, 4871, 5358, 5894, 6484, 7132, 7845, 8630, 9493, 10442, 11487, 12635, 13899, 15289, 16818,
  18500, 20350, 22385, 24623, 27086, 29794, 32767};
static const int8_t ADPCM_IDX[8] = {-1, -1, -1, -1, 2, 4, 6, 8};

static void adpcmDecode(const uint8_t *src, int16_t *dst, uint32_t n) {
  int pred = (int16_t)(src[0] | (src[1] << 8)), idx = src[2];
  const uint8_t *p = src + 4;
  for (uint32_t i = 0; i < n; i++) {
    uint8_t code = (i & 1) ? (p[i >> 1] >> 4) : (p[i >> 1] & 15);
    int step = ADPCM_STEP[idx], delta = step >> 3;
    if (code & 4) delta += step;
    if (code & 2) delta += step >> 1;
    if (code & 1) delta += step >> 2;
    pred += (code & 8) ? -delta : delta;
    pred = constrain(pred, -32768, 32767);
    idx = constrain(idx + ADPCM_IDX[code & 7], 0, 88);
    dst[i] = (int16_t)pred;
  }
}

static int16_t ulawToLinear(uint8_t u) {                // G.711 mu-law, same as Python's audioop
  u = ~u;
  int t = ((u & 0x0F) << 3) + 0x84;
  t <<= (u & 0x70) >> 4;
  return (u & 0x80) ? (0x84 - t) : (t - 0x84);
}

static uint16_t blend565(uint32_t bg, uint32_t fg, int a) {  // a = 0..15
  int r = (((bg >> 16) & 255) * (15 - a) + ((fg >> 16) & 255) * a) / 15;
  int g = (((bg >> 8) & 255) * (15 - a) + ((fg >> 8) & 255) * a) / 15;
  int b = ((bg & 255) * (15 - a) + (fg & 255) * a) / 15;
  return canvas.color565(r, g, b);
}

// 4-bit coverage card -> canvas, white text over bg, top-centred at y0
static void drawCard(const uint8_t *px, int w, int h, int y0, uint32_t bg) {
  uint16_t pal[16];
  for (int a = 0; a < 16; a++) pal[a] = blend565(bg, 0xFFFFFF, a);
  int x0 = (W - w) / 2, stride = (w + 1) / 2;
  for (int y = 0; y < h && y0 + y < H; y++)
    for (int x = 0; x < w; x++) {
      uint8_t v = px[y * stride + (x >> 1)];
      int a = (x & 1) ? (v & 15) : (v >> 4);
      if (a) canvas.drawPixel(x0 + x, y0 + y, pal[a]);
    }
}

static void drawFlag(int lang, int x, int y) {
  const int w = 44, h = 28;
  switch (lang) {
    case 0: canvas.fillRect(x, y, w / 3, h, (uint32_t)0x0055A4); canvas.fillRect(x + w / 3, y, w / 3, h, TFT_WHITE);
            canvas.fillRect(x + 2 * w / 3, y, w - 2 * w / 3, h, (uint32_t)0xEF4135); break;
    case 1: canvas.fillRect(x, y, w, h, TFT_WHITE); canvas.fillSmoothCircle(x + w / 2, y + h / 2, 8, (uint32_t)0xBC002D); break;
    case 2: canvas.fillRect(x, y, w / 3, h, (uint32_t)0x009246); canvas.fillRect(x + w / 3, y, w / 3, h, TFT_WHITE);
            canvas.fillRect(x + 2 * w / 3, y, w - 2 * w / 3, h, (uint32_t)0xCE2B37); break;
    case 3: canvas.fillRect(x, y, w, h / 3, (uint32_t)0xFF9933); canvas.fillRect(x, y + h / 3, w, h / 3, TFT_WHITE);
            canvas.fillRect(x, y + 2 * h / 3, w, h - 2 * h / 3, (uint32_t)0x138808);
            canvas.drawCircle(x + w / 2, y + h / 2, 4, (uint32_t)0x000080); break;
    case 4: canvas.fillRect(x, y, w, h, (uint32_t)0xDE2910);
            drawStar(x + 10, y + 10, 6, canvas.color565(255, 222, 0));
            for (int i = 0; i < 4; i++) drawStar(x + 20 + (i & 1) * 3, y + 3 + i * 5, 2, canvas.color565(255, 222, 0));
            break;
    case 5: canvas.fillRect(x, y, w, h, (uint32_t)0xAA151B);                         // Spain: red, yellow, red
            canvas.fillRect(x, y + h / 4, w, h / 2, (uint32_t)0xF1BF00); break;
    case 6: canvas.fillRect(x, y, w, h / 3, TFT_WHITE);                              // Russia: white, blue, red
            canvas.fillRect(x, y + h / 3, w, h / 3, (uint32_t)0x0039A6);
            canvas.fillRect(x, y + 2 * h / 3, w, h - 2 * h / 3, (uint32_t)0xD52B1E); break;
    default:                                                                          // USA: stripes + blue canton
      for (int i = 0; i < 7; i++) canvas.fillRect(x, y + i * h / 7, w, (i + 1) * h / 7 - i * h / 7, i % 2 ? TFT_WHITE : (uint32_t)0xB22234);
      canvas.fillRect(x, y, w * 2 / 5, h * 4 / 7, (uint32_t)0x3C3B6E);
      for (int r = 0; r < 3; r++) for (int c = 0; c < 4; c++) canvas.drawPixel(x + 2 + c * 4, y + 2 + r * 5, TFT_WHITE);
  }
  canvas.drawRect(x - 1, y - 1, w + 2, h + 2, (uint32_t)0x202020);
}

static void drawParrot(int cx, int cy, int r, bool beakOpen, uint32_t bg) {
  canvas.fillSmoothCircle(cx, cy, r, (uint32_t)0x2EB82E);                            // head
  canvas.fillSmoothCircle(cx - r / 3, cy + r / 3, r / 2, (uint32_t)0x7ED957);         // cheek
  canvas.fillSmoothCircle(cx + r / 6, cy - r / 4, r / 4, TFT_WHITE);                  // eye
  canvas.fillSmoothCircle(cx + r / 6 + r / 14, cy - r / 4, r / 9, TFT_BLACK);
  int bx = cx + r - r / 6, by = cy;                                                   // beak
  canvas.fillTriangle(bx - r / 5, by - r / 4, bx + r / 2, by, bx - r / 5, by + r / 10, (uint32_t)0xFF9F1C);
  int open = beakOpen ? r / 5 : 0;
  canvas.fillTriangle(bx - r / 5, by + r / 10 + open, bx + r / 3, by + r / 8 + open, bx - r / 5, by + r / 3 + open, (uint32_t)0xE07A00);
  (void)bg;
}

static void runParrot() {
  Preferences prefs;
  prefs.begin("kidgames");
  waitRelease();

  const esp_partition_t *part = esp_partition_find_first(ESP_PARTITION_TYPE_DATA, ESP_PARTITION_SUBTYPE_DATA_FAT, "ffat");
  uint8_t hdr[16] = {0};
  uint16_t count = 0, version = 0;
  if (part && esp_partition_read(part, 0, hdr, 16) == ESP_OK && !memcmp(hdr, "PRT1", 4)) {
    version = hdr[4] | (hdr[5] << 8);
    count = hdr[6] | (hdr[7] << 8);
  }
  PrtEntry *idx = count ? (PrtEntry *)ps_malloc(count * sizeof(PrtEntry)) : nullptr;
  if (idx && esp_partition_read(part, 16, idx, count * sizeof(PrtEntry)) != ESP_OK) count = 0;
  const uint32_t MAXN = 22050 * 12;                                                   // 12 s clips at most
  int16_t *pcm = (int16_t *)ps_malloc(MAXN * 2);
  uint8_t *raw = (uint8_t *)ps_malloc(MAXN + 8);                                      // mu-law: 1 byte/sample
  uint8_t *natPx = (uint8_t *)ps_malloc(232 * 260 / 2), *enPx = (uint8_t *)ps_malloc(232 * 120 / 2);
  if (!count || !pcm || !raw || !natPx || !enPx) {
    canvas.fillScreen(TFT_BLACK);
    canvas.setTextDatum(middle_center); canvas.setFont(&fonts::FreeSansBold9pt7b); canvas.setTextColor(TFT_WHITE);
    canvas.drawString("No phrase data yet", W / 2, H / 2 - 12);
    canvas.setFont(&fonts::Font0); canvas.drawString("Run ./build.sh data on the Mac", W / 2, H / 2 + 14);
    canvas.pushSprite(0, 0);
    while (!holdBack()) { M5.update(); delay(20); }
    free(idx); free(pcm); free(raw); free(natPx); free(enPx); prefs.end(); waitRelease(); return;
  }
  std::vector<uint16_t> byLang[PRT_NLANG];
  for (uint16_t i = 0; i < count; i++) if (idx[i].lang < PRT_NLANG) byLang[idx[i].lang].push_back(i);

  int cur = -1, lastClip = 0;
  int langChoice = prefs.getInt("parrot_lang", -1);  // -1 = random, else 0..PRT_NLANG-1
  if (langChoice >= PRT_NLANG) langChoice = -1;
  float lastSpeed = 1.0f;
  bool revealed = false;
  const char *voiceTag = "";
  uint32_t toastUntil = 0;
  const char *toast = "";

  float meterRms = 0, meterThr = 0;                   // live voice meter (peak hold, falls back slowly)
  auto drawScreen = [&](int mode, float level) {      // mode 0 = waiting, 1 = listening, 2 = thinking, 3 = card
    if (mode < 3 || cur < 0) {
      canvas.fillScreen((uint32_t)0x10243A);
      drawParrot(W / 2 - 10, 100, 52, mode == 1 && ((millis() / 120) % 2), 0x10243A);
      canvas.setTextDatum(middle_center); canvas.setFont(&fonts::FreeSansBold12pt7b); canvas.setTextColor(TFT_WHITE);
      const char *msg = mode == 1 ? "Listening..." : mode == 2 ? "Hmm..." : "Say something!";
      canvas.drawString(msg, W / 2, 182);
      if (mode == 0) {
        canvas.setFont(&fonts::Font0); canvas.setTextColor(TFT_LIGHTGREY);
        canvas.drawString(langChoice < 0 ? "Random language  (hold OK to choose)" : PRT_LANG[langChoice], W / 2, 226);
      }
      if (mode <= 1) drawVoiceMeter(40, 200, W - 80, 10, meterRms, meterThr);
      if (mode == 2) for (int i = 0; i < 3; i++)
        canvas.fillSmoothCircle(W / 2 - 16 + i * 16, 205, ((millis() / 150) % 3 == (uint32_t)i) ? 5 : 3, TFT_WHITE);
    } else {
      const PrtEntry &e = idx[cur];
      const bool hide = false;  // guess mode removed: always show the language
      uint32_t bg = hide ? PRT_GUESS_BG : PRT_BG[e.lang];
      canvas.fillScreen(bg);
      canvas.setTextDatum(middle_left); canvas.setFont(&fonts::FreeSansBold12pt7b); canvas.setTextColor(TFT_WHITE);
      if (hide) {
        canvas.fillSmoothCircle(28, 20, 15, TFT_WHITE);
        canvas.setTextDatum(middle_center); canvas.setTextColor((uint32_t)PRT_GUESS_BG); canvas.drawString("?", 28, 21);
        canvas.setTextDatum(middle_left); canvas.setTextColor(TFT_WHITE); canvas.drawString("Which language?", 52, 20);
        drawCard(enPx, e.enW, e.enH, 100 - e.enH / 2, bg);
      } else {
        drawFlag(e.lang, 8, 6);
        canvas.drawString(PRT_LANG[e.lang], 62, 20);
        int y = 42;
        drawCard(natPx, e.natW, e.natH, y, bg);
        y += e.natH + 8;
        if (e.enH > 1) {                                  // English entries have no separate translation
          canvas.drawFastHLine(30, y - 4, W - 60, blend565(bg, 0xFFFFFF, 6));
          drawCard(enPx, e.enW, e.enH, y, bg);
        }
      }
      canvas.setFont(&fonts::Font0); canvas.setTextDatum(bottom_center); canvas.setTextColor(blend565(bg, 0xFFFFFF, 11));
      canvas.drawString("< again   > slow   OK new one", W / 2, H - 12);
      drawVoiceMeter(W - 66, 16, 58, 7, meterRms, meterThr);
      canvas.drawString(*voiceTag ? voiceTag : (langChoice < 0 ? "hold OK: choose language" : "hold OK: change language"), W / 2, H - 2);
    }
    if (millis() < toastUntil) {
      canvas.fillRoundRect(30, 100, W - 60, 36, 10, TFT_WHITE);
      canvas.setTextDatum(middle_center); canvas.setFont(&fonts::FreeSansBold9pt7b); canvas.setTextColor(TFT_BLACK);
      canvas.drawString(toast, W / 2, 118);
    }
    canvas.pushSprite(0, 0);
  };

  // v3 cards are zlib-compressed (u32 length, then the stream); unpack with the ROM inflate into px
  auto readCard = [&](uint32_t off, uint8_t *px, uint32_t size, uint32_t cap) {
    if (size > cap) size = cap;
    if (version < 3) { esp_partition_read(part, off, px, size); return; }
    uint32_t len = 0;
    esp_partition_read(part, off, &len, 4);
    if (len > MAXN) { memset(px, 0, size); return; }
    esp_partition_read(part, off + 4, raw, len);         // raw (the clip buffer) is free while cards load
    tinfl_decompressor *d = (tinfl_decompressor *)malloc(sizeof(tinfl_decompressor));
    if (!d) { memset(px, 0, size); return; }
    tinfl_init(d);
    size_t inSz = len, outSz = size;
    tinfl_status st = tinfl_decompress(d, raw, &inSz, px, px, &outSz,
                                       TINFL_FLAG_PARSE_ZLIB_HEADER | TINFL_FLAG_USING_NON_WRAPPING_OUTPUT_BUF);
    if (st != TINFL_STATUS_DONE) memset(px, 0, size);
    free(d);
  };
  auto loadCards = [&](int i) {
    const PrtEntry &e = idx[i];
    readCard(e.natOff, natPx, ((e.natW + 1) / 2) * e.natH, 232 * 260 / 2);
    readCard(e.enOff, enPx, ((e.enW + 1) / 2) * e.enH, 232 * 120 / 2);
  };

  // play clip c (0/1 normal voice, 2 slow) of the current phrase at a playback-speed factor
  auto play = [&](int c, float speed) {
    const PrtEntry &e = idx[cur];
    uint32_t n = min(e.clipN[c], MAXN);
    if (!n) return;
    uint32_t rate = e.rate ? e.rate : 16000;
    int codec = version >= 3 ? (e.codec >> (2 * c)) & 3 : ((e.codec >> c) & 1);
    if (codec == 2) {                                   // AAC: u32 length, then ADTS frames
      uint32_t len = 0;
      esp_partition_read(part, e.clipOff[c], &len, 4);
      len = min<uint32_t>(len, MAXN);
      esp_partition_read(part, e.clipOff[c] + 4, raw, len);
      n = 0;
      HAACDecoder dec = AACInitDecoder();
      static short frame[AAC_MAX_NSAMPS * AAC_MAX_NCHANS * 2];   // *2: room for SBR
      unsigned char *in = raw;
      int left = (int)len;
      while (dec && left > 0 && n < MAXN) {
        int sync = AACFindSyncWord(in, left);
        if (sync < 0) break;
        in += sync; left -= sync;
        if (AACDecode(dec, &in, &left, frame) != 0) break;
        AACFrameInfo fi; AACGetLastFrameInfo(dec, &fi);
        uint32_t k = min<uint32_t>(fi.outputSamps / max(1, fi.nChans), MAXN - n);
        for (uint32_t i = 0; i < k; i++) pcm[n + i] = frame[i * max(1, fi.nChans)];
        n += k;
      }
      if (dec) AACFreeDecoder(dec);
      if (!n) return;
    } else if (codec == 1) {                            // mu-law
      esp_partition_read(part, e.clipOff[c], raw, n);
      for (uint32_t i = 0; i < n; i++) pcm[i] = ulawToLinear(raw[i]);
    } else {                                            // IMA ADPCM
      esp_partition_read(part, e.clipOff[c], raw, 4 + (n + 1) / 2);
      adpcmDecode(raw, pcm, n);
    }
    M5.Mic.end();
    M5.Speaker.begin();
    M5.Speaker.setVolume(PRT_VOLUME);
    M5.Speaker.playRaw(pcm, n, (uint32_t)(rate * speed), false, 1, 0, true);
    while (M5.Speaker.isPlaying()) {
      M5.update(); lastActivity = millis();
      if (comboHeld()) { M5.Speaker.stop(); break; }
      delay(10);
    }
    M5.Speaker.end();
    delay(250);                                     // let the room go quiet before listening again
    M5.Mic.begin();
  };

  auto newPhrase = [&]() {
    int lang = (langChoice >= 0 && langChoice < PRT_NLANG) ? langChoice : (int)(esp_random() % PRT_NLANG);
    if (byLang[lang].empty()) return;
    int pick;
    do { pick = byLang[lang][esp_random() % byLang[lang].size()]; } while (pick == cur && byLang[lang].size() > 1);
    cur = pick; revealed = false;
    loadCards(cur);
    lastClip = (idx[cur].nNormal > 1 && (esp_random() & 1)) ? 1 : 0;
    lastSpeed = 1.0f;
    voiceTag = "";
    drawScreen(3, 0);
    play(lastClip, lastSpeed);
  };

  // Hold OK: choose a language (Random or one of the eight), as a 3 x 3 grid; saved in NVS.
  auto pickLanguage = [&]() {
    const int N = PRT_NLANG + 1;                      // 0 = Random
    int sel = langChoice + 1;
    beep(880, 40);
    waitRelease();
    while (true) {
      M5.update();
      if (holdBack()) { waitRelease(); return; }
      if (BtnPrev.wasClicked()) { sel = (sel + N - 1) % N; beep(660, 20); }
      if (BtnNext.wasClicked()) { sel = (sel + 1) % N; beep(660, 20); }
      if (BtnOk.wasClicked()) { langChoice = sel - 1; prefs.putInt("parrot_lang", langChoice); beep(1047, 60); waitRelease(); return; }
      canvas.fillScreen((uint32_t)0x10243A);
      canvas.setTextDatum(top_center); canvas.setFont(&fonts::FreeSansBold9pt7b); canvas.setTextColor(TFT_WHITE);
      canvas.drawString("Choose a language", W / 2, 4);
      for (int i = 0; i < N; i++) {
        int col = i % 3, row = i / 3, x = 4 + col * 78, y = 26 + row * 71;
        bool on = i == sel;
        canvas.fillSmoothRoundRect(x, y, 76, 67, 8, on ? (uint32_t)0x7ED957 : (uint32_t)0x22384F);
        if (i == 0) {
          canvas.fillSmoothCircle(x + 38, y + 20, 13, TFT_WHITE);
          canvas.setTextDatum(middle_center); canvas.setFont(&fonts::FreeSansBold12pt7b); canvas.setTextColor((uint32_t)0x10243A);
          canvas.drawString("?", x + 38, y + 21);
        } else {
          canvas.setClipRect(x + 16, y + 7, 44, 28); drawFlag(i - 1, x + 16, y + 7); canvas.clearClipRect();
        }
        canvas.setTextDatum(bottom_center); canvas.setFont(&fonts::FreeSans9pt7b);
        canvas.setTextColor(on ? (uint32_t)0x10243A : TFT_WHITE);
        canvas.drawString(i == 0 ? "Random" : PRT_LANG[i - 1], x + 38, y + 63);
      }
      canvas.pushSprite(0, 0);
      delay(15);
    }
  };

  // --- listening loop ---
  static int16_t vbuf[320];                           // 20 ms at 16 kHz
  auto chunkRms = [&]() {
    M5.Mic.record(vbuf, 320, 16000);
    while (M5.Mic.isRecording()) delay(1);
    int32_t mean = 0;
    for (int i = 0; i < 320; i++) mean += vbuf[i];
    mean /= 320;
    float acc = 0;
    for (int i = 0; i < 320; i++) { float d = vbuf[i] - mean; acc += d * d; }
    return sqrtf(acc / 320);
  };

  M5.Speaker.end();
  M5.Mic.begin();
  drawScreen(0, 0);
  float floorRms = 0;
  for (int i = 0; i < 25; i++) floorRms += chunkRms() / 25;     // 0.5 s of room noise
  int above = 0, quiet = 0, speechChunks = 0;
  bool inSpeech = false, okLongDone = false;
  uint32_t lastDraw = 0;
  while (true) {
    M5.update();
    if (holdBack()) break;
    float rms = chunkRms();
    float thr = max(floorRms * 3.0f, 350.0f);
    meterRms = max(rms, meterRms * 0.8f); meterThr = thr;
    if (!inSpeech) {
      above = rms > thr ? above + 1 : 0;
      if (rms < thr) floorRms = floorRms * 0.98f + rms * 0.02f;
      if (above >= 3) { inSpeech = true; speechChunks = above; quiet = 0; lastActivity = millis(); }
    } else {
      speechChunks++; lastActivity = millis();
      quiet = rms < thr * 0.6f ? quiet + 1 : 0;
      if (quiet >= 35 || speechChunks > 400) {          // 0.7 s of quiet (or 8 s of talking)
        inSpeech = false; above = 0;
        if (speechChunks - quiet >= 12) {               // at least ~0.25 s of actual talking
          for (int i = 0; i < 12; i++) { drawScreen(2, 0); delay(40); }
          newPhrase();
        }
        drawScreen(cur < 0 ? 0 : 3, 0);
        continue;
      }
    }
    // buttons
    if (BtnOk.pressedFor(800) && !BtnPrev.isPressed() && !BtnNext.isPressed()) {
      pickLanguage();
      M5.update();
      toast = langChoice < 0 ? "Random languages" : PRT_LANG[langChoice]; toastUntil = millis() + 1200;
    } else if (BtnOk.wasClicked()) newPhrase();
    if (cur >= 0 && BtnPrev.wasClicked() && !BtnNext.isPressed()) { voiceTag = ""; drawScreen(3, 0); play(lastClip, lastSpeed); }
    if (cur >= 0 && BtnNext.wasClicked() && !BtnPrev.isPressed()) { voiceTag = "slowly..."; drawScreen(3, 0); play(2, 1.0f); }
    if (millis() - lastDraw > 70) {
      lastDraw = millis();
      if (inSpeech) drawScreen(1, rms / (thr * 4));
      else drawScreen(cur < 0 ? 0 : 3, 0);
    }
  }
  M5.Mic.end();
  M5.Speaker.begin();
  M5.Speaker.setVolume(70);                           // back to the other games' level
  free(idx); free(pcm); free(raw); free(natPx); free(enPx);
  prefs.end();
  waitRelease();
}

// ---------- Speaker (Wi-Fi speaker: plays sound sent from a Mac or Linux box) ----------
// Receives RTP L16 audio (16-bit big-endian PCM, 48 kHz, mono) on UDP port 46000 and answers as
// captain.local, the stream ~/chain-captain/chain-captain-mac and "Chain Captain.app" send from the Mac (and
// PipeWire's RTP sink from azure3). Wi-Fi joins the network saved in NVS (WiFi.begin() with no arguments),
// so no password is in this file. Wi-Fi power saving is off while the tile is open: with it on, the radio
// naps between beacons and packets arrive up to ~200 ms late, which made the sound choppy. A ~300 ms
// jitter buffer covers the rest; after an underrun it refills before playing again. With two senders it
// stays on the one that is playing until that one has been quiet for 1 s.
// Buttons: < > = volume (saved), hold < + > = back.
static const int SPK_RATE = 48000, SPK_PORT = 46000;
static const uint32_t SPK_RING = SPK_RATE * 2;           // 2 s ring buffer (PSRAM)
static const uint32_t SPK_START = SPK_RATE * 300 / 1000;  // start / restart playing at 300 ms buffered
static const uint32_t SPK_MAX = SPK_RATE * 700 / 1000;    // above 700 ms (clock drift), skip back to 300 ms
static const int SPK_CHUNK = 2400;                        // 50 ms per speaker buffer, 2 queued = 100 ms cushion
                                                          // (a screen redraw takes ~40 ms, longer than 2 x 20 ms)
static int16_t *spkRing = nullptr;
static volatile uint32_t spkW = 0, spkR = 0;              // free-running sample counters (written by one side each)
static volatile bool spkRun = false;
static volatile uint32_t spkPackets = 0, spkLost = 0, spkLastAudio = 0, spkSender = 0;
static TaskHandle_t spkTask = nullptr;

static void speakerRx(void *) {
  int sock = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
  sockaddr_in addr = {};
  addr.sin_family = AF_INET; addr.sin_port = htons(SPK_PORT); addr.sin_addr.s_addr = htonl(INADDR_ANY);
  bind(sock, (sockaddr *)&addr, sizeof addr);
  timeval tv = {0, 100000};
  setsockopt(sock, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof tv);
  int rcvbuf = 32768; setsockopt(sock, SOL_SOCKET, SO_RCVBUF, &rcvbuf, sizeof rcvbuf);
  static uint8_t pkt[1500];
  uint16_t lastSeq = 0; bool haveSeq = false;
  static int16_t lastPkt[750];                           // previous packet, for loss concealment
  int lastN = 0;
  uint32_t lastLoud = 0;                                 // when the current sender last sent non-silence
  while (spkRun) {
    sockaddr_in from; socklen_t fl = sizeof from;
    int n = recvfrom(sock, pkt, sizeof pkt, 0, (sockaddr *)&from, &fl);
    if (n < 12 || (pkt[0] >> 6) != 2) continue;          // RTP version 2
    int hdr = 12 + 4 * (pkt[0] & 0x0F);
    if ((pkt[0] & 0x10) && n >= hdr + 4) hdr += 4 + 4 * ((pkt[hdr + 2] << 8) | pkt[hdr + 3]);
    if (pkt[0] & 0x20) n -= pkt[n - 1];                  // padding
    int samples = (n - hdr) / 2;
    if (samples <= 0) continue;
    const uint8_t *pl = pkt + hdr;
    int peak = 0;
    for (int i = 0; i < samples; i++) { int v = (int16_t)((pl[2 * i] << 8) | pl[2 * i + 1]); peak = max(peak, abs(v)); }
    uint32_t ip = from.sin_addr.s_addr, now = millis();
    if (ip != spkSender) {                               // another sender: take over only if the current one is quiet
      if (spkSender && now - lastLoud < 1000) continue;
      spkSender = ip; haveSeq = false; lastN = 0;
    }
    if (peak > 64) { lastLoud = now; spkLastAudio = now; }
    uint16_t seq = (pkt[2] << 8) | pkt[3];
    uint16_t step = haveSeq ? (uint16_t)(seq - lastSeq) : 1;
    if (haveSeq && (step == 0 || step > 0x8000)) continue;   // duplicate or late (already concealed): drop
    uint32_t w = spkW;
    // Lost packets: fill their time with the previous packet's audio, fading out, so the buffer doesn't
    // drain (a lost packet becomes a short soft patch instead of a rebuffering pause).
    if (haveSeq && step > 1 && step < 50 && lastN > 0) {
      int lost = step - 1;
      spkLost += lost;
      for (int k = 0; k < lost; k++)
        for (int i = 0; i < lastN; i++) {
          if (w - spkR + 1 >= SPK_RING) break;
          int fade = lastN * (k + 1);                    // 1st copy fades from full, later copies quieter
          int32_t v = (int32_t)lastPkt[i] * (lastN * (k + 1) - i) / (fade * (k + 1));
          spkRing[w % SPK_RING] = (int16_t)v; w++;
        }
    }
    lastSeq = seq; haveSeq = true;
    spkPackets++;
    if (w - spkR + samples >= SPK_RING) { spkW = w; continue; }   // full (shouldn't happen): drop
    lastN = min(samples, (int)(sizeof lastPkt / 2));
    for (int i = 0; i < samples; i++) {
      int16_t v = (int16_t)((pl[2 * i] << 8) | pl[2 * i + 1]);
      spkRing[(w + i) % SPK_RING] = v;
      if (i < lastN) lastPkt[i] = v;
    }
    spkW = w + samples;
  }
  close(sock);
  spkTask = nullptr;
  vTaskDelete(nullptr);
}

// Wi-Fi setup over USB (speaker/set_wifi.py): a line "WIFI <ssid>\t<password>" joins that network and saves it
// in NVS (WiFi.persistent), so later WiFi.begin() calls find it. Replies WIFI-OK <ip> or WIFI-FAIL.
static void speakerSerialWifi() {
  static String line;
  while (Serial.available()) {
    char c = Serial.read();
    if (c == '\r') continue;
    if (c != '\n') { if (line.length() < 200) line += c; continue; }
    if (line.startsWith("WIFI ")) {
      int tab = line.indexOf('\t');
      String ssid = line.substring(5, tab > 0 ? tab : line.length()), pass = tab > 0 ? line.substring(tab + 1) : "";
      WiFi.persistent(true);
      WiFi.disconnect();
      WiFi.begin(ssid.c_str(), pass.c_str());
      uint32_t t = millis();
      while (WiFi.status() != WL_CONNECTED && millis() - t < 20000) delay(100);
      if (WiFi.status() == WL_CONNECTED) Serial.printf("WIFI-OK %s\n", WiFi.localIP().toString().c_str());
      else Serial.print("WIFI-FAIL\n");
    }
    line = "";
  }
}

static void runSpeaker() {
  Serial.begin(115200);
  Preferences prefs;
  prefs.begin("kidgames");
  int vol = prefs.getInt("spk_vol", 160);
  waitRelease();
  auto screen = [&](const char *title, const String &line1, const String &line2, uint32_t col) {
    canvas.fillScreen((uint32_t)0x101820);
    canvas.setTextDatum(top_center); canvas.setFont(&fonts::FreeSansBold12pt7b); canvas.setTextColor(TFT_WHITE);
    canvas.drawString("Speaker", W / 2, 6);
    canvas.setFont(&fonts::FreeSansBold9pt7b); canvas.setTextColor(col);
    canvas.drawString(title, W / 2, 48);
    canvas.setFont(&fonts::FreeSans9pt7b); canvas.setTextColor((uint32_t)0xB8C4D6);
    canvas.drawString(line1, W / 2, 78);
    canvas.drawString(line2, W / 2, 100);
  };
  screen("Joining Wi-Fi...", "", "", TFT_YELLOW);
  canvas.pushSprite(0, 0);
  WiFi.mode(WIFI_STA);
  WiFi.setHostname("captain");
  WiFi.begin();                                          // the network saved in NVS
  uint32_t t0 = millis();
  while (WiFi.status() != WL_CONNECTED && millis() - t0 < 20000) {
    M5.update();
    if (holdBack()) break;
    speakerSerialWifi();
    delay(100);
  }
  if (WiFi.status() != WL_CONNECTED) {
    screen("No Wi-Fi", "Plug into a computer and run", "speaker/set_wifi.py", TFT_RED);
    canvas.setFont(&fonts::Font0); canvas.setTextDatum(bottom_center); canvas.setTextColor((uint32_t)0xB8C4D6);
    canvas.drawString("hold < + > to go back", W / 2, H - 4);
    canvas.pushSprite(0, 0);
    bool back = false;
    while (WiFi.status() != WL_CONNECTED) {               // wait for set_wifi.py (or give up)
      M5.update();
      if (holdBack()) { back = true; break; }
      speakerSerialWifi();
      delay(30);
    }
    if (back) { WiFi.disconnect(true); WiFi.mode(WIFI_OFF); prefs.end(); waitRelease(); return; }
  }
  WiFi.setSleep(false);                                  // no modem sleep: steady packet timing
  esp_wifi_set_ps(WIFI_PS_NONE);
  MDNS.begin("captain");
  MDNS.addService("rtp", "udp", SPK_PORT);
  if (!spkRing) spkRing = (int16_t *)ps_malloc(SPK_RING * 2);
  spkW = spkR = 0; spkPackets = spkLost = 0; spkSender = 0; spkLastAudio = 0;
  spkRun = true;
  xTaskCreatePinnedToCore(speakerRx, "spk_rx", 4096, nullptr, 5, &spkTask, 0);
  // M5Unified runs the Captain's speaker at 44.1 kHz and resamples anything else; run it at the stream's
  // 48 kHz instead so the audio reaches the codec untouched (put back on exit for the other apps).
  M5.Speaker.end();
  auto spkCfg = M5.Speaker.config();
  const uint32_t normalRate = spkCfg.sample_rate;
  spkCfg.sample_rate = SPK_RATE;
  M5.Speaker.config(spkCfg);
  M5.Speaker.begin();
  M5.Speaker.setVolume(vol);
  static int16_t out[3][SPK_CHUNK];                      // 3 x 4.8 KB, internal RAM (I2S DMA reads it)
  int outNext = 0;
  bool playing = false;
  uint32_t lastDraw = 0, underruns = 0;
  while (true) {
    M5.update();
    if (millis() - spkLastAudio < 5000) lastActivity = millis();   // music playing: don't auto-sleep
    speakerSerialWifi();
    if (holdBack()) break;
    if (BtnPrev.wasClicked() && !BtnNext.isPressed()) { vol = max(0, vol - 16); M5.Speaker.setVolume(vol); prefs.putInt("spk_vol", vol); }
    if (BtnNext.wasClicked() && !BtnPrev.isPressed()) { vol = min(255, vol + 16); M5.Speaker.setVolume(vol); prefs.putInt("spk_vol", vol); }
    auto feed = [&]() {                                  // keep two 50 ms buffers queued at the speaker
      uint32_t buffered = spkW - spkR;
      if (!playing && buffered >= SPK_START) playing = true;
      if (buffered > SPK_MAX) spkR = spkW - SPK_START;   // sender's clock runs a little fast: catch up
      while (playing && M5.Speaker.isPlaying(0) < 2) {
        if (spkW - spkR < (uint32_t)SPK_CHUNK) { playing = false; underruns++; break; }   // ran dry: refill first
        int16_t *b = out[outNext]; outNext = (outNext + 1) % 3;
        uint32_t r = spkR;
        for (int i = 0; i < SPK_CHUNK; i++) b[i] = spkRing[(r + i) % SPK_RING];
        spkR = r + SPK_CHUNK;
        M5.Speaker.playRaw(b, SPK_CHUNK, SPK_RATE, false, 1, 0, false);
      }
    };
    feed();
    if (millis() - lastDraw > 1000) {
      lastDraw = millis();
      bool hearing = millis() - spkLastAudio < 1500;
      IPAddress from(spkSender);
      screen(hearing ? "Playing" : "Waiting for sound",
             hearing ? String("from ") + from.toString() : String("captain.local  ") + WiFi.localIP().toString(),
             String("buf ") + ((spkW - spkR) * 1000 / SPK_RATE) + "ms  lost " + spkLost + "  gaps " + underruns,
             hearing ? (uint32_t)0x7ED957 : (uint32_t)0xFFD23F);
      int bw = W - 60;                                   // volume bar
      canvas.drawRoundRect(30, 140, bw, 16, 6, TFT_WHITE);
      canvas.fillRoundRect(32, 142, (bw - 4) * vol / 255, 12, 4, (uint32_t)0x5BB4F0);
      canvas.setFont(&fonts::Font0); canvas.setTextDatum(top_center); canvas.setTextColor((uint32_t)0xB8C4D6);
      canvas.drawString(String("volume ") + (vol * 100 / 255) + "%", W / 2, 162);
      canvas.drawString(String("Wi-Fi ") + WiFi.RSSI() + " dBm", W / 2, 178);
      canvas.setTextDatum(bottom_center);
      canvas.drawString("< > volume    hold < + > back", W / 2, H - 4);
      feed();                                            // top up right before the slow part
      canvas.pushSprite(0, 0);
      feed();
    }
    delay(2);
  }
  spkRun = false;
  while (spkTask) delay(10);
  M5.Speaker.stop();
  M5.Speaker.end();
  spkCfg.sample_rate = normalRate;
  M5.Speaker.config(spkCfg);
  M5.Speaker.begin();
  M5.Speaker.setVolume(70);
  MDNS.end();
  WiFi.disconnect(true);                                 // true = also stop the radio; the saved network stays in NVS
  WiFi.mode(WIFI_OFF);
  prefs.end();
  waitRelease();
}

// ---------- Sleep (power off now) ----------
static void runSleep() {
  waitRelease();
  bool onUsb = M5.Power.getVBUSVoltage() > 4000;
  canvas.fillScreen((uint32_t)0x0B1030);
  for (int i = 0; i < 40; i++) canvas.drawPixel(esp_random() % W, esp_random() % 150, TFT_WHITE);  // stars
  canvas.fillSmoothCircle(W / 2, 78, 36, (uint32_t)0xF6E7A1);                                      // moon
  canvas.fillSmoothCircle(W / 2 + 16, 66, 32, (uint32_t)0x0B1030);
  canvas.setTextDatum(middle_center); canvas.setTextColor(TFT_WHITE);
  canvas.setFont(&fonts::FreeSansBold12pt7b); canvas.drawString("Good night!", W / 2, 150);
  canvas.setFont(&fonts::FreeSans9pt7b);
  canvas.drawString("Press any front button to wake", W / 2, 185);
  (void)onUsb;
  canvas.pushSprite(0, 0);
  const float n[] = {784, 659, 523, 392};
  for (float f : n) { beep(f, 140); delay(170); }
  delay(900);
  waitRelease();
  powerDownNow();
}

// ---------- Menu (styled after the factory launcher: carousel of big tiles) ----------
// Layout and colours copied from M5Chain-Captain-UserDemo main/apps/app_launcher/view/view.cpp
static const uint32_t BG_COLOR = 0xCBDEEE, PANEL_COLOR = 0x6C7FA2, TILE_COLOR = 0xF4F4F5;
static const uint32_t DOT_ON = 0x7C8FAE, DOT_OFF = 0x9CAFC8;
static const int ICON = 128, ICON_X = 56, ICON_Y = 46, STEP = 160, PANEL_Y = 203;

static void iconMaze(int x, int y) {
  uint32_t c = 0x3E63DD;
  canvas.drawRect(x + 10, y + 10, 80, 80, c); canvas.drawRect(x + 11, y + 11, 78, 78, c);
  const int seg[][4] = {{30, 10, 30, 70}, {50, 30, 50, 90}, {70, 10, 70, 70}, {10, 50, 22, 50}, {50, 30, 62, 30}};
  for (auto &s : seg) { canvas.fillRect(x + s[0] - 2, y + s[1], 5, s[3] - s[1] + 1, c); if (s[1] == s[3]) canvas.fillRect(x + s[0], y + s[1] - 2, s[2] - s[0], 5, c); }
  canvas.fillRect(x + 76, y + 76, 12, 12, (uint32_t)0xFFC53D);
  canvas.fillSmoothCircle(x + 20, y + 20, 7, (uint32_t)0xE5484D);
}
static void iconStars(int x, int y) {
  canvas.fillSmoothRoundRect(x + 6, y + 6, 88, 88, 18, (uint32_t)0x1B1F3B);
  drawStar(x + 50, y + 40, 24, TFT_YELLOW);
  drawStar(x + 24, y + 22, 8, TFT_GOLD);
  canvas.fillSmoothRoundRect(x + 28, y + 74, 44, 12, 5, (uint32_t)0x46A758);
}
static void iconEcho(int x, int y) {
  uint32_t c = 0x8E4EC6;
  canvas.fillSmoothRoundRect(x + 38, y + 14, 24, 44, 12, c);
  canvas.drawArc(x + 50, y + 44, 24, 20, 0, 180, c);
  canvas.fillRect(x + 48, y + 66, 5, 14, c);
  canvas.fillSmoothRoundRect(x + 34, y + 80, 32, 6, 3, c);
  for (int r = 0; r < 2; r++) {  // sound waves
    canvas.drawArc(x + 50, y + 36, 38 + r * 9, 35 + r * 9, 320, 360, (uint32_t)0xD6409F);
    canvas.drawArc(x + 50, y + 36, 38 + r * 9, 35 + r * 9, 0, 40, (uint32_t)0xD6409F);
    canvas.drawArc(x + 50, y + 36, 38 + r * 9, 35 + r * 9, 140, 220, (uint32_t)0xD6409F);
  }
}

static void iconRace(int x, int y) {
  canvas.fillSmoothRoundRect(x + 6, y + 6, 88, 88, 18, (uint32_t)0x5BA8F5);
  canvas.fillRect(x + 6, y + 50, 88, 44, (uint32_t)0x46A758);
  canvas.fillSmoothRoundRect(x + 6, y + 70, 88, 24, 18, (uint32_t)0x46A758);
  canvas.fillTriangle(x + 44, y + 50, x + 56, y + 50, x + 86, y + 94, (uint32_t)0x737373);
  canvas.fillTriangle(x + 44, y + 50, x + 14, y + 94, x + 86, y + 94, (uint32_t)0x737373);
  canvas.fillRect(x + 49, y + 56, 2, 6, TFT_WHITE); canvas.fillRect(x + 49, y + 70, 3, 8, TFT_WHITE);
  canvas.fillSmoothRoundRect(x + 32, y + 72, 36, 12, 4, (uint32_t)0xE5484D);
  canvas.fillSmoothRoundRect(x + 38, y + 64, 24, 10, 4, (uint32_t)0xE5484D);
  canvas.fillRect(x + 30, y + 82, 8, 5, TFT_BLACK); canvas.fillRect(x + 62, y + 82, 8, 5, TFT_BLACK);
}

static void iconPlane(int x, int y) {
  canvas.fillSmoothRoundRect(x + 6, y + 6, 88, 88, 18, (uint32_t)0x5BB4F0);
  canvas.fillRect(x + 6, y + 66, 88, 28, (uint32_t)0x3DA64A);
  canvas.fillSmoothRoundRect(x + 6, y + 60, 88, 34, 18, (uint32_t)0x3DA64A);
  canvas.fillCircle(x + 26, y + 26, 8, TFT_WHITE); canvas.fillCircle(x + 36, y + 24, 10, TFT_WHITE);
  canvas.fillCircle(x + 46, y + 28, 7, TFT_WHITE);
  skyFlyerDrawPlane(canvas, x + 50, y + 64, -0.25f, 0.2f);
}

static void iconTv(int x, int y) {
  canvas.fillSmoothRoundRect(x + 8, y + 16, 84, 56, 8, (uint32_t)0x2B2F45);
  canvas.fillSmoothRoundRect(x + 14, y + 22, 72, 44, 4, (uint32_t)0x5BB4F0);
  canvas.fillRect(x + 44, y + 72, 12, 8, (uint32_t)0x2B2F45);
  canvas.fillRect(x + 32, y + 80, 36, 5, (uint32_t)0x2B2F45);
  canvas.drawArc(x + 50, y + 45, 13, 10, 300, 240, TFT_WHITE);
  canvas.fillRect(x + 48, y + 28, 5, 16, TFT_WHITE);
}

static void iconParrot(int x, int y) {
  drawParrot(x + 42, y + 56, 32, true, 0);
  canvas.fillSmoothRoundRect(x + 52, y + 6, 46, 24, 8, TFT_WHITE);
  canvas.fillTriangle(x + 60, y + 28, x + 70, y + 28, x + 60, y + 36, TFT_WHITE);
  canvas.setFont(&fonts::Font2); canvas.setTextDatum(middle_center); canvas.setTextColor((uint32_t)0x3C1E5A);
  canvas.drawString("Ciao!", x + 75, y + 18);
}

static void iconSpeaker(int x, int y) {
  canvas.fillSmoothRoundRect(x + 6, y + 6, 88, 88, 18, (uint32_t)0x2B2F45);
  canvas.fillRect(x + 26, y + 40, 14, 20, (uint32_t)0xF5C38B);
  canvas.fillTriangle(x + 38, y + 40, x + 56, y + 24, x + 56, y + 76, (uint32_t)0xF5C38B);
  canvas.fillTriangle(x + 38, y + 60, x + 56, y + 76, x + 38, y + 40, (uint32_t)0xF5C38B);
  for (int r = 0; r < 3; r++) canvas.drawArc(x + 56, y + 50, 14 + r * 9, 12 + r * 9, -50, 50, (uint32_t)0x7ED957);
}

static void iconSleep(int x, int y) {
  canvas.fillSmoothRoundRect(x + 6, y + 6, 88, 88, 18, (uint32_t)0x0B1030);
  canvas.fillSmoothCircle(x + 50, y + 50, 26, (uint32_t)0xF6E7A1);
  canvas.fillSmoothCircle(x + 62, y + 40, 24, (uint32_t)0x0B1030);
  for (int i = 0; i < 3; i++) canvas.fillSmoothCircle(x + 20 + i * 9, y + 22 + (i % 2) * 6, 2, TFT_WHITE);
  canvas.setFont(&fonts::Font2); canvas.setTextDatum(middle_center); canvas.setTextColor(TFT_WHITE);
  canvas.drawString("z z", x + 70, y + 78);
}

struct Game { const char *name; uint32_t theme; void (*icon)(int, int); void (*run)(); };
static const Game games[] = {
  {"Tilt Maze", 0x9DB4F0, iconMaze, runMaze},
  {"Star Catcher", 0xA8D5B0, iconStars, runStars},
  {"Road Racer", 0xF5C38B, iconRace, runRace},
  {"Sky Flyer", 0x9ED8F5, iconPlane, runPlane},
  {"Echo", 0xD3B4EC, iconEcho, runEcho},
  {"Parrot", 0xC9F2B5, iconParrot, runParrot},
  {"TV Remote", 0xB8C4D6, iconTv, runTvRemote},
  {"Speaker", 0x8FB8E0, iconSpeaker, runSpeaker},
  {"Sleep", 0x9AA6D6, iconSleep, runSleep},
};
static const int NGAMES = sizeof games / sizeof games[0];

static void drawStatus() {
  canvas.setFont(&fonts::FreeSansBold9pt7b);
  canvas.setTextColor((uint32_t)0x63717D);
  canvas.setTextDatum(middle_left);
  canvas.drawString("KidGames", 12, 18);
  int lvl = M5.Power.getBatteryLevel();
  bool chg = M5.Power.isCharging() == m5::Power_Class::is_charging_t::is_charging;
  int bx = W - 44, by = 11;
  uint32_t c = lvl >= 0 && lvl < 20 ? 0xE5484D : 0x63717D;
  canvas.drawRoundRect(bx, by, 28, 14, 3, c);
  canvas.fillRect(bx + 28, by + 4, 3, 6, c);
  if (lvl >= 0) canvas.fillRect(bx + 2, by + 2, max(1, 24 * lvl / 100), 10, chg ? 0x46A758 : c);
  canvas.setFont(&fonts::Font0);
  canvas.setTextDatum(middle_right);
  canvas.drawString(lvl >= 0 ? String(lvl) + (chg ? "+" : "%") : String("?"), bx - 4, by + 7);
}

static void drawMenu(float cam, int sel, float panelY) {
  canvas.fillScreen((uint32_t)BG_COLOR);
  drawStatus();
  for (int i = 0; i < NGAMES; i++) {  // page dots (revealed while the name bar slides away)
    int dx = W / 2 + i * 16 - (NGAMES - 1) * 8, d = i == sel ? 12 : 8;
    canvas.fillSmoothRoundRect(dx - d / 2, 213 - d / 2, d, d, d / 2, i == sel ? DOT_ON : DOT_OFF);
  }
  // selector: theme-coloured halo behind the chosen tile, it stays centred while tiles slide
  canvas.fillSmoothRoundRect(ICON_X - 12, ICON_Y - 12, ICON + 24, ICON + 24, 42, games[sel].theme);
  for (int i = 0; i < NGAMES; i++) {
    int x = ICON_X + (int)(i * STEP - cam);
    if (x > W || x + ICON < 0) continue;
    canvas.fillSmoothRoundRect(x, ICON_Y, ICON, ICON, 32, (uint32_t)TILE_COLOR);
    games[i].icon(x + 14, ICON_Y + 14);
  }
  canvas.fillSmoothRoundRect(-7, (int)panelY, 254, 45, 23, (uint32_t)PANEL_COLOR);
  canvas.setFont(&fonts::FreeSansBold12pt7b);
  canvas.setTextColor(TFT_WHITE);
  canvas.setTextDatum(top_center);
  canvas.drawString(games[sel].name, W / 2, (int)panelY + 10);
  canvas.pushSprite(0, 0);
}

void setup() {
  // From a red-button power-on, the screen stays dark (green LED solid, chip running, battery draining):
  // the display comes up before its power is ready. A plain chip restart with the power already up
  // always works, so after a power-on, wait a moment and restart once. A restart reports ESP_RST_SW,
  // so this happens only once per power-on.
  if (esp_reset_reason() == ESP_RST_POWERON) {
    delay(300);
    esp_restart();
  }
  auto cfg = M5.config();
  cfg.pmic_button = false;  // red button unused (see top of file)
  M5.begin(cfg);
  M5.Display.setBrightness(160);
  M5.Speaker.setVolume(70);  // 0-255; was 140, too loud
  W = M5.Display.width();
  H = M5.Display.height();
  canvas.setPsram(true);
  canvas.createSprite(W, H);
  waitRelease();  // the button press that woke it from sleep should not also move the menu
  lastActivity = millis();
}

void loop() {
  static int sel = 0;
  static float cam = 0, panelY = H;
  static uint32_t lastDraw = 0;
  M5.update();
  if (holdBack()) goSleep();  // PREV+NEXT on the launcher = sleep now
  if (BtnPrev.wasClicked()) { sel = (sel + NGAMES - 1) % NGAMES; beep(700, 30); }
  if (BtnNext.wasClicked()) { sel = (sel + 1) % NGAMES; beep(700, 30); }
  if (BtnOk.wasClicked()) {
    beep(1000, 60);
    games[sel].run();
    M5.update(); lastActivity = millis();
    panelY = H;  // name bar slides back up, like the factory launcher
  }
  float target = sel * STEP;
  bool moving = fabsf(target - cam) > 0.5f;
  cam += (target - cam) * 0.22f;
  if (!moving) cam = target;
  float panelTarget = moving ? H : PANEL_Y;  // hide the name while sliding
  panelY += (panelTarget - panelY) * (moving ? 0.35f : 0.18f);
  bool animating = moving || fabsf(panelTarget - panelY) > 0.5f;
  if (animating || millis() - lastDraw > 2000) {  // redraw every frame while animating, else refresh battery every 2 s
    drawMenu(cam, sel, panelY);
    lastDraw = millis();
  }
  delay(animating ? 12 : 20);
}
