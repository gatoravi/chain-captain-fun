// KidGames for M5Stack Chain Captain: launcher with Shake Dice, Tilt Maze, Star Catcher, Road Racer and Echo.
// Buttons (as printed on the case): OK (G1) = select, PREV (G4) / NEXT (G5) = choose / option.
// Hold PREV+NEXT together: in a game = back to menu, on the launcher = sleep. 2 min idle on battery = sleep.
// Any front button wakes it. The red button is NOT used by this code: on the Captain, holding it
// makes the M5PM1 enter download mode (black screen, green LED), so kids should never need it.
#include <M5Unified.h>
#include <Preferences.h>
#include "alphabet_audio.h"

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

static const uint32_t IDLE_SLEEP_MS = 120000;  // 2 minutes with no buttons and no movement
static uint32_t lastActivity = 0;

static bool comboHeld() { return BtnPrev.pressedFor(500) && BtnNext.pressedFor(500); }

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
  M5.Mic.end();
  M5.Speaker.end();
  M5.Display.setBrightness(0);
  M5.Display.sleep();
  const uint64_t mask = (1ULL << GPIO_NUM_1) | (1ULL << GPIO_NUM_4) | (1ULL << GPIO_NUM_5);
  for (gpio_num_t g : {GPIO_NUM_1, GPIO_NUM_4, GPIO_NUM_5}) { rtc_gpio_pullup_en(g); rtc_gpio_pulldown_dis(g); }
  esp_sleep_enable_ext1_wakeup(mask, ESP_EXT1_WAKEUP_ANY_LOW);
  esp_deep_sleep_start();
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

// ---------- Shake Dice ----------
static const uint16_t DICE_COLORS[] = {TFT_RED, TFT_BLUE, TFT_DARKGREEN, TFT_PURPLE, TFT_ORANGE};

static void drawDie(int cx, int cy, int size, int value, uint16_t color) {
  int h = size / 2, r = size / 10;
  canvas.fillRoundRect(cx - h, cy - h, size, size, size / 6, color);
  canvas.drawRoundRect(cx - h, cy - h, size, size, size / 6, TFT_WHITE);
  int o = size / 4;
  auto pip = [&](int dx, int dy) { canvas.fillCircle(cx + dx * o, cy + dy * o, r, TFT_WHITE); };
  if (value % 2) pip(0, 0);
  if (value >= 2) { pip(-1, -1); pip(1, 1); }
  if (value >= 4) { pip(1, -1); pip(-1, 1); }
  if (value == 6) { pip(-1, 0); pip(1, 0); }
}

static void drawDice(const int *vals, int n, uint16_t color, const char *footer) {
  canvas.fillScreen(TFT_BLACK);
  if (n == 1) {
    drawDie(W / 2, H / 2 - 10, 130, vals[0], color);
  } else {
    drawDie(W / 4 + 5, H / 2 - 10, 95, vals[0], color);
    drawDie(3 * W / 4 - 5, H / 2 - 10, 95, vals[1], color);
  }
  canvas.setTextDatum(bottom_center);
  canvas.setTextColor(TFT_WHITE);
  canvas.setFont(&fonts::FreeSansBold9pt7b);
  canvas.drawString(footer, W / 2, H - 6);
  canvas.pushSprite(0, 0);
}

static void runDice() {
  int n = 1, vals[2] = {1, 1};
  uint16_t color = DICE_COLORS[0];
  drawDice(vals, n, color, "Shake me!");
  waitRelease();
  while (true) {
    M5.update();
    if (holdBack()) { waitRelease(); return; }
    if (BtnPrev.wasClicked() || BtnNext.wasClicked()) {
      n = 3 - n;  // toggle 1 <-> 2 dice
      beep(880, 40);
      drawDice(vals, n, color, n == 1 ? "1 die - shake!" : "2 dice - shake!");
    }
    float x, y, z;
    readAccel(x, y, z);
    float g = sqrtf(x * x + y * y + z * z);
    if (fabsf(g - 1.0f) > 0.9f || BtnOk.wasClicked()) {
      color = DICE_COLORS[esp_random() % 5];
      for (int i = 0; i < 14; i++) {  // tumbling animation, slowing down
        for (int k = 0; k < n; k++) vals[k] = 1 + esp_random() % 6;
        drawDice(vals, n, color, "");
        beep(300 + esp_random() % 500, 15);
        delay(30 + i * 12);
      }
      char buf[24];
      if (n == 1) snprintf(buf, sizeof buf, "You rolled %d!", vals[0]);
      else snprintf(buf, sizeof buf, "%d + %d = %d", vals[0], vals[1], vals[0] + vals[1]);
      drawDice(vals, n, color, buf);
      beep(1046, 80); delay(90); beep(1568, 120);
      delay(600);  // ignore the tail end of the shake
    }
    delay(20);
  }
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

// ---------- Alphabet (Learn + Quiz), voice clips from Piper TTS in alphabet_audio.h ----------
static const uint16_t ABC_COLORS[] = {0xE8E4, 0xFC60, 0x2E8B, 0x2B5F, 0x901F, 0xF81F, 0x07FF, 0xFD20};

static void sayClip(const uint8_t *d, size_t n) {
  M5.Speaker.playRaw(d, n, 16000, false, 1, 0, true);
}
static void waitSpeech() {
  while (M5.Speaker.isPlaying()) { M5.update(); if (comboHeld()) { M5.Speaker.stop(); return; } delay(5); }
}

static void drawLetterCard(int L) {
  uint16_t bg = ABC_COLORS[L % 8];
  canvas.fillScreen(bg);
  canvas.setTextColor(TFT_WHITE);
  canvas.setTextDatum(middle_center);
  canvas.setFont(&fonts::FreeSansBold24pt7b);
  canvas.setTextSize(2);
  char big[3] = {(char)('A' + L), (char)('a' + L), 0};
  canvas.drawString(big, W / 2, 92);
  canvas.setTextSize(1);
  canvas.setFont(&fonts::FreeSansBold18pt7b);
  canvas.drawString(alpha_words[L], W / 2, 168);
  for (int i = 0; i < 26; i++)  // progress: which letter of 26
    canvas.fillCircle(14 + i * 8.5f, 210, i == L ? 4 : 2, i <= L ? TFT_WHITE : 0x8410);
  canvas.setFont(&fonts::Font0);
  canvas.setTextDatum(bottom_center);
  canvas.drawString("< >  letters    OK: again", W / 2, H - 4);
  canvas.pushSprite(0, 0);
}

static void runAbcLearn() {
  int L = 0;
  waitRelease();
  drawLetterCard(L); sayClip(snd_learn[L], snd_learn_len[L]);
  while (true) {
    M5.update();
    if (holdBack()) { M5.Speaker.stop(); waitRelease(); return; }
    int nl = L;
    if (BtnNext.wasClicked()) nl = (L + 1) % 26;
    if (BtnPrev.wasClicked()) nl = (L + 25) % 26;
    if (nl != L || BtnOk.wasClicked()) {
      L = nl;
      drawLetterCard(L);
      sayClip(snd_learn[L], snd_learn_len[L]);
    }
    delay(10);
  }
}

static void drawQuiz(const int *opt, int sel, int stars, int wrongIdx, bool won) {
  canvas.fillScreen((uint32_t)0xFFF4D6);
  canvas.setTextDatum(top_center);
  canvas.setFont(&fonts::FreeSansBold12pt7b);
  canvas.setTextColor((uint32_t)0x6B4D2B);
  canvas.drawString("Find the letter!", W / 2, 10);
  for (int i = 0; i < 3; i++) {
    int x = 10 + i * 76, y = 60;
    uint32_t c = (won && i == sel) ? 0x46A758 : (i == wrongIdx ? 0xE5484D : 0xFFFFFF);
    if (i == sel) canvas.fillSmoothRoundRect(x - 4, y - 4, 72, 112, 16, (uint32_t)0xFFB224);
    canvas.fillSmoothRoundRect(x, y, 64, 104, 12, c);
    canvas.setFont(&fonts::FreeSansBold24pt7b);
    canvas.setTextDatum(middle_center);
    canvas.setTextColor(c == 0xFFFFFF ? ABC_COLORS[opt[i] % 8] : TFT_WHITE);
    char t[2] = {(char)('A' + opt[i]), 0};
    canvas.drawString(t, x + 32, y + 52);
  }
  for (int i = 0; i < min(stars, 10); i++) drawStar(24 + i * 21, 196, 8, TFT_GOLD);
  canvas.setFont(&fonts::Font0);
  canvas.setTextDatum(bottom_center);
  canvas.setTextColor((uint32_t)0x6B4D2B);
  canvas.drawString("< > choose   OK: pick", W / 2, H - 4);
  canvas.pushSprite(0, 0);
}

static void runAbcQuiz() {
  int stars = 0;
  waitRelease();
  while (true) {
    int target = esp_random() % 26, opt[3];
    int slot = esp_random() % 3;
    for (int i = 0; i < 3; i++) {
      if (i == slot) { opt[i] = target; continue; }
      int r;
      do { r = esp_random() % 26; } while (r == target || (i > 0 && r == opt[0]) || (i > 1 && r == opt[1]));
      opt[i] = r;
    }
    int sel = 1, wrong = -1;
    drawQuiz(opt, sel, stars, wrong, false);
    sayClip(snd_find[target], snd_find_len[target]);
    while (true) {
      M5.update();
      if (holdBack()) { M5.Speaker.stop(); waitRelease(); return; }
      if (BtnPrev.wasClicked()) { sel = (sel + 2) % 3; drawQuiz(opt, sel, stars, wrong, false); }
      if (BtnNext.wasClicked()) { sel = (sel + 1) % 3; drawQuiz(opt, sel, stars, wrong, false); }
      if (BtnOk.wasClicked()) {
        if (opt[sel] == target) {
          stars++;
          drawQuiz(opt, sel, stars, -1, true);
          int k = esp_random() % 3;
          if (k == 0) sayClip(SND(ok_0)); else if (k == 1) sayClip(SND(ok_1)); else sayClip(SND(ok_2));
          waitSpeech();
          sayClip(snd_learn[target], snd_learn_len[target]);  // reinforce: "Bee is for Ball!"
          waitSpeech();
          delay(300);
          break;
        }
        wrong = sel;
        drawQuiz(opt, sel, stars, wrong, false);
        sayClip(SND(bad_0)); waitSpeech();
        sayClip(snd_find[target], snd_find_len[target]);
        wrong = -1;
        drawQuiz(opt, sel, stars, wrong, false);
      }
      delay(10);
    }
  }
}

// ---------- Echo (voice changer) ----------
// Mic and speaker share the ES8311 codec, so only one can be running at a time.
static const uint32_t REC_RATE = 16000, REC_SECS = 3, REC_LEN = REC_RATE * REC_SECS;
// Each voice = playback speed (changes pitch and tempo together) + an effect run on the recording.
enum Fx { FX_NONE, FX_REVERSE, FX_ROBOT, FX_ALIEN, FX_GHOST, FX_GIANT, FX_CAVE, FX_RADIO,
          FX_UNDERWATER, FX_VILLAIN, FX_WOBBLY, FX_BEE,
          FX_RETRO, FX_DROID, FX_GLITCH, FX_IDOLS, FX_AUTOTUNE, FX_STAGE,
          FX_PRINCESS, FX_FAIRY, FX_MOUSE, FX_BEAR, FX_SORCERER, FX_TOY };
struct Voice { const char *name; float speed; Fx fx; uint16_t color; };
static const Voice voices[] = {
  {"Normal", 1.0f, FX_NONE, TFT_DARKGREEN},
  {"Chipmunk", 1.6f, FX_NONE, TFT_MAGENTA},
  {"Monster", 0.65f, FX_NONE, TFT_MAROON},
  {"Backwards", 1.0f, FX_REVERSE, TFT_NAVY},
  {"Robot", 1.0f, FX_ROBOT, 0x4208},
  {"Retro Robot", 1.0f, FX_RETRO, 0x2945},
  {"Space Droid", 1.0f, FX_DROID, 0x18E3},
  {"Robot Glitch", 1.0f, FX_GLITCH, 0x5000},
  {"Alien", 1.15f, FX_ALIEN, 0x0480},
  {"Ghost", 0.85f, FX_GHOST, 0x4A69},
  {"Giant", 0.55f, FX_GIANT, 0x8200},
  {"Cave Echo", 1.0f, FX_CAVE, 0x5140},
  {"Walkie-Talkie", 1.0f, FX_RADIO, 0x3186},
  {"Underwater", 0.95f, FX_UNDERWATER, 0x03B5},
  {"Space Villain", 0.78f, FX_VILLAIN, 0x2000},
  {"Wobbly", 1.0f, FX_WOBBLY, 0xC300},
  {"Buzzy Bee", 1.9f, FX_BEE, 0xB580},
  {"Idol Group", 1.0f, FX_IDOLS, 0xD8B9},
  {"Auto-Tune Star", 1.0f, FX_AUTOTUNE, 0x901F},
  {"Stage Mic", 1.0f, FX_STAGE, 0xC0A8},
  {"Princess", 1.0f, FX_PRINCESS, 0xF3B5},
  {"Fairy", 1.0f, FX_FAIRY, 0x5D7F},
  {"Tiny Mouse", 1.15f, FX_MOUSE, 0x8C71},
  {"Big Friendly Bear", 1.0f, FX_BEAR, 0x9260},
  {"Evil Sorcerer", 1.0f, FX_SORCERER, 0x480F},
  {"Talking Toy", 1.0f, FX_TOY, 0xFC60},
};
static const int NVOICES = sizeof voices / sizeof voices[0];
static const size_t FX_CAP = REC_LEN * 2;  // room for echo tails

// --- tiny DSP toolbox, all in place on a float buffer (16 kHz mono) ---
static const float FS = (float)REC_RATE;
static void fxLowpass(float *f, size_t n, float hz) {       // one-pole low-pass
  float a = 1.0f - expf(-2.0f * PI * hz / FS), y = 0;
  for (size_t i = 0; i < n; i++) { y += a * (f[i] - y); f[i] = y; }
}
static void fxHighpass(float *f, size_t n, float hz) {      // input minus its low-passed self
  float a = 1.0f - expf(-2.0f * PI * hz / FS), y = 0;
  for (size_t i = 0; i < n; i++) { y += a * (f[i] - y); f[i] -= y; }
}
static size_t fxEcho(float *f, size_t n, float ms, float fb, int repeats) {  // feedback delay, grows the buffer
  size_t d = (size_t)(ms * FS / 1000), len = min<size_t>(FX_CAP, n + d * repeats);
  for (size_t i = n; i < len; i++) f[i] = 0;
  for (size_t i = d; i < len; i++) f[i] += f[i - d] * fb;
  return len;
}
static void fxComb(float *f, size_t n, float ms, float fb) {  // very short echo = metal tube / helmet sound
  size_t d = max<size_t>(1, (size_t)(ms * FS / 1000));
  for (size_t i = d; i < n; i++) f[i] += f[i - d] * fb;
}
static void fxVibrato(float *f, size_t n, float hz, float depth) {  // wobbling delay = wobbling pitch
  // Walk backwards so every read (from an earlier index) is still unmodified input.
  for (size_t i = n; i-- > 0;) {
    float d = depth + 2 + depth * sinf(2 * PI * hz * i / FS);
    float pos = i - d;
    if (pos < 0) { f[i] = 0; continue; }
    size_t k = (size_t)pos; float t = pos - k;
    f[i] = f[k] * (1 - t) + f[k + 1] * t;
  }
}
static void fxRing(float *f, size_t n, float hz, float mix) {  // ring modulation = robot / alien buzz
  for (size_t i = 0; i < n; i++) f[i] = f[i] * (1 - mix) + f[i] * sinf(2 * PI * hz * i / FS) * mix * 1.6f;
}
static void fxTremolo(float *f, size_t n, float hz, float depth) {
  for (size_t i = 0; i < n; i++) f[i] *= 1 - depth * (0.5f + 0.5f * sinf(2 * PI * hz * i / FS));
}
static void fxDrive(float *f, size_t n, float gain) {          // soft clipping = crunchy / radio distortion
  for (size_t i = 0; i < n; i++) f[i] = tanhf(f[i] * gain / 32768.0f) * 32768.0f / tanhf(gain);
}


// Pitch shift WITHOUT changing speed: two read heads sweep a 30 ms window of the input and
// crossfade (sin^2 weights sum to 1), the "rotating tape head" trick. Adds into dst.
// ratios: optional per-hop (256 samples) ratio track, e.g. from autotune; else constant `ratio`.
static const int PS_WIN = 480, HOP = 256;
static void pitchAdd(const int16_t *src, size_t n, float *dst, float ratio, float gain,
                     size_t offset = 0, const float *ratios = nullptr) {
  float ph = 0;
  for (size_t i = 0; i < n && i + offset < FX_CAP; i++) {
    float r = ratios ? ratios[i / HOP] : ratio;
    ph += (1.0f - r) / PS_WIN;
    ph -= floorf(ph);
    float acc = 0;
    for (int k = 0; k < 2; k++) {
      float q = ph + 0.5f * k; if (q >= 1) q -= 1;
      float pos = (float)i - q * PS_WIN;
      if (pos < 0) continue;
      size_t j = (size_t)pos; float t = pos - j;
      float smp = src[j] + (j + 1 < n ? (src[j + 1] - src[j]) * t : 0);
      float w = sinf(PI * q); acc += smp * w * w;
    }
    dst[i + offset] += acc * gain;
  }
}
static float semis(float st) { return powf(2.0f, st / 12.0f); }

// Pitch tracker: normalised autocorrelation on 512-sample frames every HOP, 80-500 Hz. 0 = unvoiced.
static void pitchTrack(const int16_t *x, size_t n, float *f0, size_t frames) {
  const int FR = 512, LMIN = 32, LMAX = 200;
  for (size_t fi = 0; fi < frames; fi++) {
    size_t s0 = fi * HOP; f0[fi] = 0;
    if (s0 + FR + LMAX >= n) continue;
    float e0 = 0;
    for (int j = 0; j < FR; j++) e0 += (float)x[s0 + j] * x[s0 + j];
    if (e0 < FR * 300.0f * 300.0f) continue;  // too quiet
    float best = 0; int bl = 0;
    for (int l = LMIN; l <= LMAX; l++) {
      float c = 0, el = 0;
      for (int j = 0; j < FR; j += 2) { float b = x[s0 + j + l]; c += (float)x[s0 + j] * b; el += b * b; }
      float r = c / sqrtf(e0 * 0.5f * el + 1);
      if (r > best) { best = r; bl = l; }
    }
    if (best > 0.55f && bl) f0[fi] = FS / bl;
  }
}
// Ratio track that moves each voiced frame onto a target: the nearest C-major note (autotune)
// or one fixed note (monotone robot). Unvoiced frames keep the last ratio so it doesn't jump.
static void tuneRatios(const float *f0, float *ratios, size_t frames, bool monotone) {
  static const int major[] = {0, 2, 4, 5, 7, 9, 11};
  float last = 1;
  for (size_t i = 0; i < frames; i++) {
    if (f0[i] > 0) {
      float target;
      if (monotone) target = 140;
      else {
        float midi = 69 + 12 * log2f(f0[i] / 440.0f);
        int base = (int)floorf(midi / 12) * 12, bestNote = 0; float bd = 99;
        for (int o = -12; o <= 12; o += 12) for (int m : major) {
          float d = fabsf(midi - (base + o + m)); if (d < bd) { bd = d; bestNote = base + o + m; }
        }
        target = 440.0f * powf(2.0f, (bestNote - 69) / 12.0f);
      }
      last = constrain(target / f0[i], 0.5f, 2.0f);
    }
    ratios[i] = last;
  }
}

// Schroeder reverb: 4 damped combs in parallel then 2 allpasses. size scales the room. Grows the buffer.
static size_t fxReverb(float *f, size_t n, float wet, float size, float tailSec) {
  static float cb[4][1400], ab[2][420];
  const int cl[4] = {557, 593, 641, 677}, al[2] = {225, 341};
  int cn[4], an[2], ci[4] = {0}, ai[2] = {0};
  float lp[4] = {0};
  for (int k = 0; k < 4; k++) { cn[k] = min(1399, (int)(cl[k] * size)); memset(cb[k], 0, sizeof cb[k]); }
  for (int k = 0; k < 2; k++) { an[k] = min(419, (int)(al[k] * size)); memset(ab[k], 0, sizeof ab[k]); }
  size_t len = min<size_t>(FX_CAP, n + (size_t)(tailSec * FS));
  for (size_t i = n; i < len; i++) f[i] = 0;
  for (size_t i = 0; i < len; i++) {
    float x = f[i], s = 0;
    for (int k = 0; k < 4; k++) {
      float y = cb[k][ci[k]];
      lp[k] = y * 0.7f + lp[k] * 0.3f;
      cb[k][ci[k]] = x + lp[k] * 0.84f;
      ci[k] = (ci[k] + 1) % cn[k];
      s += y;
    }
    s *= 0.25f;
    for (int k = 0; k < 2; k++) {
      float b = ab[k][ai[k]];
      float o = -s + b;
      ab[k][ai[k]] = s + b * 0.5f;
      ai[k] = (ai[k] + 1) % an[k];
      s = o;
    }
    f[i] = x * (1 - wet) + s * wet * 2.0f;
  }
  return len;
}
static void fxChime(float *f, size_t &len, const float *notes, int nn) {  // twinkly pings after the voice
  size_t start = len, step = REC_RATE / 9, tot = min<size_t>(FX_CAP, start + step * nn + REC_RATE / 2);
  for (size_t i = start; i < tot; i++) f[i] = 0;
  for (int k = 0; k < nn; k++)
    for (size_t i = 0; start + k * step + i < tot; i++)
      f[start + k * step + i] += 7000 * expf(-i / 1800.0f) * sinf(2 * PI * notes[k] * i / FS);
  len = tot;
}

// Runs the voice's effect on the recording; returns the output length (echo tails make it longer).
static size_t applyFx(const int16_t *rec, size_t n, float *f, int16_t *out, int fx) {  // int, not Fx: Arduino puts auto-prototypes above the enum
  for (size_t i = 0; i < n; i++) f[i] = rec[i];
  size_t len = n;
  switch ((Fx)fx) {
    case FX_NONE: break;
    case FX_REVERSE: for (size_t i = 0; i < n / 2; i++) std::swap(f[i], f[n - 1 - i]); break;
    case FX_ROBOT: fxRing(f, n, 50, 1.0f); fxComb(f, n, 9, 0.45f); break;
    case FX_ALIEN: fxRing(f, n, 330, 0.7f); fxVibrato(f, n, 6, 25); break;
    case FX_GHOST: fxVibrato(f, n, 1.5f, 40); fxLowpass(f, n, 3000); len = fxEcho(f, n, 220, 0.55f, 5); fxTremolo(f, len, 3, 0.3f); break;
    case FX_GIANT: len = fxEcho(f, n, 110, 0.35f, 4); break;
    case FX_CAVE: len = fxEcho(f, n, 330, 0.55f, 6); break;
    case FX_RADIO: {
      fxHighpass(f, n, 450); fxHighpass(f, n, 450); fxLowpass(f, n, 2400); fxLowpass(f, n, 2400);
      fxDrive(f, n, 4);
      for (size_t i = 0; i < n; i++) f[i] += (int32_t)(esp_random() % 1200) - 600;  // static hiss
      len = min<size_t>(FX_CAP, n + REC_RATE / 5);                                           // "roger" chirp
      for (size_t i = n; i < len; i++) f[i] = (i - n < REC_RATE / 8) ? 9000 * sinf(2 * PI * 1400 * (i - n) / FS) : 0;
      break;
    }
    case FX_UNDERWATER: fxLowpass(f, n, 450); fxLowpass(f, n, 450); fxVibrato(f, n, 7, 45); break;
    case FX_VILLAIN: fxComb(f, n, 7, 0.65f); fxLowpass(f, n, 3500); fxDrive(f, n, 2.5f); break;
    case FX_WOBBLY: fxVibrato(f, n, 4, 60); break;
    case FX_BEE: fxTremolo(f, n, 30, 0.8f); break;
    case FX_RETRO:  // 4 kHz sample-and-hold + 4-bit levels, like an old game console
      for (size_t i = 0; i < n; i++) { float hld = f[i - i % 4]; f[i] = roundf(hld / 4096) * 4096; }
      fxRing(f, n, 60, 0.3f); break;
    case FX_DROID: {  // flatten the pitch to one note, then a metal-tube buzz
      size_t frames = n / HOP + 1;
      float *f0 = (float *)ps_malloc(frames * 4), *rt = (float *)ps_malloc(frames * 4);
      if (f0 && rt) {
        pitchTrack(rec, n, f0, frames); tuneRatios(f0, rt, frames, true);
        memset(f, 0, FX_CAP * sizeof(float)); pitchAdd(rec, n, f, 1, 1, 0, rt);
      }
      free(f0); free(rt);
      fxComb(f, n, 5, 0.5f); fxDrive(f, n, 2); break;
    }
    case FX_GLITCH: {  // stutters ("he-he-hello") and little reversed chunks
      size_t si = 0, o = 0;
      while (si < n && o < FX_CAP) {
        size_t chunk = min<size_t>(n - si, 1600 + esp_random() % 1600);
        uint32_t r = esp_random() % 10;
        if (r < 3) {
          size_t piece = min<size_t>(chunk, 700);
          for (int rep = 0; rep < 3; rep++) for (size_t j = 0; j < piece && o < FX_CAP; j++) f[o++] = rec[si + j];
        } else if (r == 3) {
          for (size_t j = 0; j < chunk && o < FX_CAP; j++) f[o++] = rec[si + chunk - 1 - j];
          si += chunk; continue;
        }
        for (size_t j = 0; j < chunk && o < FX_CAP; j++) f[o++] = rec[si + j];
        si += chunk;
      }
      len = o; break;
    }
    case FX_IDOLS:  // you + a major third + a fifth, slightly late = a group singing together
      memset(f, 0, FX_CAP * sizeof(float));
      pitchAdd(rec, n, f, 1, 1.0f);
      pitchAdd(rec, n, f, semis(4), 0.7f, 240);
      pitchAdd(rec, n, f, semis(7), 0.6f, 400);
      len = min<size_t>(FX_CAP, n + 400);
      len = fxReverb(f, len, 0.25f, 1.0f, 0.6f); break;
    case FX_AUTOTUNE: {
      size_t frames = n / HOP + 1;
      float *f0 = (float *)ps_malloc(frames * 4), *rt = (float *)ps_malloc(frames * 4);
      if (f0 && rt) {
        pitchTrack(rec, n, f0, frames); tuneRatios(f0, rt, frames, false);
        memset(f, 0, FX_CAP * sizeof(float)); pitchAdd(rec, n, f, 1, 1, 0, rt);
      }
      free(f0); free(rt);
      len = fxReverb(f, n, 0.2f, 0.9f, 0.5f); break;
    }
    case FX_STAGE:
      fxHighpass(f, n, 150);
      len = fxEcho(f, n, 90, 0.25f, 2);
      len = fxReverb(f, len, 0.35f, 1.8f, 1.2f); break;
    case FX_PRINCESS:
      memset(f, 0, FX_CAP * sizeof(float)); pitchAdd(rec, n, f, semis(5), 1);
      fxHighpass(f, n, 200);
      len = fxReverb(f, n, 0.3f, 1.3f, 0.9f); break;
    case FX_FAIRY: {
      memset(f, 0, FX_CAP * sizeof(float)); pitchAdd(rec, n, f, semis(12), 1);
      len = fxEcho(f, n, 180, 0.4f, 3);
      const float tw[] = {2093, 2637, 3136, 4186};
      fxChime(f, len, tw, 4); break;
    }
    case FX_MOUSE:
      memset(f, 0, FX_CAP * sizeof(float)); pitchAdd(rec, n, f, semis(9), 1);
      fxHighpass(f, n, 300); break;
    case FX_BEAR:
      memset(f, 0, FX_CAP * sizeof(float)); pitchAdd(rec, n, f, semis(-7), 1);
      fxLowpass(f, n, 2500);
      len = fxReverb(f, n, 0.15f, 0.6f, 0.3f); break;
    case FX_SORCERER: {
      memset(f, 0, FX_CAP * sizeof(float)); pitchAdd(rec, n, f, semis(-5), 1);
      float env = 0, hp = 0;  // whisper layer: hiss that follows how loud you talk
      for (size_t i = 0; i < n; i++) {
        env += 0.002f * (fabsf((float)rec[i]) - env);
        float nz = ((int32_t)(esp_random() % 2000) - 1000) / 1000.0f;
        hp += 0.6f * (nz - hp);
        f[i] += (nz - hp) * env * 1.2f;
      }
      fxLowpass(f, n, 4000);
      len = fxReverb(f, n, 0.4f, 1.9f, 1.4f); break;
    }
    case FX_TOY:
      fxHighpass(f, n, 700); fxLowpass(f, n, 3000); fxDrive(f, n, 2); fxVibrato(f, n, 8, 10); break;
  }
  // Gentle normalise: ~60% full scale, at most 3x. (90%/8x boosted hiss and clipped the little speaker.)
  float peak = 1;
  for (size_t i = 0; i < len; i++) peak = max(peak, fabsf(f[i]));
  float g = min(3.0f, 20000.0f / peak);
  for (size_t i = 0; i < len; i++) out[i] = (int16_t)constrain(f[i] * g, -32767.0f, 32767.0f);
  return len;
}

static void echoScreen(int v, const char *msg, float level = -1) {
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
  // Speed changes pitch + tempo together; the newer voices also pitch-shift inside applyFx.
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
      for (recorded = 0; recorded < REC_LEN; recorded += CHUNK) {
        echoScreen(v, "Listening...", (float)recorded / REC_LEN);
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

// ---------- Menu (styled after the factory launcher: carousel of big tiles) ----------
// Layout and colours copied from M5Chain-Captain-UserDemo main/apps/app_launcher/view/view.cpp
static const uint32_t BG_COLOR = 0xCBDEEE, PANEL_COLOR = 0x6C7FA2, TILE_COLOR = 0xF4F4F5;
static const uint32_t DOT_ON = 0x7C8FAE, DOT_OFF = 0x9CAFC8;
static const int ICON = 128, ICON_X = 56, ICON_Y = 46, STEP = 160, PANEL_Y = 203;

static void iconDice(int x, int y) {
  canvas.fillSmoothRoundRect(x + 14, y + 14, 72, 72, 16, (uint32_t)0xE5484D);
  const int p[][2] = {{32, 32}, {68, 32}, {50, 50}, {32, 68}, {68, 68}};
  for (auto &q : p) canvas.fillSmoothCircle(x + q[0], y + q[1], 7, TFT_WHITE);
}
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

static void iconAbcLearn(int x, int y) {
  canvas.setFont(&fonts::FreeSansBold24pt7b);
  canvas.setTextDatum(middle_center);
  canvas.setTextColor((uint32_t)0xE5484D); canvas.drawString("A", x + 26, y + 34);
  canvas.setTextColor((uint32_t)0x46A758); canvas.drawString("B", x + 74, y + 34);
  canvas.setTextColor((uint32_t)0x3E63DD); canvas.drawString("C", x + 50, y + 74);
}
static void iconAbcQuiz(int x, int y) {
  for (int i = 0; i < 3; i++)
    canvas.fillSmoothRoundRect(x + 4 + i * 32, y + 26, 28, 46, 6, i == 1 ? (uint32_t)0x46A758 : (uint32_t)0xD0D0D0);
  canvas.setFont(&fonts::FreeSansBold12pt7b);
  canvas.setTextDatum(middle_center);
  canvas.setTextColor(TFT_WHITE); canvas.drawString("B", x + 50, y + 49);
  canvas.setTextColor((uint32_t)0x606060); canvas.drawString("?", x + 18, y + 49); canvas.drawString("?", x + 82, y + 49);
  drawStar(x + 50, y + 88, 9, TFT_GOLD);
}

struct Game { const char *name; uint32_t theme; void (*icon)(int, int); void (*run)(); };
static const Game games[] = {
  {"Shake Dice", 0xF2A7A9, iconDice, runDice},
  {"Tilt Maze", 0x9DB4F0, iconMaze, runMaze},
  {"Star Catcher", 0xA8D5B0, iconStars, runStars},
  {"Road Racer", 0xF5C38B, iconRace, runRace},
  {"Echo", 0xD3B4EC, iconEcho, runEcho},
  {"ABC Learn", 0xF7D774, iconAbcLearn, runAbcLearn},
  {"ABC Quiz", 0xB7E4A8, iconAbcQuiz, runAbcQuiz},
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
  auto cfg = M5.config();
  cfg.pmic_button = false;  // red button unused (see top of file)
  M5.begin(cfg);
  M5.Display.setBrightness(160);
  M5.Speaker.setVolume(140);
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
