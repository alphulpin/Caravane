// ==== Caravane =======================================================================
// Ecran.h — firmware CaravaneDemo, version 0.13.0 — dernière modification : 2026-12-12
// Auteur : Alexandre Phulpin (développement assisté par Claude)
// Dépôt : https://github.com/alphulpin/Caravane
// ====
// Ecran — affichage de la carte.
//   - Heltec V2 et V3 : OLED 128x64 intégré (SSD1306, I2C), via la bibliothèque U8g2.
//   - Tour (NM-EPD-420) : e-paper 4,2" 400x300 noir et blanc (GYE042A87), via GxEPD2 et
//     U8g2_for_Adafruit_GFX. L'image reste affichée sans alimentation ; elle est redessinée
//     chaque minute (rafraîchissement partiel), et entièrement à chaque heure pile.
// Dans les deux cas, l'écran commande aussi l'alimentation des capteurs (Ve / Vext, ou l'AHT20).
#pragma once
#include <Arduino.h>
#include "Config.h"

#if CARTE_TOUR

// Ce que la tour affiche (préparé par le programme principal, voir CaravaneDemo.ino)
constexpr uint8_t VUE_POINTS = 96;               // 24 h à raison d'un point par 15 min
constexpr int16_t VUE_VIDE = INT16_MIN;          // pas de mesure pour ce créneau

struct VueTour {
  String titre;                                  // nom de la carte, ou « TOUR DE CONTRÔLE »
  String etat;                                   // bandeau, à droite : liaisons et LiPo
  bool heureValide = false;
  time_t heureLocale = 0;                        // epoch décalé du fuseau de la carte
  String origineHeure;                           // « heure : téléphone », « heure : Internet »…
  float temp = NAN, hum = NAN;                   // mesure actuelle, étalonnée
  int16_t histT[VUE_POINTS];                     // dixièmes de °C, du plus ancien au plus récent
  int16_t histH[VUE_POINTS];                     // dixièmes de %
  VueTour() { for (uint8_t i = 0; i < VUE_POINTS; i++) histT[i] = histH[i] = VUE_VIDE; }
};

class Ecran {
public:
  void demarrer(bool busPartage);  // alimente l'AHT20 et prépare l'e-paper
  // Coupe l'AHT20 et les périphériques avant la veille ; garderRadio : la radio reste alimentée
  // (écoute de la liaison locale pendant la veille légère)
  void eteindre(bool garderRadio = false);
  void sommeil(bool actif) { _endormi = actif; }   // l'e-paper garde son image : rien à éteindre
  bool endormi() const { return _endormi; }
  // Interface des écrans OLED : sans effet sur l'e-paper (trop lent pour être redessiné chaque seconde)
  void afficher(const String&, const String&, const String&, const String&, const String&) {}
  // Dessine la vue ; complet = rafraîchissement complet (efface les traces), sinon partiel
  void afficherTour(const VueTour& v, bool complet);

private:
  bool _endormi = false;
  bool _demarre = false;
};

#else

#include <U8g2lib.h>

class Ecran {
public:
  Ecran();
  // Alimente Vext et initialise l'écran. busPartage = des capteurs utilisent le même bus I2C
  // (cas de la carte de prototypage V2) : on reste alors à 100 kHz.
  void demarrer(bool busPartage);
  void eteindre();               // coupe l'écran ET Vext (donc les capteurs) avant la veille profonde
  void sommeil(bool actif);      // éteint seulement l'affichage, Vext reste alimenté
  bool endormi() const { return _endormi; }
  void afficher(const String& l1, const String& l2, const String& l3, const String& l4, const String& etat);

private:
  U8G2_SSD1306_128X64_NONAME_F_HW_I2C _oled;
  bool _endormi = false;
  bool _demarre = false;
};

#endif
