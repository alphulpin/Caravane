// ==== Caravane =======================================================================
// LiaisonLocale.cpp — firmware CaravaneDemo, version 0.14.0 — dernière modification : 2026-12-12
// Auteur : Alexandre Phulpin (développement assisté par Claude)
// Dépôt : https://github.com/alphulpin/Caravane
// ====
#include "LiaisonLocale.h"
#include "Journal.h"

String CarteDistante::nom() const {
  char t[7];
  snprintf(t, sizeof t, "%02X%02X%02X", serie[3], serie[4], serie[5]);
  return t;
}

#if !CONFIG_IDF_TARGET_ESP32S3

// ---------- V2 : pas de radio LoRa ----------
void LiaisonLocale::charger() {}
void LiaisonLocale::oublier() {}
bool LiaisonLocale::envoyerReleve(const Releve&) { return false; }
bool LiaisonLocale::demanderAppairage() { return false; }
void LiaisonLocale::ecouter() {}
void LiaisonLocale::suspendre() {}
void LiaisonLocale::reprendre() {}
bool LiaisonLocale::traiter() { return false; }
void LiaisonLocale::ouvrirAppairage(uint32_t) {}
bool LiaisonLocale::appairageOuvert() const { return false; }
bool LiaisonLocale::candidat(String&) const { return false; }
void LiaisonLocale::accepterCandidat() {}
String LiaisonLocale::evenement() { return String(); }
size_t LiaisonLocale::historique(uint8_t, uint32_t, Releve*, size_t) { return 0; }
int8_t LiaisonLocale::chercherNom(const String&) const { return -1; }
bool LiaisonLocale::nommer(uint8_t, const String&) { return false; }
bool LiaisonLocale::choisirPression(int8_t) { return false; }
void LiaisonLocale::restaurer() {}

#else

#include <RadioLib.h>
#include <Preferences.h>
#include "mbedtls/md.h"
#include "mbedtls/sha256.h"
#include "mbedtls/ecdh.h"
#include "mbedtls/ccm.h"
#include "esp_random.h"
#include "Lora.h"
#include "Releves.h"
#include "Horloge.h"
#include "Identite.h"

// ---------- Radio (voir docs/liaison-locale.md) ----------
static constexpr float   FREQ_MHZ = 869.525f;   // sous-bande à 10 % de temps d'émission
static constexpr uint8_t SF = 7, CR = 5, MOT_SYNCHRO = 0x12, PREAMBULE = 8;
static constexpr float   BANDE_KHZ = 125.0f;
static constexpr int8_t  PUISSANCE = 14, PUISSANCE_APPAIRAGE = 0;   // dBm
static constexpr uint32_t FENETRE_ACCUSE_MS = 1500;
static constexpr uint8_t BROCHE_DIO1 = 14;
static constexpr uint8_t VERSION = 1;
enum : uint8_t { T_RELEVE = 1, T_DERNIER = 2, T_ANNONCE = 3, T_APPAIRAGE = 4, T_ACCUSE = 8, T_REP_APPAIRAGE = 9 };
static constexpr size_t EN_TETE = 7, SIGNATURE = 4, TAG = 8;

static volatile bool recu = false;
static void IRAM_ATTR surReception() { recu = true; }

// ---------- Outils ----------
static void u16(uint8_t* p, uint16_t v) { p[0] = v & 0xFF; p[1] = v >> 8; }
static void u32(uint8_t* p, uint32_t v) { for (uint8_t i = 0; i < 4; i++) p[i] = (v >> (8 * i)) & 0xFF; }
static uint16_t lu16(const uint8_t* p) { return p[0] | (p[1] << 8); }
static uint32_t lu32(const uint8_t* p) { return p[0] | (p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24); }

static int aleatoire(void*, unsigned char* sortie, size_t n) { esp_fill_random(sortie, n); return 0; }

// 4 premiers octets du HMAC-SHA256 (clé réseau, données)
static void signer(const uint8_t cle[16], const uint8_t* d, size_t n, uint8_t sortie[4]) {
  uint8_t h[32];
  mbedtls_md_hmac(mbedtls_md_info_from_type(MBEDTLS_MD_SHA256), cle, 16, d, n, h);
  memcpy(sortie, h, SIGNATURE);
}
static bool signatureValide(const uint8_t cle[16], const uint8_t* trame, size_t n) {
  if (n < EN_TETE + SIGNATURE) return false;
  uint8_t s[SIGNATURE];
  signer(cle, trame, n - SIGNATURE, s);
  uint8_t diff = 0;
  for (uint8_t i = 0; i < SIGNATURE; i++) diff |= s[i] ^ trame[n - SIGNATURE + i];
  return diff == 0;
}

static uint16_t reseauDe(const uint8_t cle[16]) {
  uint8_t h[32];
  mbedtls_sha256(cle, 16, h, 0);
  return lu16(h);
}

static void enTete(uint8_t* t, uint8_t type, uint16_t reseau, uint16_t carte, uint16_t compteur) {
  t[0] = (VERSION << 4) | type;
  u16(t + 1, reseau);
  u16(t + 3, carte);
  u16(t + 5, compteur);
}

// Compteur de trames du capteur : continue pendant la veille (RTC) ; repris de la flash après une
// coupure, avec 64 d'avance (la flash n'est réécrite que toutes les 64 trames)
RTC_DATA_ATTR static uint16_t compteurRtc = 0;
RTC_DATA_ATTR static bool compteurValide = false;
static uint16_t prochainCompteur() {
  Preferences nvs;
  if (!compteurValide) {
    nvs.begin("locale", false);
    compteurRtc = nvs.getUShort("cpt", 0) + 64;
    nvs.putUShort("cpt", compteurRtc);
    nvs.end();
    compteurValide = true;
  }
  compteurRtc++;
  if ((compteurRtc & 63) == 0) {
    nvs.begin("locale", false);
    nvs.putUShort("cpt", compteurRtc);
    nvs.end();
  }
  return compteurRtc;
}

// ---------- Échange de clés (appairage) ----------
struct Echange {
  mbedtls_ecp_group grp;
  mbedtls_mpi d;
  mbedtls_ecp_point q;
  Echange()  { mbedtls_ecp_group_init(&grp); mbedtls_mpi_init(&d); mbedtls_ecp_point_init(&q); }
  ~Echange() { mbedtls_ecp_group_free(&grp); mbedtls_mpi_free(&d); mbedtls_ecp_point_free(&q); }

  bool generer(uint8_t pub[32]) {
    size_t n = 0;
    return mbedtls_ecp_group_load(&grp, MBEDTLS_ECP_DP_CURVE25519) == 0 &&
           mbedtls_ecp_gen_keypair(&grp, &d, &q, aleatoire, nullptr) == 0 &&
           mbedtls_ecp_point_write_binary(&grp, &q, MBEDTLS_ECP_PF_UNCOMPRESSED, &n, pub, 32) == 0 && n == 32;
  }
  // Clé de session : SHA-256 du secret partagé, 16 premiers octets
  bool session(const uint8_t pubAutre[32], uint8_t cle[16]) {
    mbedtls_ecp_point qa;
    mbedtls_mpi z;
    mbedtls_ecp_point_init(&qa);
    mbedtls_mpi_init(&z);
    uint8_t s[32], h[32];
    bool ok = mbedtls_ecp_point_read_binary(&grp, &qa, pubAutre, 32) == 0 &&
              mbedtls_ecdh_compute_shared(&grp, &z, &qa, &d, aleatoire, nullptr) == 0 &&
              mbedtls_mpi_write_binary_le(&z, s, 32) == 0;
    if (ok) { mbedtls_sha256(s, 32, h, 0); memcpy(cle, h, 16); }
    mbedtls_ecp_point_free(&qa);
    mbedtls_mpi_free(&z);
    return ok;
  }
};

// AES-128-CCM, nonce nul (clé de session à usage unique), en-tête de trame en données associées
static bool chiffrer(const uint8_t cle[16], const uint8_t* ad, size_t nad, const uint8_t* clair, size_t n,
                     uint8_t* chiffre, uint8_t tag[TAG]) {
  mbedtls_ccm_context c;
  mbedtls_ccm_init(&c);
  uint8_t iv[12] = {};
  bool ok = mbedtls_ccm_setkey(&c, MBEDTLS_CIPHER_ID_AES, cle, 128) == 0 &&
            mbedtls_ccm_encrypt_and_tag(&c, n, iv, sizeof iv, ad, nad, clair, chiffre, tag, TAG) == 0;
  mbedtls_ccm_free(&c);
  return ok;
}
static bool dechiffrer(const uint8_t cle[16], const uint8_t* ad, size_t nad, const uint8_t* chiffre, size_t n,
                       uint8_t* clair, const uint8_t tag[TAG]) {
  mbedtls_ccm_context c;
  mbedtls_ccm_init(&c);
  uint8_t iv[12] = {};
  bool ok = mbedtls_ccm_setkey(&c, MBEDTLS_CIPHER_ID_AES, cle, 128) == 0 &&
            mbedtls_ccm_auth_decrypt(&c, n, iv, sizeof iv, ad, nad, chiffre, clair, tag, TAG) == 0;
  mbedtls_ccm_free(&c);
  return ok;
}

// ---------- Commun ----------

void LiaisonLocale::charger() {
  Identite::octets(_serie);
  Preferences nvs;
  nvs.begin("locale", true);
  _appairee = nvs.getBytes("cle", _cle, 16) == 16;
  _nb = 0;
#if CARTE_TOUR
  uint8_t liste[LOC_CARTES_MAX * 6];
  size_t n = nvs.getBytes("cartes", liste, sizeof liste);
  for (size_t i = 0; i + 6 <= n && _nb < LOC_CARTES_MAX; i += 6) {
    _cartes[_nb] = CarteDistante();
    memcpy(_cartes[_nb].serie, liste + i, 6);
    _nb++;
  }
  char noms[LOC_CARTES_MAX * 13] = {};
  nvs.getBytes("noms", noms, sizeof noms);
  for (uint8_t i = 0; i < _nb; i++) { memcpy(_cartes[i].libelle, noms + 13 * i, 12); _cartes[i].libelle[12] = 0; }
  _pression = nvs.getChar("pression", -1);
  if (_pression >= _nb) _pression = -1;
#endif
  nvs.end();
#if CARTE_TOUR
  if (!_appairee) {                                // la tour crée la clé de son réseau
    esp_fill_random(_cle, 16);
    nvs.begin("locale", false);
    nvs.putBytes("cle", _cle, 16);
    nvs.end();
    _appairee = true;
    journalln("Liaison locale : clé réseau créée");
  }
#endif
  _reseau = _appairee ? reseauDe(_cle) : 0;
  if (_appairee) journalf("Liaison locale : réseau %04X%s\n", _reseau, CARTE_TOUR ? "" : " (appairée)");
  else journalln("Liaison locale : non appairée (appui sur le bouton de la tour, puis sur celui de la carte)");
}

void LiaisonLocale::oublier() {
  Preferences nvs;
  nvs.begin("locale", false);
#if CARTE_TOUR
  nvs.remove("cartes");
  nvs.remove("noms");
  nvs.remove("pression");
  _nb = 0;
  _pression = -1;
  journalln("Liaison locale : cartes oubliées");
#else
  nvs.remove("cle");
  _appairee = false;
  _reseau = 0;
  journalln("Liaison locale : clé oubliée, carte non appairée");
#endif
  nvs.end();
}

bool LiaisonLocale::configurerRadio(int8_t puissance) {
  SX1262* r = Lora::radioPrete();
  if (!r) return false;
  r->standby();
  bool ok = r->setFrequency(FREQ_MHZ) == RADIOLIB_ERR_NONE &&
            r->setBandwidth(BANDE_KHZ) == RADIOLIB_ERR_NONE &&
            r->setSpreadingFactor(SF) == RADIOLIB_ERR_NONE &&
            r->setCodingRate(CR) == RADIOLIB_ERR_NONE &&
            r->setSyncWord(MOT_SYNCHRO) == RADIOLIB_ERR_NONE &&
            r->setPreambleLength(PREAMBULE) == RADIOLIB_ERR_NONE &&
            r->invertIQ(false) == RADIOLIB_ERR_NONE &&
            r->setOutputPower(puissance) == RADIOLIB_ERR_NONE;
  if (!ok) journalln("Liaison locale : réglage radio refusé");
  return ok;
}

// ---------- Capteur ----------

bool LiaisonLocale::envoyerReleve(const Releve& rel) {
  if (!_appairee || CARTE_TOUR) return false;
  if (!configurerRadio(PUISSANCE)) return false;
  SX1262* radio = Lora::radioPrete();
  uint8_t corps[64];
  size_t nc = trameReleve(rel, corps);             // format du port 1 ; on retire l'octet de version
  uint8_t t[EN_TETE + 2 + 64 + SIGNATURE];
  uint16_t numero = _serie[4] << 8 | _serie[5];
  uint16_t cpt = prochainCompteur();
  enTete(t, T_RELEVE, _reseau, numero, cpt);
  size_t n = EN_TETE;
  t[n++] = 0;                                      // version de réglages appliquée (aucune pour l'instant)
  t[n++] = (rel.secteur() ? 0x01 : 0) | (_sansAccuse >= 4 ? 0x02 : 0) | (Horloge::valide() ? 0 : 0x04);
  memcpy(t + n, corps + 1, nc - 1);
  n += nc - 1;
  signer(_cle, t, n, t + n);
  n += SIGNATURE;

  int16_t e = radio->transmit(t, n);
  if (e != RADIOLIB_ERR_NONE) { journalf("Liaison locale : émission impossible (code %d)\n", e); return false; }
  uint8_t a[64];
  e = radio->receive(a, sizeof a, FENETRE_ACCUSE_MS);
  size_t na = e == RADIOLIB_ERR_NONE ? radio->getPacketLength(false) : 0;
  radio->sleep();
  bool ok = na >= EN_TETE + 13 + SIGNATURE && a[0] == ((VERSION << 4) | T_ACCUSE) &&
            lu16(a + 1) == _reseau && lu16(a + 3) == numero && lu16(a + 5) == cpt && signatureValide(_cle, a, na);
  if (!ok) {
    if (_sansAccuse < 255) _sansAccuse++;
    journalf("Liaison locale : relevé n°%lu envoyé, pas d'accusé de la tour\n", (unsigned long)rel.numero);
    return false;
  }
  _sansAccuse = 0;
  uint32_t heure = lu32(a + EN_TETE);
  if (heure && (!Horloge::valide() || llabs((long long)Horloge::epoch() - (long long)heure) > 1)) {
    Horloge::regler((int64_t)heure);
    journalf("Liaison locale : heure recalée sur la tour (%s)\n", Horloge::iso8601((time_t)heure).c_str());
  }
  journalf("Liaison locale : relevé n°%lu acquitté par la tour\n", (unsigned long)rel.numero);
  return true;
}

bool LiaisonLocale::demanderAppairage() {
  if (_appairee || CARTE_TOUR) return false;
  if (!configurerRadio(PUISSANCE_APPAIRAGE)) return false;
  SX1262* radio = Lora::radioPrete();
  Echange ech;
  uint8_t pub[32];
  if (!ech.generer(pub)) { journalln("Liaison locale : génération de clé impossible"); return false; }
  uint8_t t[EN_TETE + 6 + 1 + 3 + 1 + 32];
  uint16_t numero = _serie[4] << 8 | _serie[5];
  uint16_t cpt = prochainCompteur();
  enTete(t, T_APPAIRAGE, 0, numero, cpt);
  size_t n = EN_TETE;
  memcpy(t + n, _serie, 6); n += 6;
  t[n++] = 2;                                      // type de carte : 1 V2, 2 V3, 3 tour, 4 capteur simple
  t[n++] = 0; t[n++] = 13; t[n++] = 0;             // firmware 0.13.0
  t[n++] = 0;                                      // grandeurs mesurées (masque) : à venir
  memcpy(t + n, pub, 32); n += 32;

  int16_t e = radio->transmit(t, n);
  if (e != RADIOLIB_ERR_NONE) { journalf("Liaison locale : émission impossible (code %d)\n", e); return false; }
  journalln("Liaison locale : demande d'appairage envoyée");
  // (la réponse n'arrive que si la tour cherche des cartes et que la carte a été acceptée par USER)
  uint8_t a[96];
  e = radio->receive(a, sizeof a, FENETRE_ACCUSE_MS);
  size_t na = e == RADIOLIB_ERR_NONE ? radio->getPacketLength(false) : 0;
  radio->sleep();
  const size_t secret = 16 + 4;                    // clé réseau + heure
  if (na != EN_TETE + 32 + secret + TAG || a[0] != ((VERSION << 4) | T_REP_APPAIRAGE) ||
      lu16(a + 3) != numero || lu16(a + 5) != cpt) return false;
  uint8_t cleSession[16], clair[secret];
  if (!ech.session(a + EN_TETE, cleSession)) return false;
  if (!dechiffrer(cleSession, a, EN_TETE, a + EN_TETE + 32, secret, clair, a + EN_TETE + 32 + secret)) {
    journalln("Liaison locale : réponse d'appairage invalide");
    return false;
  }
  memcpy(_cle, clair, 16);
  _reseau = reseauDe(_cle);
  _appairee = true;
  _sansAccuse = 0;
  Preferences nvs;
  nvs.begin("locale", false);
  nvs.putBytes("cle", _cle, 16);
  nvs.end();
  uint32_t heure = lu32(clair + 16);
  if (heure) Horloge::regler((int64_t)heure);
  journalf("Liaison locale : appairée au réseau %04X\n", _reseau);
  return true;
}

// ---------- Tour ----------

void LiaisonLocale::ecouter() {
  if (!CARTE_TOUR) return;
  if (!_journal.pret() && _journal.demarrer()) restaurer();   // premier appel : LittleFS est monté
  bool avant = _ecoute;
  _ecoute = false;
  if (!configurerRadio(PUISSANCE)) return;
  SX1262* radio = Lora::radioPrete();
  radio->setPacketReceivedAction(surReception);    // le LoRaWAN remplace cette action : on la remet
  recu = false;
  int16_t e = radio->startReceive();
  if (e == RADIOLIB_ERR_NONE) {
    if (!avant) journalln("Liaison locale : écoute sur 869,525 MHz");
    _ecoute = true;
  } else journalf("Liaison locale : réception impossible (code %d)\n", e);
}

// En veille légère, le réveil par DIO1 passe la broche en interruption « sur niveau » : une
// interruption attachée se déclencherait en boucle tant que DIO1 est haute. On la retire avant la
// veille et on la remet au réveil ; traiter() lit aussi le niveau de DIO1.
void LiaisonLocale::suspendre() {
  SX1262* radio = _ecoute ? Lora::radioPrete() : nullptr;
  if (radio) radio->clearPacketReceivedAction();
}

void LiaisonLocale::reprendre() {
  SX1262* radio = _ecoute ? Lora::radioPrete() : nullptr;
  if (radio) radio->setPacketReceivedAction(surReception);
}

void LiaisonLocale::ouvrirAppairage(uint32_t ms) {
  _appairageJusqua = millis() + ms;
  _appairageOuvertFlag = true;
  journalln("Liaison locale : recherche de nouvelles cartes pendant 2 min");
}

bool LiaisonLocale::appairageOuvert() const {
  return _appairageOuvertFlag && (int32_t)(_appairageJusqua - millis()) > 0;
}

bool LiaisonLocale::candidat(String& nom) const {
  if (!_candidat || !appairageOuvert()) return false;
  char t[7];
  snprintf(t, sizeof t, "%02X%02X%02X", _serieCandidat[3], _serieCandidat[4], _serieCandidat[5]);
  nom = t;
  return true;
}

void LiaisonLocale::accepterCandidat() {
  if (!_candidat) return;
  _candidatAccepte = true;
  _appairageJusqua = millis() + 30000;             // la carte redemande dans les 10 s
  _appairageOuvertFlag = true;
  journalln("Liaison locale : carte acceptée, attente de sa prochaine demande");
}

// Dernières valeurs de chaque carte appairée, relues du journal (après un redémarrage de la tour)
void LiaisonLocale::restaurer() {
  for (uint8_t i = 0; i < _nb; i++) {
    CarteDistante& c = _cartes[i];
    Releve r;
    if (!_journal.dernier(c.numero(), r)) continue;
    c.vue = true;
    c.recuLe = r.horodatage;
    c.recuMs = 0;
    c.releve = r.numero;
    c.etat = r.secteur() ? 0x01 : 0;
    c.nb = min<uint8_t>(r.nb, LOC_VOIES_MAX);
    memcpy(c.voies, r.voies, c.nb);
    memcpy(c.valeurs, r.valeurs, c.nb * sizeof(int16_t));
  }
}

size_t LiaisonLocale::historique(uint8_t i, uint32_t depuis, Releve* sortie, size_t max) {
  if (i >= _nb) return 0;
  return _journal.historique(_cartes[i].numero(), depuis, sortie, max);
}

String LiaisonLocale::evenement() {
  String e = _evenement;
  _evenement = "";
  return e;
}

int8_t LiaisonLocale::chercher(const uint8_t* serie) const {
  for (uint8_t i = 0; i < _nb; i++) if (memcmp(_cartes[i].serie, serie, 6) == 0) return i;
  return -1;
}

int8_t LiaisonLocale::chercherNumero(uint16_t numero) const {
  for (uint8_t i = 0; i < _nb; i++) if (_cartes[i].numero() == numero) return i;
  return -1;
}

void LiaisonLocale::enregistrerCartes() {
  uint8_t liste[LOC_CARTES_MAX * 6];
  char noms[LOC_CARTES_MAX * 13] = {};
  for (uint8_t i = 0; i < _nb; i++) {
    memcpy(liste + 6 * i, _cartes[i].serie, 6);
    memcpy(noms + 13 * i, _cartes[i].libelle, 13);
  }
  Preferences nvs;
  nvs.begin("locale", false);
  nvs.putBytes("cartes", liste, 6 * _nb);
  nvs.putBytes("noms", noms, 13 * _nb);
  nvs.putChar("pression", _pression);
  nvs.end();
}

int8_t LiaisonLocale::chercherNom(const String& nom) const {
  for (uint8_t i = 0; i < _nb; i++)
    if (nom.equalsIgnoreCase(_cartes[i].nom()) || (_cartes[i].libelle[0] && nom.equalsIgnoreCase(_cartes[i].libelle))) return i;
  return -1;
}

bool LiaisonLocale::nommer(uint8_t i, const String& libelle) {
  if (i >= _nb) return false;
  strlcpy(_cartes[i].libelle, libelle.c_str(), sizeof _cartes[i].libelle);
  enregistrerCartes();
  journalf("Liaison locale : carte %s nommée « %s »\n", _cartes[i].nom().c_str(), _cartes[i].libelle);
  return true;
}

bool LiaisonLocale::choisirPression(int8_t i) {
  if (i >= (int8_t)_nb) return false;
  _pression = i < 0 ? -1 : i;
  enregistrerCartes();
  return true;
}

bool LiaisonLocale::traiter() {
  if (!CARTE_TOUR || !_ecoute) return false;
  // En veille légère, l'interruption peut être manquée : DIO1 reste haute tant que la trame n'est pas lue
  if (!recu && digitalRead(BROCHE_DIO1) != HIGH) return false;
  recu = false;
  SX1262* radio = Lora::radioPrete();
  if (!radio) return false;
  uint8_t t[128];
  size_t n = radio->getPacketLength(true);
  int16_t e = radio->readData(t, min(n, sizeof t));
  int16_t rssi = (int16_t)radio->getRSSI();
  float snr = radio->getSNR();
  bool traitee = false;
  journalf("Liaison locale : trame reçue (%u octets, type %u, code %d, %d dBm)\n",
           (unsigned)n, n ? (unsigned)(t[0] & 0x0F) : 0, e, rssi);   // diagnostic
  if (e == RADIOLIB_ERR_NONE && n >= EN_TETE && (t[0] >> 4) == VERSION) {
    uint8_t type = t[0] & 0x0F;
    if (type == T_RELEVE) { repondreReleve(t, n, rssi, snr); traitee = true; }
    else if (type == T_APPAIRAGE) { repondreAppairage(t, n); traitee = true; }
  }
  recu = false;                                    // l'émission de la réponse a pu lever DIO1
  radio->startReceive();
  return traitee;
}

void LiaisonLocale::repondreReleve(const uint8_t* t, size_t n, int16_t rssi, float snr) {
  if (lu16(t + 1) != _reseau || !signatureValide(_cle, t, n) || n < EN_TETE + 2 + 6 + SIGNATURE) return;
  uint16_t numero = lu16(t + 3), cpt = lu16(t + 5);
  int8_t i = chercherNumero(numero);
  if (i < 0) return;                               // signée avec notre clé, mais carte inconnue : on ignore
  CarteDistante& c = _cartes[i];
  if (c.compteurConnu) {
    uint16_t ecart = cpt - c.compteur;
    if (ecart == 0 || ecart > 30000) { journalf("Liaison locale : trame rejouée ignorée (%s)\n", c.nom().c_str()); return; }
  }
  // Réponse d'abord : le capteur n'écoute que 1,5 s
  uint8_t a[EN_TETE + 13 + SIGNATURE];
  enTete(a, T_ACCUSE, _reseau, numero, cpt);
  size_t k = EN_TETE;
  uint32_t heure = Horloge::valide() ? (uint32_t)Horloge::epoch() : 0;
  u32(a + k, heure); k += 4;
  u16(a + k, 0); k += 2;                           // millisecondes (pas encore utilisées)
  u16(a + k, 0); k += 2;                           // période attribuée (0 = inchangée ; étape 4)
  u16(a + k, 0); k += 2;                           // décalage du créneau (étape 4)
  a[k++] = 0;                                      // version des réglages joints : aucun
  a[k++] = 0; a[k++] = 0;                          // (réservé)
  signer(_cle, a, k, a + k);
  k += SIGNATURE;
  delay(30);
  Lora::radioPrete()->transmit(a, k);

  // Puis on range la valeur
  c.compteur = cpt;
  c.compteurConnu = true;
  c.vue = true;
  c.recuLe = heure;
  c.recuMs = millis();
  c.rssi = rssi;
  c.snr = snr;
  c.etat = t[EN_TETE + 1];
  const uint8_t* p = t + EN_TETE + 2;              // n° de relevé, drapeaux, n, voies
  c.releve = lu32(p);
  uint8_t nb = min<uint8_t>(p[5], LOC_VOIES_MAX);
  if (EN_TETE + 2 + 6 + 3 * (size_t)nb + SIGNATURE > n) nb = 0;
  c.nb = nb;
  for (uint8_t v = 0; v < nb; v++) { c.voies[v] = p[6 + 3 * v]; c.valeurs[v] = (int16_t)lu16(p + 7 + 3 * v); }
  Releve r = {};                                   // dans le journal de la tour (historiques)
  r.numero = c.releve;
  r.horodatage = heure;
  r.drapeaux = (c.etat & 0x01) ? Releve::SECTEUR : 0;
  r.nb = nb;
  memcpy(r.voies, c.voies, nb);
  memcpy(r.valeurs, c.valeurs, nb * sizeof(int16_t));
  _journal.ajouter(numero, r);
  journalf("Liaison locale : relevé n°%lu de %s (%d dBm, SNR %.1f, %u valeurs)\n",
           (unsigned long)c.releve, c.nom().c_str(), rssi, snr, nb);
}

void LiaisonLocale::repondreAppairage(const uint8_t* t, size_t n) {
  if (n != EN_TETE + 6 + 1 + 3 + 1 + 32 || !appairageOuvert()) return;
  const uint8_t* serie = t + EN_TETE;
  if (!_candidatAccepte || memcmp(serie, _serieCandidat, 6) != 0) {
    if (!_candidat || memcmp(serie, _serieCandidat, 6) != 0) {
      memcpy(_serieCandidat, serie, 6);
      _candidat = true;
      _candidatAccepte = false;
      _candidatMs = millis();
      String nom;
      candidat(nom);
      _evenement = "Nouvelle carte " + nom + " : appui sur USER pour l'ajouter";
      journalf("Liaison locale : demande d'appairage de %s (appuyez sur USER pour l'accepter)\n", nom.c_str());
    }
    return;
  }
  // Carte acceptée : réponse chiffrée avec la clé réseau et l'heure
  Echange ech;
  uint8_t pub[32], cleSession[16];
  if (!ech.generer(pub) || !ech.session(t + EN_TETE + 6 + 1 + 3 + 1, cleSession)) {
    journalln("Liaison locale : échange de clés impossible");
    return;
  }
  uint8_t clair[20];
  memcpy(clair, _cle, 16);
  u32(clair + 16, Horloge::valide() ? (uint32_t)Horloge::epoch() : 0);
  uint8_t a[EN_TETE + 32 + sizeof clair + TAG];
  enTete(a, T_REP_APPAIRAGE, 0, lu16(t + 3), lu16(t + 5));
  memcpy(a + EN_TETE, pub, 32);
  if (!chiffrer(cleSession, a, EN_TETE, clair, sizeof clair, a + EN_TETE + 32, a + EN_TETE + 32 + sizeof clair)) return;
  delay(30);
  Lora::radioPrete()->transmit(a, sizeof a);

  int8_t i = chercher(serie);
  if (i < 0 && _nb < LOC_CARTES_MAX) {
    _cartes[_nb] = CarteDistante();
    memcpy(_cartes[_nb].serie, serie, 6);
    _nb++;
    enregistrerCartes();
  }
  if (i >= 0) _cartes[i].compteurConnu = false;    // carte remise à zéro : son compteur repart
  String nom;
  candidat(nom);
  _evenement = "Carte " + nom + " ajoutée";
  journalf("Liaison locale : carte %s appairée\n", nom.c_str());
  _candidat = false;
  _candidatAccepte = false;
  _appairageOuvertFlag = false;
}

#endif
