// ==== Caravane =======================================================================
// EcranTour.cpp — firmware CaravaneDemo, version 0.13.0 — dernière modification : 2026-12-12
// Auteur : Alexandre Phulpin (développement assisté par Claude)
// Dépôt : https://github.com/alphulpin/Caravane
// ====
// Écran e-paper de la tour (NM-EPD-420-BW), 400x300 noir et blanc.
// Mise en page : maquette « Bêta – heure, intérieur, historique » (canevas de la tour sur claude.ai) :
//   bandeau (titre, liaisons, LiPo) · heure et date · deux tuiles (température, humidité, avec
//   tendance sur 1 h et min/max sur 24 h) · historique 24 h à double axe (barres = température,
//   courbe = humidité).
// Bibliothèques : GxEPD2 (Jean-Marc Zingg), U8g2_for_Adafruit_GFX (olikraus).
#include "Ecran.h"

#if CARTE_TOUR

#include <SPI.h>
#include <GxEPD2_BW.h>
#include <U8g2_for_Adafruit_GFX.h>
#include "driver/gpio.h"

static GxEPD2_BW<GxEPD2_420_GYE042A87, GxEPD2_420_GYE042A87::HEIGHT> epd(
    GxEPD2_420_GYE042A87(EPD_CS, EPD_DC, EPD_RST, EPD_BUSY));
static U8G2_FOR_ADAFRUIT_GFX u8f;

// L'e-paper a déjà reçu une image depuis la mise sous tension : le rafraîchissement partiel est
// alors possible (la mémoire RTC n'est remise à zéro qu'à la mise sous tension ou au redémarrage).
RTC_DATA_ATTR static bool epdInitialise = false;

static const char* JOURS[] = { "dimanche", "lundi", "mardi", "mercredi", "jeudi", "vendredi", "samedi" };
static const char* MOIS[] = { "janvier", "février", "mars", "avril", "mai", "juin", "juillet",
                              "août", "septembre", "octobre", "novembre", "décembre" };
static const uint8_t BROCHES_VEILLE[] = { BROCHE_VEXT, (uint8_t)BROCHE_VBAT_CTRL, (uint8_t)BROCHE_LORA_EN,
                                          BROCHE_CODEC_EN, BROCHE_AMPLI_EN };

// ---------- Alimentation ----------

void Ecran::demarrer(bool) {
  for (uint8_t b : BROCHES_VEILLE) gpio_hold_dis((gpio_num_t)b);   // maintenues pendant la veille
  gpio_deep_sleep_hold_dis();
  for (uint8_t b : { BROCHE_CODEC_EN, BROCHE_AMPLI_EN }) { pinMode(b, OUTPUT); digitalWrite(b, LOW); }
  pinMode(BROCHE_VEXT, OUTPUT);
  digitalWrite(BROCHE_VEXT, VEXT_ACTIF);           // alimente l'AHT20
  delay(50);
  SPI.begin(EPD_SCK, -1, EPD_MOSI, EPD_CS);
  epd.epd2.selectSPI(SPI, SPISettings(4000000, MSBFIRST, SPI_MODE0));
  epd.init(0, !epdInitialise, 2, false);           // 0 : pas de diagnostic sur le port série
  epd.setRotation(0);
  u8f.begin(epd);
  _endormi = false;
  _demarre = true;
}

void Ecran::eteindre(bool garderRadio) {
  if (_demarre) epd.hibernate();                   // l'image reste affichée
  for (uint8_t b : BROCHES_VEILLE) {
    if (garderRadio && b == BROCHE_LORA_EN) continue;   // radio alimentée : elle écoute
    pinMode(b, OUTPUT);
    digitalWrite(b, b == BROCHE_VEXT ? !VEXT_ACTIF : LOW);
    gpio_hold_en((gpio_num_t)b);                   // garde l'état pendant la veille profonde
  }
  gpio_deep_sleep_hold_en();
  _demarre = false;                                // à redémarrer avant le prochain dessin
}

// ---------- Dessin ----------

static String virgule(float v, int dec) {
  char b[12];
  snprintf(b, sizeof b, "%.*f", dec, v);
  for (char* p = b; *p; p++) if (*p == '.') *p = ',';
  return String(b);
}

static void texteDroite(int xDroite, int y, const String& s) {
  u8f.drawUTF8(xDroite - u8f.getUTF8Width(s.c_str()), y, s.c_str());
}

static void fleche(int x, int y, int sens) {       // x, y : centre ; 2 = pas de flèche
  if (sens == 1) epd.fillTriangle(x - 6, y + 4, x + 6, y + 4, x, y - 5, GxEPD_BLACK);
  else if (sens == -1) epd.fillTriangle(x - 6, y - 4, x + 6, y - 4, x, y + 5, GxEPD_BLACK);
  else if (sens == 0) epd.fillTriangle(x - 5, y - 6, x - 5, y + 6, x + 6, y, GxEPD_BLACK);
}

static void minMax(const int16_t* h, int16_t& mn, int16_t& mx) {
  mn = INT16_MAX; mx = INT16_MIN;
  for (uint8_t i = 0; i < VUE_POINTS; i++) {
    if (h[i] == VUE_VIDE) continue;
    mn = min(mn, h[i]); mx = max(mx, h[i]);
  }
}

// +1 hausse, -1 baisse, 0 stable, 2 inconnu : mesure actuelle comparée à celle d'il y a 1 h
static int tendance(const int16_t* h, float actuel, float seuil) {
  int16_t v = h[VUE_POINTS - 5];
  if (v == VUE_VIDE || isnan(actuel)) return 2;
  float d = actuel - v / 10.0f;
  return d > seuil ? 1 : (d < -seuil ? -1 : 0);
}

static void tuile(int x, const char* titre, const String& val, const char* unite, int sens, const String& note) {
  const int y = 102, w = 191, h = 84;
  epd.drawRect(x, y, w, h, GxEPD_BLACK);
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

static void graphique(const VueTour& v) {
  const int X0 = 30, Y0 = 208, W = 334, H = 74, yBas = Y0 + H - 1;
  u8f.setFont(u8g2_font_helvB08_tf);
  u8f.drawUTF8(6, 201, "HISTORIQUE · 24 H");
  u8f.setFont(u8g2_font_helvR08_tf);
  epd.fillRect(258, 194, 8, 8, GxEPD_BLACK);
  u8f.drawUTF8(269, 201, "Température");
  epd.fillRect(330, 197, 12, 2, GxEPD_BLACK);
  u8f.drawUTF8(345, 201, "Humidité");
  epd.drawLine(X0, Y0, X0, yBas, GxEPD_BLACK);
  epd.drawLine(X0 + W - 1, Y0, X0 + W - 1, yBas, GxEPD_BLACK);
  epd.drawLine(X0, yBas, X0 + W - 1, yBas, GxEPD_BLACK);

  int16_t tMin, tMax, hMin, hMax;
  minMax(v.histT, tMin, tMax);
  minMax(v.histH, hMin, hMax);
  if (tMax == INT16_MIN) {
    u8f.drawUTF8(X0 + 60, Y0 + 40, "Historique en cours de constitution…");
    return;
  }
  // Échelles automatiques : au moins 4 °C et 20 % d'amplitude
  int tLo = (int)floorf(tMin / 10.0f - 0.5f), tHi = (int)ceilf(tMax / 10.0f + 0.5f);
  while (tHi - tLo < 4) { tLo--; tHi++; }
  if ((tHi - tLo) % 2) tHi++;
  int hLo = 40, hHi = 60;
  if (hMax != INT16_MIN) {
    hLo = (int)floorf(hMin / 100.0f) * 10; hHi = (int)ceilf(hMax / 100.0f) * 10;
    while (hHi - hLo < 20) { hLo = max(0, hLo - 10); hHi = min(100, hHi + 10); }
  }
  auto yT = [&](int16_t t) { return yBas - (int)lroundf((t / 10.0f - tLo) / (tHi - tLo) * (H - 2)); };
  auto yH = [&](int16_t h) { return yBas - (int)lroundf((h / 10.0f - hLo) / (float)(hHi - hLo) * (H - 2)); };
  auto xG = [&](int i) { return X0 + 1 + (i * (W - 2)) / VUE_POINTS; };

  for (int i = 0; i < VUE_POINTS; i++) {           // barres de température
    if (v.histT[i] == VUE_VIDE) continue;
    int x = xG(i), w = max(1, xG(i + 1) - x - 1), y = max(Y0, yT(v.histT[i]));
    epd.fillRect(x, y, w, yBas - y, GxEPD_BLACK);
  }
  for (int passe = 0; passe < 2; passe++) {        // courbe d'humidité : liseré blanc, puis trait noir
    int px = -1, py = 0;
    for (int i = 0; i < VUE_POINTS; i++) {
      if (v.histH[i] == VUE_VIDE) { px = -1; continue; }
      int x = (xG(i) + xG(i + 1)) / 2, y = constrain(yH(v.histH[i]), Y0, yBas);
      if (px >= 0) {
        if (passe == 0) {
          for (int d = -2; d <= 2; d++) {
            epd.drawLine(px, py + d, x, y + d, GxEPD_WHITE);
            epd.drawLine(px + d, py, x + d, y, GxEPD_WHITE);
          }
        } else {
          epd.drawLine(px, py, x, y, GxEPD_BLACK);
          epd.drawLine(px, py + 1, x, y + 1, GxEPD_BLACK);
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
  u8f.drawUTF8(X0 + W / 2 - u8f.getUTF8Width("-12 h") / 2, 294, "-12 h");
  texteDroite(X0 + W, 294, "maint.");
}

static void dessiner(const VueTour& v) {
  epd.fillScreen(GxEPD_WHITE);
  u8f.setFontMode(1);

  // Bandeau
  epd.fillRect(0, 0, 400, 20, GxEPD_BLACK);
  u8f.setForegroundColor(GxEPD_WHITE);
  u8f.setBackgroundColor(GxEPD_BLACK);
  u8f.setFont(u8g2_font_helvB08_tf);
  u8f.drawUTF8(6, 14, v.titre.c_str());
  texteDroite(394, 14, v.etat);
  u8f.setForegroundColor(GxEPD_BLACK);
  u8f.setBackgroundColor(GxEPD_WHITE);

  // Heure et date
  if (v.heureValide) {
    struct tm t;
    gmtime_r(&v.heureLocale, &t);                  // heureLocale est déjà décalée du fuseau
    char hm[6];
    snprintf(hm, sizeof hm, "%02d:%02d", t.tm_hour, t.tm_min);
    u8f.setFont(u8g2_font_logisoso46_tn);
    u8f.drawUTF8(8, 82, hm);
    u8f.setFont(u8g2_font_helvB14_tf);
    texteDroite(390, 50, JOURS[t.tm_wday]);
    u8f.setFont(u8g2_font_helvR14_tf);
    texteDroite(390, 70, String(t.tm_mday) + " " + MOIS[t.tm_mon] + " " + String(t.tm_year + 1900));
  } else {
    u8f.setFont(u8g2_font_logisoso46_tn);
    u8f.drawUTF8(8, 82, "--:--");
    u8f.setFont(u8g2_font_helvB14_tf);
    texteDroite(390, 50, "heure non réglée");
    u8f.setFont(u8g2_font_helvR10_tf);
    texteDroite(390, 70, "LoRa ou téléphone");
  }
  u8f.setFont(u8g2_font_helvR08_tf);
  texteDroite(390, 88, v.origineHeure);
  epd.drawLine(6, 96, 393, 96, GxEPD_BLACK);

  // Tuiles
  int16_t tMin, tMax, hMin, hMax;
  minMax(v.histT, tMin, tMax);
  minMax(v.histH, hMin, hMax);
  String nT = tMax == INT16_MIN ? String("min / max : en attente")
            : "min " + virgule(tMin / 10.0f, 1) + " · max " + virgule(tMax / 10.0f, 1) + " (24 h)";
  String nH = hMax == INT16_MIN ? String("min / max : en attente")
            : "min " + String((int)lroundf(hMin / 10.0f)) + " · max " + String((int)lroundf(hMax / 10.0f)) + " (24 h)";
  tuile(6, "Température", isnan(v.temp) ? String("--") : virgule(v.temp, 1), "°C", tendance(v.histT, v.temp, 0.3f), nT);
  tuile(203, "Humidité", isnan(v.hum) ? String("--") : String((int)lroundf(v.hum)), "%", tendance(v.histH, v.hum, 2.0f), nH);

  graphique(v);
}

void Ecran::afficherTour(const VueTour& v, bool complet) {
  if (!_demarre) return;
  if (complet || !epdInitialise) epd.setFullWindow();
  else epd.setPartialWindow(0, 0, epd.width(), epd.height());
  epd.firstPage();
  do { dessiner(v); } while (epd.nextPage());
  epdInitialise = true;
}

#endif
