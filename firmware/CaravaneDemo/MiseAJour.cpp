// ==== Caravane =======================================================================
// MiseAJour.cpp — firmware CaravaneDemo, version 0.18.1 — dernière modification : 2026-12-20
// Auteur : Alexandre Phulpin (développement assisté par Claude)
// Dépôt : https://github.com/alphulpin/Caravane
// ====
#include "MiseAJour.h"

#if !CONFIG_IDF_TARGET_ESP32S3
// V2 (ESP32, partition « Huge APP ») : pas de mise à jour sans câble. Rien n'est lié, ce qui
// épargne la mémoire IRAM, déjà presque pleine sur cette carte.
uint32_t MiseAJour::capacite() { return 0; }
bool MiseAJour::installer(const String&, uint32_t, const String&, String& erreur, void (*)(uint8_t)) {
  erreur = "pas de mise à jour sans câble sur cette carte";
  return false;
}
#else
#include "Config.h"
#include "Journal.h"
#include <WiFi.h>
#include <WiFiClientSecure.h>
#include <HTTPClient.h>
#include <Update.h>
#include <esp_ota_ops.h>
#include <mbedtls/sha256.h>

uint32_t MiseAJour::capacite() {
  const esp_partition_t* p = esp_ota_get_next_update_partition(nullptr);
  return p ? p->size : 0;
}

static bool hexaValide(const String& s) {
  if (s.length() != 64) return false;
  for (char c : s) if (!isxdigit((unsigned char)c)) return false;
  return true;
}

bool MiseAJour::installer(const String& url, uint32_t taille, const String& sha256Attendu, String& erreur,
                          void (*progres)(uint8_t)) {
  String attendu = sha256Attendu;
  attendu.toLowerCase();
  String debut = url.substring(0, strlen(MAJ_URL_PREFIXE)), prefixe = MAJ_URL_PREFIXE;
  debut.toLowerCase();
  prefixe.toLowerCase();
  if (debut != prefixe) { erreur = "adresse refusée (hors du dépôt du projet)"; return false; }
  if (!hexaValide(attendu)) { erreur = "empreinte SHA-256 absente ou invalide"; return false; }
  if (taille == 0) { erreur = "taille inconnue"; return false; }
  if (capacite() == 0) { erreur = "pas de partition de mise à jour (mise à jour par câble)"; return false; }
  if (taille > capacite()) { erreur = "firmware trop gros pour la partition"; return false; }
  if (WiFi.status() != WL_CONNECTED) { erreur = "Wi-Fi non connecté"; return false; }

  WiFiClientSecure client;
  client.setInsecure();                 // intégrité garantie par l'empreinte SHA-256 (voir MiseAJour.h)
  client.setHandshakeTimeout(30);
  HTTPClient http;
  http.setFollowRedirects(HTTPC_FORCE_FOLLOW_REDIRECTS);   // GitHub renvoie vers son stockage de fichiers
  http.setConnectTimeout(15000);
  http.setTimeout(20000);
  if (!http.begin(client, url)) { erreur = "adresse invalide"; return false; }
  int code = http.GET();
  if (code != HTTP_CODE_OK) {
    erreur = "téléchargement : HTTP " + String(code);
    http.end();
    return false;
  }
  int annonce = http.getSize();
  if (annonce > 0 && (uint32_t)annonce != taille) {
    erreur = "taille annoncée " + String(annonce) + " au lieu de " + String(taille);
    http.end();
    return false;
  }
  if (!Update.begin(taille, U_FLASH)) {
    erreur = String("préparation : ") + Update.errorString();
    http.end();
    return false;
  }
  journalf("Mise à jour : %u octets depuis %s\n", (unsigned)taille, url.c_str());

  mbedtls_sha256_context sha;
  mbedtls_sha256_init(&sha);
  mbedtls_sha256_starts(&sha, 0);
  NetworkClient* flux = http.getStreamPtr();
  static uint8_t tampon[4096];
  uint32_t recu = 0, dernierOctetMs = millis();
  uint8_t pct = 0;
  bool ok = true;
  while (recu < taille) {
    size_t dispo = flux->available();
    if (!dispo) {
      if (!flux->connected() || millis() - dernierOctetMs > 20000) { erreur = "connexion interrompue"; ok = false; break; }
      delay(5);
      continue;
    }
    size_t n = flux->readBytes(tampon, min(dispo, min(sizeof(tampon), (size_t)(taille - recu))));
    if (!n) continue;
    dernierOctetMs = millis();
    mbedtls_sha256_update(&sha, tampon, n);
    if (Update.write(tampon, n) != n) { erreur = String("écriture : ") + Update.errorString(); ok = false; break; }
    recu += n;
    uint8_t p = (uint64_t)recu * 100 / taille;
    if (p != pct) { pct = p; if (progres) progres(pct); }
  }
  http.end();
  uint8_t empreinte[32];
  mbedtls_sha256_finish(&sha, empreinte);
  mbedtls_sha256_free(&sha);
  if (!ok) { Update.abort(); return false; }

  char hexa[65];
  for (int i = 0; i < 32; i++) snprintf(hexa + 2 * i, 3, "%02x", empreinte[i]);
  if (attendu != hexa) {
    Update.abort();
    erreur = "empreinte différente : fichier refusé";
    journalf("Mise à jour : SHA-256 reçu %s, attendu %s\n", hexa, attendu.c_str());
    return false;
  }
  if (!Update.end(true)) { erreur = String("finalisation : ") + Update.errorString(); return false; }
  journalln("Mise à jour : firmware vérifié et installé, redémarrage");
  return true;
}
#endif
