// ==== Caravane =======================================================================
// LiaisonLocale.h — firmware CaravaneDemo, version 0.18.0 — dernière modification : 2026-12-26
// Auteur : Alexandre Phulpin (développement assisté par Claude)
// Dépôt : https://github.com/alphulpin/Caravane
// ====
// LiaisonLocale — liaison radio directe entre les cartes capteurs et la tour, sans TTN.
// Spécification : docs/liaison-locale.md (étapes 1 à 3 et appairage radio).
//
//  - Capteur (V3) : après chaque relevé, trame signée sur 869,525 MHz, puis 1,5 s d'écoute pour
//    l'accusé de la tour, qui porte l'heure (la carte se recale dessus).
//  - Tour : réception continue ; vérifie, range la dernière valeur de chaque carte, répond.
//  - Appairage par bouton : un capteur sans clé réseau émet des demandes à faible puissance ; la tour,
//    après un appui sur USER, lui envoie la clé réseau chiffrée (échange de clés X25519, AES-CCM).
//  - Créneaux (0.15.0) : la tour attribue à chaque carte un décalage dans sa période ; la carte émet
//    à t ≡ décalage (mod période) en heure UTC. La tour suit chaque carte (automate : synchronisée,
//    retard, recherche, absente, batterie faible) et n'écoute qu'autour des créneaux quand elle est
//    sur batterie.
//  - Fenêtres ajustées (0.17.0) : la tour apprend à quel moment chaque carte arrive par rapport à son
//    créneau (moyenne et dispersion) et n'écoute que quelques secondes autour ; créneaux espacés de
//    6 s pour que les cartes passent à la suite, en une seule écoute.
// La V2 n'a pas de radio LoRa : tout y est sans effet.
#pragma once
// (Ne pas nommer ce fichier « Locale.h » : sous Windows, il masquerait <locale.h> du système.)
#include <Arduino.h>
#include "Config.h"
#include "JournalDistant.h"

constexpr uint8_t LOC_CARTES_MAX = 8;
constexpr uint8_t LOC_VOIES_MAX = 12;
constexpr uint32_t LOC_FENETRE_APPAIRAGE_MS = 120000;   // tour : écoute des demandes ; capteur : émission
constexpr uint16_t LOC_PERIODE_DEFAUT = 900;               // période supposée d'une carte qui ne l'annonce pas
constexpr uint8_t  LOC_LATENCE_S = 4;                      // émission après le créneau (réveil, mesures)
constexpr uint8_t  LOC_GARDE_S = 5;                        // créneau suivant : au moins 5 s après maintenant
constexpr uint8_t  LOC_PREMIER_S = 5;                      // créneau de la 1re carte dans la période
constexpr uint8_t  LOC_ESPACEMENT_S = 6;                   // entre les créneaux de deux cartes
constexpr uint8_t  LOC_MARGE_MIN_S = 3;                    // demi-fenêtre la plus étroite

// Suivi d'une carte par la tour (docs/liaison-locale.md, « Suivi des cartes par la tour »)
enum class Suivi : uint8_t { Inconnu, Synchro, Retard, Recherche, Absente, BatterieFaible };
const char* texteSuivi(Suivi s);

// Ce que la tour sait d'une carte appairée
struct CarteDistante {
  uint8_t serie[6] = {};
  bool vue = false;                 // au moins une trame reçue depuis le démarrage de la tour
  bool compteurConnu = false;
  uint16_t compteur = 0;            // dernier compteur de trames accepté (anti-rejeu)
  uint32_t recuLe = 0;              // epoch de la dernière trame (0 si heure inconnue)
  uint32_t recuMs = 0;              // millis() de la dernière trame
  int16_t rssi = 0;
  float snr = 0;
  uint32_t releve = 0;              // n° du dernier relevé reçu
  uint8_t etat = 0;                 // octet d'état de la trame (bit 0 secteur, bit 2 heure inconnue)
  uint8_t nb = 0;
  uint8_t voies[LOC_VOIES_MAX] = {};
  int16_t valeurs[LOC_VOIES_MAX] = {};
  char libelle[13] = {};            // nom donné depuis le téléphone (« Chambre »), vide = n° de série
  // Créneau et automate
  uint16_t periode = 0;             // annoncée par la carte (0 = inconnue)
  uint16_t decalage = 0;            // attribué par la tour (0 = aucun)
  Suivi suivi = Suivi::Inconnu;
  uint32_t prochain = 0;            // epoch du prochain créneau attendu
  uint16_t marge = 0;               // demi-largeur de la fenêtre d'écoute (s)
  bool ecartConnu = false;          // arrivée de la carte apprise
  float ecart = 0;                  // arrivée moyenne par rapport au créneau (s ; réveil, mesures, dérive)
  float dispersion = 0;             // écart moyen autour de cette moyenne (s)
  uint8_t manques = 0;              // créneaux manqués d'affilée
  uint32_t finRecherche = 0;        // epoch
  uint32_t derniereRecherche = 0;   // epoch du début de la dernière recherche
  uint16_t dernierMv = 0;           // tension annoncée par le dernier message
  uint16_t periodeOuDefaut() const { return periode ? periode : LOC_PERIODE_DEFAUT; }
  uint16_t numero() const { return serie[4] << 8 | serie[5]; }
  String nom() const;               // « 84A5B4 » : 3 derniers octets du n° de série
  String affiche() const { return libelle[0] ? String(libelle) : nom(); }
};

class LiaisonLocale {
public:
  void charger();                   // clé réseau et cartes appairées (flash) ; la tour crée sa clé
  bool appairee() const { return _appairee; }
  uint16_t reseau() const { return _reseau; }
  void oublier();                   // capteur : oublie la clé (redevient non appairé) ; tour : oublie les cartes

  // ---- Capteur ----
  // Envoie le relevé et attend l'accusé ; true si la tour a répondu (heure recalée)
  // periode : période des réveils de la carte (s), annoncée à la tour
  bool envoyerReleve(const Releve& r, uint16_t periode);
  // Dernier message avant arrêt (batterie faible) ; true si la tour l'a acquitté
  bool envoyerDernier(uint8_t raison, uint16_t mv);
  // Créneau attribué par la tour (et heure connue) : la carte émet à t ≡ décalage (mod période)
  bool creneauConnu() const;
  uint16_t decalage() const { return _decalage; }
  uint32_t prochainCreneau(uint32_t apres, uint16_t periode) const;   // epoch > apres
  // Une demande d'appairage (faible puissance) suivie de 1,5 s d'écoute ; true si appairée
  bool demanderAppairage();
  bool accuseRecuRecemment() const { return _sansAccuse < 4; }

  // ---- Tour ----
  void ecouter();                   // (re)passe en réception continue
  void arreterEcoute();             // radio en sommeil
  void radioPrise();                // le LoRaWAN a reconfiguré la radio
  uint32_t ecouteMs() const;        // temps passé radio à l'écoute (depuis le démarrage ou razEcoute)
  void razEcoute();
  // Tour, veille profonde : cartes (automate, fenêtres apprises, dernières valeurs) et temps
  // d'écoute copiés en mémoire RTC, repris au réveil si la liste des cartes n'a pas changé
  void sauverEnRtc();
  bool reprendreDeRtc();
  // Automate de suivi : à appeler à chaque réveil (maintenant = epoch, 0 si heure inconnue) ;
  // externe = alimentation externe (pas de recherche périodique des cartes absentes)
  void suivre(uint32_t maintenant, bool externe);
  bool ecouteRequise(uint32_t maintenant) const;   // fenêtre d'une carte ouverte, recherche, appairage
  uint32_t secondesAvantChangement(uint32_t maintenant) const;   // prochaine ouverture ou fermeture
  void chercherAbsentes();          // recherche (une période) des cartes absentes
  bool ecoute() const { return _ecoute; }
  void suspendre();                 // avant la veille légère : plus d'interruption DIO1 (réveil par niveau)
  void reprendre();                 // au réveil
  bool traiter();                   // à appeler souvent ; true si une trame valide a été traitée
  void ouvrirAppairage(uint32_t ms = LOC_FENETRE_APPAIRAGE_MS);
  bool appairageOuvert() const;
  bool candidat(String& nom) const; // carte qui demande l'appairage, en attente de confirmation
  void accepterCandidat();          // appui sur USER : la prochaine demande de cette carte est acceptée
  uint8_t nbCartes() const { return _nb; }
  const CarteDistante& carte(uint8_t i) const { return _cartes[i]; }
  String evenement();               // dernier événement à afficher (« carte 84A5B4 ajoutée »), puis vide
  // Historique d'une carte (relevés reçus depuis l'epoch « depuis »), du plus ancien au plus récent
  size_t historique(uint8_t i, uint32_t depuis, Releve* sortie, size_t max);
  JournalDistant& journal() { return _journal; }
  // Réglages de la tour, depuis le téléphone (gardés en flash)
  int8_t chercherNom(const String& nom) const;     // par n° (« 3B2F28 ») ou par libellé ; -1 si inconnue
  bool nommer(uint8_t i, const String& libelle);
  bool choisirPression(int8_t i);                  // carte dont la pression va sur l'accueil ; -1 = automatique
  int8_t cartePression() const { return _pression; }

private:
  bool configurerRadio(int8_t puissance);
  void enregistrerCartes();
  int8_t chercher(const uint8_t* serie) const;
  int8_t chercherNumero(uint16_t numero) const;
  void repondreReleve(const uint8_t* trame, size_t n, int16_t rssi, float snr);
  void repondreAppairage(const uint8_t* trame, size_t n);
  void repondreDernier(const uint8_t* trame, size_t n, int16_t rssi, float snr);
  bool emettreEtAttendre(uint8_t* t, size_t n, uint16_t numero, uint16_t cpt, uint8_t* a, size_t& na);
  void enregistrerPeriodes();
  bool accepterTrame(const uint8_t* t, size_t n, size_t minimum, int8_t& i);   // signature, carte, anti-rejeu
  void accuser(const uint8_t* t, uint8_t i, uint32_t heure);
  void synchroniser(CarteDistante& c, uint32_t heure);
  void rechercher(CarteDistante& c, uint32_t maintenant, uint32_t duree);
  static uint16_t margeBase(uint16_t periode) { return 2 + periode / 100; }
  static uint16_t margeDe(const CarteDistante& c, uint16_t periode);   // apprise, sinon de base
  void mesurerEcart(CarteDistante& c, uint32_t heure);
  void cumulerEcoute();             // ajoute la durée d'écoute en cours ; _ecoute = false

  bool _appairee = false;
  uint8_t _cle[16] = {};
  uint16_t _reseau = 0;
  uint8_t _serie[6] = {};
  uint8_t _sansAccuse = 0;
  uint16_t _decalage = 0;           // capteur : créneau attribué par la tour
  bool _ecoute = false;
  uint32_t _ecouteDebutMs = 0, _ecouteTotalMs = 0;
  uint32_t _appairageJusqua = 0;    // millis()
  bool _appairageOuvertFlag = false;
  bool _candidat = false;
  bool _candidatAccepte = false;
  uint8_t _serieCandidat[6] = {};
  uint32_t _candidatMs = 0;
  String _evenement;
  CarteDistante _cartes[LOC_CARTES_MAX];
  JournalDistant _journal;          // tour : relevés reçus, en flash
  int8_t _pression = -1;
  void restaurer();                 // tour : dernières valeurs de chaque carte, relues du journal
  bool _depuisRtc = false;          // cartes reprises de la mémoire RTC : rien à relire
  uint8_t _nb = 0;
};
