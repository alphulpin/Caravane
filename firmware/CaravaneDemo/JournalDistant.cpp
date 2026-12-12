// ==== Caravane =======================================================================
// JournalDistant.cpp — firmware CaravaneDemo, version 0.14.0 — dernière modification : 2026-12-12
// Auteur : Alexandre Phulpin (développement assisté par Claude)
// Dépôt : https://github.com/alphulpin/Caravane
// ====
#include "JournalDistant.h"
#include "Journal.h"
#include <LittleFS.h>

static const char*    CHEMIN = "/distants.bin";
static const uint32_t MAGIQUE = 0x31545344;   // "DST1"

struct __attribute__((packed)) EnteteDistant {
  uint32_t magique;
  uint16_t tailleReleve;
  uint16_t capacite;
  uint16_t debut;
  uint16_t nombre;
  uint32_t reserve;
};
static_assert(sizeof(EnteteDistant) == 16, "taille de l'en-tête");

size_t JournalDistant::position(uint16_t index) const {
  return sizeof(EnteteDistant) + (size_t)index * sizeof(Releve);
}

bool JournalDistant::ecrireEntete(File& f) {
  EnteteDistant e = { MAGIQUE, sizeof(Releve), DISTANTS_CAPACITE, _debut, _nombre, 0 };
  return f.seek(0) && f.write((const uint8_t*)&e, sizeof(e)) == sizeof(e);
}

bool JournalDistant::creer() {
  File f = LittleFS.open(CHEMIN, "w");
  if (!f) return false;
  _debut = _nombre = 0;
  ecrireEntete(f);
  uint8_t zeros[sizeof(Releve) * 16] = {};
  for (uint16_t i = 0; i < DISTANTS_CAPACITE; i += 16) f.write(zeros, sizeof(zeros));
  f.close();
  journalf("Cartes distantes : journal créé (%u emplacements)\n", DISTANTS_CAPACITE);
  return true;
}

bool JournalDistant::demarrer() {
  if (_pret) return true;
  if (!LittleFS.begin(true)) { journalln("Cartes distantes : LittleFS indisponible"); return false; }
  File f = LittleFS.open(CHEMIN, "r");
  EnteteDistant e = {};
  bool valide = f && f.read((uint8_t*)&e, sizeof(e)) == sizeof(e) && e.magique == MAGIQUE &&
                e.tailleReleve == sizeof(Releve) && e.capacite == DISTANTS_CAPACITE &&
                e.debut < DISTANTS_CAPACITE && e.nombre <= DISTANTS_CAPACITE &&
                f.size() >= position(DISTANTS_CAPACITE);
  if (f) f.close();
  if (!valide) return _pret = creer();
  _debut = e.debut;
  _nombre = e.nombre;
  journalf("Cartes distantes : %u relevés en mémoire\n", _nombre);
  return _pret = true;
}

bool JournalDistant::ajouter(uint16_t carte, const Releve& r) {
  if (!_pret) return false;
  File f = LittleFS.open(CHEMIN, "r+");
  if (!f) return false;
  uint16_t index;
  if (_nombre < DISTANTS_CAPACITE) {
    index = (_debut + _nombre) % DISTANTS_CAPACITE;
    _nombre++;
  } else {                                         // plein : le plus ancien est remplacé
    index = _debut;
    _debut = (_debut + 1) % DISTANTS_CAPACITE;
  }
  Releve e = r;
  e.reserve[0] = carte & 0xFF;
  e.reserve[1] = carte >> 8;
  f.seek(position(index));
  bool ok = f.write((const uint8_t*)&e, sizeof(e)) == sizeof(e);
  ok = ecrireEntete(f) && ok;
  f.close();
  return ok;
}

// Parcours du plus récent au plus ancien, par paquets de 16 relevés (lecture plus rapide)
size_t JournalDistant::historique(uint16_t carte, uint32_t depuis, Releve* sortie, size_t max) {
  if (!_pret || !_nombre || !max) return 0;
  File f = LittleFS.open(CHEMIN, "r");
  if (!f) return 0;
  static Releve paquet[16];
  size_t n = 0;
  int32_t reste = _nombre;
  bool fini = false;
  while (reste > 0 && n < max && !fini) {
    uint16_t taille = min<int32_t>(reste, 16);
    // emplacements logiques [reste - taille, reste) ; peuvent chevaucher la fin de l'anneau
    for (uint16_t k = 0; k < taille; k++) {
      uint16_t idx = (_debut + reste - taille + k) % DISTANTS_CAPACITE;
      f.seek(position(idx));
      if (f.read((uint8_t*)&paquet[k], sizeof(Releve)) != sizeof(Releve)) paquet[k].nb = 0xFF;
    }
    for (int k = taille - 1; k >= 0 && n < max; k--) {
      const Releve& r = paquet[k];
      if (r.nb == 0xFF || carteDe(r) != carte) continue;
      if (depuis && r.horodatage && r.horodatage < depuis) { fini = true; break; }
      sortie[n++] = r;
    }
    reste -= taille;
  }
  f.close();
  for (size_t i = 0; i < n / 2; i++) { Releve t = sortie[i]; sortie[i] = sortie[n - 1 - i]; sortie[n - 1 - i] = t; }
  return n;
}

bool JournalDistant::dernier(uint16_t carte, Releve& r) {
  return historique(carte, 0, &r, 1) == 1;
}

void JournalDistant::effacer() {
  LittleFS.remove(CHEMIN);
  _pret = false;
  creer();
  _pret = true;
}
