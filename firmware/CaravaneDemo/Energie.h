// ==== Caravane =======================================================================
// Energie.h — firmware CaravaneDemo, version 0.19.0 — dernière modification : 2026-12-27
// Auteur : Alexandre Phulpin (développement assisté par Claude)
// Dépôt : https://github.com/alphulpin/Caravane
// ====
// Energie — estimateur de consommation et batterie simulée.
//
//  - Estimateur : la carte note le courant de fond de chaque état (actif, Bluetooth, veille, radio
//    à l'écoute) et ajoute les impulsions (émissions radio, rafraîchissements e-paper). Les courants
//    sont des estimations (Config.h, I_*) : l'ordre de grandeur et les comparaisons entre réglages
//    comptent plus que la valeur absolue. Les compteurs survivent à la veille profonde (RTC).
//  - Batterie simulée : pour essayer sur USB le fonctionnement sur batterie. La charge d'une
//    batterie fictive (capacité réglable) diminue de ce que l'estimateur compte ; la tension LiPo
//    lue est remplacée par la tension correspondante (3,30 V vide, 4,15 V pleine).
#pragma once
#include <Arduino.h>
#include "Config.h"

// Niveau de la batterie (dans un en-tête : les prototypes générés par l'IDE Arduino doivent le voir)
enum class Niveau : uint8_t { Externe, Normal, Economie, Critique };

namespace Energie {
  void demarrer();                        // au démarrage (après une veille profonde : déjà comptée)
  void courant(float mA);                 // courant de fond à partir de maintenant
  float fondActuel();                     // courant de fond en cours
  void ajouter(float mA, uint32_t ms);    // impulsion, en plus du courant de fond
  void veilleProfonde(uint32_t s, float mA = I_VEILLE);   // veille à venir, comptée d'avance
  float totalMah();                       // depuis la mise sous tension ou la remise à zéro
  uint32_t dureeS();
  float moyenneMa();                      // moyenne glissante (constante de temps 1 h)
  void remettre();

  void simuler(bool actif, uint16_t mah, float pctDepart);
  bool simulee();
  float simPct();                         // charge restante de la batterie simulée (%)
  uint16_t simMv();                       // tension LiPo correspondante

  inline uint8_t pourcent(uint16_t mv) {  // LiPo : 3,30 V = vide, 4,15 V = pleine
    if (mv >= 4150) return 100;
    if (mv <= 3300) return 0;
    return (mv - 3300) * 100 / 850;
  }
  inline bool lipoPlausible(uint16_t mv) { return mv >= 2500 && mv <= 4500; }
}
