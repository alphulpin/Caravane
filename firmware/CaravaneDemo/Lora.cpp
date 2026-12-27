// ==== Caravane =======================================================================
// Lora.cpp — firmware CaravaneDemo, version 0.19.0 — dernière modification : 2026-12-27
// Auteur : Alexandre Phulpin (développement assisté par Claude)
// Dépôt : https://github.com/alphulpin/Caravane
// ====
#include "Lora.h"
#include "Horloge.h"
#include "Journal.h"
#include "Releves.h"

// ---------- Trame binaire d'un relevé (port 1) ----------
// Petit-boutiste. Voir docs/donnees.md et ttn/decodeur.js.
//   0      version du format (2)
//   1..4   n° de relevé (uint32)
//   5      drapeaux : bit 0 = secteur
//   6      nombre de valeurs n
//   puis n fois : voie (1 octet, cf. Capteurs.h) + valeur (int16, × échelle de la grandeur)
size_t trameReleve(const Releve& r, uint8_t* t) {
  size_t n = 0;
  auto u16 = [&](uint16_t v) { t[n++] = v & 0xFF; t[n++] = v >> 8; };
  t[n++] = 2;
  u16(r.numero & 0xFFFF); u16(r.numero >> 16);
  t[n++] = r.secteur() ? 0x01 : 0x00;
  uint8_t nb = min<uint8_t>(r.nb, RELEVE_VOIES_MAX);
  t[n++] = nb;
  for (uint8_t k = 0; k < nb; k++) { t[n++] = r.voies[k]; u16((uint16_t)r.valeurs[k]); }
  return n;
}

#if !CONFIG_IDF_TARGET_ESP32S3

// ---------- V2 : pas de radio LoRa ----------
bool Lora::demarrer(const String&, const String&, const String&) { return false; }
bool Lora::envoyer(const uint8_t*, size_t, uint8_t) { return false; }
void Lora::sauverSession() {}
void Lora::sauverEtat() {}
void Lora::permettreSommeil(bool) {}
void Lora::reprendreEtat() {}
size_t Lora::chargeMax() { return 0; }
void Lora::oublier(bool) {}
bool Lora::connecter() { return false; }
void Lora::demanderHeure() {}
void Lora::lireHeure() {}
void Lora::couper() {}
SX1262* Lora::radioPrete() { return nullptr; }
String Lora::texteEtat() const { return "absent (carte sans LoRa)"; }

#else

#include <RadioLib.h>
#include <SPI.h>
#include <Preferences.h>
#include "esp_sleep.h"
#include "Energie.h"
static void attenteLora(RadioLibTime_t ms);

// SX1262 sur SPI (SCK 9, MISO 11, MOSI 10), NSS 8, DIO1 14, RESET 12, BUSY 13 : mêmes broches sur
// la Heltec V3 et sur la tour (module HT-RA62). Sur la tour, l'écran e-paper occupe le bus SPI
// principal (FSPI) : la radio a son propre bus (HSPI) et une alimentation commandée (GPIO47).
#if CARTE_TOUR
#include "driver/gpio.h"
static SPIClass spiLora(HSPI);
static SX1262 radio = new Module(8, 14, 12, 13, spiLora);
#else
static SX1262 radio = new Module(8, 14, 12, 13);
#endif
static LoRaWANNode noeud(&radio, &EU868);
static bool radioDemarree = false;

SX1262* Lora::radioPrete() {
  if (radioDemarree) return &radio;
#if CARTE_TOUR
  gpio_hold_dis((gpio_num_t)BROCHE_LORA_EN);         // maintenue à l'état bas pendant la veille
  pinMode(BROCHE_LORA_EN, OUTPUT);
  digitalWrite(BROCHE_LORA_EN, HIGH);                // alimente le module radio
  delay(10);
  spiLora.begin(9, 11, 10, 8);
#else
  SPI.begin(9, 11, 10, 8);
#endif
  int16_t e = radio.begin(868.0, 125.0, 9, 7, RADIOLIB_SX126X_SYNC_WORD_PRIVATE, 14, 8, 1.8, false);
  if (e != RADIOLIB_ERR_NONE) {
    journalf("LoRa : radio introuvable (code %d)\n", e);
    return nullptr;
  }
  radioDemarree = true;
  return &radio;
}

void Lora::couper() {
  _pret = false;
  radioDemarree = false;
}

// Session LoRaWAN conservée pendant la veille profonde (la mémoire RTC n'est perdue qu'à la
// coupure d'alimentation ou au téléversement)
RTC_DATA_ATTR static uint8_t sessionRtc[RADIOLIB_LORAWAN_SESSION_BUF_SIZE];
RTC_DATA_ATTR static bool sessionRtcValide = false;
// Échecs de connexion successifs : on espace les tentatives pour économiser la batterie
RTC_DATA_ATTR static uint8_t echecsConnexion = 0;
RTC_DATA_ATTR static uint16_t tentativesSautees = 0;
RTC_DATA_ATTR static uint32_t heureReseauLe = 0;    // epoch de la dernière mise à l'heure par le réseau
static bool heureDemandee = false;

static uint64_t hexVersU64(const String& h) {
  uint64_t v = 0;
  for (size_t i = 0; i < h.length(); i++) {
    char c = h[i];
    uint8_t d = isdigit(c) ? c - '0' : (toupper(c) - 'A' + 10);
    v = (v << 4) | (d & 0x0F);
  }
  return v;
}

static bool hexVersOctets(const String& h, uint8_t* sortie, size_t n) {
  if (h.length() != n * 2) return false;
  for (size_t i = 0; i < n; i++) {
    char tmp[3] = { h[2 * i], h[2 * i + 1], 0 };
    if (!isxdigit(tmp[0]) || !isxdigit(tmp[1])) return false;
    sortie[i] = (uint8_t)strtoul(tmp, nullptr, 16);
  }
  return true;
}

static uint8_t appKey[16];

bool Lora::demarrer(const String& devEuiHex, const String& joinEuiHex, const String& appKeyHex) {
  _pret = false;
  if (!hexVersOctets(appKeyHex, appKey, 16)) {
    journalln("LoRa : AppKey absente ou invalide (à saisir depuis le téléphone)");
    return false;
  }
  radioDemarree = false;                             // radio réinitialisée à chaque démarrage LoRaWAN
  if (!radioPrete()) {
    _etat.code = RADIOLIB_ERR_CHIP_NOT_FOUND;
    return false;
  }
  int16_t e;
  // LoRaWAN 1.0.x : une seule clé (AppKey), nwkKey = NULL
  e = noeud.beginOTAA(hexVersU64(joinEuiHex), hexVersU64(devEuiHex), nullptr, appKey);
  noeud.setSleepFunction(attenteLora);
  if (e != RADIOLIB_ERR_NONE) {
    journalf("LoRa : identifiants refusés (code %d)\n", e);
    _etat.code = e;
    return false;
  }
  // Nonces de connexion gardés en flash
  Preferences nvs;
  nvs.begin("lorawan", true);
  if (nvs.getBytesLength("nonces") == RADIOLIB_LORAWAN_NONCES_BUF_SIZE) {
    uint8_t tampon[RADIOLIB_LORAWAN_NONCES_BUF_SIZE];
    nvs.getBytes("nonces", tampon, sizeof(tampon));
    e = noeud.setBufferNonces(tampon);
    if (e != RADIOLIB_ERR_NONE) journalf("LoRa : nonces ignorés (code %d, clé changée ?)\n", e);
  }
  nvs.end();
  // Session gardée pendant la veille
  if (sessionRtcValide) {
    e = noeud.setBufferSession(sessionRtc);
    if (e != RADIOLIB_ERR_NONE) { sessionRtcValide = false; journalf("LoRa : session ignorée (code %d)\n", e); }
  }
  _pret = true;
  return true;
}

bool Lora::connecter() {
  if (noeud.isActivated()) return true;
  // Après 3 échecs, une tentative seulement un réveil sur 4 (puis sur 8, 16 au plus)
  if (echecsConnexion >= 3) {
    uint16_t pas = 1U << min<uint8_t>(echecsConnexion - 1, 4);
    if (++tentativesSautees < pas) {
      journalf("LoRa : connexion reportée (%u échecs, prochain essai dans %u réveil(s))\n",
               echecsConnexion, pas - tentativesSautees);
      return false;
    }
    tentativesSautees = 0;
  }
  if (!sessionRtcValide) journalln("LoRa : connexion au réseau (join)…");
  uint32_t t0 = millis();
  int16_t e = noeud.activateOTAA();
  // Nonces à garder après chaque vraie tentative de connexion, réussie ou non (inutile quand la
  // session est seulement restaurée depuis la mémoire RTC)
  if (e != RADIOLIB_LORAWAN_SESSION_RESTORED) {
    Preferences nvs;
    nvs.begin("lorawan", false);
    nvs.putBytes("nonces", noeud.getBufferNonces(), RADIOLIB_LORAWAN_NONCES_BUF_SIZE);
    nvs.end();
  }
  _etat.code = e;
  if (e == RADIOLIB_LORAWAN_NEW_SESSION || e == RADIOLIB_LORAWAN_SESSION_RESTORED) {
    journalf("LoRa : %s en %lu ms, adresse %08lX\n",
             e == RADIOLIB_LORAWAN_NEW_SESSION ? "connecté" : "session restaurée",
             (unsigned long)(millis() - t0), (unsigned long)noeud.getDevAddr());
    echecsConnexion = 0;
    tentativesSautees = 0;
    noeud.setADR(true);
    noeud.setDutyCycle(true, 1250);                  // politique d'usage équitable TTN (30 s/jour)
    sauverSession();
    return true;
  }
  if (echecsConnexion < 255) echecsConnexion++;
  journalf("LoRa : échec de connexion (code %d%s) en %lu ms\n", e,
           e == RADIOLIB_ERR_NO_JOIN_ACCEPT ? ", pas de réponse : passerelle hors de portée, ou clés différentes dans TTN" : "",
           (unsigned long)(millis() - t0));
  return false;
}

bool Lora::envoyer(const uint8_t* donnees, size_t taille, uint8_t port) {
  if (!_pret) return false;
  _etat.quandMs = millis();
  _etat.quandEpoch = Horloge::valide() ? (uint32_t)Horloge::epoch() : 0;
  if (!connecter()) { _etat.connecte = false; return false; }
  _etat.connecte = true;
  uint32_t attente = noeud.timeUntilUplink();
  if (attente > 0) {
    journalf("LoRa : envoi reporté (temps d'antenne : encore %lu s à attendre)\n", (unsigned long)(attente / 1000));
    _etat.code = RADIOLIB_ERR_UPLINK_UNAVAILABLE;
    return false;
  }
  demanderHeure();
  LoRaWANEvent_t montant, descendant;
  uint8_t recu[32];
  size_t tailleRecue = 0;
  int16_t e = noeud.sendReceive(donnees, taille, port, recu, &tailleRecue, false, &montant, &descendant);
  _etat.code = e < 0 ? e : 0;
  _etat.toaMs = noeud.getLastToA();
  _etat.trames = noeud.getFCntUp();
  if (e > 0) { _etat.rssi = (int16_t)radio.getRSSI(); _etat.snr = radio.getSNR(); }
  if (e > 0) lireHeure();
  heureDemandee = false;
  sauverSession();
  if (e < RADIOLIB_ERR_NONE) {
    journalf("LoRa : échec d'envoi (code %d)\n", e);
    if (e == RADIOLIB_ERR_NETWORK_NOT_JOINED || e == RADIOLIB_ERR_SESSION_DISCARDED) oublier(false);
    return false;
  }
  journalf("LoRa : trame n°%lu envoyée (%u octets, port %u, %lu ms d'antenne, DR%u)%s\n",
           (unsigned long)montant.fCnt, (unsigned)taille, port, (unsigned long)_etat.toaMs, montant.datarate,
           e > 0 ? ", réponse du réseau reçue" : "");
  return true;
}

// Heure du réseau (commande MAC DeviceTime, LoRaWAN 1.0.3) : la réponse arrive dans la fenêtre de
// réception qui suit l'envoi. Une fois par jour au plus (TTN : 10 descendants par jour et par carte),
// toutes les 6 h pour la tour (elle affiche l'heure et donne la sienne aux cartes ; chaque réponse
// mesure aussi la dérive de son horloge), et tout de suite si la carte n'a pas d'heure.
void Lora::demanderHeure() {
  bool besoin = !Horloge::valide() || !heureReseauLe ||
                (uint32_t)Horloge::epoch() - heureReseauLe >= (CARTE_TOUR ? 6UL : 24UL) * 3600;
  if (!besoin) return;
  if (noeud.sendMacCommandReq(RADIOLIB_LORAWAN_MAC_DEVICE_TIME) == RADIOLIB_ERR_NONE) heureDemandee = true;
}

void Lora::lireHeure() {
  if (!heureDemandee) return;
  uint32_t t = 0;
  uint16_t ms = 0;
  if (noeud.getMacDeviceTimeAns(&t, &ms, true) != RADIOLIB_ERR_NONE) return;
  if (!Horloge::recaler((int64_t)t)) return;
  heureReseauLe = t;
  journalf("LoRa : heure reçue du réseau (%s)\n", Horloge::iso8601((time_t)t).c_str());
}

size_t Lora::chargeMax() {
  if (!_pret || !noeud.isActivated()) return 51;
  return noeud.getMaxPayloadLen();
}

void Lora::sauverSession() {
  if (!noeud.isActivated()) return;
  memcpy(sessionRtc, noeud.getBufferSession(), RADIOLIB_LORAWAN_SESSION_BUF_SIZE);
  sessionRtcValide = true;
}

RTC_DATA_ATTR static EtatLora etatRtc;

// Attente demandée par RadioLib (précise à 1 ms près) : veille légère jusqu'à 8 ms avant la fin, puis
// attente active. Seulement pour les longues attentes (délais RX1/RX2, émission longue) : pendant une
// fenêtre de réception (< 500 ms), l'interruption DIO1 d'une trame reçue serait manquée en veille.
static bool sommeilLora = false;
static void attenteLora(RadioLibTime_t ms) {
  uint32_t debut = micros();
  if (sommeilLora && ms >= 500) {
    float avant = Energie::fondActuel();
    Energie::courant(I_VEILLE);
    esp_sleep_enable_timer_wakeup((uint64_t)(ms - 8) * 1000ULL);
    esp_light_sleep_start();
    esp_sleep_disable_wakeup_source(ESP_SLEEP_WAKEUP_TIMER);
    Energie::courant(avant);
  }
  while (micros() - debut < ms * 1000UL) delayMicroseconds(50);
}
void Lora::permettreSommeil(bool oui) { sommeilLora = oui; }
void Lora::sauverEtat() { etatRtc = _etat; }
void Lora::reprendreEtat() { _etat = etatRtc; _etat.quandMs = 0; }   // millis() repart de zéro

void Lora::oublier(bool aussiNonces) {
  noeud.clearSession();
  sessionRtcValide = false;
  echecsConnexion = 0;
  tentativesSautees = 0;
  _etat.connecte = false;
  if (!aussiNonces) return;
  Preferences nvs;
  nvs.begin("lorawan", false);
  nvs.clear();
  nvs.end();
}

// (La clé manquante est signalée par l'appelant, qui connaît les réglages.) Sur batterie, la radio est
// coupée entre deux envois : la session gardée en mémoire compte alors comme connectée.
String Lora::texteEtat() const {
  if (!_pret) {
    if (_etat.code == RADIOLIB_ERR_CHIP_NOT_FOUND) return "erreur radio (" + String(_etat.code) + ")";
    if (_etat.connecte || sessionRtcValide) return "connecté (radio en veille entre deux envois)";
    return _etat.code ? "non connecté (" + String(_etat.code) + ")" : "pas encore connecté";
  }
  if (noeud.isActivated()) return "connecté";
  if (_etat.quandMs == 0 && _etat.quandEpoch == 0) return "pas encore connecté";
  return "non connecté (" + String(_etat.code) + ")";
}

#endif
