// ==== Caravane =======================================================================
// Horloge.h — firmware CaravaneDemo, version 0.17.1 — dernière modification : 2026-12-25
// Auteur : Alexandre Phulpin (développement assisté par Claude)
// Dépôt : https://github.com/alphulpin/Caravane
// ====
// Horloge — heure système de l'ESP32 (conservée pendant la veille profonde,
// perdue à la coupure d'alimentation : elle redevient alors "n/d").
//
// Correction de dérive (tour) : en veille, l'heure est tenue par l'oscillateur interne de la puce,
// qui peut avancer ou retarder de quelques ‰ (tour 0.16 : environ +0,3 %, 4 min par jour). Chaque
// mise à l'heure par une source sûre (réseau LoRaWAN, téléphone) mesure l'écart accumulé depuis la
// précédente ; corriger(), appelée chaque minute, rattrape ensuite cette dérive seconde par seconde.
// La dérive mesurée est gardée en flash (elle sert dès le redémarrage suivant).
#pragma once
#include <Arduino.h>
#include <sys/time.h>
#include <math.h>
#include <Preferences.h>

class Horloge {
public:
  // epoch UTC en secondes ; accepte aussi des millisecondes (Date.now() en JS).
  static bool regler(int64_t epoch) {
    if (epoch > 100000000000LL) epoch /= 1000;   // c'était des millisecondes
    if (epoch < 1700000000LL) return false;      // valeur absente ou fantaisiste
    timeval tv = { (time_t)epoch, 0 };
    settimeofday(&tv, nullptr);
    s_corrigeLe = (time_t)epoch;                 // la correction de dérive repart d'ici
    s_reste = 0;
    return true;
  }

  // Mise à l'heure par une source sûre : mesure aussi la dérive. Écarts et durées s'additionnent
  // d'une mise à l'heure à la suivante jusqu'à couvrir 3 h, pour que l'imprécision de la source
  // (~1 s) compte peu ; la dérive est alors ajustée de ce qui reste après correction.
  static bool recaler(int64_t epoch) {
    if (epoch > 100000000000LL) epoch /= 1000;
    if (epoch < 1700000000LL) return false;
    if (valide() && s_reference && epoch > s_reference) {
      corriger();
      s_cumulEcart += (double)time(nullptr) - s_reste - (double)epoch;   // > 0 : l'horloge avance
      s_cumulDuree += epoch - s_reference;
      if (s_cumulDuree >= 3 * 3600) {
        float ppm = s_ppm + 0.7f * (float)(s_cumulEcart / (double)s_cumulDuree * 1e6);
        ppm = constrain(ppm, -20000.0f, 20000.0f);
        s_cumulEcart = 0;
        s_cumulDuree = 0;
        if (fabsf(ppm - s_ppm) >= 5) {
          s_ppm = ppm;
          Preferences p;
          p.begin("horloge", false);
          p.putFloat("ppm", s_ppm);
          p.end();
        }
      }
    }
    s_reference = epoch;
    return regler(epoch);
  }

  // Rattrape la dérive mesurée ; à appeler régulièrement (la tour : à chaque minute)
  static void corriger() {
    if (!valide() || s_ppm == 0) return;
    time_t t = time(nullptr);
    if (!s_corrigeLe) { s_corrigeLe = t; return; }
    int32_t ecoule = (int32_t)(t - s_corrigeLe);
    if (ecoule < 30) return;
    s_reste += ecoule * (double)s_ppm * 1e-6;
    s_corrigeLe = t;
    if (fabs(s_reste) < 1.0) return;
    int32_t pas = (int32_t)s_reste;              // secondes entières, vers zéro
    timeval tv;
    gettimeofday(&tv, nullptr);                  // garde les microsecondes
    tv.tv_sec -= pas;
    settimeofday(&tv, nullptr);
    s_corrigeLe -= pas;
    s_reste -= pas;
  }

  static void chargerDerive() {
    Preferences p;
    p.begin("horloge", true);
    s_ppm = p.getFloat("ppm", 0);
    p.end();
  }
  static float derivePpm() { return s_ppm; }

  static bool valide()      { return time(nullptr) > 1700000000; }

  // "2026-11-17T06:14:00Z" (UTC), pour Supabase
  static String iso8601(time_t instant) {
    struct tm u;
    gmtime_r(&instant, &u);
    char t[48];
    snprintf(t, sizeof(t), "%04d-%02d-%02dT%02d:%02d:%02dZ",
             u.tm_year + 1900, u.tm_mon + 1, u.tm_mday, u.tm_hour, u.tm_min, u.tm_sec);
    return t;
  }
  static time_t epoch()     { return time(nullptr); }

  // "16/11/2026 08:10:42" en heure locale, ou "n/d" si l'heure n'a jamais été réglée.
  static String texte(int16_t fuseauMin) {
    if (!valide()) return "n/d";
    time_t local = time(nullptr) + (time_t)fuseauMin * 60;
    struct tm t;
    gmtime_r(&local, &t);
    // snprintf plutôt que strftime : strftime occupe 3 Ko d'IRAM, qui manquent sur l'ESP32 (V2)
    char tampon[48];
    snprintf(tampon, sizeof(tampon), "%02d/%02d/%04d %02d:%02d:%02d",
             t.tm_mday, t.tm_mon + 1, t.tm_year + 1900, t.tm_hour, t.tm_min, t.tm_sec);
    return tampon;
  }

private:
  static inline float s_ppm = 0;                 // dérive mesurée (millionièmes ; > 0 : avance)
  static inline double s_reste = 0;              // correction due, pas encore appliquée (s)
  static inline time_t s_corrigeLe = 0;          // dernière correction (ou mise à l'heure)
  static inline int64_t s_reference = 0;         // dernière mise à l'heure par une source sûre
  static inline double s_cumulEcart = 0;         // écarts constatés depuis la dernière mesure (s)
  static inline int64_t s_cumulDuree = 0;        // durée couverte par ces écarts (s)
};
