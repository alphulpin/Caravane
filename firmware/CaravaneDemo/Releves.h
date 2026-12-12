// ==== Caravane =======================================================================
// Releves.h — firmware CaravaneDemo, version 0.12.0 — dernière modification : 2026-12-09
// Auteur : Alexandre Phulpin (développement assisté par Claude)
// Dépôt : https://github.com/alphulpin/Caravane
// ====
// Releves — journal des relevés en mémoire flash (LittleFS), avec une marque « publié ».
//
// Fichier /releves.bin : un en-tête puis RELEVES_CAPACITE emplacements de 48 octets,
// utilisés en anneau (quand c'est plein, le plus ancien est remplacé, publié ou non).
// 1000 relevés = 48 Ko : rien à craindre pour la mémoire (partition de 1 Mo au moins).
// Usure de la flash : une écriture par relevé et par publication, négligeable à 4 relevés par heure.
// Format 2 : chaque relevé porte jusqu'à 12 « voies » (grandeur + n° de capteur, voir Capteurs.h).
// Un journal au format 1 (valeurs fixes) est converti automatiquement au démarrage.
#pragma once
#include <Arduino.h>
#include <FS.h>
#include "Config.h"

constexpr uint8_t RELEVE_VOIES_MAX = 12;

struct __attribute__((packed)) Releve {
  uint32_t numero;        // numéro croissant propre à la carte (clé d'unicité dans Supabase)
  uint32_t horodatage;    // epoch UTC ; 0 = heure inconnue
  uint8_t  drapeaux;      // bit 0 : secteur ; bit 1 : publié
  uint8_t  nb;            // nombre de voies remplies
  uint8_t  voies[RELEVE_VOIES_MAX];
  int16_t  valeurs[RELEVE_VOIES_MAX];   // valeur × échelle de la grandeur (dixièmes pour temp/hum/pression)
  uint8_t  reserve[2];

  static constexpr uint8_t SECTEUR = 0x01;
  static constexpr uint8_t PUBLIE  = 0x02;
  bool publie() const  { return drapeaux & PUBLIE; }
  bool secteur() const { return drapeaux & SECTEUR; }
  // Ajoute une valeur (ignorée si NAN ou s'il n'y a plus de place)
  bool mettre(uint8_t voie, float valeur, float echelle) {
    if (isnan(valeur) || nb >= RELEVE_VOIES_MAX) return false;
    voies[nb] = voie;
    valeurs[nb] = (int16_t)constrain(lroundf(valeur * echelle), -32768L, 32767L);
    nb++;
    return true;
  }
};
static_assert(sizeof(Releve) == 48, "taille de Releve");
class Releves {
public:
  bool demarrer();                        // monte LittleFS, ouvre ou crée le journal
  bool pret() const { return _pret; }

  bool ajouter(const Releve& r, uint16_t* indexAjoute = nullptr);
  // Donne une date à un relevé pris avant que l'horloge soit réglée (sans effet s'il en a déjà une).
  bool dater(uint16_t index, uint32_t horodatage);
  // Les plus anciens relevés non publiés (max au plus) ; index[] sert à les marquer ensuite.
  size_t nonPublies(Releve* sortie, uint16_t* index, size_t max);
  bool dernier(Releve& r, uint16_t& index);
  // Les max relevés les plus récents, du plus ancien au plus récent (historique de l'écran de la tour)
  size_t recents(Releve* sortie, size_t max);
  void marquerPublies(const uint16_t* index, size_t n);
  void effacer();

  uint16_t nombre() const   { return _nombre; }
  uint16_t aPublier() const { return _aPublier; }
  uint16_t capacite() const { return RELEVES_CAPACITE; }

private:
  bool creer();
  bool convertirV1(uint16_t debut, uint16_t nombre, uint16_t capacite);
  bool ecrireEntete(File& f);
  size_t position(uint16_t index) const;

  bool _pret = false;
  uint16_t _debut = 0, _nombre = 0, _aPublier = 0;
};
