// ==== Caravane =======================================================================
// Capteurs.h — firmware CaravaneDemo, version 0.12.0 — dernière modification : 2026-12-09
// Auteur : Alexandre Phulpin (développement assisté par Claude)
// Dépôt : https://github.com/alphulpin/Caravane
// ====
// Capteurs — liste dynamique des capteurs branchés sur la carte, réglable depuis le téléphone.
//
// Chaque capteur de la liste a : un nom (« intérieur », « frigo »…), un type, une adresse I2C (ou
// une broche pour une entrée analogique), les grandeurs qu'il publie et son étalonnage
// (pente × brute + décalage, par grandeur). La liste est gardée en flash ; au premier démarrage,
// elle est créée à partir des capteurs détectés sur le bus I2C.
//
// Types pris en charge (pilotes écrits ici, sans bibliothèque) :
//   BME280  (0x76/0x77) : température, humidité, pression
//   BMP280  (0x76/0x77) : température, pression
//   Si7021 / HTU21D (0x40) : température, humidité
//   HDC1080 (0x40) : température, humidité
//   CCS811  (0x5A/0x5B) : qualité d'air (eCO2, COV) — chauffé seulement sur secteur ou en Wi-Fi
//   AHT20 / AHT10 (0x38) : température, humidité (intégré à la tour NM-EPD-420)
//   Pont diviseur sur une entrée analogique : tension (bat12_mv), pente = rapport du pont
//
// Nom des valeurs publiées : le premier capteur de la liste qui mesure une grandeur publie sous
// le nom de base (temp_c) ; les suivants ajoutent leur n° dans la liste (temp_c_3 = capteur n°3).
// Le nom du capteur voyage avec la configuration ; Supabase s'en sert pour les libellés.
#pragma once
#include <Arduino.h>
#include <Wire.h>
#include <ArduinoJson.h>
#include "Etalonnage.h"

constexpr uint8_t CAPTEURS_MAX = 8;
constexpr uint8_t CAPTEUR_NOM_MAX = 12;           // octets (UTF-8), sans le zéro final

enum TypeCapteur : uint8_t {
  // Nouveaux types toujours ajoutés à la fin : le n° est gardé en flash dans la liste
  CAP_AUCUN = 0, CAP_BME280, CAP_BMP280, CAP_SI7021, CAP_HDC1080, CAP_CCS811, CAP_PONT, CAP_AHT20, CAP_TYPES
};

// Grandeurs que chaque type sait mesurer (masque de bits sur Grandeur)
uint8_t grandeursDuType(uint8_t type);
const char* nomType(uint8_t type);                // "bme280", "bmp280", "si7021", "hdc1080", "ccs811", "pont", "aht20"
int typeDepuisNom(const char* nom);

struct __attribute__((packed)) DefCapteur {
  uint8_t type = CAP_AUCUN;
  uint8_t adresse = 0;                            // adresse I2C, ou broche pour le pont diviseur
  uint8_t grandeurs = 0;                          // masque des grandeurs publiées
  char nom[CAPTEUR_NOM_MAX + 1] = {};
  Etalon etal[G_NOMBRE];                          // étalonnage par grandeur
};

// Voie d'un relevé : une valeur d'une grandeur, venant d'un capteur de la liste.
//   bits 0-3 : grandeur ; bits 4-6 : n° du capteur dans la liste (0-7) ;
//   bit 7    : capteur secondaire pour cette grandeur (nom publié avec suffixe _n°)
inline uint8_t voie(uint8_t grandeur, uint8_t capteur, bool secondaire) {
  return (grandeur & 0x0F) | ((capteur & 0x07) << 4) | (secondaire ? 0x80 : 0);
}
inline uint8_t grandeurDeVoie(uint8_t v) { return v & 0x0F; }
String cleDeVoie(uint8_t v);                      // "temp_c" ou "temp_c_3"
float echelleGrandeur(uint8_t g);                 // 10 pour temp/hum/pression (dixièmes), 1 sinon

class Capteurs {
public:
  // À appeler après la mise sous tension de Ve/Vext et après l'écran.
  // partage = mêmes broches que l'écran : on réutilise Wire, déjà démarré par l'écran.
  // etalAncien : étalonnage global des versions précédentes, repris à la création de la liste.
  void demarrer(uint8_t sda, uint8_t scl, bool partage, const Etalonnage* etalAncien);
  void lire();                                    // lit tous les capteurs présents
  void activerQualiteAir(bool actif);
  bool qualiteAirActive() const { return _ccsActif; }

  // Liste
  uint8_t nombre() const { return _n; }
  const DefCapteur& def(uint8_t i) const { return _def[i]; }
  bool present(uint8_t i) const { return i < _n && _etat[i].present; }
  bool principal(uint8_t i, uint8_t g) const;     // premier de la liste pour cette grandeur ?
  float valeur(uint8_t i, uint8_t g) const;       // valeur étalonnée, NAN si absente
  float principale(uint8_t g) const;              // valeur du capteur principal de la grandeur

  // Téléphone et configuration
  void versJson(JsonArray sortie, bool avecValeurs) const;
  bool depuisJson(JsonArrayConst liste);          // remplace la liste ; true si elle a changé
  bool definirEtalon(uint8_t i, uint8_t g, float pente, float decalage);
  void detecter(JsonArray sortie);                // capteurs I2C trouvés (type, adresse)

  String diagnostic() const;                      // une ligne pour le moniteur série
  uint8_t adresses(const uint8_t*& liste) const { liste = _adresses; return _nbAdresses; }

private:
  struct Bmx {                                    // coefficients Bosch (BME280 / BMP280)
    uint16_t T1, P1; int16_t T2, T3, P2, P3, P4, P5, P6, P7, P8, P9;
    uint8_t H1, H3; int16_t H2, H4, H5; int8_t H6;
  };
  struct Etat {
    bool present = false;
    bool ccsActif = false;                        // CCS811 en mesure
    bool humidite = false;                        // BME280 : humidité disponible
    float brut[G_NOMBRE];
    Bmx bmx;
  };

  bool initialiser(uint8_t i);
  void lireCapteur(uint8_t i);
  bool initBmx(uint8_t i);
  void lireBmx(uint8_t i);
  bool lireTH(uint8_t adr, uint8_t type, float& t, float& h);
  bool initAht(uint8_t adr);
  bool lireAht(uint8_t adr, float& t, float& h);
  void lireCcs(uint8_t i);
  int8_t identifier0x40();                        // CAP_HDC1080, CAP_SI7021 ou -1
  void creerListe(const Etalonnage* etalAncien);
  void enregistrer();
  void balayer();

  bool ecrire(uint8_t adr, uint8_t reg, const uint8_t* data, size_t n);
  bool lireRegs(uint8_t adr, uint8_t reg, uint8_t* data, size_t n);
  bool lireAvecStop(uint8_t adr, uint8_t cmd, uint8_t* data, size_t n, uint16_t attenteMs);
  bool repond(uint8_t adr);

  TwoWire* _bus = &Wire1;
  DefCapteur _def[CAPTEURS_MAX];
  Etat _etat[CAPTEURS_MAX];
  uint8_t _n = 0;
  bool _ccsActif = false;
  uint8_t _adresses[16] = {};
  uint8_t _nbAdresses = 0;
};
