// ==== Caravane =======================================================================
// EcranTour.cpp — firmware CaravaneDemo, version 0.19.0 — dernière modification : 2026-12-27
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
#include "esp_sleep.h"
#include "Energie.h"

static GxEPD2_BW<GxEPD2_420_GYE042A87, GxEPD2_420_GYE042A87::HEIGHT> epd(
    GxEPD2_420_GYE042A87(EPD_CS, EPD_DC, EPD_RST, EPD_BUSY));
static U8G2_FOR_ADAFRUIT_GFX u8f;

// L'e-paper a déjà reçu une image depuis la mise sous tension : le rafraîchissement partiel est
// alors possible (la mémoire RTC n'est remise à zéro qu'à la mise sous tension ou au redémarrage).
RTC_DATA_ATTR static bool epdInitialise = false;

// Attente de l'e-paper (appelée par GxEPD2 tant que BUSY est haut) : veille légère jusqu'à ce que
// BUSY retombe (100 ms au plus, GxEPD2 vérifie ensuite lui-même)
static bool sommeilEpd = false;
static void attenteEpd(const void*) {
  if (!sommeilEpd) { delay(1); return; }
  float avant = Energie::fondActuel();
  Energie::courant(I_VEILLE);
  gpio_wakeup_enable((gpio_num_t)EPD_BUSY, GPIO_INTR_LOW_LEVEL);
  esp_sleep_enable_gpio_wakeup();
  esp_sleep_enable_timer_wakeup(100000);
  esp_light_sleep_start();
  esp_sleep_disable_wakeup_source(ESP_SLEEP_WAKEUP_TIMER);
  esp_sleep_disable_wakeup_source(ESP_SLEEP_WAKEUP_GPIO);
  gpio_wakeup_disable((gpio_num_t)EPD_BUSY);
  Energie::courant(avant);
}
void Ecran::permettreSommeil(bool oui) { sommeilEpd = oui; }

static const char* JOURS[] = { "dimanche", "lundi", "mardi", "mercredi", "jeudi", "vendredi", "samedi" };
static const char* MOIS[] = { "janvier", "février", "mars", "avril", "mai", "juin", "juillet",
                              "août", "septembre", "octobre", "novembre", "décembre" };
static const uint8_t BROCHES_VEILLE[] = { BROCHE_VEXT, (uint8_t)BROCHE_VBAT_CTRL, (uint8_t)BROCHE_LORA_EN,
                                          BROCHE_CODEC_EN, BROCHE_AMPLI_EN };

// ---------- Alimentation ----------

void Ecran::alimenterCapteurs() {
  for (uint8_t b : BROCHES_VEILLE) gpio_hold_dis((gpio_num_t)b);   // maintenues pendant la veille
  gpio_deep_sleep_hold_dis();
  for (uint8_t b : { BROCHE_CODEC_EN, BROCHE_AMPLI_EN }) { pinMode(b, OUTPUT); digitalWrite(b, LOW); }
  if (_capteurs) return;
  pinMode(BROCHE_VEXT, OUTPUT);
  digitalWrite(BROCHE_VEXT, VEXT_ACTIF);           // alimente l'AHT20
  delay(50);
  _capteurs = true;
}

void Ecran::couperCapteurs() {
  if (!_capteurs) return;
  digitalWrite(BROCHE_VEXT, !VEXT_ACTIF);
  _capteurs = false;
}

// L'e-paper n'a besoin que de son bus SPI : sans capteurs, aucune broche maintenue n'est touchée
// (l'AHT20, la mesure de la batterie, l'audio et la radio restent coupés)
void Ecran::demarrer(bool, bool capteurs) {
  if (capteurs) alimenterCapteurs();
  SPI.begin(EPD_SCK, -1, EPD_MOSI, EPD_CS);
  epd.epd2.selectSPI(SPI, SPISettings(4000000, MSBFIRST, SPI_MODE0));
  epd.init(0, !epdInitialise, 2, false);           // 0 : pas de diagnostic sur le port série
  epd.epd2.setBusyCallback(attenteEpd);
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
  _capteurs = false;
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

static bool minMax(const Historique& h, int16_t& mn, int16_t& mx) {
  mn = INT16_MAX; mx = INT16_MIN;
  for (uint8_t i = 0; i < VUE_POINTS; i++) {
    if (h.v[i] == VUE_VIDE) continue;
    mn = min(mn, h.v[i]); mx = max(mx, h.v[i]);
  }
  return mx != INT16_MIN;
}

// +1 hausse, -1 baisse, 0 stable, 2 inconnu : mesure actuelle comparée à celle d'il y a 1 h
static int tendance(const Historique& h, float actuel, float seuil) {
  int16_t v = VUE_VIDE;
  for (int i = VUE_POINTS - 5; i >= VUE_POINTS - 8 && v == VUE_VIDE; i--) v = h.v[i];
  if (v == VUE_VIDE || isnan(actuel)) return 2;
  float d = actuel - v / 10.0f;
  return d > seuil ? 1 : (d < -seuil ? -1 : 0);
}

static String noteMinMax(const Historique& h, int dec) {
  int16_t mn, mx;
  if (!minMax(h, mn, mx)) return "min / max : en attente";
  return dec ? "min " + virgule(mn / 10.0f, 1) + " · max " + virgule(mx / 10.0f, 1)
             : "min " + String((int)lroundf(mn / 10.0f)) + " · max " + String((int)lroundf(mx / 10.0f));
}

// Échelle d'un graphique, en unités entières : multiple de « pas », amplitude au moins « ampMin »
struct Echelle { int lo, hi; };
static Echelle echelle(const Historique& h, int pas, int ampMin, int plancher, int plafond) {
  int16_t mn, mx;
  if (!minMax(h, mn, mx)) return { plancher, plancher + ampMin };
  int lo = (int)floorf(mn / 10.0f / pas) * pas, hi = (int)ceilf(mx / 10.0f / pas) * pas;
  while (hi - lo < ampMin) { lo -= pas; hi += pas; }
  if (lo < plancher) { hi += plancher - lo; lo = plancher; }
  if (hi > plafond) { lo = max(plancher, lo - (hi - plafond)); hi = plafond; }
  return { lo, hi };
}
static Echelle echelleT(const Historique& h) { return echelle(h, 1, 4, -40, 80); }
static Echelle echelleH(const Historique& h) { return echelle(h, 10, 20, 0, 100); }
static Echelle echelleP(const Historique& h) { return echelle(h, 5, 10, 900, 1100); }

static int xG(int X0, int W, int i) { return X0 + 1 + (i * (W - 2)) / VUE_POINTS; }
static int yE(int Y0, int H, Echelle e, int16_t v) {
  int yBas = Y0 + H - 1;
  return constrain(yBas - (int)lroundf((v / 10.0f - e.lo) / (float)(e.hi - e.lo) * (H - 2)), Y0, yBas);
}

static void cadre(int X0, int Y0, int W, int H, bool droite) {
  int yBas = Y0 + H - 1;
  epd.drawLine(X0, Y0, X0, yBas, GxEPD_BLACK);
  if (droite) epd.drawLine(X0 + W - 1, Y0, X0 + W - 1, yBas, GxEPD_BLACK);
  epd.drawLine(X0, yBas, X0 + W - 1, yBas, GxEPD_BLACK);
}

static void barres(const Historique& h, int X0, int Y0, int W, int H, Echelle e) {
  int yBas = Y0 + H - 1;
  for (int i = 0; i < VUE_POINTS; i++) {
    if (h.v[i] == VUE_VIDE) continue;
    int x = xG(X0, W, i), w = max(1, xG(X0, W, i + 1) - x - 1), y = yE(Y0, H, e, h.v[i]);
    epd.fillRect(x, y, w, max(1, yBas - y), GxEPD_BLACK);
  }
}

// Courbe épaisse ; liseret : bord blanc pour rester lisible par-dessus des barres
static void ligne(const Historique& h, int X0, int Y0, int W, int H, Echelle e, bool liseret) {
  for (int passe = liseret ? 0 : 1; passe < 2; passe++) {
    int px = -1, py = 0;
    for (int i = 0; i < VUE_POINTS; i++) {
      if (h.v[i] == VUE_VIDE) { px = -1; continue; }
      int x = (xG(X0, W, i) + xG(X0, W, i + 1)) / 2, y = yE(Y0, H, e, h.v[i]);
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
}

// Graduations : haut, milieu (si « milieu »), bas
static void axe(int x, int Y0, int H, Echelle e, const char* unite, bool aDroite, bool milieu) {
  u8f.setFont(u8g2_font_helvR08_tf);
  int yBas = Y0 + H - 1;
  String hi = String(e.hi) + unite, mi = String((e.hi + e.lo) / 2) + unite, lo = String(e.lo) + unite;
  if (aDroite) {
    u8f.drawUTF8(x, Y0 + 7, hi.c_str());
    if (milieu) u8f.drawUTF8(x, Y0 + H / 2 + 3, mi.c_str());
    u8f.drawUTF8(x, yBas, lo.c_str());
  } else {
    texteDroite(x, Y0 + 7, hi);
    if (milieu) texteDroite(x, Y0 + H / 2 + 3, mi);
    texteDroite(x, yBas, lo);
  }
}

static void axeTemps(int X0, int W, int y) {
  u8f.setFont(u8g2_font_helvR08_tf);
  u8f.drawUTF8(X0, y, "-24 h");
  u8f.drawUTF8(X0 + W / 2 - u8f.getUTF8Width("-12 h") / 2, y, "-12 h");
  texteDroite(X0 + W, y, "maint.");
}

static void enAttente(int X0, int Y0, int W, int H) {
  u8f.setFont(u8g2_font_helvR08_tf);
  const char* t = "Historique en cours de constitution…";
  u8f.drawUTF8(X0 + (W - u8f.getUTF8Width(t)) / 2, Y0 + H / 2 + 3, t);
}

static void bandeau(const VueTour& v) {
  epd.fillRect(0, 0, 400, 20, GxEPD_BLACK);
  u8f.setForegroundColor(GxEPD_WHITE);
  u8f.setBackgroundColor(GxEPD_BLACK);
  u8f.setFont(u8g2_font_helvB08_tf);
  u8f.drawUTF8(6, 14, v.titre.c_str());
  texteDroite(394, 14, v.etat);
  u8f.setForegroundColor(GxEPD_BLACK);
  u8f.setBackgroundColor(GxEPD_WHITE);
}

static void tuile(int x, int y, int w, int h, const char* titre, const String& val, const char* unite,
                  int sens, const String& note, bool grand) {
  epd.drawRect(x, y, w, h, GxEPD_BLACK);
  u8f.setFont(u8g2_font_helvB10_tf);
  u8f.drawUTF8(x + 6, y + 15, titre);
  fleche(x + w - 14, y + 10, sens);
  u8f.setFont(grand ? (const uint8_t*)u8g2_font_logisoso32_tf : (const uint8_t*)u8g2_font_logisoso24_tf);
  int yv = grand ? y + 60 : y + 50;
  u8f.drawUTF8(x + 6, yv, val.c_str());
  int wv = u8f.getUTF8Width(val.c_str());
  u8f.setFont(grand ? (const uint8_t*)u8g2_font_helvB12_tf : (const uint8_t*)u8g2_font_helvB10_tf);
  u8f.drawUTF8(x + 10 + wv, yv, unite);
  u8f.setFont(u8g2_font_helvR08_tf);
  u8f.drawUTF8(x + 6, y + h - 6, note.c_str());
}

static String valeur(float v, int dec) { return isnan(v) ? String("--") : (dec ? virgule(v, 1) : String((int)lroundf(v))); }

// ---------- Page 1 : accueil (la tour) ----------
static void pageAccueil(const VueTour& v) {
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

  tuile(6, 102, 191, 84, "Température", valeur(v.temp, 1), "°C", tendance(v.histT, v.temp, 0.3f),
        noteMinMax(v.histT, 1) + " (24 h)", true);
  tuile(203, 102, 191, 84, "Humidité", valeur(v.hum, 0), "%", tendance(v.histH, v.hum, 2.0f),
        noteMinMax(v.histH, 0) + " (24 h)", true);

  const int X0 = 30, Y0 = 208, W = 330, H = 74;
  u8f.setFont(u8g2_font_helvB08_tf);
  u8f.drawUTF8(6, 201, "HISTORIQUE · 24 H");
  u8f.setFont(u8g2_font_helvR08_tf);
  int wC = u8f.getUTF8Width(v.courbeNom.c_str());
  int xC = 394 - wC;                                // légende de la courbe, alignée à droite
  epd.fillRect(xC - 15, 197, 12, 2, GxEPD_BLACK);
  u8f.drawUTF8(xC, 201, v.courbeNom.c_str());
  int xT = xC - 22 - u8f.getUTF8Width("Temp. tour");
  epd.fillRect(xT - 11, 194, 8, 8, GxEPD_BLACK);
  u8f.drawUTF8(xT, 201, "Temp. tour");
  cadre(X0, Y0, W, H, true);
  int16_t a, b;
  if (!minMax(v.histT, a, b) && !minMax(v.courbe, a, b)) { enAttente(X0, Y0, W, H); axeTemps(X0, W, 294); return; }
  Echelle eT = echelleT(v.histT);
  Echelle eC = v.courbePression ? echelleP(v.courbe) : echelleH(v.courbe);
  barres(v.histT, X0, Y0, W, H, eT);
  ligne(v.courbe, X0, Y0, W, H, eC, true);
  axe(X0 - 4, Y0, H, eT, "°", false, true);
  axe(X0 + W + 3, Y0, H, eC, v.courbePression ? "" : " %", true, true);
  axeTemps(X0, W, 294);
}

// ---------- Page 2 : deux cartes côte à côte ----------
static void colonneCarte(const VueCarte& c, int x) {
  const int y = 26, w = 191, h = 268;
  epd.drawRect(x, y, w, h, GxEPD_BLACK);
  u8f.setFont(u8g2_font_helvB12_tf);
  u8f.drawUTF8(x + 8, y + 18, c.nom.c_str());
  u8f.setFont(u8g2_font_helvR08_tf);
  texteDroite(x + w - 8, y + 16, c.info);
  String t = valeur(c.temp, 1);
  u8f.setFont(u8g2_font_logisoso32_tf);
  u8f.drawUTF8(x + 8, y + 64, t.c_str());
  int wt = u8f.getUTF8Width(t.c_str());
  u8f.setFont(u8g2_font_helvB12_tf);
  u8f.drawUTF8(x + 12 + wt, y + 64, "°C");
  fleche(x + w - 16, y + 50, tendance(c.t, c.temp, 0.3f));
  u8f.setFont(u8g2_font_helvR08_tf);
  u8f.drawUTF8(x + 8, y + 80, (noteMinMax(c.t, 1) + " (24 h)").c_str());
  epd.drawLine(x + 8, y + 88, x + w - 9, y + 88, GxEPD_BLACK);
  u8f.setFont(u8g2_font_helvB10_tf);
  u8f.drawUTF8(x + 8, y + 110, "Humidité");
  u8f.drawUTF8(x + 8, y + 136, "Pression");
  u8f.setFont(u8g2_font_helvB14_tf);
  texteDroite(x + w - 8, y + 111, valeur(c.hum, 0) + " %");
  texteDroite(x + w - 8, y + 137, valeur(c.press, 0) + " hPa");
  epd.drawLine(x + 8, y + 146, x + w - 9, y + 146, GxEPD_BLACK);
  u8f.setFont(u8g2_font_helvB08_tf);
  u8f.drawUTF8(x + 8, y + 162, "TEMPÉRATURE · 24 H");
  const int gx = x + 8, gy = y + 168, gw = w - 16, gh = 70;
  int16_t a, b;
  epd.drawLine(gx, gy + gh - 1, gx + gw - 1, gy + gh - 1, GxEPD_BLACK);
  if (minMax(c.t, a, b)) ligne(c.t, gx, gy, gw, gh, echelleT(c.t), false);
  else { u8f.setFont(u8g2_font_helvR08_tf); u8f.drawUTF8(gx + 30, gy + 38, "en attente"); }
  u8f.setFont(u8g2_font_helvR08_tf);
  u8f.drawUTF8(x + 8, y + h - 8, c.liaison.c_str());
}

static void pageDistants(const VueTour& v) {
  if (v.nbCartes == 0) {
    u8f.setFont(u8g2_font_helvB12_tf);
    u8f.drawUTF8(20, 130, "Aucune carte appairée");
    u8f.setFont(u8g2_font_helvR10_tf);
    u8f.drawUTF8(20, 156, "Appui long (3 s) sur USER pour en chercher une,");
    u8f.drawUTF8(20, 174, "puis appui sur le bouton de la carte.");
    return;
  }
  colonneCarte(v.cartes[0], 6);
  if (v.nbCartes > 1) colonneCarte(v.cartes[1], 203);
}

// ---------- Page 3 : état des cartes ----------
static void pageEtat(const VueTour& v) {
  const int X[] = { 6, 102, 172, 236, 312 };
  u8f.setFont(u8g2_font_helvB08_tf);
  const char* tetes[] = { "CARTE", "ALIM.", "SIGNAL", "SUIVI", "DERNIER" };
  for (int k = 0; k < 5; k++) u8f.drawUTF8(X[k], 34, tetes[k]);
  epd.drawLine(6, 38, 393, 38, GxEPD_BLACK);
  for (uint8_t i = 0; i < v.nbLignes; i++) {
    const LigneEtat& l = v.lignes[i];
    int y = 39 + 38 * i;
    u8f.setFont(u8g2_font_helvB10_tf);
    u8f.drawUTF8(X[0], y + 16, l.nom.c_str());
    u8f.setFont(u8g2_font_helvR08_tf);
    u8f.drawUTF8(X[0], y + 30, l.materiel.c_str());
    u8f.setFont(u8g2_font_helvB10_tf);
    u8f.drawUTF8(X[1], y + 16, l.alim.c_str());
    u8f.setFont(u8g2_font_helvR08_tf);
    u8f.drawUTF8(X[1], y + 30, l.alimNote.c_str());
    for (int k = 0; k < 4; k++) {                   // barres de signal
      int hb = 4 + 3 * k, xb = X[2] + 6 * k, yb = y + 26 - hb;
      if (k < l.barres) epd.fillRect(xb, yb, 4, hb, GxEPD_BLACK);
      else epd.drawRect(xb, yb, 4, hb, GxEPD_BLACK);
    }
    u8f.drawUTF8(X[2] + 26, y + 26, l.signalTxt.c_str());
    u8f.setFont(u8g2_font_helvB08_tf);
    int ws = u8f.getUTF8Width(l.suivi.c_str()) + 6;
    if (l.alerte) {
      epd.fillRect(X[3], y + 13, ws, 14, GxEPD_BLACK);
      u8f.setForegroundColor(GxEPD_WHITE);
      u8f.setBackgroundColor(GxEPD_BLACK);
      u8f.drawUTF8(X[3] + 3, y + 24, l.suivi.c_str());
      u8f.setForegroundColor(GxEPD_BLACK);
      u8f.setBackgroundColor(GxEPD_WHITE);
    } else {
      epd.drawRect(X[3], y + 13, ws, 14, GxEPD_BLACK);
      u8f.drawUTF8(X[3] + 3, y + 24, l.suivi.c_str());
    }
    u8f.setFont(u8g2_font_helvR08_tf);
    u8f.drawUTF8(X[4], y + 24, l.dernier.c_str());
    epd.drawLine(6, y + 37, 393, y + 37, GxEPD_BLACK);
  }
  if (!v.nbLignes) { u8f.setFont(u8g2_font_helvR10_tf); u8f.drawUTF8(20, 80, "Aucune carte appairée"); }
  epd.drawLine(0, 283, 399, 283, GxEPD_BLACK);
  u8f.setFont(u8g2_font_helvR08_tf);
  u8f.drawUTF8(6, 295, v.pied.c_str());
  texteDroite(394, 295, "USER 3 s : chercher une carte");
}

// ---------- Pages 4… : une carte, trois historiques ----------
static void pageCarte(const VueTour& v) {
  if (!v.nbCartes) return;
  const VueCarte& c = v.cartes[0];
  u8f.setFont(u8g2_font_helvR08_tf);
  u8f.drawUTF8(6, 33, c.info.c_str());
  texteDroite(394, 33, c.liaison);
  struct Bande { const Historique* h; Echelle e; const char* unite; const char* titre; float val; int dec;
                 const char* u; float seuil; bool barres; };
  Bande bandes[3] = {
    { &c.t, echelleT(c.t), "°", "Température", c.temp, 1, "°C", 0.3f, true },
    { &c.p, echelleP(c.p), "", "Pression", c.press, 0, "hPa", 0.5f, false },
    { &c.h, echelleH(c.h), " %", "Humidité", c.hum, 0, "%", 2.0f, false }
  };
  for (int k = 0; k < 3; k++) {
    const Bande& b = bandes[k];
    int y0 = 38 + 84 * k;
    const int X0 = 30, W = 232, H = 70;
    epd.drawLine(X0, y0 + 2, X0, y0 + 2 + H - 1, GxEPD_BLACK);
    epd.drawLine(X0, y0 + 2 + H - 1, X0 + W - 1, y0 + 2 + H - 1, GxEPD_BLACK);
    int16_t a, z;
    if (minMax(*b.h, a, z)) {
      if (b.barres) barres(*b.h, X0, y0 + 2, W, H, b.e);
      else ligne(*b.h, X0, y0 + 2, W, H, b.e, false);
      axe(X0 - 3, y0 + 2, H, b.e, b.unite, false, false);
    } else {
      u8f.setFont(u8g2_font_helvR08_tf);
      u8f.drawUTF8(X0 + 60, y0 + 40, "pas de données");
    }
    tuile(270, y0, 124, 76, b.titre, valeur(b.val, b.dec), b.u, tendance(*b.h, b.val, b.seuil),
          noteMinMax(*b.h, b.dec), false);
  }
  axeTemps(30, 232, 296);
}

static void dessiner(const VueTour& v) {
  epd.fillScreen(GxEPD_WHITE);
  u8f.setFontMode(1);
  u8f.setForegroundColor(GxEPD_BLACK);
  u8f.setBackgroundColor(GxEPD_WHITE);
  bandeau(v);
  switch (v.page) {
    case PAGE_DISTANTS: pageDistants(v); break;
    case PAGE_ETAT:     pageEtat(v); break;
    case PAGE_CARTE:    pageCarte(v); break;
    default:            pageAccueil(v); break;
  }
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
