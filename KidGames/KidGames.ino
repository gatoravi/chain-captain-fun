// KidGames for M5Stack Chain Captain: launcher with Tilt Maze, Star Catcher, Road Racer, Sky Flyer, Echo and ABC games.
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

// ---------- Sky Flyer (pseudo-3D flight: tilt left/right = steer, forward = dive, back = climb) ----------
// Same projection as Road Racer: p = FLY_NEAR / z. The camera sits a little above and behind the plane,
// and the ground rows use its height, so the fields spread out as you climb and rush past low down.
static const float FLY_NEAR = 1.0f, FLY_FAR = 14.0f, CAM_UP = 0.35f;
static const float PITCH_SIGN = 1.0f;  // flip to -1.0f if tilting forward climbs instead of dives
struct FlyObj { float z, x, h; uint8_t kind; bool done; };  // kind 0 = ring, 1 = star, 2 = bird, 3 = cloud

static void fillBar(float cx, float cy, float len, float th, float a, uint16_t c) {  // rotated rectangle
  float ca = cosf(a), sa = sinf(a), ox = -sa * th, oy = ca * th;
  float x1 = cx - ca * len, y1 = cy - sa * len, x2 = cx + ca * len, y2 = cy + sa * len;
  canvas.fillTriangle(x1 + ox, y1 + oy, x2 + ox, y2 + oy, x2 - ox, y2 - oy, c);
  canvas.fillTriangle(x1 + ox, y1 + oy, x2 - ox, y2 - oy, x1 - ox, y1 - oy, c);
}

static void drawPlane(int cx, int cy, float bank, float climb) {  // seen from behind; bank in radians
  float ca = cosf(bank), sa = sinf(bank);
  fillBar(cx, cy + 2, 46, 4, bank, 0xD000);                               // wings
  canvas.fillCircle(cx - (int)(ca * 46), cy + 2 - (int)(sa * 46), 3, TFT_RED);    // wingtip lights
  canvas.fillCircle(cx + (int)(ca * 46), cy + 2 + (int)(sa * 46), 3, TFT_GREEN);
  float ty = -10 + climb * 4;                                              // tailplane tips with climb
  fillBar(cx + sa * -ty, cy + ca * ty, 17, 2, bank, 0xA000);
  canvas.fillTriangle(cx - (int)(ca * 4), cy - (int)(sa * 4), cx + (int)(ca * 4), cy + (int)(sa * 4),
                      cx + (int)(sa * 26), cy - (int)(ca * 26), 0xD000);   // tail fin
  canvas.fillCircle(cx, cy, 11, TFT_RED);                                  // fuselage
  canvas.fillCircle(cx + (int)(sa * 5), cy - (int)(ca * 5), 5, 0x7DFF);    // cockpit glass
}

static void runPlane() {
  Preferences prefs;
  prefs.begin("kidgames");
  int best = prefs.getInt("fly_best", 0);
  waitRelease();
  auto rnd = [](float a, float b) { return a + (b - a) * (esp_random() % 1000) / 1000.0f; };
  while (true) {
    float px = 0, ph = 1.0f, climb = 0, dist = 0, ringX = 0, ringH = 1.0f;
    int lives = 3, bonus = 0, rings = 0;
    uint32_t hurtUntil = 0, start = millis();
    const int NO = 8;
    FlyObj obj[NO];
    for (int i = 0; i < NO; i++) {
      uint8_t k = i < 3 ? 0 : i == 3 ? 1 : i < 6 ? 2 : 3;
      obj[i] = {4.0f + i * 1.6f, 0, 1.0f, k, false};
      if (k == 0) { obj[i].z = 4.0f + i * 4.5f; obj[i].x = 0; obj[i].h = 1.0f; }
      if (k == 2) { obj[i].z = 10 + i * 2; obj[i].x = rnd(-1.2f, 1.2f); obj[i].h = rnd(0.3f, 2.0f); }
      if (k == 3) { obj[i].x = rnd(-3, 3); obj[i].h = rnd(1.6f, 2.8f); obj[i].z = rnd(3, FLY_FAR); }
    }
    float nx, ny, nz;
    readAccel(nx, ny, nz);
    while (lives > 0) {
      M5.update();
      if (holdBack()) { waitRelease(); prefs.end(); return; }
      if (BtnOk.wasPressed()) { beep(196, 60); delay(30); beep(220, 60); }  // engine "vroom"
      if (BtnPrev.wasClicked() || BtnNext.wasClicked()) { readAccel(nx, ny, nz); beep(660, 40); }  // re-level
      float ax, ay, az;
      readAccel(ax, ay, az);
      float steer = constrain((ax - nx) * -2.2f, -1.0f, 1.0f);              // same sign as Road Racer
      float pitch = constrain((ay - ny) * 2.2f * PITCH_SIGN, -1.0f, 1.0f);  // + = climb (tilt back)

      float speed = min(2.0f, 1.0f + (millis() - start) / 90000.0f);
      float step = speed * 0.09f;
      climb += (pitch - climb) * 0.15f;
      px = constrain(px + steer * 0.045f * (0.4f + speed * 0.6f), -1.6f, 1.6f);
      ph = constrain(ph + climb * 0.035f * (0.4f + speed * 0.6f), 0.15f, 2.2f);
      dist += step;

      float farRing = 0;
      for (auto &o : obj) if (o.kind == 0) farRing = max(farRing, o.z);
      for (auto &o : obj) {
        o.z -= step * (o.kind == 2 ? 1.3f : o.kind == 3 ? 0.5f : 1.0f);     // birds fly at you, clouds drift
        float dx = fabsf(o.x - px), dh = fabsf(o.h - ph);
        if (!o.done && o.z < 1.3f && o.z > 0.9f) {
          if (o.kind == 0 && dx < 0.34f && dh < 0.34f) {
            o.done = true; rings++; bonus += 10; beep(1319, 50); delay(20); beep(1760, 80);
          } else if (o.kind == 1 && dx < 0.3f && dh < 0.3f) {
            o.done = true; o.z = 0; bonus += 25; beep(1568, 60);
          } else if (o.kind == 2 && dx < 0.25f && dh < 0.25f && millis() > hurtUntil) {
            o.done = true; lives--; hurtUntil = millis() + 1200; beep(110, 300);
          }
        }
        if (o.z < 0.6f) {                                                    // passed: respawn far away
          o.done = false;
          if (o.kind == 0) {        // rings follow a gentle path you can steer along
            ringX = constrain(ringX + rnd(-0.6f, 0.6f), -1.1f, 1.1f);
            ringH = constrain(ringH + rnd(-0.5f, 0.5f), 0.35f, 1.9f);
            o.z = max(FLY_FAR, farRing + 4.5f); o.x = ringX; o.h = ringH; farRing = o.z;
          } else if (o.kind == 1) { o.z = FLY_FAR + rnd(0, 6); o.x = rnd(-1.1f, 1.1f); o.h = rnd(0.4f, 1.9f); }
          else if (o.kind == 2) { o.z = FLY_FAR + rnd(0, 8); o.x = rnd(-1.3f, 1.3f); o.h = rnd(0.3f, 2.0f); }
          else { o.z = FLY_FAR + rnd(0, 4); o.x = rnd(-3, 3); o.h = rnd(1.6f, 2.8f); }
        }
      }

      // --- draw: sky, ground rows with field lines, objects far to near, plane ---
      int hy = (int)(H * 0.42f + climb * 35);                               // nose up = horizon drops
      float camH = ph + CAM_UP, k = W * 0.45f;
      for (int y = 0; y < hy; y++) canvas.drawFastHLine(0, y, W, canvas.color565(min(255, 90 + y), min(255, 160 + y / 2), 255));
      canvas.fillCircle(40, 26, 13, TFT_YELLOW);
      for (int y = hy; y < H; y++) {
        float z = camH * k / (y - hy + 1);                                   // ground distance of this row
        bool stripe = fmodf(z * 1.2f + dist * 1.2f, 2.0f) < 1.0f;
        uint16_t c = z > FLY_FAR ? 0x6E3B : stripe ? 0x3DA6 : 0x2E05;       // haze far away
        canvas.drawFastHLine(0, y, W, c);
        float sc = k / z;
        for (int f = -6; f <= 6; f++) {                                      // field edges converge on the horizon
          int fx = (int)(W / 2 + (f * 0.9f - px) * sc);
          if (fx >= 0 && fx < W) canvas.drawFastHLine(fx, y, max(1, (int)(sc * 0.03f)), 0x1C83);
        }
      }
      int order[NO];
      for (int i = 0; i < NO; i++) order[i] = i;
      std::sort(order, order + NO, [&](int a, int b) { return obj[a].z > obj[b].z; });
      for (int i : order) {
        auto &o = obj[i];
        if (o.z < 0.7f || o.z > FLY_FAR + 8) continue;
        float sc = k * FLY_NEAR / o.z;
        int sx = (int)(W / 2 + (o.x - px) * sc), sy = (int)(hy + (camH - o.h) * sc);
        if (sx < -80 || sx > W + 80 || sy < -80 || sy > H + 80) continue;
        if (o.kind == 0) {
          int r = (int)(0.38f * sc), th = max(1, (int)(0.05f * sc));
          for (int t = 0; t < th; t++) canvas.drawCircle(sx, sy, r - t, o.done ? TFT_GREEN : TFT_ORANGE);
        } else if (o.kind == 1) {
          drawStar(sx, sy, max(2, (int)(0.12f * sc)), TFT_GOLD);
        } else if (o.kind == 2) {
          float flap = sinf(millis() / 90.0f + i) * 0.5f, s = 0.14f * sc;
          fillBar(sx - s * 0.5f, sy, s * 0.5f, max(1.0f, s * 0.12f), 0.4f + flap, 0x2104);
          fillBar(sx + s * 0.5f, sy, s * 0.5f, max(1.0f, s * 0.12f), -0.4f - flap, 0x2104);
        } else {
          int r = max(2, (int)(0.25f * sc));
          canvas.fillCircle(sx - r, sy, r, TFT_WHITE); canvas.fillCircle(sx + r, sy, r, TFT_WHITE);
          canvas.fillCircle(sx, sy - r / 2, r + r / 3, TFT_WHITE);
        }
      }
      bool blink = millis() < hurtUntil && (millis() / 100) % 2;
      if (!blink) drawPlane(W / 2, hy + (int)(CAM_UP * k / 1.1f), steer * 0.5f, climb);

      int score = (int)(dist * 2) + bonus;
      canvas.setFont(&fonts::FreeSansBold9pt7b);
      canvas.setTextDatum(top_left);
      canvas.setTextColor(TFT_WHITE);
      canvas.drawString(String(score), 6, 4);
      for (int i = 0; i < lives; i++) canvas.fillCircle(W - 12 - i * 16, 12, 5, TFT_RED);
      canvas.fillRect(W - 10, 30, 5, 60, 0x4208);                            // altitude bar
      canvas.fillRect(W - 10, 30 + (int)(60 * (1 - (ph - 0.15f) / 2.05f)), 5, 4, TFT_WHITE);
      canvas.pushSprite(0, 0);
      delay(10);
      if (lives == 0) {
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
        canvas.drawString(String("Rings: ") + rings + "   Best: " + best, W / 2, H / 2 + 30);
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
  canvas.drawString(big, W / 2, 105);  // just the letter, no word underneath
  canvas.setTextSize(1);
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
  drawPlane(x + 50, y + 56, -0.25f, 0);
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
  {"Tilt Maze", 0x9DB4F0, iconMaze, runMaze},
  {"Star Catcher", 0xA8D5B0, iconStars, runStars},
  {"Road Racer", 0xF5C38B, iconRace, runRace},
  {"Sky Flyer", 0x9ED8F5, iconPlane, runPlane},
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
