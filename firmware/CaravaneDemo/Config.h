// ==== Caravane =======================================================================
// Config.h — firmware CaravaneDemo, version 0.19.0 — dernière modification : 2026-12-27
// Auteur : Alexandre Phulpin (développement assisté par Claude)
// Dépôt : https://github.com/alphulpin/Caravane
// ====
// Config.h — brochage par carte, valeurs par défaut et protocole Bluetooth.
// Tout ce qui doit être aligné avec le client web du téléphone est regroupé ici.
//
// La carte est reconnue à la compilation, d'après la carte choisie dans l'IDE :
//   - « Heltec WiFi LoRa 32(V3) » (ESP32-S3)   -> Heltec V3
//   - « ESP32S3 Dev Module » (ESP32-S3)         -> tour de contrôle RockBase NM-EPD-420-BW
//                                                  (écran e-paper 4,2", AHT20, LoRa HT-RA62)
//   - « Heltec WiFi Kit 32 » (ESP32)            -> Heltec V2 (schéma de partition
//                                                  « Huge APP (3MB No OTA/1MB SPIFFS) »)
// Un même binaire ne peut pas servir à deux cartes : on recompile pour chacune.
// Les broches des capteurs et du contact secteur restent réglables depuis le téléphone.
#pragma once
#include <Arduino.h>

#if CONFIG_IDF_TARGET_ESP32S3 && defined(ARDUINO_ESP32S3_DEV)
// ---------- Tour de contrôle RockBase NM-EPD-420-BW (ESP32-S3R8) ----------
// Carte « ESP32S3 Dev Module », Flash Size 16MB, PSRAM « OPI PSRAM », USB CDC On Boot « Enabled »,
// Partition Scheme « 8M with spiffs (3MB APP/1.5MB SPIFFS) » (le journal des relevés est en SPIFFS).
#define CARTE_TOUR 1
#define CARTE_NOM "TOUR"
#define CARTE_NOM_BLE "Tour caravane"
constexpr bool    CARTE_LORA      = true;
constexpr uint8_t BROCHE_OLED_SDA = 255;     // pas d'OLED : écran e-paper sur SPI (voir plus bas)
constexpr uint8_t BROCHE_OLED_SCL = 255;
constexpr uint8_t BROCHE_OLED_RST = 255;
constexpr uint8_t BROCHE_VEXT     = 40;      // alimentation du capteur AHT20
constexpr uint8_t VEXT_ACTIF      = HIGH;
constexpr int8_t  BROCHE_LED      = -1;      // pas de LED
constexpr int8_t  BROCHE_VBAT     = 3;       // mesure LiPo, pont 2:1
constexpr int8_t  BROCHE_VBAT_CTRL = 43;     // mise en service du pont
constexpr int8_t  VBAT_CTRL_ACTIF = HIGH;
constexpr float   VBAT_RAPPORT    = 2.0f;
constexpr uint8_t DEFAUT_CAPTEURS_SDA = 39;  // AHT20 intégré (0x38), bus partagé avec le codec audio
constexpr uint8_t DEFAUT_CAPTEURS_SCL = 38;
constexpr uint8_t DEFAUT_SECTEUR      = 48;  // pas de contact secteur câblé : entrée libre, lue « batterie »
// Radio LoRa (module HT-RA62, SX1262) : bus HSPI, alimentation commandée
constexpr int8_t  BROCHE_LORA_EN  = 47;      // HIGH = radio alimentée
// Écran e-paper GYE042A87 (400x300, SSD1683) : bus FSPI
constexpr uint8_t EPD_SCK = 2, EPD_MOSI = 1, EPD_CS = 46, EPD_DC = 4, EPD_RST = 5, EPD_BUSY = 6;
// Périphériques à couper pendant la veille (audio, ampli)
constexpr uint8_t BROCHE_CODEC_EN = 44, BROCHE_AMPLI_EN = 41;
constexpr uint32_t AFFICHAGE_TOUR_S = 60;    // l'écran se met à jour chaque minute (heure)
// Courants estimés (mA) pour l'estimateur de consommation (Energie.h) : ordres de grandeur, à
// corriger d'après une mesure réelle
// Éveillée : 50 mA à 240 MHz, 28 mA à 80 MHz (veille sur batterie) ; recalé en 0.19.0 sur la décharge
// mesurée (0.18.1 : ~2,8 mA réels pour 1,4 mA estimés avec 32 mA)
constexpr float I_ACTIF = 50.0f, I_ACTIF_LENT = 28.0f, I_BLE = 8.0f, I_WIFI = 70.0f, I_VEILLE = 0.6f;
constexpr float I_VEILLE_PROFONDE = 0.06f;   // tour entre deux réveils (estimation : puce ~10 µA, reste de la carte)
constexpr float I_ECOUTE = 5.3f, I_EMISSION = 45.0f;      // radio SX1262 : réception, émission 14 dBm
constexpr float I_EPD = 5.0f;                             // e-paper pendant un rafraîchissement
constexpr uint32_t EPD_PARTIEL_MS = 800, EPD_COMPLET_MS = 3000;
#elif CONFIG_IDF_TARGET_ESP32S3
// ---------- Heltec WiFi LoRa 32 V3 (ESP32-S3) ----------
#define CARTE_TOUR 0
#define CARTE_NOM "V3"
#define CARTE_NOM_BLE "Heltec V3"
constexpr bool    CARTE_LORA      = true;
constexpr uint8_t BROCHE_OLED_SDA = 17;
constexpr uint8_t BROCHE_OLED_SCL = 18;
constexpr uint8_t BROCHE_OLED_RST = 21;
constexpr uint8_t BROCHE_VEXT     = 36;  // LOW = Ve alimenté (écran, capteurs)
constexpr uint8_t VEXT_ACTIF      = LOW;
constexpr int8_t  BROCHE_LED      = 35;  // LED blanche
constexpr int8_t  BROCHE_VBAT     = 1;   // mesure LiPo (pont 390k/100k)
constexpr int8_t  BROCHE_VBAT_CTRL = 37; // mise en service du pont
constexpr int8_t  VBAT_CTRL_ACTIF = -1;  // selon la révision : détecté au démarrage (voir Batterie.h)
constexpr float   VBAT_RAPPORT    = 4.9f;
// Défauts réglables : CJMCU-8128 sur un second bus, contact secteur
constexpr uint8_t DEFAUT_CAPTEURS_SDA = 41;   // J3 broche 15
constexpr uint8_t DEFAUT_CAPTEURS_SCL = 42;   // J3 broche 16
constexpr uint8_t DEFAUT_SECTEUR      = 7;    // J2 broche 12
constexpr int8_t  BROCHE_LORA_EN  = -1;       // radio toujours alimentée
constexpr float I_ACTIF = 50.0f, I_BLE = 8.0f, I_WIFI = 70.0f, I_VEILLE = 0.03f;   // veille profonde
constexpr float I_ACTIF_LENT = I_ACTIF;
constexpr float I_ECOUTE = 5.3f, I_EMISSION = 45.0f, I_EPD = 0.0f;
constexpr uint32_t EPD_PARTIEL_MS = 0, EPD_COMPLET_MS = 0;
#else
// ---------- Heltec WiFi Kit 32 V2 / WiFi LoRa 32 V2 (ESP32) ----------
#define CARTE_TOUR 0
#define CARTE_NOM "V2"
#define CARTE_NOM_BLE "Heltec V2"
constexpr bool    CARTE_LORA      = false;   // LoRa non géré sur cette carte
constexpr uint8_t BROCHE_OLED_SDA = 4;
constexpr uint8_t BROCHE_OLED_SCL = 15;
constexpr uint8_t BROCHE_OLED_RST = 16;
constexpr uint8_t BROCHE_VEXT     = 21;  // LOW = Vext alimenté
constexpr uint8_t VEXT_ACTIF      = LOW;
constexpr int8_t  BROCHE_LED      = 25;  // LED blanche
constexpr int8_t  BROCHE_VBAT     = -1;  // mesure LiPo non gérée sur V2
constexpr int8_t  BROCHE_VBAT_CTRL = -1;
constexpr int8_t  VBAT_CTRL_ACTIF = -1;
constexpr float   VBAT_RAPPORT    = 1.0f;
// Défauts réglables : sur la carte de prototypage V2, la CJMCU partage le bus de l'écran
constexpr uint8_t DEFAUT_CAPTEURS_SDA = 4;
constexpr uint8_t DEFAUT_CAPTEURS_SCL = 15;
constexpr uint8_t DEFAUT_SECTEUR      = 32;   // broche RTC : peut réveiller la carte
constexpr int8_t  BROCHE_LORA_EN  = -1;
constexpr float I_ACTIF = 60.0f, I_BLE = 10.0f, I_WIFI = 80.0f, I_VEILLE = 0.05f;
constexpr float I_ACTIF_LENT = I_ACTIF;
constexpr float I_ECOUTE = 0.0f, I_EMISSION = 0.0f, I_EPD = 0.0f;
constexpr uint32_t EPD_PARTIEL_MS = 0, EPD_COMPLET_MS = 0;
#endif

constexpr uint8_t BROCHE_BOUTON = 0;     // bouton USER/PRG (BOOT sur la tour), actif à l'état bas
// Second bouton (tour : USER, GPIO 45, hors domaine RTC : il réveille la veille légère seulement)
#if CARTE_TOUR
constexpr int8_t BROCHE_BOUTON2 = 45;
#else
constexpr int8_t BROCHE_BOUTON2 = -1;
#endif

// Câblage CJMCU-8128 : VCC -> Ve/Vext (ou 3V3), GND -> GND, SDA/SCL -> broches ci-dessus,
// WAK -> GND (pont conservé), INT/RST/ADD non branchés.
// Contact secteur : contact sec du relais 230 V entre la broche secteur et GND (fermé = secteur).

// ---------- Valeurs par défaut (codées en dur) ----------
#define NOM_DEFAUT "Hello world"          // affiché tant que la carte n'a pas de nom
#define SB_TABLE_DEFAUT "caravane_releves"
#define SB_TABLE_CONFIG "caravane_config"   // configuration publiée au démarrage, à chaque changement et chaque jour
#define FIRMWARE_VERSION "0.19.0"
// Mise à jour sans câble : seuls les fichiers publiés dans les versions du dépôt sont acceptés
#define MAJ_URL_PREFIXE "https://github.com/alphulpin/Caravane/releases/download/"
constexpr uint32_t CONFIG_PERIODE_S = 24UL * 3600;  // battement de cœur de la configuration
constexpr uint32_t INACTIVITE_DEFAUT_S = 5 * 60;   // avant mise en veille profonde
constexpr uint32_t VEILLE_DEFAUT_S     = 15 * 60;  // durée de la veille profonde
constexpr uint32_t RELEVE_DEFAUT_S     = 15 * 60;  // période des relevés quand la carte reste éveillée
constexpr int16_t  FUSEAU_DEFAUT_MIN   = 60;       // décalage heure locale / UTC (hiver France)

// Bornes acceptées pour les réglages venant du téléphone
constexpr uint32_t INACTIVITE_MIN_S = 30,  INACTIVITE_MAX_S = 3600;
constexpr uint32_t VEILLE_MIN_S     = 60,  VEILLE_MAX_S     = 86400;
constexpr uint32_t RELEVE_MIN_S     = 60,  RELEVE_MAX_S     = 86400;
constexpr size_t   NOM_LONGUEUR_MAX = 21;          // une ligne d'écran
constexpr uint16_t RELEVES_CAPACITE = 1000;        // relevés gardés en flash (≈10 jours à 4 par heure)
constexpr uint8_t  RELEVES_PAR_LOT  = 10;          // relevés par envoi Supabase

// Énergie (Energie.h) : capacité par défaut de la batterie (réelle ou simulée) et seuils de la LiPo
constexpr uint16_t CAPACITE_DEFAUT_MAH = 1000;
constexpr uint8_t  SEUIL_ECONOMIE_PCT = 20;       // tour : créneaux imposés, écran toutes les 5 min
constexpr uint8_t  SEUIL_CRITIQUE_PCT = 5;        // tour : radio coupée ; capteur : dernier message
// Écoute de la liaison locale par la tour
enum class ModeEcoute : uint8_t { Auto = 0, Continue = 1, Creneaux = 2 };

// Modes de communication
enum class ModeComm : uint8_t { Aucun = 0, Wifi = 1, Lora = 2, WifiLora = 3 };

// ---------- Protocole Bluetooth (BLE, compatible Web Bluetooth) ----------
// Service "Nordic UART" : le téléphone écrit sur RX, la carte notifie sur TX.
// Nom annoncé en Bluetooth : le nom de la carte s'il est défini, sinon CARTE_NOM_BLE.
// (Le client web trouve la carte par son service, quel que soit son nom.)
#define BLE_UUID_SERVICE "6E400001-B5A3-F393-E0A9-E50E24DCCA9E"
#define BLE_UUID_RX      "6E400002-B5A3-F393-E0A9-E50E24DCCA9E"  // téléphone -> carte (write)
#define BLE_UUID_TX      "6E400003-B5A3-F393-E0A9-E50E24DCCA9E"  // carte -> téléphone (notify)

// Échanges : une ligne JSON terminée par '\n', dans les deux sens.
// Un champ absent, vide ("") ou nul (0) ne modifie rien (sauf les broches, voir plus bas).
#define CLE_NOM        "nom"           // nom de la carte (21 caractères), affiché et publié
#define CLE_HEURE      "heure"         // heure du téléphone, epoch UTC (secondes ou millisecondes)
#define CLE_FUSEAU     "tz_min"        // décalage local en minutes (= -getTimezoneOffset() en JS)
#define CLE_INACTIVITE "inactivite_s"  // délai d'inactivité avant veille, en secondes
#define CLE_VEILLE     "veille_s"      // durée de veille profonde, en secondes
#define CLE_JOURNAL    "journal"       // true/false : messages de suivi sur le port série (défaut true)
#define CLE_CAPTEURS   "capteurs_liste" // liste des capteurs [{nom,type,adr,grandeurs,etal}] (remplace la liste)
#define CLE_ETALONNAGE "etalonnage"    // {"temp_c":{"pente":1,"decalage":-1.5},...} : valeur = pente × brute + décalage
#define CLE_RELEVE     "releve_s"      // période des relevés quand la carte reste éveillée, en secondes
#define CLE_ECOUTE     "ecoute"        // tour : "auto" (continue sur alimentation externe, créneaux sur batterie) | "continue" | "creneaux"
#define CLE_BAT_SIM    "bat_sim"       // {"actif":true,"mah":1000,"pct":100} : batterie simulée (essais sur USB)
#define CLE_DEFAUT     "defaut"        // true = temporisations d'origine (nom, Wi-Fi, Supabase, broches conservés)
// Administration
#define CLE_COMM       "comm"          // "aucun" | "wifi" | "lora" | "wifi_lora"
#define CLE_WIFI_SSID  "wifi_ssid"     // nom du réseau Wi-Fi
#define CLE_WIFI_MDP   "wifi_mdp"      // mot de passe (jamais renvoyé)
#define CLE_SB_URL     "sb_url"        // https://<projet>.supabase.co
#define CLE_SB_CLE     "sb_cle"        // clé API Supabase (jamais renvoyée)
#define CLE_SB_TABLE   "sb_table"      // table de destination
#define CLE_LORA_JOINEUI "lora_joineui"  // JoinEUI (AppEUI) LoRaWAN, 16 hexa (défaut 0000000000000000)
#define CLE_LORA_APPKEY  "lora_appkey"   // AppKey LoRaWAN, 32 hexa (jamais renvoyée)
#define CLE_BROCHES    "broches"       // {"sda":41,"scl":42,"secteur":7} ; -1 = défaut de la carte
#define CLE_CMD        "cmd"           // "scan_wifi" | "releve" | "effacer_nom" | "effacer_releves" | "redemarrer"
// Réponses seulement
#define CLE_CARTE      "carte"         // "V2", "V3" ou "TOUR"
#define CLE_ID         "id_carte"      // n° de série : adresse MAC d'usine, 12 chiffres hexadécimaux
#define CLE_DEVEUI     "dev_eui"       // identifiant LoRaWAN (V3), tiré de l'adresse MAC
#define CLE_VBAT       "vbat_mv"       // tension LiPo de la carte, en mV (V3 seulement)
#define CLE_SECTEUR    "secteur"       // true si secteur présent
#define CLE_TEMP       "temp_c"        // température HDC1080, °C
#define CLE_HUMIDITE   "hum_pct"       // humidité HDC1080, %
#define CLE_PRESSION   "press_hpa"     // pression BMP280, hPa
#define CLE_ECO2       "eco2_ppm"      // CO2 équivalent CCS811 (capteur actif seulement)
#define CLE_TVOC       "tvoc_ppb"      // COV totaux CCS811 (capteur actif seulement)
