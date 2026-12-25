# Liaison locale capteurs ↔ tour (spécification, version 1 — projet)

État : étapes 1 à 3 et appairage radio **codés dans le firmware 0.13.0, à tester** ; étapes 4 et 5 à venir. Dernière modification : 2026-12-12.

## But

En déplacement, la caravane est presque toujours hors de portée d'une passerelle LoRaWAN. La tour de
contrôle reçoit donc les relevés des autres cartes **en direct**, sans TTN :

- chaque carte capteur envoie, à chaque relevé, une **trame locale** à la tour, puis (si elle a le
  LoRaWAN) sa trame TTN habituelle, indépendante ;
- la tour répond par un **accusé** qui porte l'heure exacte et, s'il y en a, des réglages en attente :
  les cartes restent à l'heure et se règlent depuis la tour, sans téléphone ni réseau ;
- la tour suit chaque carte (automate ci-dessous) et n'écoute la radio qu'autour des créneaux
  attendus, pour ménager sa batterie.

Plus tard, des capteurs simples (sans LoRaWAN) pourront n'avoir que cette liaison ; la tour relaiera
alors leurs relevés vers le VPS (voir « Relais »).

## Radio

| Réglage | Valeur | Raison |
|---|---|---|
| Fréquence | 869,525 MHz | sous-bande 869,40-869,65 MHz : 10 % de temps d'émission, hors des canaux LoRaWAN |
| Modulation | LoRa SF7, 125 kHz, CR 4/5 | rapide : 60 à 100 ms pour une trame de relevé, ~50 ms pour un accusé |
| Mot de synchro | 0x12 (privé) | les passerelles LoRaWAN (0x34) ignorent ces trames |
| Préambule | 8 symboles, en-tête explicite, CRC | réglages par défaut |
| Puissance | 14 dBm | portée de quelques dizaines de mètres en caravane, très au-delà du besoin |

Même puce SX1262 que le LoRaWAN : RadioLib reconfigure la radio entre les deux usages.
Ordre à chaque réveil d'un capteur : **trame locale → fenêtre d'accusé → trame LoRaWAN** (l'envoi
LoRaWAN reconfigure de toute façon la radio).

## Trames

Octets en petit-boutiste. Toutes les trames commencent par le même en-tête de 7 octets et finissent
par une signature de 4 octets (sauf les trames d'appairage, protégées autrement : voir « Appairage »).

### En-tête commun

| Octets | Champ |
|---|---|
| 1 | bits 4-7 : version (1) ; bits 0-3 : type (1 relevé, 2 dernier message, 3 annonce, 4 demande d'appairage, 8 accusé, 9 réponse d'appairage) |
| 2 | réseau : identifiant du réseau caravane (2 premiers octets du SHA-256 de la clé réseau) |
| 2 | carte : n° court de la carte émettrice (relevé, annonce, dernier message) ou destinataire (accusé) ; 2 derniers octets du n° de série |
| 2 | compteur de trames de la carte (uint16) ; l'accusé reprend celui de la trame acquittée |

### Signature

4 octets : début du HMAC-SHA256 (clé réseau, en-tête + contenu). Une trame dont le réseau ou la
signature ne correspond pas est ignorée sans réponse. La tour garde le dernier compteur reçu de
chaque carte et refuse une trame plus ancienne (rejeu). La clé réseau (16 octets) est créée par la
tour à son premier démarrage et remise à chaque carte par l'appairage radio (jamais publiée, jamais
saisie à la main).

### Type 1 — relevé (capteur → tour)

| Octets | Champ |
|---|---|
| 7 | en-tête |
| 1 | version de réglages appliquée (voir accusé) |
| 1 | état : bit 0 secteur, bit 1 sans accusé depuis au moins 4 cycles, bit 2 heure inconnue |
| 5 + 3 × n | corps de la trame LoRa du port 1 sans son octet de version : n° de relevé (uint32), drapeaux, n, puis n × (voie, valeur) — même codage des voies que `docs/donnees.md` |
| 4 | signature |

Soit 54 octets au plus pour 12 valeurs ; 27 octets pour température, humidité et tension.

### Type 2 — dernier message (capteur → tour)

Envoyé une fois quand la carte se met en veille prolongée : tension de batterie sous le seuil d'arrêt,
ou arrêt demandé.

| Octets | Champ |
|---|---|
| 7 | en-tête |
| 1 | raison : 1 batterie faible, 2 arrêt demandé |
| 2 | tension de la batterie de la carte (mV) |
| 4 | signature |

### Type 3 — annonce (capteur → tour)

Au démarrage (mise sous tension, bouton) et tant que la carte n'a jamais reçu d'accusé : demande
d'appairage et de créneau. Contenu : période d'émission souhaitée (uint16, s), type de carte (1 octet :
1 V2, 2 V3, 3 tour, 4 capteur simple), version du firmware (3 octets), puis signature.

### Type 8 — accusé (tour → capteur)

Émis par la tour 100 ms après la fin de la trame reçue (relevé, annonce, et dernier message : pour
confirmer qu'il est bien arrivé).

| Octets | Champ |
|---|---|
| 7 | en-tête (carte = destinataire, compteur = celui de la trame acquittée) |
| 4 | heure UTC (epoch, s) au début de l'émission de l'accusé |
| 2 | millisecondes de cette heure |
| 2 | période d'émission attribuée (s) |
| 2 | décalage du créneau dans la période (s) |
| 1 | version des réglages joints (0 = aucun) |
| 0 à 24 | réglages : suite de (clé 1 octet, longueur 1 octet, valeur) |
| 4 | signature |

La carte recale son horloge sur l'heure reçue, plus la durée d'émission de l'accusé (connue).
Les réglages en attente pour une carte sont saisis depuis le téléphone connecté à la tour ; la tour
les joint à chaque accusé jusqu'à ce que la carte annonce la même version dans ses relevés.
Clés prévues : 1 période (uint16, s), 2 nom (texte, 12 octets max), 3 seuil de batterie basse
(uint16, mV), 4 réglages radio LoRaWAN actifs ou non (1 octet).

## Créneaux

- Chaque carte émet à `t ≡ décalage (mod période)` en heure UTC ; la tour attribue les décalages
  pour que les cartes ne se chevauchent pas : 5 s, 15 s, 25 s… (10 s d'écart).
- Avant le premier accusé (heure inconnue ou jamais appairée), la carte émet à son rythme et envoie une
  annonce au démarrage ; la tour la trouvera par sa recherche (ci-dessous).
- La carte se réveille 0,5 s avant son créneau (temps de démarrage), émet, garde la radio en réception
  1,5 s pour l'accusé, puis passe au LoRaWAN.
- Dérive : l'horloge de veille d'un ESP32 dérive de l'ordre de 1 % au pire ; la carte mesure l'écart
  constaté à chaque accusé et corrige sa durée de veille suivante (compensation apprise). La tour garde
  une marge de **± (2 s + 1 % de la période)**, soit ± 11 s pour 15 min, réduite quand la carte est
  stable.

## Suivi des cartes par la tour (automate)

| État | Écoute de la tour | Sortie |
|---|---|---|
| **Synchronisée** | fenêtre normale autour du créneau | créneau manqué → Retard |
| **Retard** | fenêtre doublée à chaque créneau manqué | fenêtre ≥ une période → Recherche |
| **Recherche** | écoute continue, 2 périodes au plus | rien reçu → Veille |
| **Veille** | aucune écoute programmée ; écran : « absente depuis hh:mm » | voir ci-dessous |
| **Veille batterie** | idem, après un dernier message | idem |

- Toute trame valide reçue, dans n'importe quel état, ramène la carte en **Synchronisée** (accusé avec
  l'heure).
- Coût : une recherche de 15 min ≈ 1,2 mAh (réception ~5 mA) ; acceptable occasionnellement, d'où
  l'état Veille.
- Sortie de Veille : courte recherche (une période) toutes les 6 h ; écoute continue tant que la tour
  est alimentée (USB, 12 V) ; recherche relancée à la main depuis le téléphone ; trame reçue par
  hasard pendant la fenêtre d'une autre carte. Une carte en **Veille batterie** n'est recherchée que
  sur alimentation externe ou à la main.
- Appairage d'une nouvelle carte : depuis le téléphone, « chercher une carte » met la tour en écoute
  continue 2 périodes ; la première annonce ou trame signée avec la bonne clé ajoute la carte.

### Appairage d'un capteur sans Bluetooth

Un capteur simple (pas de Bluetooth, pas d'écran) ne connaît rien au départ : ni clé réseau, ni
période, ni nom. Tout vient de la tour, par radio, avec une confirmation de l'utilisateur.

1. Le capteur, sans clé réseau, démarre en état **non appairé** : il émet une **demande d'appairage**
   (type 4, non signée) toutes les 10 s pendant 2 min après chaque mise sous tension ou appui sur son
   bouton, puis toutes les heures, à **puissance réduite (0 dBm)** pour qu'elle ne porte qu'à
   quelques mètres. Contenu : n° de série complet (6 octets), type de carte, version du firmware,
   grandeurs mesurées (masque), et une clé publique éphémère X25519 (32 octets).
2. La tour, en écoute d'appairage (« chercher une carte » depuis le téléphone, ou appui long sur
   USER), affiche : « Nouvelle carte 84A5B4 — appuyez sur USER pour l'ajouter ». Rien n'est accepté
   sans cet appui (ou une validation depuis le téléphone).
3. Après confirmation, la tour répond (type 9, **réponse d'appairage**) : sa propre clé publique
   éphémère, puis la clé réseau, l'identifiant réseau et les premiers réglages (période, créneau, heure,
   nom par défaut), chiffrés en AES-128-CCM avec la clé tirée de l'échange X25519 (bibliothèque
   mbedTLS, présente dans l'ESP32).
4. Le capteur enregistre la clé réseau en flash et passe au fonctionnement normal (relevés signés,
   accusés). Les réglages suivants (période, nom, seuils) passent par les accusés, saisis depuis le
   téléphone connecté à la tour.

Protection : l'échange de clés empêche une écoute passive de récupérer la clé réseau ; la portée
réduite et la confirmation sur la tour empêchent l'ajout d'un appareil étranger. Remise à zéro d'un
capteur (appui de 10 s sur son bouton) : il oublie sa clé et redevient non appairé ; côté tour,
« oublier la carte » depuis le téléphone.

Toutes les cartes, y compris celles qui ont le Bluetooth (V3), utilisent cet appairage par bouton.

### Retrouver une carte perdue (geste « deux boutons »)

1. Appui sur **USER de la tour** : en plus du Bluetooth, la tour écoute en continu pendant **2 min**
   (l'écran affiche « recherche des cartes… »).
2. Dans ces 2 min, appui sur le **bouton de la carte** (ou mise sous tension) : elle envoie une annonce,
   puis la répète toutes les 10 s pendant 1 min tant qu'aucun accusé n'arrive.
3. La tour répond : heure, période, créneau. La carte est de nouveau Synchronisée ; l'écran l'affiche
   aussitôt.

Cas couverts : carte restée hors de portée (elle émettait toujours), batterie vidée puis rechargée
(heure perdue : bit 2 de l'état), carte rallumée après un arrêt. Une carte qui a perdu sa clé réseau
(remise à zéro) doit d'abord la recevoir par Bluetooth. Sans geste, la resynchronisation se fait
quand même, plus lentement : écoute continue de la tour sur alimentation externe, ou recherche
toutes les 6 h.

Côté capteur : sans accusé, il continue d'émettre à son heure estimée (bit 1 de l'état après 4 cycles)
et garde ses relevés en flash ; il ne change rien d'autre — c'est la tour qui fait l'effort de le
retrouver.

## Ce que fait la tour des trames reçues

- Journal à part (`/distants.bin` en flash) : n° de carte, heure de réception, relevé. L'heure de
  réception sert d'heure de mesure (la trame est émise juste après la mesure).
- Affichage : page « état des cartes » (dernière valeur, âge, état de suivi, batterie).
- Pas de transmission à TTN : une carte LoRaWAN envoie déjà elle-même.

## Relais (plus tard)

Pour les capteurs sans LoRaWAN : la tour reprend leurs relevés dans sa propre trame TTN (port dédié, un
bloc par carte) ou les publie en Wi-Fi avec l'historique. Le budget TTN de la tour (30 s/jour) limite
le nombre de capteurs relayés ; à évaluer quand le premier capteur simple existera.

## Mise en œuvre (firmware 0.13.0)

- Module `LiaisonLocale.h/.cpp` ; la radio est partagée avec le LoRaWAN par `Lora::radioPrete()`.
- **Capteur (V3)** : trame relevé après chaque relevé enregistré (avant le LoRaWAN), 1,5 s d'écoute de
  l'accusé, heure recalée. Non appairé : demandes d'appairage toutes les 10 s pendant 2 min après la
  mise sous tension ou un appui sur le bouton PRG. Appui de 10 s sur PRG : oubli de la clé.
- **Tour** : écoute continue (constante `TOUR_ECOUTE_CONTINUE`, y compris en veille légère, réveil par
  DIO1) ; accusé avec l'heure ; dernière trame de chaque carte gardée en mémoire et publiée dans l'état
  Bluetooth (`locale.cartes`) ; le bandeau de l'écran affiche le nombre de cartes et les événements.
  Appui sur USER : ouvre la recherche (2 min) ou accepte la carte qui demande l'appairage.
- Commandes Bluetooth : `{"cmd":"locale_chercher"}` (tour, comme USER), `{"cmd":"locale_oublier"}`
  (capteur : oublie la clé ; tour : oublie les cartes).
- Pas encore : créneaux et automate (la tour écoute en permanence, ~5 mA), journal `/distants.bin`,
  page « état des cartes », dernier message, réglages joints à l'accusé, annonce (type 3), masque des
  grandeurs dans la demande d'appairage.

### Essai sur le bureau

1. Téléverser 0.13.0 sur la tour et sur la V3.
2. Tour : appui sur USER → bandeau « Recherche de cartes (2 min) ».
3. V3 : appui sur PRG (ou mise sous tension) → elle envoie ses demandes ; la tour affiche
   « Nouvelle carte xxxxxx : USER pour l'ajouter ».
4. Tour : appui sur USER → au plus 10 s plus tard, « Carte xxxxxx ajoutée » ; la V3 écrit
   « Liaison locale : appairée au réseau … ».
5. À chaque relevé de la V3 : « relevé n°… acquitté par la tour » côté V3, « relevé n°… de xxxxxx »
   côté tour ; le bandeau affiche « 1 carte ».

## Mise en œuvre des créneaux (firmware 0.15.0)

- **Capteur (V3)** : chaque trame relevé porte en fin de corps la période de réveil de la carte
  (`veille_s`, uint16). L'accusé de la tour 0.15 porte le décalage attribué (5 s, 15 s, 25 s… selon le
  rang de la carte) ; la carte le garde en flash. Dès qu'elle a un créneau et l'heure :
  - sur batterie, la veille profonde se termine 1 s avant le prochain créneau ;
  - éveillée (secteur, Bluetooth), elle prend un relevé et l'envoie à la tour à chaque créneau ;
  - les relevés hors créneau (période `releve_s`) ne partent plus vers la tour, seulement en LoRaWAN.
  Bit 3 de l'octet d'état : « émise à son créneau ». Pas de compensation de dérive apprise : la carte
  se recale sur l'heure de chaque accusé, l'erreur ne dépasse donc pas une période de dérive (≈ 1 %).
- **Tour** : automate par carte (synchronisée → retard → recherche → absente ; batterie faible après
  un dernier message), fenêtre ± (2 s + 1 % de la période) autour du créneau, plus 4 s de latence
  (réveil et mesures du capteur), doublée à chaque créneau manqué. Les périodes annoncées sont
  gardées en flash : après un redémarrage, la tour attend directement chaque carte à son créneau.
- **Écoute** (réglage `ecoute`) : *auto* = continue sur alimentation externe, créneaux sur batterie ;
  *continue* ; *créneaux*. Sans heure, écoute continue (pas de créneau possible). Tour éveillée
  (Bluetooth) : écoute continue.
- **Dernier message** (type 2) : envoyé une fois par le capteur sous 5 % de batterie (LiPo réelle ou
  simulée) ; ensuite il n'émet plus vers la tour jusqu'à remonter au-dessus de 15 %. La tour l'affiche
  (« batterie faible ») et ne programme plus d'écoute pour cette carte.
- Compatibilité : une tour 0.14 ignore la période et n'attribue pas de créneau (décalage 0) ; un
  capteur 0.14 n'annonce pas de période : la tour 0.15 le suit avec une période supposée de 15 min.

## Fenêtres apprises (firmware 0.17.0)

- **Créneaux resserrés** : 5 s, 11 s, 17 s… dans la période (6 s d'écart au lieu de 10) ; une carte
  0.15 adopte le nouveau décalage au premier accusé, sans mise à jour.
- **Arrivée apprise** : à chaque trame reçue, la tour mesure l'écart entre son arrivée et le créneau
  attendu (réveil, mesures et dérive du capteur, ramené au créneau le plus proche), en moyenne et en
  dispersion glissantes (coefficient 0,25). La fenêtre est alors centrée sur cette arrivée moyenne,
  de ± (2,5 × dispersion + 1 s), entre 3 s et la marge de base (2 s + 1 % de la période, 11 s pour
  15 min). Elle se ferme dès la trame reçue ; un créneau manqué la double, comme avant ; un écart de
  plus de 30 s fait réapprendre.
- Le client web affiche, pour chaque carte de la tour, la demi-fenêtre et l'arrivée moyenne
  (« ± 3 s, arrive 1,8 s après »).
- **Relevé de la tour** juste après la dernière fenêtre du quart d'heure : les cartes et la tour
  passent ainsi en une seule séquence (écoute, puis mesure et LoRaWAN).

### Essai sur USB (batterie simulée)

1. Téléverser 0.15.0 sur la tour et sur la V3 ; la tour doit avoir l'heure (téléphone ou LoRaWAN).
2. Laisser passer un relevé de la V3 : le journal de la V3 écrit « créneau attribué par la tour : 5 s ».
3. Sur la tour, section Énergie : cocher « Simuler une batterie » (1000 mAh, 100 %), Enregistrer.
   L'écoute passe en créneaux : le journal montre « Veille légère pour … s (créneau) » et la radio
   n'est à l'écoute que quelques secondes autour du créneau de chaque carte.
4. Comparer la consommation moyenne affichée avec et sans simulation (écoute continue ≈ +5 mA).
5. Mettre la charge de départ à 15 % : économie (écran toutes les 5 min) ; à 3 % : radio coupée.
6. Sur la V3, simuler une batterie à 3 % : elle envoie son dernier message, la tour affiche
   « batterie faible » pour cette carte.

## Étapes de réalisation

1. Trame locale et signature dans un module commun (`LiaisonLocale.h/.cpp`), clé réseau remise par l'appairage radio.
2. V3 : émission de la trame relevé avant le LoRaWAN, fenêtre d'accusé, recalage de l'heure.
3. Tour : réception en écoute continue (sur USB), accusé, journal `/distants.bin`, affichage simple.
4. Créneaux et automate côté tour (0.15.0) ; fenêtres apprises, créneaux resserrés (0.17.0) ; compensation de dérive côté capteur (pas nécessaire : il se recale à chaque accusé).
5. Dernier message (0.15.0), page « état des cartes » (0.14.0) ; réglages joints à l'accusé : à faire.
6. Appairage radio (capteurs sans Bluetooth).
