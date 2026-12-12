// ==== Caravane =======================================================================
// JournalDistant.h — firmware CaravaneDemo, version 0.14.0 — dernière modification : 2026-12-12
// Auteur : Alexandre Phulpin (développement assisté par Claude)
// Dépôt : https://github.com/alphulpin/Caravane
// ====
// JournalDistant — relevés reçus des autres cartes par la liaison locale (tour seulement).
//
// Fichier /distants.bin (LittleFS, même partition que /releves.bin) : un en-tête puis
// DISTANTS_CAPACITE emplacements de 48 octets (structure Releve), en anneau. Pour chaque relevé :
//   numero     = n° du relevé sur la carte d'origine
//   horodatage = heure de réception par la tour (epoch UTC ; 0 si la tour n'avait pas l'heure)
//   drapeaux   = bit 0 secteur (comme la carte l'a indiqué)
//   reserve    = n° court de la carte d'origine (2 derniers octets de son n° de série)
// 1536 emplacements = 72 Ko : 24 h complètes pour 8 cartes à un relevé par quart d'heure, et davantage
// avec moins de cartes. Sert aux historiques de l'écran et survit aux coupures d'alimentation.
#pragma once
#include <Arduino.h>
#include "Releves.h"

constexpr uint16_t DISTANTS_CAPACITE = 1536;

class JournalDistant {
public:
  bool demarrer();                                 // LittleFS doit pouvoir être monté
  bool pret() const { return _pret; }
  bool ajouter(uint16_t carte, const Releve& r);
  // Relevés d'une carte reçus depuis l'epoch « depuis », du plus ancien au plus récent (max au plus)
  size_t historique(uint16_t carte, uint32_t depuis, Releve* sortie, size_t max);
  bool dernier(uint16_t carte, Releve& r);
  void effacer();
  uint16_t nombre() const { return _nombre; }

  static uint16_t carteDe(const Releve& r) { return r.reserve[0] | (r.reserve[1] << 8); }

private:
  bool creer();
  bool ecrireEntete(File& f);
  size_t position(uint16_t index) const;
  bool _pret = false;
  uint16_t _debut = 0, _nombre = 0;
};
