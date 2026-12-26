// ==== Caravane =======================================================================
// Horloge.cpp — firmware CaravaneDemo, version 0.18.1 — dernière modification : 2026-12-26
// Auteur : Alexandre Phulpin (développement assisté par Claude)
// Dépôt : https://github.com/alphulpin/Caravane
// ====
#include "Horloge.h"
#include <esp_attr.h>

// Initialisé à la mise sous tension et au redémarrage, gardé pendant la veille profonde
RTC_DATA_ATTR Horloge::Etat Horloge::e = {};
