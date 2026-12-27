# Tour de contrôle (NM-EPD-420-BW)

Écran e-paper 4,2" posé dans la caravane : heure, date, température et humidité intérieures, historique 24 h. Plus tard : affichage des autres cartes reçues en LoRa direct.

Firmware : **`firmware/CaravaneDemo`** (depuis la version 0.12.0), comme les Heltec. La tour en est un troisième profil de carte (`carte` = `TOUR`), choisi automatiquement à la compilation avec la carte « ESP32S3 Dev Module ». Elle se règle donc depuis le même client web Bluetooth (Wi-Fi, LoRa, nom, périodes, heure, étalonnage) et ses relevés suivent le même chemin (journal en flash, LoRa → TTN → Node-RED, ou Wi-Fi).

L'ancien croquis autonome `firmware/TourBeta/TourBeta.ino` (bêta 0.1, sans Bluetooth ni LoRa) reste en dépôt pour mémoire ; il n'est plus maintenu.
Maquettes de l'écran (taille réelle 400 × 300, noir et blanc) : canevas « Tour de contrôle caravane – écran e-paper 400×300 » sur claude.ai, planche « Bêta – heure, intérieur, historique ».

## Carte

RockBase NM-EPD-420-BW : ESP32-S3R8 (16 Mo flash, PSRAM octale), e-paper GYE042A87 (SSD1683) avec rafraîchissement partiel ~1 s, capteur AHT20, radio SX1262 en option (module HT-RA62), lecteur microSD, codec audio ES8311. Documentation du fabricant : dépôt Gitee `Rockbase-iot/nm-epd-420`.

### Brochage

| Fonction | GPIO | Remarque |
|---|---|---|
| E-paper SCK / MOSI / CS / DC / RST / BUSY | 2 / 1 / 46 / 4 / 5 / 6 | bus FSPI |
| AHT20 SDA / SCL | 39 / 38 | I2C, adresse 0x38, partagé avec le codec |
| Alimentation AHT20 | 40 | HIGH = allumé |
| Mesure LiPo | 3 | pont 2:1, activé par GPIO 43 (HIGH) |
| LoRa NSS / RST / BUSY / DIO1 | 8 / 12 / 13 / 14 | bus HSPI (SCK 9, MOSI 10, MISO 11), partagé avec la SD (CS 7) |
| Alimentation LoRa | 47 | HIGH = allumée |
| Codec / ampli audio | 44 / 41 | HIGH = allumés (éteints par la tour) |
| Bouton BOOT | 0 | actif bas, réveille la carte (veille légère et profonde) |
| Bouton USER | 45 | actif bas, pas une broche RTC : réveille la veille légère seulement |

## Compilation

- IDE Arduino 2.x, paquet esp32 d'Espressif 3.x.
- Ouvrir `firmware/CaravaneDemo/CaravaneDemo.ino`.
- Outils : carte **ESP32S3 Dev Module**, Flash Size **16MB**, PSRAM **OPI PSRAM**, USB CDC On Boot **Enabled**, Partition Scheme **8M with spiffs (3MB APP/1.5MB SPIFFS)** — le journal des relevés a besoin de la partition « spiffs » ; le schéma « 16M Flash (3MB APP/9.9MB FATFS) » utilisé par la bêta ne convient pas.
- Bibliothèques : celles de CaravaneDemo (**U8g2**, **ArduinoJson** v7, **RadioLib** 7.8.1) plus **GxEPD2** (Jean-Marc Zingg) et **U8g2_for_Adafruit_GFX** (olikraus). L'AHT20 est lu directement, sans bibliothèque.
- Rien à mettre dans le code : Wi-Fi, clés LoRa et heure se règlent par Bluetooth.

## Mise en service

1. Téléverser, puis ouvrir le client web (`index.html`) sur le téléphone et se connecter à « Tour caravane ».
2. Le téléphone règle l'heure à la connexion. Sans heure, l'écran affiche « --:-- » et « heure non réglée ».
3. LoRa : relever le **DevEUI** affiché par le client, déclarer l'appareil dans l'application TTN (OTAA, même JoinEUI que les Heltec), puis saisir l'AppKey dans le client (Communication → LoRa). Le décodeur TTN et le flux Node-RED sont ceux des Heltec : rien à changer.
4. Wi-Fi (facultatif) : saisir le réseau dans le client ; en mode Wi-Fi la carte reste éveillée.

## Fonctionnement

- Sur batterie : réveil au début de chaque minute pour l'écran **seulement** (heure, dernières valeurs : rafraîchissement partiel ; l'AHT20, la mesure de la batterie et la radio restent coupés).
- **Veille profonde** entre deux réveils (0.18.0) : la veille légère (0.12.1 à 0.17) coûtait à elle seule l'essentiel de la consommation (~6 mA en moyenne ; 0.17 n'avait gagné que 7 %). La puce redémarre à chaque réveil (~0,3 s) ; ce qui doit durer est gardé en mémoire RTC : suivi et fenêtres apprises des cartes, dernières valeurs, session et dernier envoi LoRaWAN, compteurs, dérive de l'horloge, minute de l'écran (le rafraîchissement reste partiel). La veille reste **légère** pendant l'écoute des cartes (la radio reste allumée et une trame reçue réveille la tour), sans heure, pendant un appairage, sur une autre page que l'accueil ou avec un message affiché. Réveil pour une fenêtre d'écoute : 1 s plus tôt, pour le redémarrage.
- Réveils plus économes (0.19.0) : processeur à **80 MHz** pendant les réveils de veille (240 MHz dès le Bluetooth) ; **veille légère** pendant que l'e-paper se rafraîchit (réveil quand sa broche BUSY retombe) et pendant les attentes de l'envoi LoRaWAN (délai de ~5 s avant la fenêtre RX1 chez TTN, puis RX2 ; pas pendant les fenêtres elles-mêmes, où l'interruption d'une trame reçue serait manquée). Mesures de la 0.18.1 : écran 0,81 s, relevé 7,7 s par réveil. Si l'heure ne revient plus du réseau (« LoRa : heure reçue » absent du journal), soupçonner d'abord ces attentes.
- En veille profonde, seul **BOOT** réveille la tour (USER n'est pas une broche RTC) : appuyer sur BOOT pour le Bluetooth, puis USER pour les pages. Ce réveil n'est pas un démarrage : ni relevé, ni configuration publiée.
- Téléversement par USB : le port USB de l'ESP32-S3 disparaît pendant la veille profonde. Appuyer sur BOOT juste avant (la tour reste alors éveillée 5 min), ou téléverser par OTA.
- **Relevé** de la tour (AHT20 alimenté le temps de la mesure, batterie ; enregistré en flash, envoyé en LoRaWAN toutes les `veille_s`) : depuis 0.17.0, juste après l'écoute des cartes du quart d'heure, quand la tour est déjà réveillée et que la radio vient de servir. Sans carte suivie (ou en écoute continue), au réveil de la minute, au plus tard 15 min après le précédent.
- Rafraîchissement complet à la mise sous tension et à chaque heure pile (efface les traces du partiel).
- Bouton **BOOT** (ou **USER** si la tour est en veille légère, ou mise sous tension) : la carte reste éveillée avec le Bluetooth pendant `inactivite_s` (5 min par défaut), puis se rendort. Hors de ces 5 minutes, la carte n'émet pas en Bluetooth : appuyer sur BOOT avant de se connecter.
- Heure : l'ESP32-S3 la garde pendant la veille, pas sans alimentation (la carte n'a pas de RTC sauvegardée par pile). Elle est reprise automatiquement : par le **réseau LoRa** (commande DeviceTime, au premier envoi sans heure puis toutes les 6 h, soit 4 descendants/jour sur les 10 permis par TTN), par le téléphone à chaque connexion Bluetooth, ou par Internet en mode Wi-Fi.
- Dérive de l'horloge (0.17.0) : en veille, l'heure est tenue par l'oscillateur interne de l'ESP32-S3, qui avançait d'environ 0,3 % sur la tour (≈ 4 min par jour, visible à l'écran et sur les créneaux des cartes). Chaque mise à l'heure par le réseau ou le téléphone, à plus de 3 h de la précédente, mesure l'écart ; la tour le rattrape ensuite seconde par seconde à chaque minute. La dérive mesurée est gardée en flash et affichée dans la section Énergie du client.
- Historique 24 h : relu dans le journal des relevés (flash), un point par quart d'heure ; il survit donc à une coupure de batterie. Seuls les relevés datés y figurent.
- Bandeau : nom de la carte, Bluetooth, Wi-Fi, LoRa (« LoRa sans clé » tant que l'AppKey manque), tension et charge de la LiPo (« USB » sans batterie).
- Radio : le module HT-RA62 (SX1262) est piloté comme celui de la V3 (TCXO 1,8 V) sur son propre bus HSPI, alimenté par GPIO 47 seulement pendant l'envoi. À confirmer sur la carte : si la jonction échoue, vérifier le TCXO du module.

## Pages de l'écran (0.14.0)

Maquette : canevas « Tour de contrôle caravane », rangée « Proposition du 12/12 ».

| Page | Contenu |
|---|---|
| 1 Accueil | heure, température et humidité de la tour ; histogramme 24 h : barres de température de la tour + courbe de **pression** d'une carte (celle choisie depuis le téléphone, sinon la première qui en mesure ; sans pression reçue depuis 2 h : humidité de la tour) |
| 2 Cartes | les deux premières cartes appairées côte à côte : température, humidité, pression, courbe 24 h |
| 3 État des cartes | une ligne par carte : alimentation, signal, suivi (reçue, retard, absente), dernier contact |
| 4… | une page par carte : historiques 24 h empilés (température, pression, humidité) avec leur tuile en face |

- **USER, appui court** : page suivante (ou acceptation d'une carte qui demande l'appairage).
- **USER, appui de 3 s** : recherche de nouvelles cartes pendant 2 min.
- Sans appui pendant 2 min : retour à l'accueil.
- Les historiques des cartes viennent du journal `/distants.bin` de la tour (1536 relevés, en flash).

Réglages par Bluetooth (en attendant leur place dans le client web) :
`{"cmd":"locale_nom","carte":"3B2F28","nom":"Chambre"}`, `{"cmd":"locale_pression","carte":"Chambre"}`
(`"carte":""` = choix automatique), `{"cmd":"page"}` (page suivante).

## Énergie et batterie simulée (0.15.0)

- **Estimateur** : la carte compte le temps passé dans chaque état (actif, Bluetooth, veille légère ou profonde,
  radio à l'écoute) et les impulsions (émissions, rafraîchissements de l'écran). Les courants sont des
  ordres de grandeur (`Config.h`, `I_*`) : à corriger après une mesure au multimètre. La section
  Énergie du client web affiche la moyenne sur 1 h, le total et l'autonomie estimée.
- **Courants** (0.19.0) : éveillée 50 mA à 240 MHz, 28 mA à 80 MHz, recalés sur la décharge réelle de la
  0.18.1 (~2,8 mA mesurés pour 1,4 mA estimés). Le démarrage après une veille profonde, avant le programme,
  est mesuré (durée de la veille au-delà de celle prévue) et compté ; le client l'affiche avec les réveils,
  ainsi que la part des relevés passée à l'envoi LoRaWAN.
- **Réveils pendant la veille** (0.17.0) : nombre et durée éveillée de chaque sorte de réveil (écran,
  relevés, trames reçues, ouvertures et fermetures de fenêtres d'écoute) et part du temps passé radio
  allumée, depuis le démarrage ou la remise à zéro de l'estimation : à comparer avec la consommation
  mesurée (batterie de 700 mAh vide en ~4,6 jours avec la 0.16, soit ~6 mA en moyenne).
- **Batterie simulée** : pour essayer le fonctionnement sur batterie avec la tour sur USB. La charge
  d'une batterie fictive diminue de la consommation estimée ; la tension LiPo lue est remplacée
  (bandeau : « Sim. 4,02 V · 85 % »). La charge simulée est gardée en flash tous les quarts d'heure.
- **Niveaux** : alimentation externe (pas de LiPo, pas de simulation) → écoute continue ; batterie →
  créneaux (réglage *auto*) ; sous 20 % → économie : créneaux imposés, écran toutes les 5 min ;
  sous 5 % → radio coupée (ni liaison locale ni LoRaWAN), écran toutes les heures.

| Commande Bluetooth | Effet |
|---|---|
| `{"ecoute":"auto"}` / `"continue"` / `"creneaux"` | écoute de la liaison locale |
| `{"bat_sim":{"actif":true,"mah":1000,"pct":100}}` | batterie simulée (capacité, charge de départ) |
| `{"cmd":"energie_raz"}` | remet l'estimateur à zéro (la batterie simulée garde sa charge) |

## Batterie

- LiPo 1 cellule, connecteur 2 points au pas de 1,25 mm. **Polarité : BAT+ côté pastille ronde (repère CN2), GND de l'autre côté** — vérifier au multimètre, beaucoup de batteries du commerce sont câblées à l'inverse.
- Logement : 30 × 35 mm, 6 mm de profondeur. Format visé : 502030 ou 503030 (5 mm d'épaisseur).
- Chargeur LGS4056H (linéaire, jusqu'à 1 A) : le courant est fixé par R18 (RPROG). À mesurer avant d'utiliser une batterie de moins de 500 mAh (courant de charge ≤ capacité).
- Charge par la prise USB-C, LED CHG allumée pendant la charge, LED Done en fin de charge.
