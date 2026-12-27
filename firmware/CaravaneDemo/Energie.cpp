// ==== Caravane =======================================================================
// Energie.cpp — firmware CaravaneDemo, version 0.19.0 — dernière modification : 2026-12-27
// Auteur : Alexandre Phulpin (développement assisté par Claude)
// Dépôt : https://github.com/alphulpin/Caravane
// ====
#include "Energie.h"
#include <math.h>

namespace {
  constexpr float TAU_S = 3600.0f;          // constante de temps de la moyenne glissante
  RTC_DATA_ATTR double totalMAs = 0;        // charge consommée (mA·s)
  RTC_DATA_ATTR double dureeMs = 0;
  RTC_DATA_ATTR float moyenne = NAN;        // mA
  RTC_DATA_ATTR float fond = 0;             // courant de fond en cours (mA)
  RTC_DATA_ATTR bool simActif = false;
  RTC_DATA_ATTR uint16_t simMah = CAPACITE_DEFAUT_MAH;
  RTC_DATA_ATTR float simDepart = 100;
  RTC_DATA_ATTR double simDebutMAs = 0;
  uint32_t marqueMs = 0;

  void segment(float mA, double ms) {        // ajoute un intervalle à courant constant
    if (ms <= 0) return;
    totalMAs += mA * ms / 1000.0;
    dureeMs += ms;
    if (isnan(moyenne)) moyenne = mA;
    else moyenne += (mA - moyenne) * (1.0f - expf(-(float)(ms / 1000.0) / TAU_S));
  }
  void clore() {
    uint32_t m = millis();
    segment(fond, (double)(m - marqueMs));
    marqueMs = m;
  }
}

namespace Energie {
  // Réveil d'une veille profonde : le démarrage (depuis millis() = 0) est compté au courant actif
  void demarrer() { marqueMs = esp_reset_reason() == ESP_RST_DEEPSLEEP ? 0 : millis(); }
  void courant(float mA) { clore(); fond = mA; }
  float fondActuel() { return fond; }
  void ajouter(float mA, uint32_t ms) {
    if (!ms || mA <= 0) return;
    totalMAs += mA * ms / 1000.0;
    if (!isnan(moyenne)) moyenne += mA * (ms / 1000.0f) / TAU_S;   // charge étalée sur la constante de temps
  }
  void veilleProfonde(uint32_t s, float mA) { clore(); segment(mA, s * 1000.0); fond = I_ACTIF; }
  float totalMah() { clore(); return (float)(totalMAs / 3600.0); }
  uint32_t dureeS() { clore(); return (uint32_t)(dureeMs / 1000.0); }
  float moyenneMa() { clore(); return isnan(moyenne) ? fond : moyenne; }
  void remettre() {
    clore();
    double avant = totalMAs;
    totalMAs = 0; dureeMs = 0; moyenne = NAN;
    simDebutMAs -= avant;                    // la batterie simulée garde sa charge
  }

  void simuler(bool actif, uint16_t mah, float pctDepart) {
    clore();
    simActif = actif;
    simMah = mah ? mah : CAPACITE_DEFAUT_MAH;
    simDepart = constrain(pctDepart, 0.0f, 100.0f);
    simDebutMAs = totalMAs;
  }
  bool simulee() { return simActif; }
  float simPct() {
    if (!simActif) return NAN;
    clore();
    float use = (float)((totalMAs - simDebutMAs) / 3600.0) / simMah * 100.0f;
    return constrain(simDepart - use, 0.0f, 100.0f);
  }
  uint16_t simMv() { return (uint16_t)(3300 + simPct() * 8.5f); }
}
