// ==== Caravane =======================================================================
// Lora.h — firmware CaravaneDemo, version 0.19.0 — dernière modification : 2026-12-27
// Auteur : Alexandre Phulpin (développement assisté par Claude)
// Dépôt : https://github.com/alphulpin/Caravane
// ====
// Lora — liaison LoRaWAN vers The Things Network (Heltec V3, puce SX1262), avec RadioLib 7.8.
//
// Activation OTAA (LoRaWAN 1.0.3) : DevEUI tiré du n° de série, JoinEUI et AppKey saisis depuis le
// téléphone. Pour ne pas refaire la connexion (« join ») à chaque réveil :
//   - la session (clés, compteurs) est gardée en mémoire RTC, qui survit à la veille profonde ;
//   - les « nonces » de connexion sont gardés en flash (NVS), comme l'exige LoRaWAN : un même
//     DevNonce ne peut pas resservir, même après une coupure d'alimentation.
// Sur la V2 (pas de radio LoRa), la classe existe mais ne fait rien.
#pragma once
#include <Arduino.h>
#include "Config.h"

class SX1262;                   // RadioLib

// Résultat du dernier échange, pour le téléphone et le journal
struct EtatLora {
  bool connecte = false;        // session LoRaWAN active
  int16_t code = 0;             // dernier code RadioLib (0 = OK)
  uint32_t quandMs = 0;         // millis() du dernier envoi tenté (0 = jamais, ou avant le démarrage)
  uint32_t quandEpoch = 0;      // epoch du même envoi (0 si heure inconnue) : survit à la veille profonde
  uint32_t toaMs = 0;           // temps d'antenne du dernier envoi
  uint32_t trames = 0;          // compteur de trames montantes (FCntUp)
  int16_t rssi = 0;             // signal reçu de la passerelle (s'il y a eu une réponse)
  float snr = 0;
};

class Lora {
public:
  // Prépare la radio et les identifiants. appKeyHex : 32 caractères hexadécimaux.
  bool demarrer(const String& devEuiHex, const String& joinEuiHex, const String& appKeyHex);
  bool pret() const { return _pret; }

  // Envoie une trame (port 1 = relevé). Restaure la session ou se connecte si besoin.
  // Renvoie true si la trame est partie.
  bool envoyer(const uint8_t* donnees, size_t taille, uint8_t port);

  // Taille maximale d'une trame au débit actuel (51 octets au plus lent, SF10 à SF12)
  size_t chargeMax();
  // À appeler juste avant la veille profonde (copie la session en mémoire RTC)
  void sauverSession();
  // Tour : état du dernier envoi copié en mémoire RTC avant la veille profonde, repris au réveil
  void sauverEtat();
  // Attentes de l'envoi (délais avant les fenêtres de réception, ~5 s chez TTN) en veille légère.
  // Pas avec le Bluetooth ou le Wi-Fi allumés.
  void permettreSommeil(bool oui);
  void reprendreEtat();
  // Oublie la session ; avec aussiNonces, oublie aussi les nonces (nouvelle clé : la carte repart
  // de zéro, il faut alors aussi réinitialiser les nonces de l'appareil dans TTN)
  void oublier(bool aussiNonces);
  // Après une coupure de la radio (veille légère de la tour) : tout sera réinitialisé au prochain
  // demarrer(), session comprise (restaurée depuis la copie RTC)
  void couper();

  // Radio seule (alimentation, bus, puce), sans LoRaWAN : sert aussi à la liaison locale
  // (LiaisonLocale), qui n'a pas besoin d'AppKey. Renvoie la radio prête, ou nullptr.
  // Le LoRaWAN reconfigure entièrement la radio avant chaque envoi : les deux usages cohabitent.
  static SX1262* radioPrete();

  const EtatLora& etat() const { return _etat; }
  String texteEtat() const;     // « connecté », « non connecté (code) », « clé manquante »…

private:
  bool connecter();
  void demanderHeure();         // DeviceTimeReq : au démarrage sans heure, puis une fois par jour
  void lireHeure();
  bool _pret = false;
  EtatLora _etat;
};

// Trame binaire d'un relevé (port 1). Format décrit dans docs/donnees.md, décodée par
// ttn/decodeur.js. Renvoie la taille écrite dans « sortie » (43 octets au plus).
struct Releve;
size_t trameReleve(const Releve& r, uint8_t* sortie);
