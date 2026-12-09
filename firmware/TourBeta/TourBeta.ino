/*
  Tour de contrôle caravane — programme bêta 0.1
  ------------------------------------------------
  Carte : RockBase NM-EPD-420-BW (ESP32-S3R8, e-paper 4,2" GYE042A87 400x300, capteur AHT20)

  Ce que fait cette version :
    - se réveille chaque minute (veille profonde entre deux réveils) ;
    - mesure température et humidité intérieures (AHT20) et la tension de la LiPo ;
    - garde un historique de 24 h en mémoire RTC (un point toutes les 15 min) ;
    - affiche l'heure, la date, deux tuiles avec tendance et min/max, et un graphique
      double axe (température en barres, humidité en courbe) ;
    - met l'heure à l'heure par NTP si un Wi-Fi est configuré (au démarrage puis une fois
      par jour), sinon reprend l'heure de compilation ;
    - bouton BOOT : réveil immédiat avec rafraîchissement complet.

  Réglages IDE Arduino (menu Outils) :
    Carte : "ESP32S3 Dev Module" · Flash Size : 16MB · Partition : une option 16MB
    PSRAM : "OPI PSRAM" · USB CDC On Boot : "Enabled"

  Bibliothèques (Gestionnaire de bibliothèques) :
    GxEPD2 (Jean-Marc Zingg) · U8g2_for_Adafruit_GFX (olikraus) · Adafruit AHTX0
    (+ dépendances proposées : Adafruit GFX, Adafruit BusIO, Adafruit Unified Sensor)

  Avant de compiler : copier secrets.h.exemple en secrets.h et le remplir.
*/

#include <Arduino.h>
#include <SPI.h>
#include <Wire.h>
#include <WiFi.h>
#include <time.h>
#include <sys/time.h>
#include "esp_sleep.h"
#include "esp_sntp.h"
#include "driver/gpio.h"
#include <GxEPD2_BW.h>
#include <U8g2_for_Adafruit_GFX.h>
#include <Adafruit_AHTX0.h>
#include "secrets.h"

#define VERSION "beta 0.1"

// ---------------------------------------------------------------- brochage NM-EPD-420
constexpr int PIN_EPD_SCK = 2, PIN_EPD_MOSI = 1, PIN_EPD_CS = 46;
constexpr int PIN_EPD_DC = 4, PIN_EPD_RST = 5, PIN_EPD_BUSY = 6;
constexpr int PIN_SDA = 39, PIN_SCL = 38;
constexpr int PIN_TEMP_EN = 40;      // alimentation AHT20, HIGH = allumé
constexpr int PIN_BATT_ADC = 3;      // pont diviseur 2:1
constexpr int PIN_BATT_EN = 43;      // HIGH = pont de mesure actif
constexpr int PIN_LORA_EN = 47;      // radio, éteinte dans cette version
constexpr int PIN_CODEC_EN = 44;     // audio, éteint
constexpr int PIN_PA_EN = 41;        // ampli audio, éteint
constexpr gpio_num_t PIN_BOOT = GPIO_NUM_0;   // bouton BOOT, actif à l'état bas

// ---------------------------------------------------------------- réglages
constexpr int HIST_N = 96;           // 96 points = 24 h
constexpr int HIST_STEP_MIN = 15;    // un point toutes les 15 min
constexpr int16_t NO_DATA = INT16_MIN;
constexpr uint32_t NTP_PERIOD_S = 24UL * 3600UL;
const char *TZ_PARIS = "CET-1CEST,M3.5.0,M10.5.0/3";

// ---------------------------------------------------------------- mémoire conservée en veille
RTC_DATA_ATTR uint32_t bootCount = 0;
RTC_DATA_ATTR int16_t histT[HIST_N];   // °C x10, du plus ancien au plus récent (anneau)
RTC_DATA_ATTR int16_t histH[HIST_N];   // % x10
RTC_DATA_ATTR int histHead = 0;        // prochaine case à écrire
RTC_DATA_ATTR int32_t lastHistSlot = -1;
RTC_DATA_ATTR time_t lastNtpSync = 0;      // dernière synchro réussie
RTC_DATA_ATTR time_t lastNtpAttempt = 0;   // dernière tentative
RTC_DATA_ATTR bool timeFromNtp = false;

// ---------------------------------------------------------------- objets
GxEPD2_BW<GxEPD2_420_GYE042A87, GxEPD2_420_GYE042A87::HEIGHT> display(
    GxEPD2_420_GYE042A87(PIN_EPD_CS, PIN_EPD_DC, PIN_EPD_RST, PIN_EPD_BUSY));
U8G2_FOR_ADAFRUIT_GFX u8f;
Adafruit_AHTX0 aht;

struct Mesure {
  bool ok = false;
  float temp = NAN, hum = NAN, vbat = NAN;
};

const char *JOURS[] = {"dimanche", "lundi", "mardi", "mercredi", "jeudi", "vendredi", "samedi"};
const char *MOIS[] = {"janvier", "février", "mars", "avril", "mai", "juin", "juillet",
                      "août", "septembre", "octobre", "novembre", "décembre"};

// ================================================================ heure
bool heureValide() { return time(nullptr) > 1700000000; }

// Heure de compilation, en secours quand aucun Wi-Fi n'est disponible.
void heureDeCompilation() {
  const char *noms = "JanFebMarAprMayJunJulAugSepOctNovDec";
  char m[4] = {0};
  int j, a, h, mi, s;
  sscanf(__DATE__, "%3s %d %d", m, &j, &a);
  sscanf(__TIME__, "%d:%d:%d", &h, &mi, &s);
  struct tm t = {};
  t.tm_year = a - 1900;
  t.tm_mon = (strstr(noms, m) - noms) / 3;
  t.tm_mday = j;
  t.tm_hour = h; t.tm_min = mi; t.tm_sec = s;
  t.tm_isdst = -1;
  timeval tv = {mktime(&t), 0};
  settimeofday(&tv, nullptr);
  timeFromNtp = false;
}

bool synchroNtp() {
  if (strlen(WIFI_SSID) == 0) return false;
  WiFi.mode(WIFI_STA);
  WiFi.begin(WIFI_SSID, WIFI_PASS);
  uint32_t t0 = millis();
  while (WiFi.status() != WL_CONNECTED && millis() - t0 < 8000) delay(100);
  bool ok = false;
  if (WiFi.status() == WL_CONNECTED) {
    configTzTime(TZ_PARIS, "pool.ntp.org", "time.google.com");
    t0 = millis();
    while (sntp_get_sync_status() != SNTP_SYNC_STATUS_COMPLETED && millis() - t0 < 6000) delay(100);
    ok = sntp_get_sync_status() == SNTP_SYNC_STATUS_COMPLETED;
  }
  WiFi.disconnect(true);
  WiFi.mode(WIFI_OFF);
  if (ok) { lastNtpSync = time(nullptr); timeFromNtp = true; }
  Serial.printf("NTP : %s\n", ok ? "synchronisé" : "échec");
  return ok;
}

// ================================================================ mesures
Mesure mesurer() {
  Mesure m;
  pinMode(PIN_TEMP_EN, OUTPUT);
  digitalWrite(PIN_TEMP_EN, HIGH);
  delay(40);                                  // démarrage de l'AHT20
  Wire.begin(PIN_SDA, PIN_SCL);
  if (aht.begin(&Wire)) {
    sensors_event_t h, t;
    aht.getEvent(&h, &t);
    m.temp = t.temperature;
    m.hum = h.relative_humidity;
    m.ok = true;
  } else {
    Serial.println("AHT20 absent");
  }
  Wire.end();
  digitalWrite(PIN_TEMP_EN, LOW);

  pinMode(PIN_BATT_EN, OUTPUT);
  digitalWrite(PIN_BATT_EN, HIGH);
  delay(5);
  uint32_t s = 0;
  for (int i = 0; i < 16; i++) s += analogReadMilliVolts(PIN_BATT_ADC);
  digitalWrite(PIN_BATT_EN, LOW);
  m.vbat = s / 16.0f * 2.0f / 1000.0f;       // pont 2:1
  return m;
}

int pourcentBatterie(float v) {
  if (v >= 4.15f) return 100;
  if (v <= 3.30f) return 0;
  return (int)((v - 3.30f) / (4.15f - 3.30f) * 100.0f);
}

// ================================================================ historique
void ajouterPoint(int16_t t, int16_t h) {
  histT[histHead] = t;
  histH[histHead] = h;
  histHead = (histHead + 1) % HIST_N;
}

// i = 0 : point le plus ancien ; i = HIST_N - 1 : le plus récent
int16_t lireT(int i) { return histT[(histHead + i) % HIST_N]; }
int16_t lireH(int i) { return histH[(histHead + i) % HIST_N]; }

void enregistrer(const Mesure &m) {
  if (!m.ok) return;
  int32_t creneau = time(nullptr) / (HIST_STEP_MIN * 60);
  if (creneau == lastHistSlot) return;
  if (lastHistSlot >= 0 && creneau > lastHistSlot) {
    int trous = min<int32_t>(creneau - lastHistSlot - 1, HIST_N);
    for (int i = 0; i < trous; i++) ajouterPoint(NO_DATA, NO_DATA);   // créneaux manqués
  }
  ajouterPoint((int16_t)lroundf(m.temp * 10), (int16_t)lroundf(m.hum * 10));
  lastHistSlot = creneau;
}

void minMax(int16_t (*lire)(int), int16_t &mn, int16_t &mx) {
  mn = INT16_MAX; mx = INT16_MIN;
  for (int i = 0; i < HIST_N; i++) {
    int16_t v = lire(i);
    if (v == NO_DATA) continue;
    mn = min(mn, v); mx = max(mx, v);
  }
}

// +1 hausse, -1 baisse, 0 stable, 2 inconnu (comparaison avec il y a 1 h)
int tendance(int16_t (*lire)(int), float actuel, float seuil) {
  int16_t v = lire(HIST_N - 1 - 60 / HIST_STEP_MIN);
  if (v == NO_DATA || isnan(actuel)) return 2;
  float d = actuel - v / 10.0f;
  if (d > seuil) return 1;
  if (d < -seuil) return -1;
  return 0;
}

// ================================================================ dessin
String virgule(float v, int dec) {
  char b[12];
  snprintf(b, sizeof b, "%.*f", dec, v);
  for (char *p = b; *p; p++) if (*p == '.') *p = ',';
  return String(b);
}

void texteDroite(int xDroite, int y, const String &s) {
  u8f.drawUTF8(xDroite - u8f.getUTF8Width(s.c_str()), y, s.c_str());
}

void fleche(int x, int y, int sens) {        // x, y : centre
  if (sens == 1) display.fillTriangle(x - 6, y + 4, x + 6, y + 4, x, y - 5, GxEPD_BLACK);
  else if (sens == -1) display.fillTriangle(x - 6, y - 4, x + 6, y - 4, x, y + 5, GxEPD_BLACK);
  else if (sens == 0) display.fillTriangle(x - 5, y - 6, x - 5, y + 6, x + 6, y, GxEPD_BLACK);
}

void ligneEpaisse(int x0, int y0, int x1, int y1, uint16_t c, int demi) {
  for (int d = -demi; d <= demi; d++) {
    display.drawLine(x0, y0 + d, x1, y1 + d, c);
    display.drawLine(x0 + d, y0, x1 + d, y1, c);
  }
}

void dessinerTuile(int x, const char *titre, const String &val, const char *unite,
                   int sens, const String &note) {
  const int y = 102, w = 191, h = 84;
  display.drawRect(x, y, w, h, GxEPD_BLACK);
  u8f.setFont(u8g2_font_helvB10_tf);
  u8f.drawUTF8(x + 6, y + 15, titre);
  fleche(x + w - 14, y + 10, sens);
  u8f.setFont(u8g2_font_logisoso32_tf);
  u8f.drawUTF8(x + 6, y + 60, val.c_str());
  int wv = u8f.getUTF8Width(val.c_str());
  u8f.setFont(u8g2_font_helvB12_tf);
  u8f.drawUTF8(x + 10 + wv, y + 60, unite);
  u8f.setFont(u8g2_font_helvR08_tf);
  u8f.drawUTF8(x + 6, y + 78, note.c_str());
}

void dessinerGraphique() {
  const int X0 = 30, Y0 = 208, W = 334, H = 74;   // cadre du tracé
  const int yBas = Y0 + H - 1;

  u8f.setFont(u8g2_font_helvB08_tf);
  u8f.drawUTF8(6, 201, "HISTORIQUE · 24 H");
  u8f.setFont(u8g2_font_helvR08_tf);
  display.fillRect(258, 194, 8, 8, GxEPD_BLACK);
  u8f.drawUTF8(269, 201, "Température");
  display.fillRect(330, 197, 12, 2, GxEPD_BLACK);
  u8f.drawUTF8(345, 201, "Humidité");

  display.drawLine(X0, Y0, X0, yBas, GxEPD_BLACK);
  display.drawLine(X0 + W - 1, Y0, X0 + W - 1, yBas, GxEPD_BLACK);
  display.drawLine(X0, yBas, X0 + W - 1, yBas, GxEPD_BLACK);

  int16_t tMin, tMax, hMin, hMax;
  minMax(lireT, tMin, tMax);
  minMax(lireH, hMin, hMax);
  if (tMax == INT16_MIN) {
    u8f.drawUTF8(X0 + 60, Y0 + 40, "Historique en cours de constitution…");
    return;
  }
  // Échelles automatiques : au moins 4 °C et 20 % d'amplitude
  int tLo = (int)floorf(tMin / 10.0f - 0.5f), tHi = (int)ceilf(tMax / 10.0f + 0.5f);
  while (tHi - tLo < 4) { tLo--; tHi++; }
  if ((tHi - tLo) % 2) tHi++;
  int hLo = (int)floorf(hMin / 100.0f) * 10, hHi = (int)ceilf(hMax / 100.0f) * 10;
  while (hHi - hLo < 20) { hLo = max(0, hLo - 10); hHi = min(100, hHi + 10); }

  auto yT = [&](int16_t v) { return yBas - (int)lroundf((v / 10.0f - tLo) / (tHi - tLo) * (H - 2)); };
  auto yH = [&](int16_t v) { return yBas - (int)lroundf((v / 10.0f - hLo) / (float)(hHi - hLo) * (H - 2)); };
  auto xG = [&](int i) { return X0 + 1 + (i * (W - 2)) / HIST_N; };

  for (int i = 0; i < HIST_N; i++) {               // barres de température
    int16_t v = lireT(i);
    if (v == NO_DATA) continue;
    int x = xG(i), w = max(1, xG(i + 1) - x - 1), y = max(Y0, yT(v));
    display.fillRect(x, y, w, yBas - y, GxEPD_BLACK);
  }
  for (int pass = 0; pass < 2; pass++) {           // courbe d'humidité : liseré blanc puis noir
    int px = -1, py = 0;
    for (int i = 0; i < HIST_N; i++) {
      int16_t v = lireH(i);
      if (v == NO_DATA) { px = -1; continue; }
      int x = (xG(i) + xG(i + 1)) / 2, y = constrain(yH(v), Y0, yBas);
      if (px >= 0) {
        if (pass == 0) {
          ligneEpaisse(px, py, x, y, GxEPD_WHITE, 2);
        } else {
          display.drawLine(px, py, x, y, GxEPD_BLACK);
          display.drawLine(px, py + 1, x, y + 1, GxEPD_BLACK);
        }
      }
      px = x; py = y;
    }
  }

  u8f.setFont(u8g2_font_helvR08_tf);
  texteDroite(X0 - 4, Y0 + 7, String(tHi) + "°");
  texteDroite(X0 - 4, Y0 + H / 2 + 3, String((tHi + tLo) / 2) + "°");
  texteDroite(X0 - 4, yBas, String(tLo) + "°");
  u8f.drawUTF8(X0 + W + 3, Y0 + 7, (String(hHi) + " %").c_str());
  u8f.drawUTF8(X0 + W + 3, Y0 + H / 2 + 3, (String((hHi + hLo) / 2) + " %").c_str());
  u8f.drawUTF8(X0 + W + 3, yBas, (String(hLo) + " %").c_str());
  u8f.drawUTF8(X0, 294, "-24 h");
  String mid = "-12 h";
  u8f.drawUTF8(X0 + W / 2 - u8f.getUTF8Width(mid.c_str()) / 2, 294, mid.c_str());
  texteDroite(X0 + W, 294, "maint.");
}

void dessinerEcran(const Mesure &m) {
  time_t now = time(nullptr);
  struct tm lt;
  localtime_r(&now, &lt);

  display.fillScreen(GxEPD_WHITE);
  u8f.setFontMode(1);

  // Bandeau
  display.fillRect(0, 0, 400, 20, GxEPD_BLACK);
  u8f.setForegroundColor(GxEPD_WHITE);
  u8f.setBackgroundColor(GxEPD_BLACK);
  u8f.setFont(u8g2_font_helvB08_tf);
  u8f.drawUTF8(6, 14, "TOUR DE CONTRÔLE · INTÉRIEUR");
  String bat = m.vbat > 4.35f ? String("USB") :
               "LiPo " + virgule(m.vbat, 2) + " V · " + String(pourcentBatterie(m.vbat)) + " %";
  texteDroite(394, 14, bat);
  u8f.setForegroundColor(GxEPD_BLACK);
  u8f.setBackgroundColor(GxEPD_WHITE);

  // Heure et date
  char hm[6];
  snprintf(hm, sizeof hm, "%02d:%02d", lt.tm_hour, lt.tm_min);
  u8f.setFont(u8g2_font_logisoso46_tn);
  u8f.drawUTF8(8, 82, hm);
  u8f.setFont(u8g2_font_helvB14_tf);
  texteDroite(390, 50, JOURS[lt.tm_wday]);
  u8f.setFont(u8g2_font_helvR14_tf);
  texteDroite(390, 70, String(lt.tm_mday) + " " + MOIS[lt.tm_mon] + " " + String(lt.tm_year + 1900));
  u8f.setFont(u8g2_font_helvR08_tf);
  String src;
  if (timeFromNtp) {
    struct tm st;
    localtime_r(&lastNtpSync, &st);
    char b[32];
    snprintf(b, sizeof b, "heure : NTP %02d:%02d", st.tm_hour, st.tm_min);
    src = b;
  } else {
    src = "heure : compilation";
  }
  texteDroite(390, 88, src);
  display.drawLine(6, 96, 393, 96, GxEPD_BLACK);

  // Tuiles
  int16_t tMin, tMax, hMin, hMax;
  minMax(lireT, tMin, tMax);
  minMax(lireH, hMin, hMax);
  String nT = tMax == INT16_MIN ? String("min / max : en attente")
            : "min " + virgule(tMin / 10.0f, 1) + " · max " + virgule(tMax / 10.0f, 1) + " (24 h)";
  String nH = hMax == INT16_MIN ? String("min / max : en attente")
            : "min " + String((int)lroundf(hMin / 10.0f)) + " · max " + String((int)lroundf(hMax / 10.0f)) + " (24 h)";
  dessinerTuile(6, "Température", m.ok ? virgule(m.temp, 1) : String("--"), "°C",
                tendance(lireT, m.temp, 0.3f), nT);
  dessinerTuile(203, "Humidité", m.ok ? String((int)lroundf(m.hum)) : String("--"), "%",
                tendance(lireH, m.hum, 2.0f), nH);

  dessinerGraphique();
}

// ================================================================ veille
void libererBroches() {
  const int broches[] = {PIN_TEMP_EN, PIN_BATT_EN, PIN_LORA_EN, PIN_CODEC_EN, PIN_PA_EN};
  for (int p : broches) gpio_hold_dis((gpio_num_t)p);
  gpio_deep_sleep_hold_dis();
}

void dormir() {
  const int broches[] = {PIN_TEMP_EN, PIN_BATT_EN, PIN_LORA_EN, PIN_CODEC_EN, PIN_PA_EN};
  for (int p : broches) {
    pinMode(p, OUTPUT);
    digitalWrite(p, LOW);
    gpio_hold_en((gpio_num_t)p);           // reste à l'état bas pendant la veille
  }
  gpio_deep_sleep_hold_en();

  time_t now = time(nullptr);
  int s = 60 - (now % 60);                 // réveil au début de la minute suivante
  if (s < 5) s += 60;
  esp_sleep_enable_timer_wakeup((uint64_t)s * 1000000ULL);
  esp_sleep_enable_ext0_wakeup(PIN_BOOT, 0);
  Serial.printf("Veille %d s\n", s);
  Serial.flush();
  esp_deep_sleep_start();
}

// ================================================================ programme principal
void setup() {
  esp_sleep_wakeup_cause_t cause = esp_sleep_get_wakeup_cause();
  bool demarrageAFroid = (cause == ESP_SLEEP_WAKEUP_UNDEFINED);
  bool bouton = (cause == ESP_SLEEP_WAKEUP_EXT0);

  libererBroches();
  Serial.begin(115200);
  if (demarrageAFroid) delay(1500);        // laisse le temps d'ouvrir le moniteur série
  setenv("TZ", TZ_PARIS, 1);
  tzset();
  bootCount++;
  Serial.printf("\nTour %s — réveil n°%lu (cause %d)\n", VERSION, (unsigned long)bootCount, (int)cause);

  if (demarrageAFroid) {
    for (int i = 0; i < HIST_N; i++) { histT[i] = NO_DATA; histH[i] = NO_DATA; }
    histHead = 0;
    lastHistSlot = -1;
    timeFromNtp = false;
    if (!synchroNtp()) heureDeCompilation();
    lastNtpAttempt = time(nullptr);
  } else if (time(nullptr) - lastNtpAttempt > (time_t)NTP_PERIOD_S) {
    synchroNtp();                          // une tentative par jour au plus
    lastNtpAttempt = time(nullptr);
  }

  Mesure m = mesurer();
  Serial.printf("T = %.1f °C  H = %.0f %%  Vbat = %.2f V\n", m.temp, m.hum, m.vbat);
  enregistrer(m);

  // Écran : rafraîchissement complet au démarrage, sur bouton et à chaque heure pile
  struct tm lt;
  time_t now = time(nullptr);
  localtime_r(&now, &lt);
  bool complet = demarrageAFroid || bouton || lt.tm_min == 0;

  SPI.begin(PIN_EPD_SCK, -1, PIN_EPD_MOSI, PIN_EPD_CS);
  display.epd2.selectSPI(SPI, SPISettings(4000000, MSBFIRST, SPI_MODE0));
  display.init(115200, demarrageAFroid, 2, false);
  display.setRotation(0);
  u8f.begin(display);
  if (complet) display.setFullWindow();
  else display.setPartialWindow(0, 0, display.width(), display.height());
  display.firstPage();
  do { dessinerEcran(m); } while (display.nextPage());
  display.hibernate();

  if (bouton) while (digitalRead(PIN_BOOT) == LOW) delay(10);   // attendre le relâchement
  dormir();
}

void loop() {}   // jamais atteint : tout se passe dans setup() puis veille
