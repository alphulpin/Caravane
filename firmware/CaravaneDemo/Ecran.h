// ==== Caravane =======================================================================
// Ecran.h — firmware CaravaneDemo, version 0.19.0 — dernière modification : 2026-12-27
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

// Pages (bouton USER : page suivante) — maquette « Tour de contrôle caravane », planches de 12/12
enum PageTour : uint8_t { PAGE_ACCUEIL = 0, PAGE_DISTANTS, PAGE_ETAT, PAGE_CARTE };

// Historiques 24 h, en dixièmes (°C, %, hPa), du plus ancien au plus récent
struct Historique {
  int16_t v[VUE_POINTS];
  Historique() { for (uint8_t i = 0; i < VUE_POINTS; i++) v[i] = VUE_VIDE; }
};

// Une carte distante, telle que l'écran la montre
struct VueCarte {
  String nom;                                    // « Chambre » ou n° de série
  String info;                                   // « il y a 3 min », « jamais vue »…
  String liaison;                                // « reçue · -68 dBm »
  float temp = NAN, hum = NAN, press = NAN;      // dernières valeurs reçues
  Historique t, h, p;
};

// Une ligne de la page « état des cartes »
struct LigneEtat {
  String nom, materiel, alim, alimNote, signalTxt, suivi, dernier;
  uint8_t barres = 0;                            // 0 à 4
  bool alerte = false;                           // suivi en inversé
};

struct VueTour {
  PageTour page = PAGE_ACCUEIL;
  String titre;                                  // bandeau, à gauche
  String etat;                                   // bandeau, à droite : liaisons, LiPo, n° de page
  bool heureValide = false;
  time_t heureLocale = 0;                        // epoch décalé du fuseau de la carte
  String origineHeure;
  // Accueil : la tour
  float temp = NAN, hum = NAN;                   // mesure actuelle, étalonnée
  Historique histT, histH;                       // histH : humidité de la tour (tuile)
  Historique courbe;                             // courbe de l'histogramme : pression d'une carte, sinon humidité
  bool courbePression = false;
  String courbeNom;                              // « Pression · Chambre » ou « Humidité »
  // Pages des cartes : 2 cartes (chambre & caravane) ou 1 (page par carte)
  VueCarte cartes[2];
  uint8_t nbCartes = 0;
  // État des cartes
  LigneEtat lignes[6];
  uint8_t nbLignes = 0;
  String pied;                                   // bas de page de l'état
};

class Ecran {
public:
  // Prépare l'e-paper ; capteurs : alimente aussi l'AHT20 (et libère la mesure de la batterie).
  // Réveil de la minute : capteurs = false, seul l'écran est rafraîchi.
  void demarrer(bool busPartage, bool capteurs = true);
  void alimenterCapteurs();        // AHT20 alimenté, broches libérées : relevé sans l'écran
  void couperCapteurs();           // AHT20 coupé dès la mesure faite
  // Coupe l'AHT20 et les périphériques avant la veille ; garderRadio : la radio reste alimentée
  // (écoute de la liaison locale pendant la veille légère)
  void eteindre(bool garderRadio = false);
  // Pendant que l'e-paper se rafraîchit (broche BUSY), l'ESP32 attend en veille légère au lieu de
  // tourner à vide. Pas avec le Bluetooth ou le Wi-Fi allumés.
  void permettreSommeil(bool oui);
  void sommeil(bool actif) { _endormi = actif; }   // l'e-paper garde son image : rien à éteindre
  bool endormi() const { return _endormi; }
  // Interface des écrans OLED : sans effet sur l'e-paper (trop lent pour être redessiné chaque seconde)
  void afficher(const String&, const String&, const String&, const String&, const String&) {}
  // Dessine la vue ; complet = rafraîchissement complet (efface les traces), sinon partiel
  void afficherTour(const VueTour& v, bool complet);

private:
  bool _endormi = false;
  bool _demarre = false;
  bool _capteurs = false;          // AHT20 alimenté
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
