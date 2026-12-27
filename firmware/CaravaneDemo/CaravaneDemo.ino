// ==== Caravane =======================================================================
// CaravaneDemo.ino — firmware CaravaneDemo, version 0.19.0 — dernière modification : 2026-12-27
// Auteur : Alexandre Phulpin (développement assisté par Claude)
// Dépôt : https://github.com/alphulpin/Caravane
// ====
// CaravaneDemo — firmware des cartes caravane : Heltec V2 (ESP32), Heltec V3 (ESP32-S3) et tour de
// contrôle NM-EPD-420 (ESP32-S3, écran e-paper ; voir docs/tour.md et le point 5 ci-dessous)
//
//  1. Démarrage (mise sous tension, bouton USER, retour du secteur) : l'écran affiche le nom
//     de la carte (« Hello world » s'il n'est pas défini), « bonjour! » et le n° de série,
//     la date-heure et les mesures (carte CJMCU-8128). Le Bluetooth (BLE) est à l'écoute.
//  2. Réveil par la minuterie, sur batterie sans Wi-Fi : relevé, enregistrement, retour
//     immédiat en veille (ni écran ni Bluetooth).
//  3. Chaque relevé est gardé en flash avec une marque « publié » (1000 relevés au plus).
//     En Wi-Fi, tous les relevés non publiés partent dans Supabase, par lots.
//     En LoRa (à venir), seul le dernier relevé sera envoyé.
//  4. Sur batterie sans Wi-Fi : veille profonde après 5 min sans activité, réveil 15 min après.
//     Sur secteur ou en Wi-Fi : pas de veille, relevé toutes les 15 min, qualité d'air (CCS811)
//     maintenue chaude ; après 5 min sans activité, l'écran ET le Bluetooth s'éteignent
//     (le bouton les rallume). Sur V2, couper le Bluetooth libère la mémoire du HTTPS.
//
//  5. Tour : mêmes réglages, mêmes relevés et même LoRa que la V3. Sur batterie, elle se réveille
//     chaque minute pour mettre à jour l'écran e-paper (heure, mesures, historique 24 h) et ne prend
//     un relevé (enregistré puis envoyé en LoRa) que toutes les veille_s secondes. Le bouton BOOT
//     la réveille avec le Bluetooth, comme le bouton USER des Heltec.
//  6. Énergie (0.15.0) : estimateur de consommation et batterie simulée (essais sur USB, voir
//     Energie.h). Liaison locale par créneaux : le capteur émet à son créneau, la tour suit chaque
//     carte et, sur batterie, n'écoute qu'autour des créneaux (docs/liaison-locale.md).
//
// Carte : voir Config.h (V3 : « Heltec WiFi LoRa 32(V3) » ; tour : « ESP32S3 Dev Module » ;
// V2 : « Heltec WiFi Kit 32 » avec le schéma de partition « Huge APP »).
// Bibliothèques à installer : U8g2 (olikraus), ArduinoJson (Benoit Blanchon, v7), RadioLib (V3, tour) ;
// tour seulement : GxEPD2 (Jean-Marc Zingg), U8g2_for_Adafruit_GFX (olikraus).

#include <ArduinoJson.h>
#include "driver/rtc_io.h"
#include "esp_bt.h"
#include "Config.h"
#include "Journal.h"
#include "Lora.h"
#include "Reglages.h"
#include "Horloge.h"
#include "Identite.h"
#include "Ecran.h"
#include "LiaisonBLE.h"
#include "Batterie.h"
#include "Capteurs.h"
#include "Reseau.h"
#include "Releves.h"
#include "LiaisonLocale.h"
#include "Energie.h"
#include "MiseAJour.h"

Reglages reglages;
Ecran ecran;
LiaisonBLE ble;
Batterie batterie;
Capteurs capteurs;
Reseau reseau;
Releves releves;
Lora lora;
LiaisonLocale locale;             // liaison radio directe capteurs ↔ tour (docs/liaison-locale.md)
#if CARTE_TOUR
constexpr uint8_t BROCHE_DIO1 = 14;
void actionUserTour(bool dessiner = true);
void rafraichirTour(bool forcer);
void pageSuivante(bool dessiner = true);
void appuiCourtTour(bool dessiner = true);
bool userIgnore = false;          // appui déjà traité au réveil : attendre qu'il soit relâché
// Appui bref sur USER pendant que loop() est occupée (dessin de l'écran ~1 s, Bluetooth) : mémorisé
// par interruption pour ne pas être perdu
volatile bool userAppuye = false;
void IRAM_ATTR surUser() { userAppuye = true; }
String evenementTour;             // message de la liaison locale affiché dans le bandeau
uint32_t evenementMs = 0;
#else
bool appairageActif = false;      // capteur non appairé : demandes d'appairage pendant 2 min
uint32_t appairageDebutMs = 0, derniereDemandeMs = 0;
uint32_t prochainLocal = 0;       // capteur éveillé : epoch du prochain créneau d'émission vers la tour
RTC_DATA_ATTR bool dernierEnvoye = false;   // dernier message (batterie faible) déjà envoyé à la tour
#endif

String idCarte;                   // n° de série (adresse MAC), ex. "34B7DA5C1E20"
String devEui;                    // identifiant LoRaWAN (V3)
RTC_DATA_ATTR uint16_t vbatMv = 0;   // dernière tension LiPo lue (V3, tour), ou simulée ; gardée en veille profonde
RTC_DATA_ATTR bool lipoReelle = false;   // une LiPo est branchée (tension plausible)
bool surSecteur = false;          // contact sec du relais 230 V fermé
bool redemarrageRequis = false;   // broches modifiées : prises en compte au prochain démarrage
uint8_t brocheSecteur = DEFAUT_SECTEUR;

bool enCycleRapide = false;             // réveil éclair sur batterie (relevé puis veille)
uint32_t derniereActiviteMs = 0;
uint32_t dernierAffichageMs = 0;
uint32_t dernierReleveMs = 0;
uint32_t dernierEssaiPublicationMs = 0;

bool lireSecteur() { return digitalRead(brocheSecteur) == LOW; }
void allumerLed(bool allumee) { if (BROCHE_LED >= 0) digitalWrite(BROCHE_LED, allumee ? HIGH : LOW); }

#if CARTE_TOUR
// Tour sur batterie : réveil chaque minute pour l'écran, relevé toutes les veille_s secondes
// Le journal (flash) reçoit au moins un relevé par quart d'heure, pour que l'historique 24 h de
// l'écran soit complet et survive à une coupure de batterie ; le LoRa suit veille_s.
constexpr uint32_t TOUR_RELEVE_MAX_S = 15 * 60;
RTC_DATA_ATTR uint32_t secondesSansReleve = 0;    // depuis le dernier relevé (estimé d'après les veilles)
RTC_DATA_ATTR uint32_t secondesSansLora = 0;      // depuis le dernier envoi LoRa
// Ces deux compteurs sont à jour jusqu'à millis() = compteMs ; rattraperCompteurs() ajoute le temps
// écoulé depuis (avant de les lire ou de les remettre à zéro)
uint32_t compteMs = 0;
void rattraperCompteurs() {
  uint32_t s = (millis() - compteMs) / 1000;
  compteMs += s * 1000;                              // (le reste compte la fois suivante)
  secondesSansReleve += s;
  secondesSansLora += s;
}
// Veille profonde entre deux réveils : pourquoi et quand la tour s'est endormie
RTC_DATA_ATTR uint8_t raisonReveil = 0;           // R_ECRAN (minute) ou R_FENETRE (écoute d'une carte)
RTC_DATA_ATTR int64_t endormiMs = 0;              // heure de l'endormissement (epoch, ms)
RTC_DATA_ATTR uint32_t dureeSommeilS = 0;         // durée programmée de cette veille
int64_t epochMs() { timeval tv; gettimeofday(&tv, nullptr); return (int64_t)tv.tv_sec * 1000 + tv.tv_usec / 1000; }
// Temps éveillé par sorte de réveil (diagnostic de consommation, page Énergie du téléphone)
enum Reveil : uint8_t { R_ECRAN, R_RELEVE, R_TRAME, R_FENETRE, R_NB };
const char* const NOMS_REVEILS[R_NB] = { "ecran", "releve", "trame", "fenetre" };
struct CompteReveils {
  uint32_t n[R_NB], ms[R_NB];
  uint32_t loraN, loraMs;                          // dont envois LoRaWAN (pendant les relevés)
  uint32_t demN, demMs;                            // démarrages après veille profonde, avant setup()
};
RTC_DATA_ATTR CompteReveils reveils = {};         // gardés pendant la veille profonde
// r : un Reveil (uint8_t : l'IDE déclare la fonction en tête du croquis, avant l'énumération)
void noterReveil(uint8_t r, uint32_t ms) { reveils.n[r]++; reveils.ms[r] += ms; }
#endif

// ---------- Énergie (Energie.h) ----------
// Niveau de la batterie : LiPo réelle, ou simulée ; « externe » = ni l'une ni l'autre (USB, 12 V)
Niveau niveauEnergie() {
  if (!Energie::simulee() && !lipoReelle) return Niveau::Externe;
  uint8_t pct = Energie::pourcent(vbatMv);
  if (pct < SEUIL_CRITIQUE_PCT) return Niveau::Critique;
  if (pct < SEUIL_ECONOMIE_PCT) return Niveau::Economie;
  return Niveau::Normal;
}
const char* texteNiveau(Niveau n) {
  switch (n) {
    case Niveau::Normal:   return "batterie";
    case Niveau::Economie: return "economie";
    case Niveau::Critique: return "critique";
    default:               return "externe";
  }
}
// Courant de fond estimé de l'état actuel
float courantActuel(bool veille) {
  float i = veille ? I_VEILLE : (getCpuFrequencyMhz() <= 80 ? I_ACTIF_LENT : I_ACTIF);
  if (!veille && ble.actif()) i += I_BLE;
  if (!veille && reglages.wifiActif()) i += I_WIFI;
  if (CARTE_TOUR && locale.ecoute()) i += I_ECOUTE;
  return i;
}

#if CARTE_TOUR
// Écoute de la liaison locale : continue (alimentation externe, réglage « continue », heure inconnue)
// ou seulement autour des créneaux des cartes. Économie : créneaux imposés ; critique : radio coupée.
bool ecouteContinue() {
  Niveau n = niveauEnergie();
  if (n == Niveau::Critique) return false;
  if (!Horloge::valide()) return true;               // sans heure, pas de créneaux
  if (n == Niveau::Economie) return false;
  switch (reglages.ecoute()) {
    case ModeEcoute::Continue: return true;
    case ModeEcoute::Creneaux: return false;
    default:                   return n == Niveau::Externe;
  }
}
uint32_t epochOuZero() { return Horloge::valide() ? (uint32_t)Horloge::epoch() : 0; }
// Met la radio à l'écoute ou en sommeil selon l'automate ; eveillee : la tour est utilisée (écoute)
void ajusterEcoute(bool eveillee) {
  uint32_t maintenant = epochOuZero();
  locale.suivre(maintenant, niveauEnergie() == Niveau::Externe);
  bool voulue = niveauEnergie() != Niveau::Critique &&
                (eveillee || ecouteContinue() || locale.ecouteRequise(maintenant));
  if (voulue && !locale.ecoute()) locale.ecouter();
  else if (!voulue && locale.ecoute()) locale.arreterEcoute();
}
#endif
bool capteurChaud() { return surSecteur || reglages.wifiActif(); }   // CCS811 actif en continu
bool peutDormir()   { return !surSecteur && !reglages.wifiActif(); } // veille profonde autorisée

static float arrondi1(float v) { return roundf(v * 10.0f) / 10.0f; }

// Tension LiPo (V3), étalonnée ; 0 = pas de mesure
uint16_t lireVbat() {
  uint16_t brute = batterie.lireMv();
  uint16_t mv = brute ? (uint16_t)constrain(lroundf(reglages.etalonnage().appliquer(G_VBAT, brute)), 1L, 65535L) : 0;
  lipoReelle = Energie::lipoPlausible(mv);
  if (Energie::simulee()) return Energie::simMv();   // batterie simulée : remplace la mesure
  return mv;
}

// ---------- Relevés ----------

// Relevés de ce démarrage pris avant que l'horloge soit réglée (le temps est perdu à chaque
// redémarrage) : on note l'instant millis() et on les date dès que l'heure arrive (Internet ou
// téléphone). Leur publication attend l'heure, 10 minutes au plus.
struct SansHeure { uint16_t index; uint32_t ms; };
SansHeure sansHeure[16];
uint8_t nbSansHeure = 0;
const uint32_t ATTENTE_HEURE_MS = 10UL * 60 * 1000;

void daterRelevesSansHeure() {
  if (!nbSansHeure || !Horloge::valide()) return;
  uint32_t maintenant = (uint32_t)Horloge::epoch();
  for (uint8_t i = 0; i < nbSansHeure; i++) {
    uint32_t h = maintenant - (millis() - sansHeure[i].ms) / 1000;
    bool ok = releves.dater(sansHeure[i].index, h);
    journalf("Relevé (emplacement %u) daté après coup : %s\n", sansHeure[i].index, ok ? Horloge::iso8601(h).c_str() : "échec");
  }
  nbSansHeure = 0;
}

// versTour : capteur, envoyer ce relevé à la tour même hors de son créneau (démarrage, créneau atteint)
void enregistrerReleve(bool versTour = false) {
  capteurs.lire();
  journalf("Capteurs : %s\n", capteurs.diagnostic().c_str());
  vbatMv = lireVbat();
  Releve r = {};
  r.numero      = reglages.prochainNumero();
  r.horodatage  = Horloge::valide() ? (uint32_t)Horloge::epoch() : 0;
  r.drapeaux    = surSecteur ? Releve::SECTEUR : 0;
  // Une voie par grandeur publiée de chaque capteur présent (voir Capteurs.h)
  for (uint8_t i = 0; i < capteurs.nombre(); i++)
    for (uint8_t g = 0; g < G_NOMBRE; g++)
      r.mettre(voie(g, i, !capteurs.principal(i, g)), capteurs.valeur(i, g), echelleGrandeur(g));
  if (Batterie::disponible() && vbatMv) r.mettre(voie(G_VBAT, 0, false), vbatMv, 1);
  uint16_t index = 0;
  bool ok = releves.ajouter(r, &index);
  dernierReleveMs = millis();
#if CARTE_TOUR
  rattraperCompteurs();
  secondesSansReleve = 0;
#endif
  if (ok && !r.horodatage && nbSansHeure < 16) sansHeure[nbSansHeure++] = { index, dernierReleveMs };
  journalf("Relevé n°%lu %s (%u à publier)\n", (unsigned long)r.numero, ok ? "enregistré" : "NON enregistré",
                releves.aPublier());
  static uint32_t simNoteeMs = 0;                    // charge simulée gardée en flash (≤ 1 fois / 15 min)
  if (Energie::simulee() && (!simNoteeMs || millis() - simNoteeMs >= 15UL * 60 * 1000 || enCycleRapide)) {
    reglages.noterBatPct(Energie::simPct());
    simNoteeMs = millis();
  }
#if !CARTE_TOUR
  // Vers la tour, avant le LoRaWAN : à chaque créneau (ou à chaque relevé tant qu'il n'y en a pas)
  if (ok && CARTE_LORA && locale.appairee() && (versTour || !locale.creneauConnu())) {
    bool vide = niveauEnergie() == Niveau::Critique;
    if (!vide && Energie::pourcent(vbatMv) > SEUIL_CRITIQUE_PCT + 10) dernierEnvoye = false;   // rechargée
    if (vide) {
      if (!dernierEnvoye) { locale.envoyerDernier(1, vbatMv); dernierEnvoye = true; }   // une seule fois
    } else {
      locale.envoyerReleve(r, (uint16_t)min<uint32_t>(reglages.veilleS(), 65535));
    }
    if (locale.creneauConnu()) prochainLocal = locale.prochainCreneau((uint32_t)Horloge::epoch() + LOC_GARDE_S, reglages.veilleS());
  }
#endif
}

// Nom annoncé en Bluetooth : celui de la carte, sinon le modèle
String nomBluetooth() {
  return reglages.nom().length() ? reglages.nom() : String(CARTE_NOM_BLE);
}

// Un relevé sous forme de ligne de la table Supabase caravane_releves : seulement les mesures
// et leur contexte (n°, heure, secteur) ; nom, carte, étalonnage… partent dans caravane_config.
// Les mesures sont dans l'objet « valeurs » (seulement celles qui existent ; un nouveau capteur =
// une clé de plus, sans toucher à la base).
void ajouterLigne(JsonArray lignes, const Releve& r) {
  JsonObject o = lignes.add<JsonObject>();
  o["appareil"]  = idCarte;
  o["releve_id"] = r.numero;
  o["source"]    = "wifi";
  if (r.horodatage) o["mesure_le"] = Horloge::iso8601(r.horodatage); else o["mesure_le"] = nullptr;
  o["secteur"]   = r.secteur();
  JsonObject v = o["valeurs"].to<JsonObject>();
  for (uint8_t k = 0; k < r.nb && k < RELEVE_VOIES_MAX; k++) {
    float e = echelleGrandeur(grandeurDeVoie(r.voies[k]));
    if (e == 1.0f) v[cleDeVoie(r.voies[k])] = r.valeurs[k];
    else v[cleDeVoie(r.voies[k])] = r.valeurs[k] / e;
  }
}

// Après un échec d'envoi : nouvel essai rapide (10 s) les 3 premières fois, puis toutes les minutes
uint8_t echecsEnvoi = 0;
uint32_t delaiNouvelEssai() { return echecsEnvoi <= 3 ? 10000 : 60000; }
void compterEnvoi() { echecsEnvoi = reseau.dernierEnvoi().ok() ? 0 : (uint8_t)min(echecsEnvoi + 1, 100); }

// Mémoire suffisante pour une connexion HTTPS ? Sur l'ESP32 (V2), Bluetooth + Wi-Fi + TLS ne
// tiennent pas ensemble : on attend que le Bluetooth soit coupé. La V3 a assez de place.
bool memoirePourHttps() {
#if CONFIG_IDF_TARGET_ESP32
  return !ble.actif();               // V2 : jamais Bluetooth et HTTPS en même temps
#else
  return true;                       // V3 : assez de mémoire pour les deux
#endif
}

// Envoie lot[debut .. debut+n-1] à Supabase ; renvoie le code HTTP
int envoyerLot(const Releve* lot, size_t debut, size_t n) {
  JsonDocument doc;
  JsonArray lignes = doc.to<JsonArray>();
  for (size_t i = debut; i < debut + n; i++) ajouterLigne(lignes, lot[i]);
  String corps;
  serializeJson(doc, corps);
  int code = reseau.envoyerSupabase(reglages.sbUrl(), reglages.sbCle(), reglages.sbTable(), corps, n);
  compterEnvoi();
  return code;
}

// Wi-Fi : publie les plus anciens relevés non publiés (un lot par appel)
void publierWifi() {
  static Releve lot[RELEVES_PAR_LOT];
  static uint16_t index[RELEVES_PAR_LOT];
  size_t n = releves.nonPublies(lot, index, RELEVES_PAR_LOT);
  dernierEssaiPublicationMs = millis();
  if (n == 0) return;
  int code = envoyerLot(lot, 0, n);
  if (reseau.dernierEnvoi().ok()) { releves.marquerPublies(index, n); return; }
  if (code == 409) {
    // Doublon : un relevé du lot est déjà dans Supabase (réponse perdue lors d'un envoi
    // précédent). On renvoie un par un ; « déjà là » vaut publication.
    size_t publies = 0;
    for (size_t i = 0; i < n; i++) {
      int c = envoyerLot(lot, i, 1);
      if (reseau.dernierEnvoi().ok() || c == 409) { releves.marquerPublies(&index[i], 1); publies++; }
      else break;
    }
    journalf("Doublon : %u relevé(s) réglé(s) un par un\n", (unsigned)publies);
    return;
  }
  journalf("Publication échouée (%d), nouvel essai dans %lu s\n", code, (unsigned long)(delaiNouvelEssai() / 1000));
}

// LoRa : seul le dernier relevé est envoyé (trame binaire, port 1). Sans Wi-Fi, il est alors
// marqué publié ; avec le Wi-Fi aussi actif, c'est le Wi-Fi qui publie tout (Supabase ignore le
// doublon envoyé par LoRa).
void demarrerLora() {
  if (!CARTE_LORA || lora.pret() || !reglages.loraActif() || !reglages.loraPret()) return;
  lora.demarrer(devEui, reglages.loraJoinEui(), reglages.loraAppKey());
}

// Configuration par LoRa (définie plus bas) : jointe au relevé, sur le port 2, quand elle est à
// publier (démarrage, changement, battement quotidien) et que le Wi-Fi ne s'en charge pas
bool configLoraAEnvoyer(uint32_t periodeS);
size_t ajouterConfigLora(uint8_t* t);
void configLoraEnvoyee();


// Âge du dernier envoi LoRa tenté (s), UINT32_MAX si aucun ; d'après l'heure s'il précède le démarrage
uint32_t ageLora(const EtatLora& l) {
  if (l.quandMs) return (millis() - l.quandMs) / 1000;
  if (l.quandEpoch && Horloge::valide()) return (uint32_t)Horloge::epoch() - l.quandEpoch;
  return UINT32_MAX;
}

void publierLora() {
#if CARTE_TOUR
  rattraperCompteurs();
  secondesSansLora = 0;
  lora.permettreSommeil(!ble.actif() && !reglages.wifiActif());   // attentes de l'envoi en veille légère
  struct Reecoute { ~Reecoute() { locale.radioPrise(); ajusterEcoute(false); } } reecoute;   // le LoRaWAN a pris la radio
  if (niveauEnergie() == Niveau::Critique) return;   // batterie presque vide : plus de LoRaWAN
#endif
  if (!CARTE_LORA) return;
  demarrerLora();
  if (!lora.pret()) return;
  Releve r;
  uint16_t index;
  if (!releves.dernier(r, index)) return;
  uint8_t trame[96];
  size_t n = trameReleve(r, trame);
  bool avecConfig = configLoraAEnvoyer(enCycleRapide ? reglages.veilleS() : reglages.releveS());
  if (avecConfig) {
    // La configuration n'est jointe que si la trame reste dans la limite du débit actuel
    // (51 octets au plus lent) ; sinon elle attend un relevé plus court ou un débit plus rapide.
    size_t c = ajouterConfigLora(trame + n);
    if (n + c <= lora.chargeMax()) n += c;
    else { avecConfig = false; journalln("LoRa : configuration reportée (trame trop longue à ce débit)"); }
  }
  bool envoye = lora.envoyer(trame, n, avecConfig ? 2 : 1);
  Energie::ajouter(I_EMISSION, lora.etat().toaMs);
  Energie::ajouter(I_ECOUTE, 2000);                  // fenêtres de réception RX1/RX2 (estimation)
  if (!envoye) return;
  if (avecConfig) configLoraEnvoyee();
  if (!reglages.wifiActif()) releves.marquerPublies(&index, 1);
}

// ---------- Configuration publiée (jumeau numérique) ----------
// Envoyée à part des mesures, dans la table caravane_config : au démarrage, à chaque changement
// et une fois par jour (battement de cœur). Jamais de secret (mot de passe Wi-Fi, clé Supabase).
// La marque « à publier » est gardée en flash : un changement fait hors connexion part plus tard.

// Étalonnage hors capteurs de la liste : tension LiPo de la carte (V3)
void ajouterEtalonnage(JsonObject e) {
  JsonObject o = e[codeGrandeur(G_VBAT)].to<JsonObject>();
  o["pente"]    = reglages.etalonnage()[G_VBAT].pente;
  o["decalage"] = reglages.etalonnage()[G_VBAT].decalage;
}

// Contenu de la configuration (sert aussi d'empreinte pour détecter un changement)
void remplirConfig(JsonObject c) {
  c["nom"]          = reglages.nom();
  c["carte"]        = CARTE_NOM;
  if (CARTE_LORA) c["dev_eui"] = devEui;
  c["firmware"]     = FIRMWARE_VERSION;
  c["comm"]         = Reglages::nomComm(reglages.comm());
  if (CARTE_LORA) c["lora_joineui"] = reglages.loraJoinEui();
  c["releve_s"]     = reglages.releveS();
  c["inactivite_s"] = reglages.inactiviteS();
  c["veille_s"]     = reglages.veilleS();
  c["tz_min"]       = reglages.fuseauMin();
  c["journal"]      = reglages.journal();
  if (Batterie::disponible() && !reglages.etalonnage()[G_VBAT].parDefaut()) {
    JsonObject e = c["etalonnage"][codeGrandeur(G_VBAT)].to<JsonObject>();
    e["pente"] = reglages.etalonnage()[G_VBAT].pente;
    e["decalage"] = reglages.etalonnage()[G_VBAT].decalage;
  }
  capteurs.versJson(c["capteurs"].to<JsonArray>(), false);
  JsonObject b = c["broches"].to<JsonObject>();
  b["sda"] = reglages.capteursSda();
  b["scl"] = reglages.capteursScl();
  b["secteur"] = reglages.secteur();
}

String empreinteConfig() {
  JsonDocument doc;
  remplirConfig(doc.to<JsonObject>());
  String s;
  serializeJson(doc, s);
  return s;
}

Preferences nvsConfig;                  // marques « configuration à publier », gardées en flash
String configEvenement;                 // "demarrage" | "changement" | "periodique" ; vide = rien à publier
uint32_t derniereConfigMs = 0;          // dernière publication réussie
uint32_t dernierEssaiConfigMs = 0;
String configEvtLora;                   // idem pour la voie LoRa (vide = rien à publier)
// Secondes écoulées depuis la dernière configuration envoyée par LoRa (estimées d'après les
// périodes de relevé, gardées pendant la veille) : battement quotidien même sans horloge
RTC_DATA_ATTR uint32_t secondesDepuisConfigLora = 0;
bool nvsConfigOuvert = false;

void ouvrirNvsConfig() {
  if (nvsConfigOuvert) return;
  nvsConfig.begin("caravane_cfg", false);
  configEvenement = nvsConfig.getString("evt", "");
  configEvtLora   = nvsConfig.getString("evtl", "");
  nvsConfigOuvert = true;
}

void configAPublier(const char* evenement) {
  ouvrirNvsConfig();
  // Un démarrage pas encore publié reste un démarrage (il porte la cause du redémarrage)
  if (!(configEvenement == "demarrage" && strcmp(evenement, "demarrage") != 0)) {
    configEvenement = evenement;
    nvsConfig.putString("evt", configEvenement);
  }
  if (CARTE_LORA && !(configEvtLora == "demarrage" && strcmp(evenement, "demarrage") != 0)) {
    configEvtLora = evenement;
    nvsConfig.putString("evtl", configEvtLora);
  }
  journalf("Configuration à publier (%s)\n", evenement);
}

uint8_t codeCauseRedemarrage() {
  switch (esp_reset_reason()) {
    case ESP_RST_POWERON:   return 1;
    case ESP_RST_SW:        return 2;
    case ESP_RST_PANIC:     return 3;
    case ESP_RST_INT_WDT:
    case ESP_RST_TASK_WDT:
    case ESP_RST_WDT:       return 4;
    case ESP_RST_BROWNOUT:  return 5;
    case ESP_RST_DEEPSLEEP: return 6;
    case ESP_RST_EXT:       return 7;
    default:                return 0;
  }
}

// ---- Configuration par LoRa (port 2 : trame du relevé suivie de ce bloc, voir docs/donnees.md) ----
bool configLoraAEnvoyer(uint32_t periodeS) {
  ouvrirNvsConfig();
  secondesDepuisConfigLora += periodeS;
  if (reglages.wifiActif()) return false;            // c'est le Wi-Fi qui publie la configuration
  if (configEvtLora.isEmpty() && secondesDepuisConfigLora >= CONFIG_PERIODE_S) {
    configEvtLora = "periodique";
    nvsConfig.putString("evtl", configEvtLora);
  }
  return configEvtLora.length() > 0;
}

size_t ajouterConfigLora(uint8_t* t) {
  size_t n = 0;
  uint8_t evt = configEvtLora == "demarrage" ? 0 : configEvtLora == "changement" ? 1 : 2;
  t[n++] = evt;
  t[n++] = evt == 0 ? codeCauseRedemarrage() : 0;
  int majeur = 0, mineur = 0, correctif = 0;
  sscanf(FIRMWARE_VERSION, "%d.%d.%d", &majeur, &mineur, &correctif);
  t[n++] = majeur; t[n++] = mineur; t[n++] = correctif;
  t[n++] = (uint8_t)reglages.comm();
  uint16_t releveMin = reglages.releveS() / 60, veilleMin = reglages.veilleS() / 60;
  t[n++] = releveMin & 0xFF; t[n++] = releveMin >> 8;
  t[n++] = veilleMin & 0xFF; t[n++] = veilleMin >> 8;
#if CONFIG_IDF_TARGET_ESP32S3
  t[n++] = (uint8_t)(int8_t)constrain(lroundf(temperatureRead()), -127L, 126L);
#else
  t[n++] = (uint8_t)(int8_t)127;                     // pas de capteur de puce
#endif
  t[n++] = reglages.journal() ? 0x01 : 0x00;
  String nom = reglages.nom();
  uint8_t l = (uint8_t)min((unsigned)nom.length(), (unsigned)NOM_LONGUEUR_MAX);
  t[n++] = l;
  memcpy(t + n, nom.c_str(), l);
  n += l;
  return n;
}

void configLoraEnvoyee() {
  journalf("Configuration envoyée par LoRa (%s)\n", configEvtLora.c_str());
  configEvtLora = "";
  nvsConfig.remove("evtl");
  secondesDepuisConfigLora = 0;
}

const char* causeRedemarrage() {
  switch (esp_reset_reason()) {
    case ESP_RST_POWERON:   return "mise sous tension";
    case ESP_RST_SW:        return "redémarrage demandé";
    case ESP_RST_PANIC:     return "plantage";
    case ESP_RST_INT_WDT:
    case ESP_RST_TASK_WDT:
    case ESP_RST_WDT:       return "chien de garde";
    case ESP_RST_BROWNOUT:  return "baisse de tension";
    case ESP_RST_DEEPSLEEP: return "réveil";
    case ESP_RST_EXT:       return "bouton reset";
    default:                return "autre";
  }
}

void publierConfig() {
  dernierEssaiConfigMs = millis();
  JsonDocument doc;
  JsonObject o = doc.to<JsonArray>().add<JsonObject>();
  o["appareil"]  = idCarte;
  o["source"]    = "wifi";
  o["evenement"] = configEvenement;
  JsonObject c = o["config"].to<JsonObject>();
  remplirConfig(c);
  if (configEvenement == "demarrage") c["cause"] = causeRedemarrage();
  // État de santé au moment de l'envoi (hors empreinte : ne déclenche pas de « changement »)
  JsonObject e = c["etat"].to<JsonObject>();
  vbatMv = lireVbat();
  if (vbatMv) e["vbat_mv"] = vbatMv;               // tension LiPo de la carte (V3)
  e["secteur"]     = surSecteur;
  e["wifi_rssi"]   = WiFi.RSSI();
  e["en_marche_s"] = millis() / 1000;
#if CONFIG_IDF_TARGET_ESP32S3
  e["temp_puce_c"] = roundf(temperatureRead() * 10.0f) / 10.0f;   // capteur interne de l'ESP32-S3 (V3)
#endif
  e["releves_a_publier"] = releves.aPublier();
  String corps;
  serializeJson(doc, corps);
  reseau.envoyerSupabase(reglages.sbUrl(), reglages.sbCle(), SB_TABLE_CONFIG, corps, 1);
  compterEnvoi();
  if (!reseau.dernierEnvoi().ok()) return;
  journalf("Configuration publiée (%s)\n", configEvenement.c_str());
  configEvenement = "";
  nvsConfig.remove("evt");
  derniereConfigMs = millis();
}

// ---------- État pour le téléphone ----------

void ajouterMesures(JsonDocument& doc) {
  doc[CLE_SECTEUR] = surSecteur;
  if (Batterie::disponible()) doc[CLE_VBAT] = vbatMv;
  // Valeurs principales (premier capteur de chaque grandeur), pour l'affichage simple
  const uint8_t gs[] = { G_TEMP, G_HUM, G_PRESS, G_ECO2, G_TVOC, G_BAT12 };
  for (uint8_t g : gs) {
    float v = capteurs.principale(g);
    if (!isnan(v)) doc[codeGrandeur(g)] = echelleGrandeur(g) == 1.0f ? roundf(v) : arrondi1(v);
  }
}

// État complet de la carte, renvoyé au téléphone à la connexion, après chaque commande
// et toutes les 10 s.
String etatJson() {
  JsonDocument doc;
  doc[CLE_NOM]        = reglages.nom();
  doc[CLE_HEURE]      = Horloge::valide() ? (int64_t)Horloge::epoch() : 0;
  doc[CLE_FUSEAU]     = reglages.fuseauMin();
  doc[CLE_INACTIVITE] = reglages.inactiviteS();
  doc[CLE_VEILLE]     = reglages.veilleS();
  doc[CLE_RELEVE]     = reglages.releveS();
  doc[CLE_JOURNAL] = reglages.journal();
  {                                                  // énergie : estimateur et batterie simulée
    JsonObject en = doc["energie"].to<JsonObject>();
    en["moyenne_ma"] = roundf(Energie::moyenneMa() * 100) / 100;
    en["total_mah"]  = roundf(Energie::totalMah() * 100) / 100;
    en["depuis_s"]   = Energie::dureeS();
    en["niveau"]     = texteNiveau(niveauEnergie());
    en["mah"]        = reglages.batMah();
    float reste = Energie::simulee() ? Energie::simPct() * reglages.batMah() / 100.0f : (float)reglages.batMah();
    float moy = Energie::moyenneMa();
    if (moy > 0.001f) en["autonomie_h"] = roundf(reste / moy * 10) / 10;
    JsonObject sim = en[CLE_BAT_SIM].to<JsonObject>();
    sim["actif"] = Energie::simulee();
    if (Energie::simulee()) { sim["pct"] = roundf(Energie::simPct() * 10) / 10; sim["mv"] = Energie::simMv(); }
    if (CARTE_TOUR) doc[CLE_ECOUTE] = Reglages::nomEcoute(reglages.ecoute());
#if CARTE_TOUR
    en["radio_ecoute"] = locale.ecoute();
    en["ecoute_s"] = locale.ecouteMs() / 1000;       // radio à l'écoute, depuis la remise à zéro
    JsonObject rv = en["reveils"].to<JsonObject>();  // [nombre, ms éveillée au total]
    for (uint8_t i = 0; i < R_NB; i++) { JsonArray a = rv[NOMS_REVEILS[i]].to<JsonArray>(); a.add(reveils.n[i]); a.add(reveils.ms[i]); }
    JsonArray lo = en["lora_envoi"].to<JsonArray>(); lo.add(reveils.loraN); lo.add(reveils.loraMs);
    JsonArray de = en["demarrage"].to<JsonArray>(); de.add(reveils.demN); de.add(reveils.demMs);
    en["derive_ppm"] = lroundf(Horloge::derivePpm());
#endif
  }
  ajouterEtalonnage(doc[CLE_ETALONNAGE].to<JsonObject>());
  ajouterMesures(doc);
  // Identification et administration
  doc[CLE_CARTE]      = CARTE_NOM;
  doc["firmware"]     = FIRMWARE_VERSION;
  doc["maj_capacite"] = MiseAJour::capacite();   // 0 : pas de mise à jour sans câble
  {                                                  // liaison locale (docs/liaison-locale.md)
    JsonObject loc = doc["locale"].to<JsonObject>();
    loc["appairee"] = locale.appairee();
#if !CARTE_TOUR
    if (locale.decalage()) loc["creneau_s"] = locale.decalage();
    if (locale.creneauConnu()) loc["prochain_s"] = (int32_t)(locale.prochainCreneau((uint32_t)Horloge::epoch(), reglages.veilleS()) - (uint32_t)Horloge::epoch());
#endif
    if (locale.appairee()) { char r[5]; snprintf(r, sizeof r, "%04X", locale.reseau()); loc["reseau"] = r; }
#if CARTE_TOUR
    JsonArray cs = loc["cartes"].to<JsonArray>();
    for (uint8_t i = 0; i < locale.nbCartes(); i++) {
      const CarteDistante& c = locale.carte(i);
      JsonObject o = cs.add<JsonObject>();
      o["carte"] = c.nom();
      if (c.libelle[0]) o["nom"] = c.libelle;
      o["pression"] = (locale.cartePression() == i);
      o["suivi"] = texteSuivi(c.suivi);
      if (c.periode) o["periode_s"] = c.periode;
      if (c.decalage) o["creneau_s"] = c.decalage;
      if (c.prochain && Horloge::valide() && (c.suivi == Suivi::Synchro || c.suivi == Suivi::Retard)) {
        o["prochain_s"] = (int32_t)(c.prochain - (uint32_t)Horloge::epoch());
        o["marge_s"] = c.marge;
        if (c.ecartConnu) o["arrivee_s"] = roundf(c.ecart * 10) / 10;   // après le créneau, en moyenne
      }
      if (c.dernierMv) o["dernier_mv"] = c.dernierMv;
      if (!c.vue) continue;
      o["age_s"]  = (c.recuLe && Horloge::valide()) ? (uint32_t)Horloge::epoch() - c.recuLe : (millis() - c.recuMs) / 1000;
      o["rssi"]   = c.rssi;
      o["releve"] = c.releve;
      JsonObject v = o["valeurs"].to<JsonObject>();
      for (uint8_t k = 0; k < c.nb; k++) v[cleDeVoie(c.voies[k])] = c.valeurs[k] / echelleGrandeur(grandeurDeVoie(c.voies[k]));
    }
#endif
  }
  doc[CLE_ID]         = idCarte;
  if (CARTE_LORA) doc[CLE_DEVEUI] = devEui;
  doc["lora_dispo"]   = CARTE_LORA;
  doc[CLE_COMM]       = Reglages::nomComm(reglages.comm());
  doc[CLE_WIFI_SSID]  = reglages.wifiSsid();
  doc["wifi_mdp_def"] = reglages.wifiMdp().length() > 0;
  doc["wifi_etat"]    = reseau.etat();
  if (reseau.connecte()) { doc["wifi_ip"] = reseau.ip(); doc["wifi_rssi"] = reseau.rssi(); }
  doc[CLE_SB_URL]     = reglages.sbUrl();
  doc[CLE_SB_TABLE]   = reglages.sbTable();
  doc["sb_cle_def"]   = reglages.sbCle().length() > 0;
  if (CARTE_LORA) {
    doc[CLE_LORA_JOINEUI] = reglages.loraJoinEui();
    doc["lora_cle_def"]   = reglages.loraPret();
    doc["lora_etat"]      = reglages.loraPret() ? lora.texteEtat() : String("clé manquante");
    const EtatLora& l = lora.etat();
    if (ageLora(l) != UINT32_MAX) {
      JsonObject le = doc["lora_dernier"].to<JsonObject>();
      le["code"]   = l.code;
      le["age_s"]  = ageLora(l);
      le["toa_ms"] = l.toaMs;
      le["trames"] = l.trames;
      if (l.rssi) { le["rssi"] = l.rssi; le["snr"] = l.snr; }
    }
  }
  JsonObject j = doc["releves"].to<JsonObject>();
  j["nombre"]    = releves.nombre();
  j["a_publier"] = releves.aPublier();
  j["capacite"]  = releves.capacite();
  const ResultatEnvoi& e = reseau.dernierEnvoi();
  if (e.tente) {
    JsonObject envoi = doc["dernier_envoi"].to<JsonObject>();
    envoi["code"]   = e.code;
    envoi["nombre"] = e.nombre;
    envoi["age_s"]  = (millis() - e.quandMs) / 1000;
  }
  JsonObject b = doc[CLE_BROCHES].to<JsonObject>();
  b["sda"] = reglages.capteursSda();
  b["scl"] = reglages.capteursScl();
  b["secteur"] = reglages.secteur();
  JsonObject d = doc["broches_defaut"].to<JsonObject>();
  d["sda"] = DEFAUT_CAPTEURS_SDA;
  d["scl"] = DEFAUT_CAPTEURS_SCL;
  d["secteur"] = DEFAUT_SECTEUR;
  capteurs.versJson(doc["capteurs_liste"].to<JsonArray>(), true);
  JsonObject c = doc["capteurs"].to<JsonObject>();
  JsonArray i2c = c["i2c"].to<JsonArray>();
  const uint8_t* liste;
  uint8_t nb = capteurs.adresses(liste);
  for (uint8_t i = 0; i < nb; i++) { char a[6]; snprintf(a, sizeof(a), "0x%02X", liste[i]); i2c.add(a); }
  if (redemarrageRequis) doc["redemarrage_requis"] = true;
  String sortie;
  serializeJson(doc, sortie);
  return sortie;
}

// Démarre ou coupe le Wi-Fi et la qualité d'air selon le mode de communication
void appliquerComm() {
  if (reglages.wifiActif()) reseau.demarrer(reglages.wifiSsid(), reglages.wifiMdp());
  else reseau.arreter();
  capteurs.activerQualiteAir(capteurChaud());
}

// ---------- Mise à jour sans câble (voir MiseAJour.h) ----------
static void progresMaj(uint8_t pct) {
  if (pct % 5) return;
  ble.envoyerLigne("{\"maj\":{\"etat\":\"telechargement\",\"pct\":" + String(pct) + "}}");
  ecran.afficher("Mise a jour", "du firmware", String(pct) + " %", "", "ne pas couper");
}

static void lancerMiseAJour(JsonDocument& doc) {
  auto etat = [](const char* e, const String& detail) {
    JsonDocument r;
    r["maj"]["etat"] = e;
    if (detail.length()) r["maj"]["detail"] = detail;
    String l;
    serializeJson(r, l);
    ble.envoyerLigne(l);
  };
  if (!MiseAJour::capacite()) { etat("erreur", "pas de mise à jour sans câble sur cette carte"); return; }
  // Wi-Fi : celui réglé sur la carte, démarré pour l'occasion si la carte n'est pas en mode Wi-Fi
  if (!reseau.connecte()) {
    if (reglages.wifiSsid().length() == 0) { etat("erreur", "aucun réseau Wi-Fi réglé"); return; }
    etat("wifi", reglages.wifiSsid());
    reseau.demarrer(reglages.wifiSsid(), reglages.wifiMdp());
    uint32_t t0 = millis();
    while (!reseau.connecte() && millis() - t0 < 30000) { reseau.entretenir(); delay(200); }
    if (!reseau.connecte()) {
      etat("erreur", "Wi-Fi « " + reglages.wifiSsid() + " » injoignable");
      appliquerComm();                               // retour au mode de communication réglé
      return;
    }
  }
  etat("telechargement", "");
  String erreur;
  if (MiseAJour::installer(doc["url"] | "", doc["taille"] | 0UL, doc["sha256"] | "", erreur, progresMaj)) {
    etat("installe", doc["version"] | "");
    ecran.afficher("Mise a jour", "installee", "redemarrage", "", "");
    delay(1500);                                     // le temps que le téléphone reçoive la réponse
    ESP.restart();
  }
  journalf("Mise à jour : échec, %s\n", erreur.c_str());
  etat("erreur", erreur);
  appliquerComm();
}

// Traite une ligne JSON venue du téléphone. Champ absent, vide ou nul = pas de changement.
void traiterCommande(const String& ligne) {
  if (ligne.length() == 0) return;
  JsonDocument doc;
  if (deserializeJson(doc, ligne)) {
    ble.envoyerLigne("{\"erreur\":\"json\"}");
    return;
  }
  const String avant = empreinteConfig();
  if (doc[CLE_DEFAUT] | false) reglages.reinitialiser();
  const String nomAvant = nomBluetooth();
  reglages.definirNom(doc[CLE_NOM] | "");
  reglages.definirInactivite(doc[CLE_INACTIVITE] | 0UL);
  reglages.definirVeille(doc[CLE_VEILLE] | 0UL);
  reglages.definirReleve(doc[CLE_RELEVE] | 0UL);
  // Étalonnage : {"temp_c":{"pente":1.02,"decalage":-1.5}} ; un champ absent garde sa valeur
  if (doc[CLE_JOURNAL].is<bool>() && reglages.definirJournal(doc[CLE_JOURNAL].as<bool>())) {
    journalActif() = true;                           // on annonce le changement dans tous les cas
    journalf("Journal série %s\n", reglages.journal() ? "activé" : "désactivé");
    journalActif() = reglages.journal();
  }
  // Étalonnage par grandeur (forme des versions précédentes) : LiPo de la carte, ou capteur
  // principal de la grandeur. La liste des capteurs porte désormais son propre étalonnage.
  JsonObject etal = doc[CLE_ETALONNAGE];
  bool etalChange = false;
  for (JsonPair p : etal) {
    int g = grandeurDepuisCode(p.key().c_str());
    if (g < 0) continue;
    JsonObject v = p.value();
    if (g == G_VBAT) {
      const Etalon& e = reglages.etalonnage()[g];
      float pente = v["pente"].is<float>() ? v["pente"].as<float>() : e.pente;
      float decalage = v["decalage"].is<float>() ? v["decalage"].as<float>() : e.decalage;
      etalChange |= reglages.definirEtalon(g, pente, decalage);
      continue;
    }
    for (uint8_t i = 0; i < capteurs.nombre(); i++) {
      if (!capteurs.principal(i, g)) continue;
      const Etalon& e = capteurs.def(i).etal[g];
      float pente = v["pente"].is<float>() ? v["pente"].as<float>() : e.pente;
      float decalage = v["decalage"].is<float>() ? v["decalage"].as<float>() : e.decalage;
      etalChange |= capteurs.definirEtalon(i, g, pente, decalage);
    }
  }
  // Liste des capteurs (remplace la liste entière)
  if (doc[CLE_CAPTEURS].is<JsonArray>()) etalChange |= capteurs.depuisJson(doc[CLE_CAPTEURS].as<JsonArray>());
  if (etalChange) { capteurs.lire(); vbatMv = lireVbat(); }   // valeurs corrigées tout de suite
  if (doc[CLE_FUSEAU].is<int>()) reglages.definirFuseau(doc[CLE_FUSEAU].as<int>());
  if (doc[CLE_ECOUTE].is<const char*>() && reglages.definirEcoute(doc[CLE_ECOUTE].as<String>()))
    journalf("Liaison locale : écoute « %s »\n", Reglages::nomEcoute(reglages.ecoute()));
  JsonObject sim = doc[CLE_BAT_SIM];
  if (!sim.isNull()) {                               // {"actif":true,"mah":1000,"pct":100}
    bool actif = sim["actif"] | Energie::simulee();
    uint16_t mah = sim["mah"] | (uint16_t)0;
    bool changeMah = mah && mah != reglages.batMah();
    reglages.definirBatSim(actif, mah);
    float pct = sim["pct"].is<float>() ? sim["pct"].as<float>()
              : (Energie::simulee() && actif ? Energie::simPct() : 100.0f);
    if (sim["pct"].is<float>() || actif != Energie::simulee() || changeMah) {
      Energie::simuler(actif, reglages.batMah(), pct);
      reglages.noterBatPct(pct);
      journalf("Batterie simulée %s (%u mAh, %.0f %%)\n", actif ? "active" : "arrêtée", reglages.batMah(), pct);
      vbatMv = lireVbat();
    }
  }
  Horloge::recaler(doc[CLE_HEURE] | (int64_t)0);   // source sûre : mesure aussi la dérive

  bool wifiChange = reglages.definirWifi(doc[CLE_WIFI_SSID] | "", doc[CLE_WIFI_MDP] | "");
  bool commChange = reglages.definirComm(doc[CLE_COMM] | "");
  reglages.definirSupabase(doc[CLE_SB_URL] | "", doc[CLE_SB_CLE] | "", doc[CLE_SB_TABLE] | "");
  if (reglages.definirLora(doc[CLE_LORA_JOINEUI] | "", doc[CLE_LORA_APPKEY] | "")) {
    lora.oublier(true);                              // nouvelle identité : nouvelle connexion au réseau
    lora = Lora();
    journalln("LoRa : identifiants changés, nouvelle connexion au prochain envoi");
  }
  if (wifiChange && reglages.wifiActif()) reseau.arreter();      // reconnexion avec les nouveaux identifiants
  if (wifiChange || commChange) appliquerComm();

  JsonObject broches = doc[CLE_BROCHES];
  if (!broches.isNull()) {
    for (const char* nom : { "sda", "scl", "secteur" }) {
      if (broches[nom].is<int>() && reglages.definirBroche(nom, broches[nom].as<int>())) redemarrageRequis = true;
    }
  }

  const String cmd = doc[CLE_CMD] | "";
  if (cmd == "maj") { lancerMiseAJour(doc); return; }   // ne revient pas si la mise à jour réussit
  if (cmd == "scan_wifi") ble.envoyerLigne(reseau.scanner());
  else if (cmd == "detecter") {                      // capteurs I2C trouvés, pour pré-remplir la liste
    JsonDocument d;
    capteurs.detecter(d["capteurs_detectes"].to<JsonArray>());
    String l;
    serializeJson(d, l);
    ble.envoyerLigne(l);
  }
  else if (cmd == "releve") {                        // relevé immédiat, publié en Wi-Fi et en LoRa
    enregistrerReleve();
    dernierEssaiPublicationMs = 0;
    if (reglages.loraActif()) publierLora();         // quelques secondes si la carte doit d'abord joindre TTN
  }
  else if (cmd == "effacer_nom") reglages.effacerNom();
  else if (cmd == "energie_raz") {                   // estimateur remis à zéro (la batterie simulée garde sa charge)
    Energie::remettre();
#if CARTE_TOUR
    reveils = {};
    locale.razEcoute();
#endif
  }
  else if (cmd == "locale_oublier") locale.oublier();   // capteur : clé réseau ; tour : cartes appairées
#if CARTE_TOUR
  else if (cmd == "locale_chercher") actionUserTour();   // comme un appui long sur USER
  else if (cmd == "locale_nom") {                    // {"cmd":"locale_nom","carte":"3B2F28","nom":"Chambre"}
    int8_t i = locale.chercherNom(doc["carte"] | "");
    if (i >= 0) locale.nommer(i, doc["nom"] | "");
  }
  else if (cmd == "locale_pression") {               // {"cmd":"locale_pression","carte":"Chambre"} ; "" = auto
    String c = doc["carte"] | "";
    locale.choisirPression(c.length() ? locale.chercherNom(c) : -1);
  }
  else if (cmd == "page") pageSuivante();            // comme un appui court sur USER
#endif
  else if (cmd == "effacer_releves") { releves.effacer(); nbSansHeure = 0; }
  if (nomBluetooth() != nomAvant) ble.renommer(nomBluetooth());

  if (empreinteConfig() != avant) configAPublier("changement");
  ble.envoyerLigne(etatJson());

  if (cmd == "redemarrer") {
    delay(500);
    ESP.restart();
  }
}

// ---------- Écran ----------

#if CARTE_TOUR
// Pourcentage approximatif d'une LiPo d'après sa tension (3,30 V = vide, 4,15 V = pleine)
static int pourcentLipo(uint16_t mv) { return Energie::pourcent(mv); }

// ---------- Pages de la tour (maquette du 12/12) ----------
// 0 accueil (la tour), 1 deux premières cartes, 2 état des cartes, 3… une page par carte.
// USER court : page suivante ; USER 3 s : recherche d'une carte ; 2 min sans appui : retour à l'accueil.
uint8_t pageTour = 0;
uint32_t dernierAppuiMs = 0;
constexpr uint32_t RETOUR_ACCUEIL_MS = 120000;
uint8_t nbPagesTour() { return 3 + locale.nbCartes(); }

// Historique 24 h d'une grandeur (voie principale) à partir de relevés horodatés
static void remplirHistorique(const Releve* t, size_t n, uint32_t maintenant, uint8_t g, Historique& h) {
  for (size_t i = 0; i < n; i++) {
    const Releve& r = t[i];
    if (!r.horodatage || r.horodatage > maintenant || maintenant - r.horodatage >= 24UL * 3600) continue;
    int creneau = VUE_POINTS - 1 - (int)((maintenant - r.horodatage) / (15 * 60));
    for (uint8_t k = 0; k < r.nb && k < RELEVE_VOIES_MAX; k++)
      if (!(r.voies[k] & 0x80) && grandeurDeVoie(r.voies[k]) == g) h.v[creneau] = r.valeurs[k];
  }
}

// Dernière valeur de la grandeur g parmi les relevés de la tour (le plus récent daté), NAN sinon
static float derniereValeur(const Releve* t, size_t n, uint8_t g) {
  float v = NAN;
  uint32_t quand = 0;
  for (size_t i = 0; i < n; i++) {
    const Releve& r = t[i];
    if (!r.horodatage || r.horodatage < quand) continue;
    for (uint8_t k = 0; k < r.nb && k < RELEVE_VOIES_MAX; k++)
      if (!(r.voies[k] & 0x80) && grandeurDeVoie(r.voies[k]) == g) {
        v = r.valeurs[k] / echelleGrandeur(g);
        quand = r.horodatage;
      }
  }
  return v;
}

static bool aDesDonnees(const Historique& h) {
  for (uint8_t i = 0; i < VUE_POINTS; i++) if (h.v[i] != VUE_VIDE) return true;
  return false;
}

// Dernière valeur d'une grandeur reçue d'une carte (voie principale), NAN si absente
static float valeurCarte(const CarteDistante& c, uint8_t g) {
  if (!c.vue) return NAN;
  for (uint8_t k = 0; k < c.nb; k++)
    if (!(c.voies[k] & 0x80) && grandeurDeVoie(c.voies[k]) == g) return c.valeurs[k] / echelleGrandeur(g);
  return NAN;
}

// Âge de la dernière trame d'une carte, en secondes (UINT32_MAX : jamais reçue)
static uint32_t ageCarte(const CarteDistante& c) {
  if (!c.vue) return UINT32_MAX;
  if (c.recuLe && Horloge::valide()) return (uint32_t)Horloge::epoch() - c.recuLe;
  if (c.recuMs) return (millis() - c.recuMs) / 1000;
  return UINT32_MAX;
}

static String ageTexte(uint32_t s) {
  if (s == UINT32_MAX) return "jamais reçue";
  if (s < 90) return "à l'instant";
  if (s < 3600) return "il y a " + String((s + 30) / 60) + " min";
  if (s < 48 * 3600) return "il y a " + String((s + 1800) / 3600) + " h";
  return "il y a " + String(s / 86400) + " j";
}

static uint8_t barresSignal(int16_t rssi) {
  if (rssi == 0) return 0;
  return rssi > -70 ? 4 : rssi > -85 ? 3 : rssi > -100 ? 2 : 1;
}

// Instant de référence des historiques : maintenant, ou à défaut le relevé daté le plus récent
static uint32_t maintenantVue() {
  return Horloge::valide() ? (uint32_t)Horloge::epoch() : 0;
}

static Releve tamponVue[192];                        // relevés relus pour un historique

static void remplirVueCarte(uint8_t i, VueCarte& vc) {
  const CarteDistante& c = locale.carte(i);
  vc.nom = c.affiche();
  uint32_t age = ageCarte(c);
  vc.info = ageTexte(age);
  vc.liaison = c.vue ? String(c.rssi) + " dBm · relevé n°" + String(c.releve) : String("pas encore reçue");
  vc.temp = valeurCarte(c, G_TEMP);
  vc.hum = valeurCarte(c, G_HUM);
  vc.press = valeurCarte(c, G_PRESS);
  uint32_t maintenant = maintenantVue();
  size_t n = locale.historique(i, maintenant ? maintenant - 24UL * 3600 : 0, tamponVue, 192);
  if (!maintenant) for (size_t k = 0; k < n; k++) maintenant = max(maintenant, tamponVue[k].horodatage);
  if (!maintenant) return;
  remplirHistorique(tamponVue, n, maintenant, G_TEMP, vc.t);
  remplirHistorique(tamponVue, n, maintenant, G_HUM, vc.h);
  remplirHistorique(tamponVue, n, maintenant, G_PRESS, vc.p);
}

// Carte dont la pression va sur l'accueil : celle choisie depuis le téléphone, sinon la première qui
// en mesure ; -1 si aucune n'a envoyé de pression depuis 2 h
static bool pressionRecente(uint8_t i) {
  const CarteDistante& c = locale.carte(i);
  return !isnan(valeurCarte(c, G_PRESS)) && ageCarte(c) < 2 * 3600;
}
static int8_t cartePourPression() {
  int8_t choix = locale.cartePression();
  if (choix >= 0 && choix < (int8_t)locale.nbCartes() && pressionRecente(choix)) return choix;
  for (uint8_t i = 0; i < locale.nbCartes(); i++) if (pressionRecente(i)) return i;
  return -1;
}

static String heureCourte() {
  if (!Horloge::valide()) return "--:--";
  time_t t = Horloge::epoch() + (time_t)reglages.fuseauMin() * 60;
  struct tm m;
  gmtime_r(&t, &m);
  char b[6];
  snprintf(b, sizeof b, "%02d:%02d", m.tm_hour, m.tm_min);
  return b;
}

static String majuscules(String s) { s.toUpperCase(); return s; }

// Prépare la page affichée
void remplirVueTour(VueTour& v) {
  uint8_t pages = nbPagesTour();
  if (pageTour >= pages) pageTour = 0;
  if (pageTour && millis() - dernierAppuiMs > RETOUR_ACCUEIL_MS) pageTour = 0;
  String numPage = String(pageTour + 1) + "/" + String(pages);
  v.heureValide = Horloge::valide();
  v.heureLocale = Horloge::epoch() + (time_t)reglages.fuseauMin() * 60;

  if (pageTour == 0) {
    v.page = PAGE_ACCUEIL;
    v.titre = reglages.nom().length() ? reglages.nom() : String("TOUR DE CONTRÔLE");
    String e;
    if (ble.connecte()) e = "BT · ";
    else if (ble.actif()) e = "bt · ";
    if (reglages.wifiActif()) e += reseau.connecte() ? "Wi-Fi · " : "Wi-Fi? · ";
    if (reglages.loraActif()) e += reglages.loraPret() ? "LoRa · " : "LoRa sans clé · ";
    if (Energie::simulee() || lipoReelle) {
      char b[32];
      snprintf(b, sizeof b, "%s %u,%02u V · %d %%", Energie::simulee() ? "Sim." : "LiPo", vbatMv / 1000,
               (vbatMv % 1000) / 10, pourcentLipo(vbatMv));
      e += b;
      if (niveauEnergie() == Niveau::Economie) e += " · éco";
      else if (niveauEnergie() == Niveau::Critique) e += " · VIDE";
    } else {
      e += "USB";
    }
    if (locale.nbCartes()) e = String(locale.nbCartes()) + (locale.nbCartes() > 1 ? " cartes · " : " carte · ") + e;
    v.etat = e;
    char o[32];
    int16_t tz = reglages.fuseauMin();
    snprintf(o, sizeof o, "heure locale UTC%+d%s", tz / 60, tz % 60 ? ":30" : "");
    v.origineHeure = o;
    v.temp = capteurs.principale(G_TEMP);
    v.hum  = capteurs.principale(G_HUM);
    size_t n = releves.recents(tamponVue, 192);
    // Réveil de veille profonde : le capteur n'a pas été lu depuis le redémarrage (il ne l'est qu'au
    // relevé) ; on affiche alors le dernier relevé enregistré en flash
    if (isnan(v.temp)) v.temp = derniereValeur(tamponVue, n, G_TEMP);
    if (isnan(v.hum))  v.hum  = derniereValeur(tamponVue, n, G_HUM);
    uint32_t maintenant = maintenantVue();
    // Heure perdue (coupure) : l'historique en flash reste affiché, calé sur le dernier relevé daté
    if (!maintenant) for (size_t i = 0; i < n; i++) maintenant = max(maintenant, tamponVue[i].horodatage);
    if (maintenant) {
      remplirHistorique(tamponVue, n, maintenant, G_TEMP, v.histT);
      remplirHistorique(tamponVue, n, maintenant, G_HUM, v.histH);
    }
    int8_t ip = cartePourPression();
    if (ip >= 0) {
      remplirVueCarte(ip, v.cartes[0]);
      if (aDesDonnees(v.cartes[0].p)) {
        v.courbe = v.cartes[0].p;
        v.courbePression = true;
        v.courbeNom = "Pression · " + v.cartes[0].nom;
      }
    }
    if (!v.courbePression) { v.courbe = v.histH; v.courbeNom = "Humidité"; }
  } else if (pageTour == 1) {
    v.page = PAGE_DISTANTS;
    v.nbCartes = min<uint8_t>(locale.nbCartes(), 2);
    for (uint8_t i = 0; i < v.nbCartes; i++) remplirVueCarte(i, v.cartes[i]);
    v.titre = v.nbCartes ? majuscules(v.cartes[0].nom) + (v.nbCartes > 1 ? " · " + majuscules(v.cartes[1].nom) : String(""))
                         : String("CARTES");
    v.etat = heureCourte() + " · " + numPage;
  } else if (pageTour == 2) {
    v.page = PAGE_ETAT;
    v.titre = "ÉTAT DES CARTES";
    v.etat = heureCourte() + " · " + numPage;
    LigneEtat& t = v.lignes[v.nbLignes++];            // la tour elle-même
    t.nom = "Tour";
    t.materiel = "NM-EPD-420";
    bool lipo = Energie::simulee() || lipoReelle;
    t.alim = lipo ? String(vbatMv / 1000) + "," + String((vbatMv % 1000) / 100) + " V" : String("USB");
    t.alimNote = lipo ? String(Energie::simulee() ? "sim. " : "LiPo ") + String(pourcentLipo(vbatMv)) + " %" : String("");
    const EtatLora& el = lora.etat();
    t.barres = el.connecte ? barresSignal(el.rssi) : 0;
    t.signalTxt = el.rssi ? String(el.rssi) : String("—");
    t.suivi = el.connecte ? "LoRaWAN" : "hors TTN";
    t.alerte = !el.connecte && reglages.loraActif();
    t.dernier = ageLora(el) != UINT32_MAX ? ageTexte(ageLora(el)) : String("—");
    for (uint8_t i = 0; i < locale.nbCartes() && v.nbLignes < 6; i++) {
      const CarteDistante& c = locale.carte(i);
      LigneEtat& l = v.lignes[v.nbLignes++];
      l.nom = c.affiche();
      l.materiel = c.nom();
      float vb = valeurCarte(c, G_VBAT);
      float v12 = valeurCarte(c, G_BAT12);
      if (!isnan(v12)) { l.alim = String(v12 / 1000.0f, 1) + " V"; l.alimNote = "batterie 12 V"; }
      else if (!isnan(vb)) { l.alim = String(vb / 1000.0f, 1) + " V"; l.alimNote = "LiPo"; }
      else { l.alim = "—"; l.alimNote = (c.etat & 0x01) ? "secteur" : ""; }
      l.alim.replace('.', ',');
      l.barres = barresSignal(c.rssi);
      l.signalTxt = c.vue ? String(c.rssi) : String("—");
      uint32_t age = ageCarte(c);
      switch (c.suivi) {                             // automate de suivi (liaison locale)
        case Suivi::Synchro:        l.suivi = "SYNCHRO";   l.alerte = false; break;
        case Suivi::Retard:         l.suivi = "RETARD";    l.alerte = true;  break;
        case Suivi::Recherche:      l.suivi = "RECHERCHE"; l.alerte = true;  break;
        case Suivi::Absente:        l.suivi = "ABSENTE";   l.alerte = true;  break;
        case Suivi::BatterieFaible: l.suivi = "BATT.";     l.alerte = true;  break;
        default:                    l.suivi = age == UINT32_MAX ? "ATTENTE" : "REÇUE"; l.alerte = false;
      }
      l.dernier = ageTexte(age);
    }
    char r[40];
    snprintf(r, sizeof r, "Réseau local %04X · 869,5 MHz", locale.reseau());
    v.pied = r;
  } else {
    v.page = PAGE_CARTE;
    uint8_t i = pageTour - 3;
    v.nbCartes = 1;
    remplirVueCarte(i, v.cartes[0]);
    v.titre = majuscules(v.cartes[0].nom);
    v.etat = "carte " + String(i + 1) + "/" + String(locale.nbCartes()) + " · " + numPage + " · USER ▶";
  }
  if (evenementTour.length() && millis() - evenementMs < LOC_FENETRE_APPAIRAGE_MS) v.etat = evenementTour;
}

void pageSuivante(bool dessiner) {
  pageTour = (pageTour + 1) % nbPagesTour();
  dernierAppuiMs = millis();
  journalf("Écran : page %u/%u\n", pageTour + 1, nbPagesTour());
  if (dessiner) rafraichirTour(true);
}

// Redessine l'écran quand la minute change (rafraîchissement complet au premier dessin de chaque
// démarrage, hors réveil de veille profonde, et à chaque heure pile ; partiel sinon)
RTC_DATA_ATTR int32_t derniereMinute = -1;
void rafraichirTour(bool forcer) {
  int32_t minute = Horloge::valide() ? (int32_t)(Horloge::epoch() / 60) : (int32_t)(millis() / 60000);
  if (!forcer && minute == derniereMinute) return;
  bool complet = derniereMinute < 0 ||
                 (Horloge::valide() && ((Horloge::epoch() + (time_t)reglages.fuseauMin() * 60) / 60) % 60 == 0);
  derniereMinute = minute;
  ecran.permettreSommeil(!ble.actif() && !reglages.wifiActif());  // attente de l'e-paper en veille légère
  static VueTour v;                                  // ~2 Ko : hors de la pile
  v = VueTour();
  remplirVueTour(v);
  ecran.afficherTour(v, complet);
  Energie::ajouter(I_EPD, complet ? EPD_COMPLET_MS : EPD_PARTIEL_MS);
}
#endif

void rafraichirEcran() {
#if CARTE_TOUR
  rafraichirTour(false);
  return;
#endif
  const float tC = capteurs.principale(G_TEMP), hP = capteurs.principale(G_HUM),
              pH = capteurs.principale(G_PRESS), co2 = capteurs.principale(G_ECO2),
              cov = capteurs.principale(G_TVOC);

  // Ligne 4 : alterne toutes les 3 s entre les mesures, la qualité d'air et les relevés en attente
  String choix[3];
  uint8_t n = 0;
  char lEnv[24] = "capteurs absents";
  if (!isnan(tC) || !isnan(pH)) {
    char t[8] = "--", h[6] = "--", p[8] = "--";
    if (!isnan(tC)) snprintf(t, sizeof(t), "%.1fC", tC);
    if (!isnan(hP)) snprintf(h, sizeof(h), "%.0f%%", hP);
    if (!isnan(pH)) snprintf(p, sizeof(p), "%.0fhPa", pH);
    snprintf(lEnv, sizeof(lEnv), "%s %s %s", t, h, p);
  }
  choix[n++] = lEnv;
  if (capteurChaud()) {
    char q[24];
    if (!isnan(co2)) snprintf(q, sizeof(q), "CO2 %.0f COV %.0f", co2, isnan(cov) ? 0.0f : cov);
    else strlcpy(q, capteurs.qualiteAirActive() ? "Air: chauffe..." : "Air: --", sizeof(q));
    choix[n++] = q;
  }
  if (releves.aPublier()) {
    char r[24];
    snprintf(r, sizeof(r), "A publier: %u", releves.aPublier());
    choix[n++] = r;
  }
  const String& ligne4 = choix[(millis() / 3000) % n];

  // Ligne d'état : Bluetooth, Wi-Fi, secteur ou décompte avant veille, LiPo
  String etat = ble.connecte() ? "BT" : (ble.actif() ? "bt" : "--");
  if (reglages.wifiActif()) etat += reseau.connecte() ? " WiFi" : " WiFi?";
  if (surSecteur) etat += " 230V";
  else if (peutDormir()) {
    uint32_t ecouleS = (millis() - derniereActiviteMs) / 1000;
    uint32_t resteS = ecouleS < reglages.inactiviteS() ? reglages.inactiviteS() - ecouleS : 0;
    char d[16];
    snprintf(d, sizeof(d), " %lu:%02lu", (unsigned long)(resteS / 60), (unsigned long)(resteS % 60));
    etat += d;
  }
  if (Batterie::disponible()) etat += " " + Batterie::texte(vbatMv);

  ecran.afficher(reglages.nomAffiche(), "bonjour! " + idCarte, Horloge::texte(reglages.fuseauMin()),
                 ligne4, etat);
}

// ---------- Veille ----------

#if CARTE_TOUR
void veilleTour();
static void minuteTour();
#endif

void entrerEnVeille() {
#if CARTE_TOUR
  veilleTour();                                      // veille légère : revient sur appui d'un bouton
  return;
#endif
  uint32_t duree = reglages.veilleS();
  bool creneau = locale.creneauConnu();
  if (creneau) {                                     // réveil 1 s avant le créneau attribué par la tour
    uint32_t maintenant = (uint32_t)Horloge::epoch();
    uint32_t c = locale.prochainCreneau(maintenant + LOC_GARDE_S, reglages.veilleS());
    duree = c - maintenant > 1 ? c - maintenant - 1 : 1;
  }
  journalf("Veille profonde pour %lu s%s\n", (unsigned long)duree, creneau ? " (jusqu'au créneau)" : "");
  Energie::veilleProfonde(duree);
  Serial.flush();
  allumerLed(false);
  reseau.arreter();
  lora.sauverSession();                              // la session LoRaWAN survit à la veille
  ecran.eteindre();                                  // coupe aussi Vext, donc les capteurs
  esp_sleep_enable_timer_wakeup((uint64_t)duree * 1000000ULL);
  esp_sleep_enable_ext0_wakeup((gpio_num_t)BROCHE_BOUTON, 0);   // bouton USER
  // Retour du secteur : le contact sec ramène la broche secteur à la masse
  if (rtc_gpio_is_valid_gpio((gpio_num_t)brocheSecteur)) {
#if CONFIG_IDF_TARGET_ESP32
    esp_sleep_enable_ext1_wakeup_io(1ULL << brocheSecteur, ESP_EXT1_WAKEUP_ALL_LOW);  // une seule broche
#else
    esp_sleep_enable_ext1_wakeup_io(1ULL << brocheSecteur, ESP_EXT1_WAKEUP_ANY_LOW);
#endif
    rtc_gpio_pullup_en((gpio_num_t)brocheSecteur);   // maintenu pendant la veille (domaine RTC actif grâce à ext0)
    rtc_gpio_pulldown_dis((gpio_num_t)brocheSecteur);
  }
  esp_deep_sleep_start();                            // au réveil : on repasse par setup()
}

// Réveil par la minuterie sur batterie : relevé, enregistrement, envoi LoRa, et on se rendort.
void cycleRapide(uint8_t sda, uint8_t scl, bool busPartage) {
#if CARTE_TOUR
  // Tour, réveil de veille profonde : l'écran (minute) ou l'ouverture d'une fenêtre d'écoute ; l'AHT20
  // et la radio restent coupés. Puis retour en veille ; revient seulement sur appui d'un bouton.
  batterie.demarrer();
  releves.demarrer();
  enCycleRapide = true;
  Energie::courant(courantActuel(false));            // 80 MHz
  uint32_t demarrageMs = millis();                   // redémarrage compté avec le réveil
  if (raisonReveil == R_ECRAN) { minuteTour(); reveils.ms[R_ECRAN] += demarrageMs; }
  else noterReveil(R_FENETRE, demarrageMs);
  veilleTour();
  return;
#else
  pinMode(BROCHE_VEXT, OUTPUT);
  digitalWrite(BROCHE_VEXT, VEXT_ACTIF);             // alimente les capteurs (l'écran reste éteint)
  delay(50);
  capteurs.demarrer(sda, scl, busPartage, &reglages.etalonnage());
  batterie.demarrer();
  releves.demarrer();
  enCycleRapide = true;
  vbatMv = lireVbat();
  enregistrerReleve(true);                           // réveil au créneau : vers la tour aussi
  if (reglages.loraActif()) publierLora();
  entrerEnVeille();
#endif
}

#if CARTE_TOUR
// Période de l'écran : chaque minute ; 5 min en économie ; 1 h quand la batterie est presque vide
static uint32_t periodeEcranS() {
  switch (niveauEnergie()) {
    case Niveau::Economie: return 300;
    case Niveau::Critique: return 3600;
    default:               return AFFICHAGE_TOUR_S;
  }
}
// Durée jusqu'à la prochaine mise à jour de l'écran (début de minute)
static uint32_t secondesJusquaEcran() {
  uint32_t p = periodeEcranS();
  uint32_t d = Horloge::valide() ? p - (uint32_t)(Horloge::epoch() % p) : p;
  return d < 5 ? d + p : d;
}

// Relevé de la tour (température, humidité, batterie) en flash au moins tous les quarts d'heure,
// LoRaWAN toutes les veille_s. Il est fait à la fin de l'écoute des cartes (la radio vient de
// servir, la tour est déjà réveillée) ; à défaut (aucune carte suivie, écoute continue), au réveil
// de la minute.
constexpr uint32_t TOUR_AVANCE_S = 120;   // fin d'écoute : relevé accepté jusqu'à 2 min en avance
static uint32_t periodeJournal() { return min(reglages.veilleS(), TOUR_RELEVE_MAX_S); }
static bool releveDu(uint32_t avance) { return secondesSansReleve + avance >= periodeJournal(); }
// Une fenêtre d'écoute s'ouvre (ou une écoute se termine) dans moins de s secondes
static bool fenetreProche(uint32_t s) { return locale.secondesAvantChangement(epochOuZero()) <= s; }
// Attendre la prochaine fin d'écoute pour le relevé ? Oui si elle arrive avant l'échéance (période
// plus TOUR_AVANCE_S). Sinon le relevé se fait tout de suite : ainsi, le premier relevé après le
// démarrage, s'il est décalé, se recale de lui-même sur la fin de l'écoute des cartes.
static bool attendreEcoute() {
  uint64_t prochaine = locale.secondesAvantChangement(epochOuZero());   // UINT32_MAX : aucune
  return secondesSansReleve + prochaine <= periodeJournal() + TOUR_AVANCE_S;
}

// L'AHT20 n'est alimenté que le temps de la mesure ; renvoie la durée éveillée
static uint32_t releveTour() {
  uint32_t t0 = millis();
  ecran.alimenterCapteurs();
  capteurs.demarrer(reglages.capteursSda(), reglages.capteursScl(), false, &reglages.etalonnage());
  enregistrerReleve();                               // mesures, batterie ; gardé en flash, même sans réseau
  ecran.couperCapteurs();
  if (secondesSansLora + TOUR_AVANCE_S >= reglages.veilleS() && reglages.loraActif()) {
    uint32_t t1 = millis();
    publierLora();
    reveils.loraN++;
    reveils.loraMs += millis() - t1;
  }
  uint32_t ms = millis() - t0;
  noterReveil(R_RELEVE, ms);
  return ms;
}

// Réveil de la minute : l'écran seulement (heure, dernières valeurs), sauf relevé en retard
static void minuteTour() {
  Horloge::corriger();                               // rattrape la dérive de l'horloge
  uint32_t t0 = millis();
  uint32_t msReleve = 0;
  // Relevé dû et pas d'écoute des cartes avant l'échéance : relevé maintenant
  if (releveDu(30) && !attendreEcoute()) msReleve = releveTour();
  ecran.demarrer(false, false);                      // e-paper seul : AHT20 et radio restent coupés
  rafraichirTour(true);
  noterReveil(R_ECRAN, millis() - t0 - msReleve);
}

// Bouton USER de la tour : accepte la carte qui demande l'appairage, sinon ouvre la recherche
void actionUserTour(bool dessiner) {
  String nom;
  if (locale.candidat(nom)) {
    locale.accepterCandidat();
    evenementTour = "Carte " + nom + " acceptée, appairage…";
  } else {
    locale.ouvrirAppairage();
    evenementTour = "Recherche de cartes (2 min)";
  }
  evenementMs = millis();
  dernierAppuiMs = millis();
  if (dessiner) rafraichirTour(true);
}

// Appui court sur USER : accepte la carte qui demande l'appairage, sinon page suivante
void appuiCourtTour(bool dessiner) {
  String nom;
  if (locale.candidat(nom)) actionUserTour(dessiner);
  else pageSuivante(dessiner);
}

// Veille profonde possible ? Pas pendant l'écoute des cartes (la radio reste allumée : veille
// légère), ni sans heure (le temps passé endormi se mesure à l'horloge), ni pendant un appairage, ni
// sur une autre page que l'accueil ou avec un message affiché : USER, qui sert alors, n'est pas une
// broche RTC et ne réveille pas une veille profonde.
static bool profondePossible(uint32_t duree) {
  String nom;
  return duree >= 3 && Horloge::valide() && !locale.ecoute() && !locale.appairageOuvert() &&
         !locale.candidat(nom) && (pageTour == 0 || millis() - dernierAppuiMs > RETOUR_ACCUEIL_MS) &&
         !(evenementTour.length() && millis() - evenementMs < LOC_FENETRE_APPAIRAGE_MS);
}

// Veille profonde jusqu'au prochain réveil (raison : R_ECRAN ou R_FENETRE) ; BOOT réveille aussi.
// Au réveil, la puce redémarre : setup(), puis cycleRapide() (minuterie) ou loop() (BOOT).
static void dormirProfond(uint32_t duree, uint8_t raison) {
  raisonReveil = raison;
  dureeSommeilS = duree;
  locale.sauverEnRtc();                              // cartes, fenêtres apprises
  lora.sauverEtat();                                 // dernier envoi LoRaWAN (la session est déjà copiée)
  Energie::veilleProfonde(duree, I_VEILLE_PROFONDE);
  journalf("Veille profonde pour %lu s%s\n", (unsigned long)duree, raison == R_FENETRE ? " (créneau)" : "");
  Serial.flush();
  esp_sleep_enable_timer_wakeup((uint64_t)duree * 1000000ULL);
  esp_sleep_enable_ext0_wakeup((gpio_num_t)BROCHE_BOUTON, 0);   // BOOT
  rtc_gpio_pullup_en((gpio_num_t)BROCHE_BOUTON);
  rtc_gpio_pulldown_dis((gpio_num_t)BROCHE_BOUTON);
  endormiMs = epochMs();
  esp_deep_sleep_start();
}

// Veille de la tour. Profonde entre deux réveils quand c'est possible (voir profondePossible) :
// ~0,06 mA au lieu de ~0,6 mA, au prix d'un redémarrage à chaque réveil (~0,3 s). Légère sinon : la
// mémoire est gardée et la radio peut rester à l'écoute (réveil par trame reçue).
// Revient (vers loop(), Bluetooth allumé) sur appui de USER (veille légère seulement) ou de BOOT.
void veilleTour() {
  ble.arreter();
  reseau.arreter();
  allumerLed(false);
  setCpuFrequencyMhz(80);                            // réveils courts : 80 MHz suffisent (moins de courant)
  Energie::courant(courantActuel(false));
  uint32_t echeanceEcran = millis() + secondesJusquaEcran() * 1000;   // prochaine mise à jour de l'écran
  rattraperCompteurs();
  bool ecoutait = false;
  for (;;) {
    // Radio : écoute continue, ou seulement pendant la fenêtre d'une carte (automate de suivi)
    ajusterEcoute(false);
    // Fin de l'écoute des cartes (et pas d'autre fenêtre juste après) : relevé de la tour et LoRaWAN,
    // s'il est dû ou si la prochaine écoute arriverait trop tard
    if (ecoutait && !locale.ecoute() && !fenetreProche(20) && (releveDu(TOUR_AVANCE_S) || !attendreEcoute())) releveTour();
    bool ecoute = locale.ecoute();
    ecoutait = ecoute;
    int32_t resteEcran = (int32_t)(echeanceEcran - millis());
    uint32_t duree = resteEcran > 1000 ? (resteEcran + 500) / 1000 : 1;
    uint32_t changement = locale.secondesAvantChangement(epochOuZero());   // ouverture ou fin de fenêtre
    bool parCreneau = changement < duree;
    if (parCreneau) duree = max<uint32_t>(changement, 1);
    bool profonde = !ecoute && profondePossible(duree);
    if (profonde && parCreneau && duree >= 4) duree--;   // le redémarrage prend ~0,3 s : réveil 1 s plus tôt
    if (!profonde) journalf("Veille légère pour %lu s%s%s\n", (unsigned long)duree, ecoute ? " (radio à l'écoute)" : "",
             parCreneau ? " (créneau)" : "");
    Serial.flush();
    lora.sauverSession();
    if (!ecoute) lora.couper();                      // radio coupée : réinitialisée au prochain envoi
    ecran.eteindre(ecoute);                          // AHT20 et audio coupés (radio aussi sans écoute)
    if (profonde) dormirProfond(duree, parCreneau ? R_FENETRE : R_ECRAN);   // ne revient pas
    Energie::courant(courantActuel(true));
    esp_sleep_enable_timer_wakeup((uint64_t)duree * 1000000ULL);
    gpio_wakeup_enable((gpio_num_t)BROCHE_BOUTON, GPIO_INTR_LOW_LEVEL);
    gpio_wakeup_enable((gpio_num_t)BROCHE_BOUTON2, GPIO_INTR_LOW_LEVEL);
    detachInterrupt(BROCHE_BOUTON2);                 // le réveil par niveau remplace l'interruption
    if (ecoute) {
      locale.suspendre();                            // pas d'interruption DIO1 pendant la veille
      gpio_wakeup_enable((gpio_num_t)BROCHE_DIO1, GPIO_INTR_HIGH_LEVEL);   // trame reçue
    }
    esp_sleep_enable_gpio_wakeup();
    esp_light_sleep_start();
    esp_sleep_wakeup_cause_t cause = esp_sleep_get_wakeup_cause();
    uint32_t reveilMs = millis();
    // Qui a réveillé ? Lu tout de suite : un appui bref est déjà relâché quelques ms plus tard
    bool trameRecue = ecoute && digitalRead(BROCHE_DIO1) == HIGH;
    bool bootPresse = digitalRead(BROCHE_BOUTON) == LOW;
    Energie::courant(courantActuel(false));
    esp_sleep_disable_wakeup_source(ESP_SLEEP_WAKEUP_ALL);
    gpio_wakeup_disable((gpio_num_t)BROCHE_BOUTON);
    gpio_wakeup_disable((gpio_num_t)BROCHE_BOUTON2);
    pinMode(BROCHE_BOUTON, INPUT_PULLUP);
    pinMode(BROCHE_BOUTON2, INPUT_PULLUP);
    userAppuye = false;
    attachInterrupt(BROCHE_BOUTON2, surUser, FALLING);
    if (ecoute) {
      gpio_wakeup_disable((gpio_num_t)BROCHE_DIO1);
      locale.reprendre();
    }
    rattraperCompteurs();                            // millis() continue pendant la veille légère
    // Réveil par GPIO sans trame ni BOOT : c'est USER (même relâché depuis)
    bool userPresse = cause == ESP_SLEEP_WAKEUP_GPIO && !trameRecue && !bootPresse;
    if (trameRecue && !bootPresse && digitalRead(BROCHE_BOUTON2) != LOW) {   // trame de la liaison locale
      locale.traiter();
      String ev = locale.evenement();
      if (ev.length()) {                             // demande d'appairage, carte ajoutée : à l'écran
        evenementTour = ev;
        evenementMs = millis();
        ecran.demarrer(false, false);
        rafraichirTour(true);
      }
      noterReveil(R_TRAME, millis() - reveilMs);
      continue;
    }
    if (cause == ESP_SLEEP_WAKEUP_TIMER && (int32_t)(echeanceEcran - millis()) > 1500) {   // créneau
      noterReveil(R_FENETRE, millis() - reveilMs);
      continue;
    }

    if (cause == ESP_SLEEP_WAKEUP_TIMER) {
      minuteTour();
      echeanceEcran = millis() + secondesJusquaEcran() * 1000;
      continue;
    }
    setCpuFrequencyMhz(240);                         // Bluetooth, téléphone : pleine vitesse
    uint8_t sda = reglages.capteursSda(), scl = reglages.capteursScl();
    ecran.demarrer(false);                           // réalimente l'AHT20 et réveille l'e-paper
    capteurs.demarrer(sda, scl, false, &reglages.etalonnage());
    journalln("Réveil par bouton : Bluetooth");      // USER ou BOOT
    if (userPresse || digitalRead(BROCHE_BOUTON2) == LOW) {
      uint32_t t0 = millis();                        // durée de l'appui : court = page, 3 s = recherche
      while (digitalRead(BROCHE_BOUTON2) == LOW && millis() - t0 < 3000) delay(10);
      if (digitalRead(BROCHE_BOUTON2) == LOW) actionUserTour(false);
      else appuiCourtTour(false);                    // dessiné juste après
      userIgnore = true;                             // loop() ne retraite pas cet appui
    }
    derniereActiviteMs = millis();
    ble.demarrer(nomBluetooth().c_str());
    vbatMv = lireVbat();
    capteurs.lire();
    ajusterEcoute(true);
    rafraichirTour(true);
    return;
  }
}
#endif

// Bascule secteur / batterie (vérifiée chaque seconde)
void suivreSecteur() {
  bool s = lireSecteur();
  if (s == surSecteur) return;
  surSecteur = s;
  capteurs.activerQualiteAir(capteurChaud());
  derniereActiviteMs = millis();                     // sur batterie, le décompte repart de zéro
  journalln(surSecteur ? "Secteur présent" : "Sur batterie");
}

void reveillerEcran() {
  derniereActiviteMs = millis();
  if (!ble.actif()) ble.demarrer(nomBluetooth().c_str());
  if (ecran.endormi()) {                             // mesure fraîche pour l'écran rallumé
    vbatMv = lireVbat();
    capteurs.lire();
    ecran.sommeil(false);
    rafraichirEcran();
  }
}

// ---------- Liaison locale (docs/liaison-locale.md) ----------

void suivreLiaisonLocale() {
#if CARTE_TOUR
  // USER : appui court = page suivante (au relâchement) ; appui de 3 s = recherche d'une carte
  static uint32_t appuiMs = 0;
  static bool longFait = false;
  bool user = digitalRead(BROCHE_BOUTON2) == LOW;
  if (userIgnore) {
    if (!user) { userIgnore = false; userAppuye = false; }
  } else if (user) {
    if (!appuiMs) { appuiMs = millis(); longFait = false; }
    else if (!longFait && millis() - appuiMs >= 3000) { longFait = true; actionUserTour(); }
  } else if (appuiMs) {
    if (!longFait) appuiCourtTour();
    appuiMs = 0;
    userAppuye = false;
  } else if (userAppuye) {                           // appui bref passé inaperçu pendant un dessin
    userAppuye = false;
    appuiCourtTour();
  }
  if (locale.traiter()) {
    String ev = locale.evenement();
    if (ev.length()) { evenementTour = ev; evenementMs = millis(); rafraichirTour(true); }
  }
#else
  if (!CARTE_LORA) return;
  // Appui long (10 s) sur le bouton : la carte oublie sa clé réseau et redemande l'appairage ;
  // appui court sur une carte non appairée : nouvelle période de demandes
  static uint32_t appuiMs = 0;
  static bool oubliFait = false;
  if (digitalRead(BROCHE_BOUTON) == LOW) {
    if (!appuiMs) {
      appuiMs = millis();
      if (!locale.appairee()) { appairageActif = true; appairageDebutMs = millis(); }
    } else if (!oubliFait && millis() - appuiMs >= 10000) {
      oubliFait = true;
      locale.oublier();
      appairageActif = true;
      appairageDebutMs = millis();
      derniereDemandeMs = 0;
    }
  } else {
    appuiMs = 0;
    oubliFait = false;
  }
  if (!appairageActif) return;
  if (locale.appairee() || millis() - appairageDebutMs > LOC_FENETRE_APPAIRAGE_MS) { appairageActif = false; return; }
  if (derniereDemandeMs && millis() - derniereDemandeMs < 10000) return;
  derniereDemandeMs = millis();
  derniereActiviteMs = millis();                     // reste éveillée pendant les demandes
  locale.demanderAppairage();                        // ~1,6 s : émission puis écoute de la réponse
#endif
}

// ---------- Programme ----------

void setup() {
  Serial.begin(115200);
  idCarte = Identite::numeroSerie();
  devEui = Identite::devEui();
  esp_sleep_wakeup_cause_t cause = esp_sleep_get_wakeup_cause();

#if CARTE_TOUR
  bool reveilProfond = esp_reset_reason() == ESP_RST_DEEPSLEEP;
  if (reveilProfond) rtc_gpio_deinit((gpio_num_t)BROCHE_BOUTON);   // BOOT : broche RTC pendant la veille
  if (reveilProfond && cause == ESP_SLEEP_WAKEUP_TIMER) setCpuFrequencyMhz(80);   // réveil court
#endif
  pinMode(BROCHE_BOUTON, INPUT_PULLUP);
  if (BROCHE_BOUTON2 >= 0) pinMode(BROCHE_BOUTON2, INPUT_PULLUP);
#if CARTE_TOUR
  attachInterrupt(BROCHE_BOUTON2, surUser, FALLING);
#endif
  if (BROCHE_LED >= 0) pinMode(BROCHE_LED, OUTPUT);
  allumerLed(false);                                 // LED éteinte hors connexion Bluetooth
  reglages.charger();
#if CARTE_TOUR
  Horloge::chargerDerive();                          // dérive de l'horloge mesurée auparavant
#if ARDUINO_USB_CDC_ON_BOOT && ARDUINO_USB_MODE
  Serial.setTxTimeoutMs(0);                          // sans câble USB, le journal n'attend pas
#endif
#endif
  Energie::demarrer();
  if (cause != ESP_SLEEP_WAKEUP_TIMER && !(CARTE_TOUR && esp_reset_reason() == ESP_RST_DEEPSLEEP))   // (après une veille profonde : gardée en RTC)
    Energie::simuler(reglages.batSim(), reglages.batMah(), reglages.batPct());
  locale.charger();
#if CARTE_TOUR
  if (reveilProfond) {                               // réveil de veille profonde (minuterie ou BOOT)
    locale.reprendreDeRtc();
    lora.reprendreEtat();
    int64_t dort = epochMs() - endormiMs;            // durée endormie, démarrage compris
    if (dort < 0 || dort > 7LL * 86400000) dort = 0;
    // Démarrage avant setup() (ROM, chargeur, initialisation) : ce que la veille a duré de plus que prévu
    int64_t avant = dort - (int64_t)dureeSommeilS * 1000 - millis();
    if (cause == ESP_SLEEP_WAKEUP_TIMER && avant >= 0 && avant < 3000) {
      reveils.demN++;
      reveils.demMs += (uint32_t)avant;
      Energie::ajouter(I_ACTIF_LENT, (uint32_t)avant);
    }
    secondesSansReleve += (uint32_t)(dort / 1000);
    secondesSansLora += (uint32_t)(dort / 1000);
    compteMs = millis() - (uint32_t)(dort % 1000);   // le reste compte au prochain rattrapage
  }
#endif
  if (!reglages.journal() && cause != ESP_SLEEP_WAKEUP_TIMER) Serial.println("Journal série désactivé (réactivable depuis le téléphone : Administration)");
  journalActif() = reglages.journal();
  journalf("CaravaneDemo %s — carte %s, n° %s, nom « %s »\n", FIRMWARE_VERSION, CARTE_NOM, idCarte.c_str(), reglages.nomAffiche().c_str());

  brocheSecteur = reglages.secteur();
  if (rtc_gpio_is_valid_gpio((gpio_num_t)brocheSecteur)) rtc_gpio_deinit((gpio_num_t)brocheSecteur);
  pinMode(brocheSecteur, INPUT_PULLUP);
  surSecteur = lireSecteur();

  uint8_t sda = reglages.capteursSda(), scl = reglages.capteursScl();
  bool busPartage = (sda == BROCHE_OLED_SDA && scl == BROCHE_OLED_SCL);

  if (cause == ESP_SLEEP_WAKEUP_TIMER && peutDormir()) {
    cycleRapide(sda, scl, busPartage);               // V3 : ne revient pas
#if CARTE_TOUR
    ouvrirNvsConfig();                               // tour : revient sur appui d'un bouton (Bluetooth allumé)
    appliquerComm();
    return;
#endif
  }
#if !CARTE_TOUR
  if (CARTE_LORA && !locale.appairee()) { appairageActif = true; appairageDebutMs = millis(); }
#endif

  ecran.demarrer(busPartage);                        // allume Vext : écran et capteurs
  capteurs.demarrer(sda, scl, busPartage, &reglages.etalonnage());
  batterie.demarrer();
  releves.demarrer();
#if CONFIG_IDF_TARGET_ESP32
  // ESP32 (V2) : on n'utilise que le BLE. Rendre la mémoire réservée au Bluetooth « classique »
  // laisse assez de place au chiffrement HTTPS vers Supabase (sinon « Memory allocation failed »).
  esp_bt_mem_release(ESP_BT_MODE_CLASSIC_BT);
#endif
  ble.demarrer(nomBluetooth().c_str());
  journalf("Mémoire libre après Bluetooth : %u o (bloc max %u o)\n",
                (unsigned)ESP.getFreeHeap(), (unsigned)ESP.getMaxAllocHeap());
  appliquerComm();                                   // Wi-Fi et qualité d'air selon le mode
  ouvrirNvsConfig();
#if CARTE_TOUR
  if (!reveilProfond) {                              // BOOT pendant la veille profonde : pas un démarrage
#endif
  configAPublier("demarrage");
  enregistrerReleve(true);                           // un relevé à chaque démarrage
  rafraichirEcran();                                 // avant le LoRa : la connexion prend quelques secondes
  if (reglages.loraActif()) publierLora();
#if CARTE_TOUR
  } else {
    journalln("Réveil par BOOT : Bluetooth");
    vbatMv = lireVbat();
    capteurs.lire();
  }
#endif
#if CARTE_TOUR
  ajusterEcoute(true);
#endif
  derniereActiviteMs = millis();
  Energie::courant(courantActuel(false));
  rafraichirEcran();
  journalln(etatJson());
}

void loop() {
  ble.entretenir();
  reseau.entretenir();
  allumerLed(ble.connecte());

  bool bouton = digitalRead(BROCHE_BOUTON) == LOW || (BROCHE_BOUTON2 >= 0 && digitalRead(BROCHE_BOUTON2) == LOW);
  suivreLiaisonLocale();
  if (bouton || (ble.actif() && ble.activiteDepuisDernierAppel())) reveillerEcran();

  // À chaque connexion, on pousse l'état courant (le téléphone peut aussi le demander avec "{}").
  if (ble.nouvelleConnexion()) { delay(1000); ble.envoyerLigne(etatJson()); }

  String ligne;
  while (ble.lireLigne(ligne)) traiterCommande(ligne);

  if (millis() - dernierAffichageMs >= 1000) {
    dernierAffichageMs = millis();
    suivreSecteur();
    Energie::courant(courantActuel(false));
#if CARTE_TOUR
    ajusterEcoute(true);                             // éveillée : écoute (sauf batterie vide)
#else
    // Capteur éveillé : émission vers la tour à chaque créneau attribué
    if (CARTE_LORA && locale.creneauConnu()) {
      uint32_t maintenant = (uint32_t)Horloge::epoch();
      if (!prochainLocal || prochainLocal > maintenant + reglages.veilleS() + LOC_GARDE_S)
        prochainLocal = locale.prochainCreneau(maintenant, reglages.veilleS());
      else if (maintenant >= prochainLocal) {
        enregistrerReleve(true);
        prochainLocal = locale.prochainCreneau(maintenant + LOC_GARDE_S, reglages.veilleS());
      }
    }
#endif
    static uint8_t compteur = 0;
    // Mesures en direct toutes les 10 s seulement avec un téléphone connecté ; sinon les capteurs
    // restent alimentés (CCS811 chaud) mais ne sont lus qu'aux relevés, et l'écran montre le dernier.
    if (++compteur >= 10) {
      compteur = 0;
      if (ble.connecte()) {
        vbatMv = lireVbat();
        capteurs.lire();
        ble.envoyerLigne(etatJson());
      }
    }
    rafraichirEcran();
  }

  // Relevé périodique tant que la carte reste éveillée
  if (millis() - dernierReleveMs >= reglages.releveS() * 1000UL) {
    enregistrerReleve();
    if (reglages.loraActif()) publierLora();
  }

  // Publication Wi-Fi des relevés en attente : lot suivant tout de suite si le précédent
  // est passé, sinon nouvel essai après 10 s (3 fois), puis toutes les minutes.
  daterRelevesSansHeure();
  if (configEvenement.isEmpty() && derniereConfigMs && millis() - derniereConfigMs >= CONFIG_PERIODE_S * 1000UL)
    configAPublier("periodique");
  bool publicationPossible = reglages.wifiActif() && reseau.connecte() && reglages.supabasePret() && memoirePourHttps();
  if (publicationPossible && configEvenement.length() &&
      (dernierEssaiConfigMs == 0 || millis() - dernierEssaiConfigMs >= delaiNouvelEssai())) publierConfig();
  bool attendreHeure = nbSansHeure && millis() < ATTENTE_HEURE_MS;
  if (publicationPossible && releves.aPublier() && !attendreHeure) {
    uint32_t delai = reseau.dernierEnvoi().ok() ? 2000 : delaiNouvelEssai();
    if (dernierEssaiPublicationMs == 0 || millis() - dernierEssaiPublicationMs >= delai) publierWifi();
  }

  bool inactif = millis() - derniereActiviteMs >= reglages.inactiviteS() * 1000UL;
  if (inactif) {
    if (peutDormir()) entrerEnVeille();
    else {                                           // reste éveillée : écran et Bluetooth coupés
      ecran.sommeil(true);
      ble.arreter();
    }
  }
  delay(20);
}
