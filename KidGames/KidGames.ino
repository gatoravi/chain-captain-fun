// KidGames for M5Stack Chain Captain: launcher with Tilt Maze, Star Catcher, Road Racer, Sky Flyer, Echo, Parrot and TV Remote.
// Buttons (as printed on the case): OK (G1) = select, PREV (G4) / NEXT (G5) = choose / option.
// Hold PREV+NEXT together: in a game = back to menu, on the launcher = sleep. 2 min idle on battery = sleep.
// Any front button wakes it. The red button is NOT used by this code: on the Captain, holding it
// makes the M5PM1 enter download mode (black screen, green LED), so kids should never need it.
#include <M5Unified.h>
#include <Preferences.h>
#include "sounds.h"
#include <driver/rmt_tx.h>
#include <driver/rmt_rx.h>
#include <esp_partition.h>
#include <vector>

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

// ---------- Sky Flyer (free flight over a cartoon map of New York) ----------
// Tilt left/right = bank, and the bank turns the plane (the view rolls with it). Tilt forward = nose up
// (climb), forward = nose down (dive). OK held = boost. Take off from the airport in Queens, fly anywhere
// (the map wraps), and land back on the runway: low, slow, lined up and gentle. Anything else crashes.
// Rendering: every ground pixel is un-rolled, projected to a ground distance z, and looked up in a 512x512
// map texture in PSRAM (mode-7 style), written straight into the sprite buffer.
static const float FLY_FAR = 16.0f, CAM_UP = 0.35f, PLANE_Z = 1.1f;
static const float GROUND_H = 0.15f, CEILING = 7.0f, CLOUD_LO = 2.4f, CLOUD_HI = 2.9f;  // cloud deck ~2,400-2,900 ft
static const float PITCH_SIGN = 1.0f;     // +1 = tilt forward to climb (the user's choice); -1 = tilt back to climb
static const float RWY_U = 5.95f, RWY_V0 = 23.5f, RWY_V1 = 32.5f, RWY_HALF = 0.35f;  // the runway
static const float U_SPAN = 32.0f, V_SPAN = 40.0f;  // map covers u -16..16, v 0..40, then repeats
static const int TEX = 512;                          // texture is TEX x TEX
static const float TU = TEX / U_SPAN, TV = TEX / V_SPAN;
struct FlyObj { float u, v, h; uint8_t kind; bool done; };  // kind 0 = ring, 1 = star, 2 = bird, 3 = cloud

enum { M_WATER, M_WAVE, M_BORO, M_STREET, M_BLOCK_A, M_BLOCK_B, M_PARK, M_TREE, M_BRIDGE, M_SHORE,
       M_GRASS, M_RUNWAY, M_LINE, M_LAKE, M_AVENUE, M_STATUE, M_NCOL };
static const uint8_t MAP_RGB[M_NCOL][3] = {
  {40, 90, 170}, {62, 116, 196}, {168, 158, 140}, {92, 92, 98}, {204, 194, 172}, {184, 174, 160},
  {64, 150, 62}, {34, 108, 40}, {170, 64, 44}, {218, 206, 160}, {92, 160, 72}, {70, 70, 76},
  {240, 240, 240}, {54, 124, 196}, {124, 124, 130}, {96, 196, 170}};
static uint16_t mapPal[3][M_NCOL];        // 3 haze levels, byte-swapped for the sprite buffer
static uint8_t *nycMap = nullptr;         // TEX x TEX, in PSRAM

static float lerpTable(const float (*t)[2], int n, float v) {
  if (v <= t[0][0]) return t[0][1];
  for (int i = 1; i < n; i++)
    if (v <= t[i][0]) return t[i - 1][1] + (t[i][1] - t[i - 1][1]) * (v - t[i - 1][0]) / (t[i][0] - t[i - 1][0]);
  return t[n - 1][1];
}
static float mhCenter(float v) { return 0.25f * sinf(v * 0.15f); }  // Manhattan's gentle wiggle
static float mhHalf(float v) {                                       // Manhattan half-width along its length
  static const float t[][2] = {{6, 0}, {7.5f, 0.9f}, {10, 1.5f}, {14, 1.9f}, {30, 2.0f}, {35, 1.3f}, {37.5f, 0.6f}, {38.5f, 0}};
  return lerpTable(t, 8, v);
}

static uint8_t mapCell(float u, float v) {
  auto inCircle = [](float u, float v, float cu, float cv, float r) { return (u - cu) * (u - cu) + (v - cv) * (v - cv) < r * r; };
  uint32_t hsh = (uint32_t)((int)(u * 7.3f + 999) * 73856093) ^ (uint32_t)((int)(v * 9.1f) * 19349663);
  // the airport in Queens
  if (u > 5.0f && u < 6.9f && v > 23.0f && v < 33.0f) {
    float au = fabsf(u - RWY_U);
    if (au < RWY_HALF && v > RWY_V0 && v < RWY_V1)
      return (au > RWY_HALF - 0.04f || (au < 0.03f && fmodf(v, 1.0f) < 0.5f)) ? M_LINE : M_RUNWAY;
    return M_GRASS;
  }
  float cu = mhCenter(v), hw = mhHalf(v);
  bool manhattan = fabsf(u - cu) < hw;
  float njEdge = -4.6f + 0.4f * sinf(v * 0.2f);
  float eastEdge = v < 7 ? 2.6f + 0.2f * sinf(v) : 3.5f + 0.5f * sinf(v * 0.17f + 1);
  if (inCircle(u, v, -2.8f, 1.6f, 0.12f)) return M_STATUE;           // Statue of Liberty
  if (inCircle(u, v, -2.8f, 1.6f, 0.38f) || inCircle(u, v, -3.4f, 2.7f, 0.26f)) return M_SHORE;  // Liberty, Ellis
  if (inCircle(u, v, 1.7f, 3.3f, 0.7f)) return (hsh % 5) ? M_PARK : M_TREE;  // Governors Island
  bool water = !manhattan && u > njEdge && u < eastEdge;
  if (water) {
    const float east[] = {8.6f, 9.6f, 12.2f, 20.0f};                 // Brooklyn, Manhattan, Williamsburg, Queensboro
    for (float bv : east) if (fabsf(v - bv) < 0.07f && u > cu) return M_BRIDGE;
    if (fabsf(v - 34.0f) < 0.08f && u < cu) return M_BRIDGE;         // George Washington
    if (u > 2.45f && u < 2.75f && v > 17 && v < 23) return M_BORO;    // Roosevelt Island
    return (hsh % 23 == 0) ? M_WAVE : M_WATER;
  }
  if (manhattan) {
    float pu = u - cu;
    if (v > 22 && v < 29 && fabsf(pu) < 0.55f) {                      // Central Park and the Reservoir
      float dx = pu / 0.32f, dv = (v - 26.2f) / 0.75f;
      if (dx * dx + dv * dv < 1) return M_LAKE;
      return (hsh % 4) ? M_PARK : M_TREE;
    }
    if (v > 8 && v < 30 && fabsf(pu - (-1.3f + (v - 8) * 0.06f)) < 0.05f) return M_AVENUE;  // Broadway
    if (fmodf(pu + 20.0f, 0.6f) < 0.07f) return M_AVENUE;            // avenues run up the island
    if (fmodf(v, 0.22f) < 0.05f) return M_STREET;                    // cross streets
    return ((int)((pu + 20) / 0.6f) + (int)(v / 0.22f)) % 3 ? M_BLOCK_A : M_BLOCK_B;
  }
  if (fmodf(u + 40.0f, 0.5f) < 0.06f || fmodf(v, 0.5f) < 0.06f) return M_STREET;  // NJ, Brooklyn, Queens
  return M_BORO;
}

static void buildNycMap() {
  if (nycMap) return;
  canvas.fillScreen(TFT_BLACK);
  canvas.setTextDatum(middle_center);
  canvas.setFont(&fonts::FreeSansBold12pt7b);
  canvas.setTextColor(TFT_WHITE);
  canvas.drawString("Loading New York...", W / 2, H / 2);
  canvas.pushSprite(0, 0);
  nycMap = (uint8_t *)ps_malloc(TEX * TEX);
  if (!nycMap) return;
  for (int ty = 0; ty < TEX; ty++)
    for (int tx = 0; tx < TEX; tx++)
      nycMap[ty * TEX + tx] = mapCell(-U_SPAN / 2 + (tx + 0.5f) / TU, (ty + 0.5f) / TV);
  for (int ty = 1; ty < TEX - 1; ty++)                // sandy shoreline: land next to water
    for (int tx = 1; tx < TEX - 1; tx++) {
      uint8_t &c = nycMap[ty * TEX + tx];
      if (c != M_BORO && c != M_BLOCK_A && c != M_BLOCK_B && c != M_STREET) continue;
      for (int d : {-1, 1, -TEX, TEX}) {
        uint8_t n = nycMap[ty * TEX + tx + d];
        if (n == M_WATER || n == M_WAVE) { c = M_SHORE; break; }
      }
    }
  const uint8_t haze[3] = {172, 200, 232};
  for (int lv = 0; lv < 3; lv++)
    for (int i = 0; i < M_NCOL; i++) {
      float f = lv * 0.25f;
      uint8_t r = MAP_RGB[i][0] + (haze[0] - MAP_RGB[i][0]) * f, g = MAP_RGB[i][1] + (haze[1] - MAP_RGB[i][1]) * f,
              b = MAP_RGB[i][2] + (haze[2] - MAP_RGB[i][2]) * f;
      mapPal[lv][i] = __builtin_bswap16(lgfx::color565(r, g, b));
    }
}

// Cloud deck pattern: 64x64 cells of 0.25 units (tiles every 16), soft blobs from smoothed value noise.
static uint8_t cloudTex[64 * 64];
static void buildClouds() {
  static bool done = false;
  if (done) return;
  done = true;
  float g[8][8];
  uint32_t r = 777;
  for (auto &row : g) for (float &c : row) { r = r * 1103515245 + 12345; c = (r >> 16 & 1023) / 1023.0f; }
  for (int y = 0; y < 64; y++)
    for (int x = 0; x < 64; x++) {
      float fx = x / 8.0f, fy = y / 8.0f;
      int i = (int)fx, j = (int)fy;
      float tx = fx - i, ty = fy - j;
      tx = tx * tx * (3 - 2 * tx); ty = ty * ty * (3 - 2 * ty);
      float v = (g[j & 7][i & 7] * (1 - tx) + g[j & 7][(i + 1) & 7] * tx) * (1 - ty) +
                (g[(j + 1) & 7][i & 7] * (1 - tx) + g[(j + 1) & 7][(i + 1) & 7] * tx) * ty;
      r = r * 1103515245 + 12345;
      v += ((r >> 16 & 255) / 255.0f - 0.5f) * 0.12f;   // ragged edges
      cloudTex[y * 64 + x] = v > 0.52f;
    }
}
static inline bool cloudAt(float u, float v) {
  return cloudTex[(((int)(v * 4 + 16384)) & 63) * 64 + (((int)(u * 4 + 16384)) & 63)];
}

static float wrapU(float u) { return u - U_SPAN * floorf((u + U_SPAN / 2) / U_SPAN); }
static float wrapV(float v) { return v - V_SPAN * floorf(v / V_SPAN); }
static float deltaU(float d) { return d - U_SPAN * roundf(d / U_SPAN); }
static float deltaV(float d) { return d - V_SPAN * roundf(d / V_SPAN); }
static uint8_t groundAt(float u, float v) {
  if (!nycMap) return M_BORO;
  int tx = ((int)((u + U_SPAN / 2) * TU + 16384)) & (TEX - 1), ty = ((int)(v * TV + 16384)) & (TEX - 1);
  return nycMap[ty * TEX + tx];
}

// Skyscrapers: square towers (u, v = centre, s = half-width, h = height; 1 unit = 1,000 ft on the altimeter).
struct Bldg { float u, v, s, h; uint16_t c; bool spire; };
static const int NB_MAX = 56;
static Bldg city[NB_MAX];
static int nCity = 0;
static void buildCity() {
  if (nCity) return;
  auto add = [](float u, float v, float s, float h, uint16_t c, bool spire) { if (nCity < NB_MAX) city[nCity++] = {u, v, s, h, c, spire}; };
  add(mhCenter(7.9f) - 0.7f, 7.9f, 0.2f, 3.3f, 0x5D7F, true);    // One World Trade Center, above the clouds
  add(mhCenter(17.6f) + 0.15f, 17.6f, 0.2f, 2.7f, 0xD6B5, true); // Empire State Building
  add(mhCenter(19.4f) + 0.7f, 19.4f, 0.16f, 2.1f, 0xC618, true); // Chrysler Building
  add(mhCenter(21.3f) + 0.35f, 21.3f, 0.1f, 2.9f, 0xEF7D, false); // 432 Park Avenue: slim and white
  uint32_t r = 4242;
  auto rnd = [&](float a, float b) { r = r * 1103515245 + 12345; return a + (b - a) * ((r >> 16) & 1023) / 1023.0f; };
  const uint16_t cols[] = {0x8C71, 0x6B6D, 0xA514, 0x7BEF, 0x94B2, 0x5AEB, 0x9CD3};
  auto cluster = [&](int n, float v0, float v1, float hmin, float hmax, bool manh, float uC, float uW) {
    for (int i = 0; i < n; i++)
      for (int tries = 0; tries < 25; tries++) {
        float v = rnd(v0, v1);
        float u = manh ? mhCenter(v) + rnd(-1, 1) * max(0.1f, mhHalf(v) - 0.35f) : uC + rnd(-uW, uW);
        if (manh && v > 21.6f && v < 29.4f && fabsf(u - mhCenter(v)) < 0.75f) continue;  // keep Central Park open
        bool clash = false;
        for (int j = 0; j < nCity; j++)
          if (fabsf(city[j].u - u) < city[j].s + 0.32f && fabsf(city[j].v - v) < city[j].s + 0.32f) clash = true;
        if (clash) continue;
        add(u, v, rnd(0.1f, 0.18f), rnd(hmin, hmax), cols[(r >> 8) % 7], false);
        break;
      }
  };
  cluster(12, 7.0f, 10.5f, 0.8f, 2.0f, true, 0, 0);       // Financial District
  cluster(16, 15.0f, 22.0f, 0.9f, 2.2f, true, 0, 0);      // Midtown
  cluster(7, 10.5f, 15.0f, 0.5f, 1.1f, true, 0, 0);       // Village and Chelsea, lower
  cluster(5, 29.5f, 36.0f, 0.4f, 0.9f, true, 0, 0);       // uptown, low
  cluster(6, 7.0f, 11.0f, 0.6f, 1.5f, false, -5.7f, 0.6f);  // Jersey City
  cluster(4, 8.0f, 11.0f, 0.5f, 1.2f, false, 4.5f, 0.4f);   // Downtown Brooklyn
}
static uint16_t shade565(uint16_t c, float f) {
  int r = min(31, (int)(((c >> 11) & 31) * f)), g = min(63, (int)(((c >> 5) & 63) * f)), b = min(31, (int)((c & 31) * f));
  return (uint16_t)((r << 11) | (g << 5) | b);
}
static uint16_t mix565(uint16_t a, uint16_t b, float t) {
  int r = ((a >> 11) & 31) * (1 - t) + ((b >> 11) & 31) * t, g = ((a >> 5) & 63) * (1 - t) + ((b >> 5) & 63) * t,
      bl = (a & 31) * (1 - t) + (b & 31) * t;
  return (uint16_t)((r << 11) | (g << 5) | bl);
}

static void fillBar(float cx, float cy, float len, float th, float a, uint16_t c) {  // rotated rectangle
  float ca = cosf(a), sa = sinf(a), ox = -sa * th, oy = ca * th;
  float x1 = cx - ca * len, y1 = cy - sa * len, x2 = cx + ca * len, y2 = cy + sa * len;
  canvas.fillTriangle(x1 + ox, y1 + oy, x2 + ox, y2 + oy, x2 - ox, y2 - oy, c);
  canvas.fillTriangle(x1 + ox, y1 + oy, x2 - ox, y2 - oy, x1 - ox, y1 - oy, c);
}

// The plane from behind. (cx, cy) = tail cone. pitch -1..1: + = nose up (we see the belly and the nose
// end rises), - = nose down (we see the top of the wings and the cockpit, the nose end drops).
static void drawPlane(int cx, int cy, float bank, float pitch, bool gear, bool flame) {
  float ca = cosf(bank), sa = sinf(bank);
  auto X = [&](float dx, float dy) { return (int)(cx + dx * ca - dy * sa); };
  auto Y = [&](float dx, float dy) { return (int)(cy + dx * sa + dy * ca); };
  float L = 11 + pitch * 15;
  float wy = -L * 0.6f - 2;
  bool top = pitch < -0.1f;
  uint16_t body = 0xD000, wing = top ? 0xF9E7 : 0x9000;
  float wth = 2.5f + fabsf(pitch) * 3.5f;
  if (gear) for (int s : {-1, 1}) {
    canvas.drawLine(X(s * 12, wy), Y(s * 12, wy), X(s * 12, wy + 9), Y(s * 12, wy + 9), TFT_BLACK);
    canvas.fillCircle(X(s * 12, wy + 9), Y(s * 12, wy + 9), 3, TFT_BLACK);
  }
  if (!top) canvas.fillCircle(X(0, -L - 6), Y(0, -L - 6), 6, (uint16_t)0x18E3);
  fillBar(X(0, wy), Y(0, wy), 44, wth, bank, wing);
  canvas.fillCircle(X(-44, wy), Y(-44, wy), 3, TFT_RED);
  canvas.fillCircle(X(44, wy), Y(44, wy), 3, TFT_GREEN);
  canvas.fillTriangle(X(-5, 0), Y(-5, 0), X(5, 0), Y(5, 0), X(9, -L), Y(9, -L), body);
  canvas.fillTriangle(X(-5, 0), Y(-5, 0), X(9, -L), Y(9, -L), X(-9, -L), Y(-9, -L), body);
  canvas.fillCircle(X(0, -L), Y(0, -L), 9, TFT_RED);
  if (top) canvas.fillCircle(X(0, -L - 2), Y(0, -L - 2), 6, (uint16_t)0x5D7F);
  fillBar(X(0, -3 + pitch * 2), Y(0, -3 + pitch * 2), 17, 2, bank, (uint16_t)0xB000);
  canvas.fillTriangle(X(-3, -1), Y(-3, -1), X(3, -1), Y(3, -1), X(0, -27), Y(0, -27), body);
  canvas.fillCircle(X(0, 0), Y(0, 0), 5, (uint16_t)0x8000);
  canvas.fillCircle(X(0, 0), Y(0, 0), 2, TFT_BLACK);
  if (flame) {
    int f = 10 + esp_random() % 6;
    canvas.fillTriangle(X(-4, 3), Y(-4, 3), X(4, 3), Y(4, 3), X(0, f), Y(0, f), TFT_ORANGE);
    canvas.fillTriangle(X(-2, 3), Y(-2, 3), X(2, 3), Y(2, 3), X(0, f - 4), Y(0, f - 4), TFT_YELLOW);
  }
}

// --- sound: the propeller loop is fed in short slices so its pitch can follow the speed ---
static const int CH_ENGINE = 7, CH_WIND = 6, CH_FX = 5, ENG_SLICE = 800;
static int16_t windNoise[1600];
static int16_t *crashSnd = nullptr;
static const size_t CRASH_LEN = 14000;
static size_t engPos = 0;

static void initFlySounds() {
  uint32_t r = 12345; float lp = 0;
  for (auto &s : windNoise) { r = r * 1103515245 + 12345; lp += 0.25f * ((int)(r >> 16 & 0x7FFF) - 16384 - lp); s = (int16_t)(lp * 0.9f); }
  if (!crashSnd) crashSnd = (int16_t *)ps_malloc(CRASH_LEN * 2);
  if (crashSnd) {
    float ph = 0; lp = 0;
    for (size_t i = 0; i < CRASH_LEN; i++) {
      float t = i / 16000.0f, env = expf(-t * 3.2f);
      r = r * 1103515245 + 12345; lp += 0.35f * ((int)(r >> 16 & 0x7FFF) - 16384 - lp);
      ph += 2 * PI * (110 - 70 * t) / 16000; crashSnd[i] = (int16_t)constrain((lp * 1.4f + 9000 * sinf(ph)) * env, -32000.0f, 32000.0f);
    }
  }
  M5.Speaker.setChannelVolume(CH_ENGINE, 150);
  M5.Speaker.setChannelVolume(CH_WIND, 0);
  M5.Speaker.setChannelVolume(CH_FX, 220);
}
static void feedEngine(float rate) {
  while (M5.Speaker.isPlaying(CH_ENGINE) < 2) {
    size_t n = min<size_t>(ENG_SLICE, sizeof snd_prop / 2 - engPos);
    M5.Speaker.playRaw(snd_prop + engPos, n, (uint32_t)(16000 * rate), false, 1, CH_ENGINE, false);
    engPos = (engPos + n) % (sizeof snd_prop / 2);
  }
}
static void feedWind(float level) {
  M5.Speaker.setChannelVolume(CH_WIND, (uint8_t)(constrain(level, 0.0f, 1.0f) * 170));
  while (M5.Speaker.isPlaying(CH_WIND) < 2) M5.Speaker.playRaw(windNoise, 1600, 16000, false, 1, CH_WIND, false);
}
static void stopFlySounds() { M5.Speaker.stop(CH_ENGINE); M5.Speaker.stop(CH_WIND); M5.Speaker.stop(CH_FX); }

static void runPlane() {
  Preferences prefs;
  prefs.begin("kidgames");
  int best = prefs.getInt("fly_best", 0);
  buildNycMap();
  buildClouds();
  buildCity();
  initFlySounds();
  waitRelease();
  auto rnd = [](float a, float b) { return a + (b - a) * (esp_random() % 1000) / 1000.0f; };
  auto quit = [&]() { stopFlySounds(); waitRelease(); prefs.end(); };
  static uint16_t skyLut[240 + 160];
  while (true) {
    // camera position (pu, pv), heading th (0 = up the map, +v), altitude ph
    float th = 0, pu = RWY_U, pv = RWY_V0 + 0.6f - PLANE_Z, ph = GROUND_H, climb = 0, bank = 0, speed = 0, dist = 0;
    float ringX = 0, ringH = 1.2f;
    int lives = 3, bonus = 0, rings = 0, landings = 0;
    int phase = 0;                                    // 0 = takeoff roll, 1 = flying, 2 = landed, rolling out
    uint32_t hurtUntil = 0, start = millis(), readySince = 0, lastWarn = 0, stoppedAt = 0, msgUntil = 0, puffUntil = 0;
    const char *msg = nullptr;
    const int NO = 10;
    FlyObj obj[NO];
    auto spawn = [&](FlyObj &o, float z, float x) {
      float fu = sinf(th), fv = cosf(th), ru = cosf(th), rv = -sinf(th);
      o.u = wrapU(pu + fu * z + ru * x); o.v = wrapV(pv + fv * z + rv * x); o.done = false;
    };
    for (int i = 0; i < NO; i++) {
      obj[i].kind = i < 3 ? 0 : i == 3 ? 1 : i < 6 ? 2 : 3;
      if (obj[i].kind == 0) { spawn(obj[i], 14 + i * 4.5f, 0); obj[i].h = 1.2f; }
      else if (obj[i].kind == 1) { spawn(obj[i], 22, rnd(-1, 1)); obj[i].h = rnd(0.6f, 2.5f); }
      else if (obj[i].kind == 2) { spawn(obj[i], rnd(16, 26), rnd(-2, 2)); obj[i].h = rnd(0.5f, 2.4f); }
      else { spawn(obj[i], rnd(-8, 16), rnd(-12, 12)); obj[i].h = rnd(CLOUD_LO, CLOUD_HI); }
    }
    auto doCrash = [&](bool splash) {                // fireball (or splash), lose a life, respawn in the air
      M5.Speaker.stop(CH_ENGINE); M5.Speaker.stop(CH_WIND);
      if (crashSnd) M5.Speaker.playRaw(crashSnd, CRASH_LEN, splash ? 24000 : 16000, false, 1, CH_FX, true);
      int cx = W / 2, cy = H - 50;
      for (int f = 0; f < 28; f++) {
        int r = 6 + f * 3;
        if (splash) {
          canvas.fillCircle(cx, cy, r, f % 2 ? (uint16_t)0xFFFF : (uint16_t)0x9EDF);
          for (int d = 0; d < 6; d++) canvas.fillCircle(cx + (int)(cosf(d + f * 0.1f) * r * 1.2f), cy - (int)(fabsf(sinf(d * 1.7f)) * r * 1.4f), 4, TFT_WHITE);
        } else {
          canvas.fillCircle(cx, cy, r, (uint16_t)0x4208);
          canvas.fillCircle(cx, cy, r * 3 / 4, TFT_RED);
          canvas.fillCircle(cx, cy, r / 2, TFT_ORANGE);
          canvas.fillCircle(cx, cy, r / 4, TFT_YELLOW);
        }
        canvas.pushSprite(0, 0);
        delay(30);
      }
      lives--;
      ph = 2.3f; climb = 0; bank = 0; speed = 1.0f; hurtUntil = millis() + 2000;  // above the ordinary towers
    };
    float nx, ny, nz;
    readAccel(nx, ny, nz);
    while (lives > 0) {
      M5.update();
      if (holdBack()) { quit(); return; }
      if (BtnPrev.wasClicked() || BtnNext.wasClicked()) { readAccel(nx, ny, nz); beep(660, 40); }  // re-level
      bool boost = BtnOk.isPressed() && phase == 1;
      float ax, ay, az;
      readAccel(ax, ay, az);
      float steer = constrain((ax - nx) * -2.2f, -1.0f, 1.0f);              // same sign as Road Racer
      // Forward/back tilt as an angle around the screen's x axis, relative to how it was held at the start
      // (or at the last re-level), so it works the same held flat, upright or anywhere in between.
      float dAng = atan2f(ay, az) - atan2f(ny, nz);
      if (dAng > PI) dAng -= 2 * PI; else if (dAng < -PI) dAng += 2 * PI;
      float pitch = constrain(dAng * 1.8f * PITCH_SIGN, -1.0f, 1.0f);       // + = nose up (tilt forward)
      float fu = sinf(th), fv = cosf(th), ru = cosf(th), rv = -sinf(th);
      float planeU = pu + fu * PLANE_Z, planeV = pv + fv * PLANE_Z;
      uint8_t under = groundAt(planeU, planeV);
      bool overAirport = under == M_RUNWAY || under == M_LINE || under == M_GRASS;

      // --- flight model ---
      const char *hint = nullptr;
      if (phase == 0) {                               // takeoff roll
        speed = min(0.85f, speed + 0.007f);
        climb += (0 - climb) * 0.2f; bank += (0 - bank) * 0.2f;
        th += steer * 0.012f * speed;                 // a little nose-wheel steering
        if (speed >= 0.8f) {
          if (!readySince) readySince = millis();
          hint = "Tilt forward to take off!";
          float want = millis() - readySince > 4000 ? 0.6f : pitch;
          if (want > 0.25f) { phase = 1; climb = want; readySince = 0; beep(523, 60); delay(20); beep(659, 60); delay(20); beep(784, 90); }
        } else hint = landings ? "Here we go again..." : "Engine on...";
      } else if (phase == 1) {
        climb += (pitch - climb) * 0.15f;
        bank += (steer - bank) * 0.12f;
        th += bank * 0.035f * (0.5f + speed * 0.5f);  // banking turns the plane
        float cruise = min(2.0f, 1.0f + (millis() - start) / 90000.0f);
        float target = cruise + (boost ? 0.7f : 0) - climb * 0.35f;
        speed += (target - speed) * 0.03f;
        float strain = (ph > CEILING - 0.6f && climb > 0) ? (CEILING - ph) / 0.6f : 1.0f;  // thin air up high
        ph = min(CEILING, ph + climb * 0.035f * (0.4f + speed * 0.6f) * strain);
        if (ph > CEILING - 0.4f) hint = "Too high!";
        if (ph <= GROUND_H) {                         // touchdown: landing or crash?
          bool aligned = fabsf(sinf(th)) < 0.7f;      // within ~45 degrees of the runway direction
          bool gentle = climb > -0.5f;
          if (overAirport && aligned && gentle) {
            bool onRunway = under != M_GRASS;
            phase = 2; ph = GROUND_H; climb = 0; landings++;
            bonus += onRunway ? 100 : 50; lives = min(3, lives + 1);
            msg = onRunway ? "Perfect landing! +100" : "Bumpy landing! +50"; msgUntil = millis() + 3000;
            const float n[] = {659, 784, 1047, 1319}; for (float f : n) { beep(f, 70); delay(80); }
          } else if (millis() > hurtUntil) {
            doCrash(under <= M_WAVE || under == M_LAKE);
          } else ph = GROUND_H + 0.01f;
        }
      } else {                                        // landed: roll out, then take off again
        speed = max(0.0f, speed - 0.012f);
        bank += (0 - bank) * 0.2f; climb += (0 - climb) * 0.2f;
        th += steer * 0.012f * speed;
        if (speed == 0 && !stoppedAt) stoppedAt = millis();
        if (stoppedAt && millis() - stoppedAt > 1500) { phase = 0; stoppedAt = 0; }
      }
      if (phase == 1) {
        for (int i = 0; i < nCity; i++) {
          const Bldg &bd = city[i];
          if (ph >= bd.h) continue;
          float bu = deltaU(bd.u - planeU), bv = deltaV(bd.v - planeV);
          if (fabsf(bu) < bd.s + 0.06f && fabsf(bv) < bd.s + 0.06f) {
            if (millis() > hurtUntil) { doCrash(false); break; }
          } else if (!hint) {
            float zb = bu * fu + bv * fv, xb = bu * ru + bv * rv;
            if (zb > 0 && zb < 2.5f && fabsf(xb) < bd.s + 0.35f) hint = "Watch out!";
          }
        }
      }
      float step = speed * 0.09f;
      pu = wrapU(pu + fu * step); pv = wrapV(pv + fv * step);
      dist += step;

      // --- sounds ---
      float fog = max(0.0f, 1 - fabsf(ph - (CLOUD_LO + CLOUD_HI) / 2) / ((CLOUD_HI - CLOUD_LO) / 2));
      float engine = phase == 1 ? 0.75f + speed * 0.28f + (boost ? 0.2f : 0) + climb * 0.08f - (ph > CEILING - 0.6f ? 0.12f : 0)
                                : 0.5f + speed * 0.5f;
      feedEngine(engine);
      feedWind(phase == 1 ? (-climb - 0.3f) * speed * 0.8f + (boost ? 0.25f : 0) + ph / CEILING * 0.35f + fog * 0.5f + (millis() < puffUntil ? 0.6f : 0) : 0);
      bool lowWarn = phase == 1 && ph < 0.45f && !overAirport;
      if (lowWarn && millis() - lastWarn > 350) { beep(1200, 50); lastWarn = millis(); }
      if (phase == 1 && overAirport && ph < 0.8f && !hint) hint = "Landing... gently!";

      // --- rings, stars, birds, clouds (positions relative to the camera, in its frame) ---
      float farRing = 0;
      for (auto &o : obj) if (o.kind == 0) {
        float du = deltaU(o.u - pu), dv = deltaV(o.v - pv);
        farRing = max(farRing, du * fu + dv * fv);
      }
      for (auto &o : obj) {
        float du = deltaU(o.u - pu), dv = deltaV(o.v - pv);
        float zf = du * fu + dv * fv, xr = du * ru + dv * rv;
        float dx = fabsf(xr), dh = fabsf(o.h - ph);
        if (phase == 1 && !o.done && zf < PLANE_Z + 0.2f && zf > PLANE_Z - 0.2f) {
          if (o.kind == 0 && dx < 0.34f && dh < 0.34f) {
            o.done = true; rings++; bonus += 10; beep(1319, 50); delay(20); beep(1760, 80);
          } else if (o.kind == 1 && dx < 0.3f && dh < 0.3f) {
            o.done = true; o.h = -10; bonus += 25; beep(1568, 60);
          } else if (o.kind == 2 && dx < 0.25f && dh < 0.25f && millis() > hurtUntil) {
            o.done = true; lives--; hurtUntil = millis() + 1200; beep(110, 300);
          }
        }
        if (o.kind == 3 && phase == 1 && fabsf(zf - PLANE_Z) < 0.5f && dx < 0.8f && dh < 0.35f && millis() > puffUntil + 400)
          puffUntil = millis() + 250;                 // flew through a cloud puff: white flash + whoosh
        bool gone = o.kind == 3 ? (du * du + dv * dv > 20 * 20) : (zf < 0.6f || zf > FLY_FAR + 14 || dx > 14);
        if (gone && phase != 0) {
          if (o.kind == 0) {        // rings follow a gentle path ahead of you
            ringX = constrain(ringX + rnd(-0.7f, 0.7f), -1.2f, 1.2f);
            ringH = constrain(ringH + rnd(-0.6f, 0.6f), 0.5f, 5.0f);
            float z = max(FLY_FAR, farRing + 4.5f); spawn(o, z, ringX); o.h = ringH; farRing = z;
          } else if (o.kind == 1) { spawn(o, FLY_FAR + rnd(0, 8), rnd(-1.2f, 1.2f)); o.h = rnd(0.5f, 5.5f); }
          else if (o.kind == 2) { spawn(o, FLY_FAR + rnd(0, 10), rnd(-1.5f, 1.5f)); o.h = rnd(0.4f, 2.5f); }
          else { spawn(o, rnd(10, 18), rnd(-12, 12)); o.h = rnd(CLOUD_LO, CLOUD_HI); }
        }
      }

      // --- draw ---
      float B = bank * 0.9f, roll = -B * 0.6f, cr = cosf(roll), sr = sinf(roll);
      float cx = W / 2.0f, cy = H / 2.0f;
      float hy = H * 0.42f + climb * 35;                                     // nose up = horizon drops
      float camH = ph + CAM_UP, k = W * 0.45f, invk = 1 / k, camHk = camH * k;
      float z1 = 6 + ph * 1.5f, z2 = 10 + ph * 2.5f, z3 = FLY_FAR + 4 + ph * 3;  // hazier further away / higher
      float alt = ph / CEILING;
      for (int i = 0; i < 400; i++) {                                         // sky gets deeper blue up high
        int y = i - 160;
        float t = constrain((y - (hy - 140)) / 140.0f, 0.0f, 1.0f);
        uint8_t r = (uint8_t)((60 + 140 * t) * (1 - 0.55f * alt)), g = (uint8_t)((130 + 90 * t) * (1 - 0.35f * alt)), b = (uint8_t)(255 * (1 - 0.15f * alt));
        skyLut[i] = __builtin_bswap16(lgfx::color565(r, g, b));
      }
      uint16_t hazeC = __builtin_bswap16(lgfx::color565(180, 205, 232));
      uint16_t cloudTop = 0xFFFF, cloudUnder = __builtin_bswap16(lgfx::color565(196, 202, 214)),
               cloudFar = __builtin_bswap16(lgfx::color565(214, 224, 240));
      bool belowDeck = camH < CLOUD_LO - 0.05f, aboveDeck = camH > CLOUD_HI + 0.05f;
      float hcl = CLOUD_LO - camH, topRatio = (camH - CLOUD_HI) / camH, zCloudMax = z3 * 1.3f;
      uint16_t *fb = (uint16_t *)canvas.getBuffer();
      for (int y = 0; y < H; y++) {
        float xp = -cx * cr + (y - cy) * sr, yp = cx * sr + (y - cy) * cr + cy;  // un-rolled coords at x = 0
        uint16_t *row = fb + y * W;
        for (int x = 0; x < W; x++, xp += cr, yp -= sr) {
          float dy = yp - hy;
          if (dy < 0.5f) {
            int i = (int)yp + 160;
            uint16_t c = skyLut[i < 0 ? 0 : i > 399 ? 399 : i];
            if (belowDeck && dy < -0.5f) {                                 // cloud ceiling overhead
              float zc = hcl * k / -dy;
              if (zc < zCloudMax) {
                float lat = xp * zc * invk;
                if (cloudAt(pu + fu * zc + ru * lat, pv + fv * zc + rv * lat)) c = zc > z2 ? cloudFar : cloudUnder;
              }
            }
            row[x] = c; continue;
          }
          float z = camHk / dy;
          if (aboveDeck) {                                                 // sea of clouds below you
            float zc = z * topRatio;
            if (zc < zCloudMax) {
              float lat = xp * zc * invk;
              if (cloudAt(pu + fu * zc + ru * lat, pv + fv * zc + rv * lat)) { row[x] = zc > z2 ? cloudFar : cloudTop; continue; }
            }
          }
          if (z > z3) { row[x] = hazeC; continue; }
          float lat = xp * z * invk;
          float u = pu + fu * z + ru * lat, v = pv + fv * z + rv * lat;
          int tx = ((int)((u + U_SPAN / 2) * TU + 16384)) & (TEX - 1), ty = ((int)(v * TV + 16384)) & (TEX - 1);
          row[x] = mapPal[z > z2 ? 2 : z > z1 ? 1 : 0][nycMap ? nycMap[ty * TEX + tx] : M_BORO];
        }
      }
      auto toScreen = [&](float sxu, float syu, int &X, int &Y) {             // un-rolled -> rolled screen
        X = (int)(cx + (sxu - cx) * cr - (syu - cy) * sr);
        Y = (int)(cy + (sxu - cx) * sr + (syu - cy) * cr);
      };
      { int X, Y; toScreen(cx, hy + camHk / PLANE_Z, X, Y);                   // shadow shows your height
        int sw = max(5, (int)(40 - ph * 6));
        if (Y < H + 10) canvas.fillEllipse(X, Y, sw, max(2, sw / 5), (uint16_t)0x2104); }
      int order[NO + NB_MAX]; float zs[NO + NB_MAX], xs[NO + NB_MAX], us[NB_MAX], vs[NB_MAX];
      int nv = 0;
      for (int i = 0; i < NO; i++) {
        float du = deltaU(obj[i].u - pu), dv = deltaV(obj[i].v - pv);
        zs[i] = du * fu + dv * fv; xs[i] = du * ru + dv * rv; order[nv++] = i;
      }
      for (int i = 0; i < nCity; i++) {
        float du = deltaU(city[i].u - pu), dv = deltaV(city[i].v - pv), z = du * fu + dv * fv, x = du * ru + dv * rv;
        if (z < -0.5f || z > FLY_FAR + 8 || fabsf(x) > z * 1.4f + 1.5f) continue;
        us[i] = du; vs[i] = dv; zs[NO + i] = z; xs[NO + i] = x; order[nv++] = NO + i;
      }
      std::sort(order, order + nv, [&](int a, int b) { return zs[a] > zs[b]; });
      uint16_t haze565 = lgfx::color565(180, 205, 232);
      auto proj = [&](float du, float dv, float hh, int &X, int &Y) {       // world offset -> screen
        float z = du * fu + dv * fv;
        if (z < 0.2f) return false;
        float sc = k / z;
        toScreen(cx + (du * ru + dv * rv) * sc, hy + (camH - hh) * sc, X, Y);
        return true;
      };
      for (int oi = 0; oi < nv; oi++) {
        int i = order[oi];
        if (i >= NO) {                                                       // a skyscraper: shaded box
          const Bldg &bd = city[i - NO];
          float du = us[i - NO], dv = vs[i - NO], sz = bd.s, hh = bd.h;
          float hz = zs[i] > z2 ? min(0.6f, (zs[i] - z2) / (z3 - z2)) : 0;
          uint16_t side = mix565(shade565(bd.c, 0.7f), haze565, hz), front = mix565(bd.c, haze565, hz),
                   roof = mix565(shade565(bd.c, 1.25f), haze565, hz), lines = shade565(front, 0.8f);
          auto face = [&](float u1, float v1, float u2, float v2, uint16_t col) {
            int x1, y1, x2, y2, x3, y3, x4, y4;
            if (!proj(u1, v1, 0, x1, y1) || !proj(u2, v2, 0, x2, y2) || !proj(u2, v2, hh, x3, y3) || !proj(u1, v1, hh, x4, y4)) return;
            canvas.fillTriangle(x1, y1, x2, y2, x3, y3, col);
            canvas.fillTriangle(x1, y1, x3, y3, x4, y4, col);
            int floors = abs(y1 - y4) / 7;                                   // floor lines on the near ones
            if (floors >= 4) for (int f = 1; f < min(floors, 24); f++) {
              float t = f / (float)min(floors, 24);
              canvas.drawLine(x1 + (x4 - x1) * t, y1 + (y4 - y1) * t, x2 + (x3 - x2) * t, y2 + (y3 - y2) * t, lines);
            }
          };
          if (du + sz < 0) face(du + sz, dv - sz, du + sz, dv + sz, side);
          if (du - sz > 0) face(du - sz, dv + sz, du - sz, dv - sz, side);
          if (dv + sz < 0) face(du - sz, dv + sz, du + sz, dv + sz, front);
          if (dv - sz > 0) face(du + sz, dv - sz, du - sz, dv - sz, front);
          if (camH > hh) {
            int x1, y1, x2, y2, x3, y3, x4, y4;
            if (proj(du - sz, dv - sz, hh, x1, y1) && proj(du + sz, dv - sz, hh, x2, y2) &&
                proj(du + sz, dv + sz, hh, x3, y3) && proj(du - sz, dv + sz, hh, x4, y4)) {
              canvas.fillTriangle(x1, y1, x2, y2, x3, y3, roof);
              canvas.fillTriangle(x1, y1, x3, y3, x4, y4, roof);
            }
          }
          if (bd.spire) {
            int x1, y1, x2, y2;
            if (proj(du, dv, hh, x1, y1) && proj(du, dv, hh + 0.4f, x2, y2)) {
              canvas.drawLine(x1, y1, x2, y2, front); canvas.drawLine(x1 + 1, y1, x2 + 1, y2, front);
            }
          }
          continue;
        }
        auto &o = obj[i];
        if (zs[i] < 0.7f || zs[i] > FLY_FAR + 10 || o.h < 0) continue;
        float sc = k / zs[i];
        int sx, sy; toScreen(cx + xs[i] * sc, hy + (camH - o.h) * sc, sx, sy);
        if (sx < -90 || sx > W + 90 || sy < -90 || sy > H + 90) continue;
        if (o.kind == 0) {
          int r = (int)(0.38f * sc), t = max(1, (int)(0.05f * sc));
          for (int j = 0; j < t; j++) canvas.drawCircle(sx, sy, r - j, o.done ? TFT_GREEN : TFT_ORANGE);
        } else if (o.kind == 1) {
          drawStar(sx, sy, max(2, (int)(0.12f * sc)), TFT_GOLD);
        } else if (o.kind == 2) {
          float flap = sinf(millis() / 90.0f + i) * 0.5f, s = 0.14f * sc;
          fillBar(sx - s * 0.5f, sy, s * 0.5f, max(1.0f, s * 0.12f), 0.4f + flap + roll, 0x2104);
          fillBar(sx + s * 0.5f, sy, s * 0.5f, max(1.0f, s * 0.12f), -0.4f - flap + roll, 0x2104);
        } else {
          int r = max(2, (int)(0.45f * sc));
          canvas.fillCircle(sx - r, sy, r, TFT_WHITE); canvas.fillCircle(sx + r, sy, r, TFT_WHITE);
          canvas.fillCircle(sx, sy - r / 2, r + r / 3, TFT_WHITE);
        }
      }
      if (millis() < puffUntil) fog = 1;                                      // inside a cloud puff
      if (fog > 0.15f) {                                                      // inside the cloud layer
        int stepY = fog > 0.75f ? 1 : fog > 0.45f ? 2 : 3;
        for (int y = (millis() / 40) % stepY; y < H; y += stepY) canvas.drawFastHLine(0, y, W, TFT_WHITE);
      }
      bool blink = millis() < hurtUntil && (millis() / 100) % 2;
      if (!blink) {
        int X, Y; toScreen(cx, hy + CAM_UP * k / PLANE_Z - 4, X, Y);
        drawPlane(X, Y, B * 0.4f, phase == 1 ? climb : 0, phase != 1 || ph < 0.6f, boost);
      }

      // --- HUD: score, altitude, lives, compass with an arrow home to the airport ---
      int score = (int)(dist * 2) + bonus;
      canvas.setFont(&fonts::FreeSansBold9pt7b);
      canvas.setTextDatum(top_left);
      canvas.setTextColor(TFT_WHITE);
      canvas.drawString(String(score), 6, 4);
      canvas.setFont(&fonts::Font0);
      canvas.drawString(String((int)((ph - GROUND_H) * 1000 / 50) * 50) + " ft", 6, 24);
      for (int i = 0; i < lives; i++) canvas.fillCircle(W - 12 - i * 16, 12, 5, TFT_RED);
      {
        int ccx = W / 2, ccy = 17, cr2 = 13;
        canvas.fillCircle(ccx, ccy, cr2, (uint16_t)0x2945);
        canvas.drawCircle(ccx, ccy, cr2, TFT_WHITE);
        float na = -th;                                                       // north relative to the nose
        canvas.setTextDatum(middle_center);
        canvas.drawString("N", ccx + (int)(sinf(na) * (cr2 - 5)), ccy - (int)(cosf(na) * (cr2 - 5)));
        float du = deltaU(RWY_U - pu), dv = deltaV((RWY_V0 + RWY_V1) / 2 - pv);
        float ha = atan2f(du * ru + dv * rv, du * fu + dv * fv);              // home, relative to the nose
        int hx = ccx + (int)(sinf(ha) * (cr2 + 6)), hy2 = ccy - (int)(cosf(ha) * (cr2 + 6));
        canvas.fillTriangle(hx + (int)(sinf(ha) * 5), hy2 - (int)(cosf(ha) * 5),
                            hx + (int)(cosf(ha) * 4), hy2 + (int)(sinf(ha) * 4),
                            hx - (int)(cosf(ha) * 4), hy2 - (int)(sinf(ha) * 4), TFT_YELLOW);
      }
      if (lowWarn && (millis() / 250) % 2) hint = "PULL UP!";
      if (msg && millis() < msgUntil) hint = msg;
      if (hint) {
        canvas.setFont(&fonts::FreeSansBold9pt7b);
        canvas.setTextDatum(top_center);
        canvas.setTextColor(TFT_BLACK); canvas.drawString(hint, W / 2 + 1, 41);
        canvas.setTextColor(TFT_WHITE); canvas.drawString(hint, W / 2, 40);
      }
      canvas.pushSprite(0, 0);
      if (lives == 0) {
        stopFlySounds();
        bool record = score > best;
        if (record) { best = score; prefs.putInt("fly_best", best); }
        canvas.fillScreen(TFT_BLACK);
        canvas.setTextDatum(middle_center);
        canvas.setFont(&fonts::FreeSansBold18pt7b);
        canvas.setTextColor(record ? TFT_GOLD : TFT_WHITE);
        canvas.drawString(record ? "NEW RECORD!" : "Game over", W / 2, H / 2 - 45);
        canvas.setFont(&fonts::FreeSansBold12pt7b);
        canvas.setTextColor(TFT_WHITE);
        canvas.drawString(String("Score: ") + score, W / 2, H / 2);
        canvas.setFont(&fonts::FreeSans9pt7b);
        canvas.drawString(String("Rings: ") + rings + "  Landings: " + landings, W / 2, H / 2 + 28);
        canvas.drawString(String("Best: ") + best, W / 2, H / 2 + 50);
        canvas.drawString("OK: again   hold < + >: menu", W / 2, H - 16);
        canvas.pushSprite(0, 0);
        if (record) { const float n[] = {784, 988, 1175, 1568}; for (float f : n) { beep(f, 110); delay(130); } }
        else { beep(392, 150); delay(170); beep(262, 300); }
      }
    }
    waitRelease();
    while (true) {
      M5.update();
      if (holdBack()) { quit(); return; }
      if (BtnOk.wasReleased()) break;
      delay(10);
    }
  }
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
// Hindi, Chinese) and phrase is spoken. The screen shows the language, its flag, the phrase in its own script,
// a pronunciation guide and the English meaning. Clips and text cards come from build/phrases.bin
// (tools/phrases/make_phrases.py), flashed into the ffat partition by ./build.sh data.
// Buttons: OK = new phrase, hold OK = choose a language (or Random), < = say it again, > = slowly, hold < + > = exit.
struct __attribute__((packed)) PrtEntry {
  uint8_t lang, nNormal; uint16_t rate;                  // rate: v2 sample rate (v1: 0 = 16 kHz)
  uint16_t natW, natH; uint32_t natOff;
  uint16_t enW, enH; uint32_t enOff;
  uint32_t clipOff[3], clipN[3], codec;                  // codec: bit i = clip i is mu-law (else IMA ADPCM)
};
static_assert(sizeof(PrtEntry) == 48, "PrtEntry must match make_phrases.py");
static const char *const PRT_LANG[5] = {"French", "Japanese", "Italian", "Hindi", "Chinese"};
static const uint32_t PRT_BG[5] = {0x0B2A66, 0x3A3A44, 0x005A2E, 0x8A4A00, 0x8A0E0E};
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
    default: canvas.fillRect(x, y, w, h, (uint32_t)0xDE2910);
             drawStar(x + 10, y + 10, 6, canvas.color565(255, 222, 0));
             for (int i = 0; i < 4; i++) drawStar(x + 20 + (i & 1) * 3, y + 3 + i * 5, 2, canvas.color565(255, 222, 0));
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
  uint16_t count = 0;
  if (part && esp_partition_read(part, 0, hdr, 16) == ESP_OK && !memcmp(hdr, "PRT1", 4)) count = hdr[6] | (hdr[7] << 8);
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
  std::vector<uint16_t> byLang[5];
  for (uint16_t i = 0; i < count; i++) if (idx[i].lang < 5) byLang[idx[i].lang].push_back(i);

  int cur = -1, lastClip = 0;
  int langChoice = prefs.getInt("parrot_lang", -1);  // -1 = random, else 0..4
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
        canvas.drawFastHLine(30, y - 4, W - 60, blend565(bg, 0xFFFFFF, 6));
        drawCard(enPx, e.enW, e.enH, y, bg);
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

  auto loadCards = [&](int i) {
    const PrtEntry &e = idx[i];
    esp_partition_read(part, e.natOff, natPx, ((e.natW + 1) / 2) * e.natH);
    esp_partition_read(part, e.enOff, enPx, ((e.enW + 1) / 2) * e.enH);
  };

  // play clip c (0/1 normal voice, 2 slow) of the current phrase at a playback-speed factor
  auto play = [&](int c, float speed) {
    const PrtEntry &e = idx[cur];
    uint32_t n = min(e.clipN[c], MAXN);
    if (!n) return;
    uint32_t rate = e.rate ? e.rate : 16000;
    if (e.codec & (1u << c)) {                          // mu-law
      esp_partition_read(part, e.clipOff[c], raw, n);
      for (uint32_t i = 0; i < n; i++) pcm[i] = ulawToLinear(raw[i]);
    } else {                                            // IMA ADPCM
      esp_partition_read(part, e.clipOff[c], raw, 4 + (n + 1) / 2);
      adpcmDecode(raw, pcm, n);
    }
    M5.Mic.end();
    M5.Speaker.begin();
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
    int lang = (langChoice >= 0 && langChoice < 5) ? langChoice : (int)(esp_random() % 5);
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

  // Hold OK: choose a language (Random or one of the five); saved in NVS.
  auto pickLanguage = [&]() {
    int sel = langChoice + 1;                         // 0 = Random
    beep(880, 40);
    waitRelease();
    while (true) {
      M5.update();
      if (holdBack()) { waitRelease(); return; }
      if (BtnPrev.wasClicked()) { sel = (sel + 5) % 6; beep(660, 20); }
      if (BtnNext.wasClicked()) { sel = (sel + 1) % 6; beep(660, 20); }
      if (BtnOk.wasClicked()) { langChoice = sel - 1; prefs.putInt("parrot_lang", langChoice); beep(1047, 60); waitRelease(); return; }
      canvas.fillScreen((uint32_t)0x10243A);
      canvas.setTextDatum(top_center); canvas.setFont(&fonts::FreeSansBold12pt7b); canvas.setTextColor(TFT_WHITE);
      canvas.drawString("Choose a language", W / 2, 6);
      for (int i = 0; i < 6; i++) {
        int y = 38 + i * 31;
        bool on = i == sel;
        canvas.fillSmoothRoundRect(14, y, W - 28, 27, 8, on ? (uint32_t)0x7ED957 : (uint32_t)0x22384F);
        if (i == 0) {
          canvas.fillSmoothCircle(36, y + 13, 9, TFT_WHITE);
          canvas.setTextDatum(middle_center); canvas.setFont(&fonts::FreeSansBold9pt7b); canvas.setTextColor((uint32_t)0x10243A);
          canvas.drawString("?", 36, y + 14);
        } else {
          canvas.setClipRect(20, y + 4, 33, 20); drawFlag(i - 1, 20, y + 4); canvas.clearClipRect();
        }
        canvas.setTextDatum(middle_left); canvas.setFont(&fonts::FreeSansBold9pt7b);
        canvas.setTextColor(on ? (uint32_t)0x10243A : TFT_WHITE);
        canvas.drawString(i == 0 ? "Random" : PRT_LANG[i - 1], 62, y + 14);
      }
      canvas.setFont(&fonts::Font0); canvas.setTextDatum(bottom_center); canvas.setTextColor(TFT_LIGHTGREY);
      canvas.drawString("< >  choose     OK  pick", W / 2, H - 2);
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
  free(idx); free(pcm); free(raw); free(natPx); free(enPx);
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
  drawPlane(x + 50, y + 64, -0.25f, 0.2f, false, false);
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
