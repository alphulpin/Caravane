// ==== Caravane =======================================================================
// Capteurs.cpp — firmware CaravaneDemo, version 0.12.1 — dernière modification : 2026-12-11
// Auteur : Alexandre Phulpin (développement assisté par Claude)
// Dépôt : https://github.com/alphulpin/Caravane
// ====
#include "Capteurs.h"
#include "Config.h"                               // CARTE_TOUR
#include "Journal.h"
#include <Preferences.h>

// ---------- Types et voies ----------

uint8_t grandeursDuType(uint8_t type) {
  switch (type) {
    case CAP_BME280:  return (1 << G_TEMP) | (1 << G_HUM) | (1 << G_PRESS);
    case CAP_BMP280:  return (1 << G_TEMP) | (1 << G_PRESS);
    case CAP_SI7021:
    case CAP_HDC1080:
    case CAP_AHT20:   return (1 << G_TEMP) | (1 << G_HUM);
    case CAP_CCS811:  return (1 << G_ECO2) | (1 << G_TVOC);
    case CAP_PONT:    return (1 << G_BAT12);
    default:          return 0;
  }
}

static const char* NOMS_TYPES[CAP_TYPES] = { "aucun", "bme280", "bmp280", "si7021", "hdc1080", "ccs811", "pont", "aht20" };

const char* nomType(uint8_t type) { return type < CAP_TYPES ? NOMS_TYPES[type] : "aucun"; }

int typeDepuisNom(const char* nom) {
  if (!nom) return -1;
  for (uint8_t t = 1; t < CAP_TYPES; t++) if (strcasecmp(nom, NOMS_TYPES[t]) == 0) return t;
  if (strcasecmp(nom, "htu21d") == 0) return CAP_SI7021;
  if (strcasecmp(nom, "aht10") == 0) return CAP_AHT20;
  return -1;
}

String cleDeVoie(uint8_t v) {
  String c = codeGrandeur(grandeurDeVoie(v));
  if (v & 0x80) c += "_" + String(((v >> 4) & 0x07) + 1);
  return c;
}

float echelleGrandeur(uint8_t g) {
  return (g == G_TEMP || g == G_HUM || g == G_PRESS) ? 10.0f : 1.0f;
}

// ---------- Accès I2C ----------

bool Capteurs::repond(uint8_t adr) {
  _bus->beginTransmission(adr);
  return _bus->endTransmission() == 0;
}

bool Capteurs::ecrire(uint8_t adr, uint8_t reg, const uint8_t* data, size_t n) {
  _bus->beginTransmission(adr);
  _bus->write(reg);
  for (size_t i = 0; i < n; i++) _bus->write(data[i]);
  return _bus->endTransmission() == 0;
}

bool Capteurs::lireRegs(uint8_t adr, uint8_t reg, uint8_t* data, size_t n) {
  _bus->beginTransmission(adr);
  _bus->write(reg);
  if (_bus->endTransmission(false) != 0) return false;
  if (_bus->requestFrom(adr, (uint8_t)n) != n) return false;
  for (size_t i = 0; i < n; i++) data[i] = _bus->read();
  return true;
}

// HDC1080 et Si7021 : commande, STOP, attente de la conversion, puis lecture
bool Capteurs::lireAvecStop(uint8_t adr, uint8_t cmd, uint8_t* data, size_t n, uint16_t attenteMs) {
  _bus->beginTransmission(adr);
  _bus->write(cmd);
  if (_bus->endTransmission(true) != 0) return false;
  delay(attenteMs);
  if (_bus->requestFrom(adr, (uint8_t)n) != n) return false;
  for (size_t i = 0; i < n; i++) data[i] = _bus->read();
  return true;
}

// ---------- Démarrage, liste ----------

void Capteurs::demarrer(uint8_t sda, uint8_t scl, bool partage, const Etalonnage* etalAncien) {
  _bus = partage ? &Wire : &Wire1;
  _bus->begin(sda, scl, 100000);                  // 100 kHz : le CCS811 étire l'horloge
  _bus->setTimeOut(100);
  delay(20);                                      // laisse les capteurs s'éveiller après Ve
  balayer();

  Preferences nvs;
  nvs.begin("capteurs", true);
  _n = 0;
  size_t taille = nvs.getBytesLength("liste");
  if (taille && taille % sizeof(DefCapteur) == 0 && taille <= sizeof(_def)) {
    nvs.getBytes("liste", _def, taille);
    _n = taille / sizeof(DefCapteur);
  }
  bool existe = nvs.isKey("n");                   // posé à chaque enregistrement, même liste vide
  nvs.end();
  if (!existe) creerListe(etalAncien);            // premier démarrage de cette version
#if CARTE_TOUR
  // Tour : son AHT20 est soudé. Une liste vide (laissée par un ancien firmware, ou effacée) est
  // recréée dès qu'il répond ; elle n'est réécrite qu'une fois, puisqu'elle ne sera plus vide.
  else if (_n == 0 && repond(0x38)) creerListe(etalAncien);
#endif

  _ccsActif = false;
  for (uint8_t i = 0; i < _n; i++) _etat[i] = Etat(), _etat[i].present = initialiser(i);
  journalf("Capteurs : %s\n", diagnostic().c_str());
  String adr;
  for (uint8_t i = 0; i < _nbAdresses; i++) { char b[6]; snprintf(b, sizeof b, " 0x%02X", _adresses[i]); adr += b; }
  journalf("Bus I2C (SDA %u, SCL %u) :%s\n", sda, scl, _nbAdresses ? adr.c_str() : " aucune réponse");
}

void Capteurs::balayer() {
  _nbAdresses = 0;
  for (uint8_t adr = 1; adr < 127; adr++)
    if (repond(adr) && _nbAdresses < sizeof(_adresses)) _adresses[_nbAdresses++] = adr;
}

void Capteurs::enregistrer() {
  Preferences nvs;
  nvs.begin("capteurs", false);
  if (_n) nvs.putBytes("liste", _def, _n * sizeof(DefCapteur));
  else nvs.remove("liste");
  nvs.putUChar("n", _n);
  nvs.end();
}

// Liste initiale : les capteurs détectés, chaque grandeur attribuée au meilleur capteur
// (température et humidité au capteur dédié plutôt qu'au BMP280), étalonnage repris de
// l'ancien réglage global.
void Capteurs::creerListe(const Etalonnage* etalAncien) {
  JsonDocument doc;
  JsonArray trouves = doc.to<JsonArray>();
  detecter(trouves);
  // Ordre de préférence : capteurs température/humidité d'abord
  const uint8_t ordre[] = { CAP_BME280, CAP_SI7021, CAP_HDC1080, CAP_AHT20, CAP_BMP280, CAP_CCS811 };
  uint8_t couvertes = 0;
  _n = 0;
  for (uint8_t type : ordre) {
    for (JsonObject t : trouves) {
      if (typeDepuisNom(t["type"]) != type || _n >= CAPTEURS_MAX) continue;
      DefCapteur& d = _def[_n];
      d = DefCapteur();
      d.type = type;
      d.adresse = t["adr"] | 0;
      d.grandeurs = grandeursDuType(type) & ~couvertes;
      if (!d.grandeurs) continue;                 // rien de nouveau : inutile de le lister
      couvertes |= d.grandeurs;
      strlcpy(d.nom, nomType(type), sizeof(d.nom));
      if (etalAncien)
        for (uint8_t g = 0; g < G_NOMBRE; g++)
          if (d.grandeurs & (1 << g)) d.etal[g] = (*etalAncien)[g];
      _n++;
    }
  }
  enregistrer();
  journalf("Capteurs : liste créée (%u capteur(s) détecté(s))\n", _n);
}

bool Capteurs::principal(uint8_t i, uint8_t g) const {
  for (uint8_t j = 0; j < _n; j++)
    if (_def[j].grandeurs & (1 << g)) return j == i;
  return false;
}

float Capteurs::valeur(uint8_t i, uint8_t g) const {
  if (!present(i) || !(_def[i].grandeurs & (1 << g))) return NAN;
  float b = _etat[i].brut[g];
  if (isnan(b)) return NAN;
  if ((g == G_ECO2 || g == G_TVOC) && b <= 0) return NAN;   // CCS811 à l'arrêt ou en chauffe
  float v = _def[i].etal[g].pente * b + _def[i].etal[g].decalage;
  if (g == G_HUM) v = constrain(v, 0.0f, 100.0f);
  return v;
}

float Capteurs::principale(uint8_t g) const {
  for (uint8_t i = 0; i < _n; i++)
    if (_def[i].grandeurs & (1 << g)) return valeur(i, g);
  return NAN;
}

// ---------- Détection ----------

int8_t Capteurs::identifier0x40() {
  uint8_t id[2] = {}, dev[2] = {};
  bool fab = lireAvecStop(0x40, 0xFE, id, 2, 2);
  bool comp = lireAvecStop(0x40, 0xFF, dev, 2, 2);
  if ((fab && id[0] == 0x54 && id[1] == 0x49) || (comp && dev[0] == 0x10 && dev[1] == 0x50)) return CAP_HDC1080;
  if (!repond(0x40)) return -1;
  // Si7021/HTU21D : 0xFE (envoyé plus haut) est sa réinitialisation ; registre utilisateur 0xE7
  delay(20);
  uint8_t ur = 0;
  return lireAvecStop(0x40, 0xE7, &ur, 1, 1) ? CAP_SI7021 : -1;
}

void Capteurs::detecter(JsonArray sortie) {
  auto ajouter = [&](uint8_t type, uint8_t adr) {
    JsonObject o = sortie.add<JsonObject>();
    o["type"] = nomType(type);
    o["adr"] = adr;
  };
  for (uint8_t adr : { (uint8_t)0x76, (uint8_t)0x77 }) {
    uint8_t id;
    if (!lireRegs(adr, 0xD0, &id, 1)) continue;
    if (id == 0x60) ajouter(CAP_BME280, adr);
    else if (id == 0x58 || id == 0x56 || id == 0x57) ajouter(CAP_BMP280, adr);
  }
  int8_t t40 = identifier0x40();
  if (t40 > 0) ajouter(t40, 0x40);
  for (uint8_t adr : { (uint8_t)0x5A, (uint8_t)0x5B }) {
    uint8_t hw;
    if (lireRegs(adr, 0x20, &hw, 1) && hw == 0x81) ajouter(CAP_CCS811, adr);
  }
  if (repond(0x38)) ajouter(CAP_AHT20, 0x38);    // AHT20/AHT10 : seul capteur courant à cette adresse
}

// ---------- AHT20 / AHT10 ----------
// Pas de registre : octet d'état puis commandes. État bit 3 = étalonné, bit 7 = mesure en cours.

bool Capteurs::initAht(uint8_t adr) {
  delay(40);                                      // démarrage après mise sous tension
  if (_bus->requestFrom(adr, (uint8_t)1) != 1) return false;
  uint8_t etat = _bus->read();
  if (!(etat & 0x08)) {                           // pas étalonné : commande d'initialisation
    _bus->beginTransmission(adr);
    _bus->write(0xBE); _bus->write(0x08); _bus->write(0x00);
    if (_bus->endTransmission() != 0) return false;
    delay(10);
  }
  return true;
}

bool Capteurs::lireAht(uint8_t adr, float& t, float& h) {
  _bus->beginTransmission(adr);
  _bus->write(0xAC); _bus->write(0x33); _bus->write(0x00);   // déclenche une mesure
  if (_bus->endTransmission() != 0) return false;
  uint8_t b[6];
  for (uint8_t essai = 0; essai < 3; essai++) {
    delay(essai ? 20 : 80);
    if (_bus->requestFrom(adr, (uint8_t)6) != 6) return false;
    for (uint8_t k = 0; k < 6; k++) b[k] = _bus->read();
    if (!(b[0] & 0x80)) break;                    // mesure terminée
    if (essai == 2) return false;
  }
  uint32_t rh = ((uint32_t)b[1] << 12) | ((uint32_t)b[2] << 4) | (b[3] >> 4);
  uint32_t rt = (((uint32_t)b[3] & 0x0F) << 16) | ((uint32_t)b[4] << 8) | b[5];
  h = rh * 100.0f / 1048576.0f;
  t = rt * 200.0f / 1048576.0f - 50.0f;
  return true;
}

// ---------- Initialisation et lecture par type ----------

bool Capteurs::initialiser(uint8_t i) {
  const DefCapteur& d = _def[i];
  for (uint8_t g = 0; g < G_NOMBRE; g++) _etat[i].brut[g] = NAN;
  switch (d.type) {
    case CAP_BME280:
    case CAP_BMP280: return initBmx(i);
    case CAP_HDC1080: {
      const uint8_t cfg[2] = { 0x10, 0x00 };      // température + humidité à la suite, 14 bits
      return ecrire(d.adresse, 0x02, cfg, 2);
    }
    case CAP_SI7021: {
      uint8_t ur;
      return lireAvecStop(d.adresse, 0xE7, &ur, 1, 1);
    }
    case CAP_CCS811: {
      uint8_t hw;
      return lireRegs(d.adresse, 0x20, &hw, 1) && hw == 0x81;
    }
    case CAP_AHT20: return initAht(d.adresse);
    case CAP_PONT:
      if (digitalPinToAnalogChannel(d.adresse) < 0) {
        journalf("Capteurs : broche %u sans entrée analogique (%s)\n", d.adresse, d.nom);
        return false;
      }
      analogSetPinAttenuation(d.adresse, ADC_11db);   // 0 à ~3,1 V
      return true;
    default: return false;
  }
}

bool Capteurs::initBmx(uint8_t i) {
  const DefCapteur& d = _def[i];
  Bmx& k = _etat[i].bmx;
  uint8_t id;
  if (!lireRegs(d.adresse, 0xD0, &id, 1)) return false;
  bool bme = id == 0x60;
  if (!bme && id != 0x58 && id != 0x56 && id != 0x57) return false;
  if (d.type == CAP_BME280 && !bme) journalf("Capteurs : « %s » est un BMP280 (pas d'humidité)\n", d.nom);
  uint8_t c[26];
  if (!lireRegs(d.adresse, 0x88, c, 26)) return false;
  auto u16 = [&](int j) { return (uint16_t)(c[j] | (c[j + 1] << 8)); };
  auto s16 = [&](int j) { return (int16_t)(c[j] | (c[j + 1] << 8)); };
  k.T1 = u16(0);  k.T2 = s16(2);  k.T3 = s16(4);
  k.P1 = u16(6);  k.P2 = s16(8);  k.P3 = s16(10); k.P4 = s16(12); k.P5 = s16(14);
  k.P6 = s16(16); k.P7 = s16(18); k.P8 = s16(20); k.P9 = s16(22);
  k.H1 = c[25];
  k.H2 = 0; k.H3 = 0; k.H4 = 0; k.H5 = 0; k.H6 = 0;
  if (bme) {
    uint8_t h[7];
    if (!lireRegs(d.adresse, 0xE1, h, 7)) return false;
    k.H2 = (int16_t)(h[0] | (h[1] << 8));
    k.H3 = h[2];
    k.H4 = (int16_t)(((int16_t)(int8_t)h[3] << 4) | (h[4] & 0x0F));
    k.H5 = (int16_t)(((int16_t)(int8_t)h[5] << 4) | (h[4] >> 4));
    k.H6 = (int8_t)h[6];
  }
  _etat[i].bmx = k;
  const uint8_t config = 0x00;                    // pas de filtre
  ecrire(d.adresse, 0xF5, &config, 1);
  _etat[i].humidite = bme;                        // un « BME280 » qui est en fait un BMP280 : pas d'humidité
  return true;
}

void Capteurs::lireBmx(uint8_t i) {
  const DefCapteur& d = _def[i];
  const Bmx& k = _etat[i].bmx;
  bool humidite = _etat[i].humidite;
  if (humidite) {
    const uint8_t hum = 0x01;                     // humidité x1 (à écrire avant ctrl_meas)
    ecrire(d.adresse, 0xF2, &hum, 1);
  }
  const uint8_t forcee = 0x2D;                    // température x1, pression x4, mesure unique
  if (!ecrire(d.adresse, 0xF4, &forcee, 1)) return;
  delay(humidite ? 30 : 20);
  uint8_t b[8];
  if (!lireRegs(d.adresse, 0xF7, b, humidite ? 8 : 6)) return;
  int32_t adcP = ((int32_t)b[0] << 12) | ((int32_t)b[1] << 4) | (b[2] >> 4);
  int32_t adcT = ((int32_t)b[3] << 12) | ((int32_t)b[4] << 4) | (b[5] >> 4);

  // Compensation : formules entières de la fiche technique Bosch
  int32_t v1 = ((((adcT >> 3) - ((int32_t)k.T1 << 1))) * (int32_t)k.T2) >> 11;
  int32_t v2 = (((((adcT >> 4) - (int32_t)k.T1) * ((adcT >> 4) - (int32_t)k.T1)) >> 12) * (int32_t)k.T3) >> 14;
  int32_t tFine = v1 + v2;
  _etat[i].brut[G_TEMP] = ((tFine * 5 + 128) >> 8) / 100.0f;

  int64_t a = (int64_t)tFine - 128000;
  int64_t c = a * a * (int64_t)k.P6;
  c += (a * (int64_t)k.P5) << 17;
  c += ((int64_t)k.P4) << 35;
  a = ((a * a * (int64_t)k.P3) >> 8) + ((a * (int64_t)k.P2) << 12);
  a = ((((int64_t)1) << 47) + a) * ((int64_t)k.P1) >> 33;
  if (a != 0) {
    int64_t p = 1048576 - adcP;
    p = (((p << 31) - c) * 3125) / a;
    a = (((int64_t)k.P9) * (p >> 13) * (p >> 13)) >> 25;
    c = (((int64_t)k.P8) * p) >> 19;
    p = ((p + a + c) >> 8) + (((int64_t)k.P7) << 4);
    _etat[i].brut[G_PRESS] = (float)p / 256.0f / 100.0f;
  }

  if (humidite) {
    int32_t adcH = ((int32_t)b[6] << 8) | b[7];
    int32_t v = tFine - 76800;
    v = (((((adcH << 14) - (((int32_t)k.H4) << 20) - (((int32_t)k.H5) * v)) + 16384) >> 15) *
         (((((((v * ((int32_t)k.H6)) >> 10) * (((v * ((int32_t)k.H3)) >> 11) + 32768)) >> 10) + 2097152) *
             ((int32_t)k.H2) + 8192) >> 14));
    v = v - (((((v >> 15) * (v >> 15)) >> 7) * ((int32_t)k.H1)) >> 4);
    v = v < 0 ? 0 : (v > 419430400 ? 419430400 : v);
    _etat[i].brut[G_HUM] = (v >> 12) / 1024.0f;
  }
}

bool Capteurs::lireTH(uint8_t adr, uint8_t type, float& t, float& h) {
  if (type == CAP_HDC1080) {
    uint8_t b[4];                                 // pointeur 0x00 : température puis humidité
    if (!lireAvecStop(adr, 0x00, b, 4, 20)) return false;
    t = ((b[0] << 8) | b[1]) / 65536.0f * 165.0f - 40.0f;
    h = ((b[2] << 8) | b[3]) / 65536.0f * 100.0f;
    return true;
  }
  uint8_t bt[3], bh[3];                           // Si7021 : 0xF3 température, 0xF5 humidité
  if (!lireAvecStop(adr, 0xF3, bt, 3, 60) || !lireAvecStop(adr, 0xF5, bh, 3, 30)) return false;
  uint16_t rt = ((bt[0] << 8) | bt[1]) & 0xFFFC, rh = ((bh[0] << 8) | bh[1]) & 0xFFFC;
  t = -46.85f + 175.72f * rt / 65536.0f;
  h = constrain(-6.0f + 125.0f * rh / 65536.0f, 0.0f, 100.0f);
  return true;
}

void Capteurs::lireCcs(uint8_t i) {
  const DefCapteur& d = _def[i];
  if (!_etat[i].ccsActif) { _etat[i].brut[G_ECO2] = _etat[i].brut[G_TVOC] = NAN; return; }
  // Compensation par la température et l'humidité principales (valeurs étalonnées)
  float t = principale(G_TEMP), h = principale(G_HUM);
  if (!isnan(t) && !isnan(h)) {
    uint16_t hh = (uint16_t)(h * 512.0f), tt = (uint16_t)((t + 25.0f) * 512.0f);
    const uint8_t env[4] = { (uint8_t)(hh >> 8), (uint8_t)hh, (uint8_t)(tt >> 8), (uint8_t)tt };
    ecrire(d.adresse, 0x05, env, 4);
  }
  uint8_t r[6];
  if (!lireRegs(d.adresse, 0x02, r, 6)) return;
  if (r[4] & 0x01) { journalf("CCS811 erreur 0x%02X\n", r[5]); return; }
  if (!(r[4] & 0x08)) return;                     // pas de nouvelle valeur : on garde la précédente
  _etat[i].brut[G_ECO2] = (r[0] << 8) | r[1];
  _etat[i].brut[G_TVOC] = (r[2] << 8) | r[3];
}

void Capteurs::lireCapteur(uint8_t i) {
  const DefCapteur& d = _def[i];
  switch (d.type) {
    case CAP_BME280:
    case CAP_BMP280: lireBmx(i); break;
    case CAP_HDC1080:
    case CAP_SI7021: {
      float t, h;
      if (lireTH(d.adresse, d.type, t, h)) { _etat[i].brut[G_TEMP] = t; _etat[i].brut[G_HUM] = h; }
      else journalf("Capteurs : lecture impossible (%s)\n", d.nom);
      break;
    }
    case CAP_AHT20: {
      float t, h;
      if (lireAht(d.adresse, t, h)) { _etat[i].brut[G_TEMP] = t; _etat[i].brut[G_HUM] = constrain(h, 0.0f, 100.0f); }
      else journalf("Capteurs : lecture impossible (%s)\n", d.nom);
      break;
    }
    case CAP_CCS811: break;                       // lu après les autres (compensation)
    case CAP_PONT: {
      uint32_t somme = 0;
      for (uint8_t k = 0; k < 8; k++) somme += analogReadMilliVolts(d.adresse);
      _etat[i].brut[G_BAT12] = somme / 8.0f;      // tension sur la broche ; pente = rapport du pont
      break;
    }
    default: break;
  }
}

void Capteurs::lire() {
  for (uint8_t i = 0; i < _n; i++) if (_etat[i].present) lireCapteur(i);
  for (uint8_t i = 0; i < _n; i++) if (_etat[i].present && _def[i].type == CAP_CCS811) lireCcs(i);
}

void Capteurs::activerQualiteAir(bool actif) {
  bool unActif = false;
  for (uint8_t i = 0; i < _n; i++) {
    if (!_etat[i].present || _def[i].type != CAP_CCS811) continue;
    Etat& e = _etat[i];
    uint8_t adr = _def[i].adresse;
    if (actif && !e.ccsActif) {
      uint8_t etat;
      if (!lireRegs(adr, 0x00, &etat, 1) || !(etat & 0x10)) continue;   // pas d'application valide
      if (!(etat & 0x80)) {                       // encore en mode démarrage : lancer l'appli
        _bus->beginTransmission(adr);
        _bus->write(0xF4);
        if (_bus->endTransmission() != 0) continue;
        delay(5);
      }
      const uint8_t mode = 0x10;                  // une mesure par seconde
      if (!ecrire(adr, 0x01, &mode, 1)) continue;
      e.ccsActif = true;
      journalf("Qualité d'air : démarrée (%s)\n", _def[i].nom);
    } else if (!actif && e.ccsActif) {
      const uint8_t repos = 0x00;
      ecrire(adr, 0x01, &repos, 1);
      e.ccsActif = false;
      e.brut[G_ECO2] = e.brut[G_TVOC] = NAN;
      journalf("Qualité d'air : arrêtée (%s)\n", _def[i].nom);
    }
    unActif |= e.ccsActif;
  }
  _ccsActif = unActif;
}

// ---------- Téléphone et configuration ----------

void Capteurs::versJson(JsonArray sortie, bool avecValeurs) const {
  for (uint8_t i = 0; i < _n; i++) {
    const DefCapteur& d = _def[i];
    JsonObject o = sortie.add<JsonObject>();
    o["nom"] = d.nom;
    o["type"] = nomType(d.type);
    o["adr"] = d.adresse;
    JsonArray gs = o["grandeurs"].to<JsonArray>();
    JsonObject et = o["etal"].to<JsonObject>();
    for (uint8_t g = 0; g < G_NOMBRE; g++) {
      if (!(d.grandeurs & (1 << g))) continue;
      gs.add(codeGrandeur(g));
      if (!d.etal[g].parDefaut()) {
        JsonObject e = et[codeGrandeur(g)].to<JsonObject>();
        e["pente"] = d.etal[g].pente;
        e["decalage"] = d.etal[g].decalage;
      }
    }
    if (!avecValeurs) continue;
    o["present"] = _etat[i].present;
    JsonObject vs = o["valeurs"].to<JsonObject>();
    for (uint8_t g = 0; g < G_NOMBRE; g++) {
      float v = valeur(i, g);
      if (!isnan(v)) vs[cleDeVoie(voie(g, i, !principal(i, g)))] = roundf(v * echelleGrandeur(g)) / echelleGrandeur(g);
    }
  }
}

bool Capteurs::depuisJson(JsonArrayConst liste) {
  DefCapteur nouv[CAPTEURS_MAX];
  uint8_t n = 0;
  for (JsonObjectConst o : liste) {
    if (n >= CAPTEURS_MAX) break;
    int type = typeDepuisNom(o["type"] | "");
    if (type <= 0) continue;
    DefCapteur& d = nouv[n];
    d = DefCapteur();
    d.type = type;
    d.adresse = o["adr"] | 0;
    strlcpy(d.nom, o["nom"] | nomType(type), sizeof(d.nom));
    uint8_t possibles = grandeursDuType(type);
    JsonArrayConst gs = o["grandeurs"];
    if (gs.isNull()) d.grandeurs = possibles;
    for (JsonVariantConst g : gs) {
      int k = grandeurDepuisCode(g | "");
      if (k >= 0 && (possibles & (1 << k))) d.grandeurs |= 1 << k;
    }
    // Étalonnage : repris de l'ancien capteur de même type et même adresse, puis modifié
    for (uint8_t j = 0; j < _n; j++)
      if (_def[j].type == d.type && _def[j].adresse == d.adresse) { memcpy(d.etal, _def[j].etal, sizeof(d.etal)); break; }
    JsonObjectConst et = o["etal"];
    for (JsonPairConst p : et) {
      int k = grandeurDepuisCode(p.key().c_str());
      if (k < 0) continue;
      JsonObjectConst v = p.value();
      float pente = v["pente"].is<float>() ? v["pente"].as<float>() : d.etal[k].pente;
      float dec = v["decalage"].is<float>() ? v["decalage"].as<float>() : d.etal[k].decalage;
      Etalonnage tmp;
      tmp.definir(k, pente, dec);                 // bornes et arrondis
      d.etal[k] = tmp[k];
    }
    n++;
  }
  if (n == _n && memcmp(nouv, _def, n * sizeof(DefCapteur)) == 0) return false;
  memcpy(_def, nouv, sizeof(nouv));
  _n = n;
  enregistrer();
  bool qa = _ccsActif;
  _ccsActif = false;
  for (uint8_t i = 0; i < _n; i++) _etat[i] = Etat(), _etat[i].present = initialiser(i);
  if (qa) activerQualiteAir(true);
  lire();
  journalf("Capteurs : liste modifiée — %s\n", diagnostic().c_str());
  return true;
}

bool Capteurs::definirEtalon(uint8_t i, uint8_t g, float pente, float decalage) {
  if (i >= _n || g >= G_NOMBRE) return false;
  Etalonnage tmp;
  tmp.definir(g, pente, decalage);
  if (memcmp(&tmp[g], &_def[i].etal[g], sizeof(Etalon)) == 0) return false;
  _def[i].etal[g] = tmp[g];
  enregistrer();
  return true;
}

String Capteurs::diagnostic() const {
  if (!_n) return "aucun capteur dans la liste";
  String s;
  for (uint8_t i = 0; i < _n; i++) {
    const DefCapteur& d = _def[i];
    char t[64];
    snprintf(t, sizeof(t), "%s%u.%s (%s 0x%02X%s)", i ? ", " : "", i + 1, d.nom, nomType(d.type), d.adresse,
             _etat[i].present ? "" : " absent");
    s += t;
    for (uint8_t g = 0; g < G_NOMBRE; g++) {
      float v = valeur(i, g);
      if (isnan(v)) continue;
      snprintf(t, sizeof(t), " %s=%.1f", codeGrandeur(g), v);
      s += t;
    }
  }
  return s;
}
