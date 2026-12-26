// ==== Caravane =======================================================================
// MiseAJour.h — firmware CaravaneDemo, version 0.18.0 — dernière modification : 2026-12-20
// Auteur : Alexandre Phulpin (développement assisté par Claude)
// Dépôt : https://github.com/alphulpin/Caravane
// ====
// MiseAJour — mise à jour du firmware sans câble (OTA), lancée depuis le téléphone.
//
// La page de réglage lit les versions publiées sur GitHub (compilées par GitHub Actions, voir
// .github/workflows/firmware.yml) et envoie à la carte, en Bluetooth :
//   {"cmd":"maj","url":"https://github.com/…/CaravaneDemo-V3.bin","taille":1234567,"sha256":"…64 hexa…"}
// La carte se connecte au Wi-Fi réglé (le partage de connexion du téléphone suffit), télécharge
// le fichier dans la partition libre, en calcule l'empreinte SHA-256 au fil de l'eau et ne bascule
// dessus que si l'empreinte et la taille correspondent. Sinon l'ancien firmware reste en place.
// L'empreinte vient de l'API GitHub (lue par le téléphone en HTTPS vérifié) : elle garantit
// que le fichier reçu est bien celui publié, même si la carte ne vérifie pas le certificat.
//
// Il faut une table de partitions avec deux emplacements d'application (V3 et tour : oui ;
// V2 en « Huge APP » : non, la mise à jour reste au câble ; le code n'y est pas compilé).
#pragma once
#include <Arduino.h>

namespace MiseAJour {
  // Taille maximale d'un firmware installable (0 = pas de partition de mise à jour)
  uint32_t capacite();

  // Télécharge et installe. progres(pct) est appelé à chaque pour-cent gagné. Renvoie true si le
  // nouveau firmware est prêt (il reste à redémarrer) ; sinon erreur dit pourquoi.
  bool installer(const String& url, uint32_t taille, const String& sha256, String& erreur,
                 void (*progres)(uint8_t pct));
}
