// ==== Caravane =======================================================================
// Releves.cpp — firmware CaravaneDemo, version 0.12.0 — dernière modification : 2026-12-09
// Auteur : Alexandre Phulpin (développement assisté par Claude)
// Dépôt : https://github.com/alphulpin/Caravane
// ====
#include "Releves.h"
#include "Journal.h"
#include <LittleFS.h>

static const char*    CHEMIN = "/releves.bin";
static const uint32_t MAGIQUE = 0x32565243;   // "CRV2"
static const uint32_t MAGIQUE_V1 = 0x31565243; // "CRV1" (valeurs fixes, 24 octets)

struct __attribute__((packed)) ReleveV1 {
  uint32_t numero, horodatage;
  int16_t temp_c10; uint16_t hum_c10, press_hpa10, eco2_ppm, tvoc_ppb, vbat_mv;
  uint8_t drapeaux, reserve[3];
};
static_assert(sizeof(ReleveV1) == 24, "taille de ReleveV1");

struct __attribute__((packed)) Entete {
  uint32_t magique;
  uint16_t tailleReleve;
  uint16_t capacite;
  uint16_t debut;        // emplacement du plus ancien relevé
  uint16_t nombre;       // relevés présents
  uint32_t reserve;
};
static_assert(sizeof(Entete) == 16, "taille de l'en-tête");

size_t Releves::position(uint16_t index) const {
  return sizeof(Entete) + (size_t)index * sizeof(Releve);
}

bool Releves::ecrireEntete(File& f) {
  Entete e = { MAGIQUE, sizeof(Releve), RELEVES_CAPACITE, _debut, _nombre, 0 };
  return f.seek(0) && f.write((const uint8_t*)&e, sizeof(e)) == sizeof(e);
}

bool Releves::creer() {
  File f = LittleFS.open(CHEMIN, "w");
  if (!f) return false;
  _debut = _nombre = _aPublier = 0;
  ecrireEntete(f);
  // Réserve toute la place d'un coup : le fichier ne grossira plus ensuite.
  uint8_t zeros[sizeof(Releve) * 10] = {};
  for (uint16_t i = 0; i < RELEVES_CAPACITE; i += 10) f.write(zeros, sizeof(zeros));
  f.close();
  journalf("Relevés : journal créé (%u emplacements)\n", RELEVES_CAPACITE);
  return true;
}

// Conversion d'un journal au format 1 : chaque valeur fixe devient une voie du capteur principal
// (mêmes noms publiés qu'avant : temp_c, hum_pct…). L'ordre et la marque « publié » sont gardés.
bool Releves::convertirV1(uint16_t debut, uint16_t nombre, uint16_t capacite) {
  const char* ANCIEN = "/releves_v1.bin";
  LittleFS.remove(ANCIEN);
  if (!LittleFS.rename(CHEMIN, ANCIEN) || !creer()) return false;
  File a = LittleFS.open(ANCIEN, "r");
  File f = LittleFS.open(CHEMIN, "r+");
  if (!a || !f) return false;
  uint16_t n = min(nombre, RELEVES_CAPACITE);
  uint16_t saut = nombre - n;                    // (capacité réduite : on garde les plus récents)
  _debut = 0; _nombre = 0; _aPublier = 0;
  for (uint16_t i = 0; i < n; i++) {
    ReleveV1 v;
    a.seek(16 + (size_t)((debut + saut + i) % capacite) * sizeof(ReleveV1));
    if (a.read((uint8_t*)&v, sizeof(v)) != sizeof(v)) break;
    Releve r = {};
    r.numero = v.numero;
    r.horodatage = v.horodatage;
    r.drapeaux = v.drapeaux;
    // voies : grandeur dans les 4 bits bas, capteur n°0, principal (cf. Capteurs.h)
    if (v.temp_c10 != INT16_MIN) { r.voies[r.nb] = 0; r.valeurs[r.nb++] = v.temp_c10; }
    if (v.hum_c10 != 0xFFFF)     { r.voies[r.nb] = 1; r.valeurs[r.nb++] = (int16_t)v.hum_c10; }
    if (v.press_hpa10 != 0xFFFF) { r.voies[r.nb] = 2; r.valeurs[r.nb++] = (int16_t)v.press_hpa10; }
    if (v.eco2_ppm)              { r.voies[r.nb] = 3; r.valeurs[r.nb++] = (int16_t)v.eco2_ppm;
                                   r.voies[r.nb] = 4; r.valeurs[r.nb++] = (int16_t)v.tvoc_ppb; }
    if (v.vbat_mv)               { r.voies[r.nb] = 5; r.valeurs[r.nb++] = (int16_t)v.vbat_mv; }
    f.seek(position(i));
    if (f.write((const uint8_t*)&r, sizeof(r)) != sizeof(r)) break;
    _nombre++;
    if (!r.publie()) _aPublier++;
  }
  ecrireEntete(f);
  f.close();
  a.close();
  LittleFS.remove(ANCIEN);
  journalf("Relevés : journal converti au format 2 (%u relevés, %u à publier)\n", _nombre, _aPublier);
  return true;
}

bool Releves::demarrer() {
  // Partition « spiffs » des deux cartes ; formatée au premier démarrage si besoin.
  if (!LittleFS.begin(true)) { journalln("Relevés : LittleFS indisponible"); return _pret = false; }
  File f = LittleFS.open(CHEMIN, "r");
  Entete e = {};
  bool valide = f && f.read((uint8_t*)&e, sizeof(e)) == sizeof(e) && e.magique == MAGIQUE &&
                e.tailleReleve == sizeof(Releve) && e.capacite == RELEVES_CAPACITE &&
                e.debut < RELEVES_CAPACITE && e.nombre <= RELEVES_CAPACITE &&
                f.size() >= position(RELEVES_CAPACITE);
  bool ancien = f && e.magique == MAGIQUE_V1 && e.tailleReleve == sizeof(ReleveV1) &&
                e.debut < e.capacite && e.nombre <= e.capacite;
  if (ancien) {
    f.close();
    return _pret = convertirV1(e.debut, e.nombre, e.capacite);
  }
  if (!valide) {
    if (f) f.close();
    return _pret = creer();
  }
  _debut = e.debut;
  _nombre = e.nombre;
  _aPublier = 0;
  Releve r;
  for (uint16_t i = 0; i < _nombre; i++) {
    f.seek(position((_debut + i) % RELEVES_CAPACITE));
    if (f.read((uint8_t*)&r, sizeof(r)) == sizeof(r) && !r.publie()) _aPublier++;
  }
  f.close();
  journalf("Relevés : %u en mémoire, %u à publier\n", _nombre, _aPublier);
  return _pret = true;
}

bool Releves::ajouter(const Releve& r, uint16_t* indexAjoute) {
  if (!_pret) return false;
  File f = LittleFS.open(CHEMIN, "r+");
  if (!f) return false;
  uint16_t index;
  if (_nombre < RELEVES_CAPACITE) {
    index = (_debut + _nombre) % RELEVES_CAPACITE;
    _nombre++;
  } else {                                     // plein : on remplace le plus ancien
    index = _debut;
    Releve ancien;
    f.seek(position(index));
    if (f.read((uint8_t*)&ancien, sizeof(ancien)) == sizeof(ancien) && !ancien.publie() && _aPublier) _aPublier--;
    _debut = (_debut + 1) % RELEVES_CAPACITE;
  }
  f.seek(position(index));
  bool ok = f.write((const uint8_t*)&r, sizeof(r)) == sizeof(r);
  ok = ecrireEntete(f) && ok;
  f.close();
  if (ok && !r.publie()) _aPublier++;
  if (ok && indexAjoute) *indexAjoute = index;
  return ok;
}

bool Releves::dater(uint16_t index, uint32_t horodatage) {
  if (!_pret || index >= RELEVES_CAPACITE) return false;
  File f = LittleFS.open(CHEMIN, "r+");
  if (!f) return false;
  const size_t decalage = offsetof(Releve, horodatage);
  uint32_t actuel = 1;
  bool ok = f.seek(position(index) + decalage) && f.read((uint8_t*)&actuel, 4) == 4 && actuel == 0 &&
            f.seek(position(index) + decalage) && f.write((const uint8_t*)&horodatage, 4) == 4;
  f.close();
  return ok;
}

size_t Releves::nonPublies(Releve* sortie, uint16_t* index, size_t max) {
  if (!_pret || _aPublier == 0 || max == 0) return 0;
  File f = LittleFS.open(CHEMIN, "r");
  if (!f) return 0;
  size_t n = 0;
  Releve r;
  for (uint16_t i = 0; i < _nombre && n < max; i++) {
    uint16_t idx = (_debut + i) % RELEVES_CAPACITE;
    f.seek(position(idx));
    if (f.read((uint8_t*)&r, sizeof(r)) != sizeof(r)) break;
    if (r.publie()) continue;
    sortie[n] = r;
    index[n] = idx;
    n++;
  }
  f.close();
  return n;
}

bool Releves::dernier(Releve& r, uint16_t& index) {
  if (!_pret || _nombre == 0) return false;
  File f = LittleFS.open(CHEMIN, "r");
  if (!f) return false;
  index = (_debut + _nombre - 1) % RELEVES_CAPACITE;
  f.seek(position(index));
  bool ok = f.read((uint8_t*)&r, sizeof(r)) == sizeof(r);
  f.close();
  return ok;
}

size_t Releves::recents(Releve* sortie, size_t max) {
  if (!_pret || _nombre == 0 || max == 0) return 0;
  File f = LittleFS.open(CHEMIN, "r");
  if (!f) return 0;
  size_t n = min((size_t)_nombre, max);
  size_t lus = 0;
  for (size_t i = 0; i < n; i++) {
    uint16_t idx = (_debut + _nombre - n + i) % RELEVES_CAPACITE;
    f.seek(position(idx));
    if (f.read((uint8_t*)&sortie[lus], sizeof(Releve)) == sizeof(Releve)) lus++;
  }
  f.close();
  return lus;
}

void Releves::marquerPublies(const uint16_t* index, size_t n) {
  if (!_pret || n == 0) return;
  File f = LittleFS.open(CHEMIN, "r+");
  if (!f) return;
  const size_t decalage = offsetof(Releve, drapeaux);
  for (size_t i = 0; i < n; i++) {
    uint8_t d;
    f.seek(position(index[i]) + decalage);
    if (f.read(&d, 1) != 1 || (d & Releve::PUBLIE)) continue;
    d |= Releve::PUBLIE;
    f.seek(position(index[i]) + decalage);
    if (f.write(&d, 1) == 1 && _aPublier) _aPublier--;
  }
  f.close();                                   // une seule validation pour tout le lot
}

void Releves::effacer() {
  if (!_pret) return;
  File f = LittleFS.open(CHEMIN, "r+");
  if (!f) return;
  _debut = _nombre = _aPublier = 0;
  ecrireEntete(f);
  f.close();
  journalln("Relevés : journal vidé");
}
