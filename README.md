# Caravane
IoT for Caravan utilities management

Domotique de caravane sur carte Heltec (ESP32) : surveillance de l'alimentation (batterie / secteur), mesures d'environnement, réglage par Bluetooth depuis un téléphone, remontée des mesures vers la base PostgreSQL du VPS par Wi-Fi ou LoRaWAN (via TTN), pilotage de la ventilation du frigo à venir.

## Contenu du dépôt

| Chemin | Rôle |
|---|---|
| `index.html` | Client web du téléphone (Web Bluetooth, Chrome Android), avec page Administration. Publié par GitHub Pages. |
| `firmware/CaravaneDemo/` | Croquis Arduino de la carte, commun aux Heltec V2, V3 et à la tour e-paper (ouvrir `CaravaneDemo.ino`). |
| `firmware/TourBeta/` | Ancienne bêta autonome de la tour (remplacée par le profil `TOUR` de CaravaneDemo). |
| `docs/liaison-locale.md` | Liaison locale capteurs ↔ tour (projet de spécification) : trames, accusé avec heure, créneaux, suivi des cartes. |
| `docs/tour.md` | Tour de contrôle (profil `TOUR` de CaravaneDemo) : brochage, compilation, mise en service, fonctionnement, batterie. |
| `grafana/caravane-releves.json` | Tableau de bord Grafana, chargé automatiquement par le Grafana du VPS (voir `docs/grafana.md`). |
| `docs/mise-a-jour.md` | Mise à jour des cartes sans PC : compilation automatique sur GitHub, installation par Wi-Fi depuis la page de réglage. |
| `docs/protocole-ble.md` | Protocole Bluetooth carte ↔ téléphone (champs JSON). |
| `docs/cablage.md` | Brochage des capteurs et du contact secteur, pour V2 et V3. |
| `docs/grafana.md` | Visualisation des relevés dans Grafana (grafana.apidev.biz). |
| `docs/donnees.md` | Modèle de données (base PostgreSQL) et trames LoRa. |
| `ttn/decodeur.js` | Décodeur TTN des trames LoRa (Payload formatters > Uplink). |
| `docs/passerelle-ttn.md` | Mise en service de la passerelle Dragino LPS8N et de l’application TTN. |
| `outils/gen_grafana.py` | Génère le tableau de bord Grafana. |

La base (schéma SQL), Node-RED et Grafana sont décrits dans le dépôt infra du VPS (`~/infra`, voir son README).
Les anciens scripts Supabase (dossier `supabase/`) ont été retirés : ils restent dans l'historique git.

## Firmware

- IDE Arduino 2.x, paquet de cartes **esp32 d'Espressif 3.x**.
- Bibliothèques : **U8g2** (olikraus), **ArduinoJson** (Benoit Blanchon, v7) et **RadioLib** (Jan Gromeš, **7.8.1**, pour le LoRa de la V3 et de la tour). Tour seulement : **GxEPD2** (Jean-Marc Zingg) et **U8g2_for_Adafruit_GFX** (olikraus) ; réglages de carte dans `docs/tour.md`.
- Carte à choisir dans l'IDE :

| Carte | Menu Tools > Board | Partition Scheme |
|---|---|---|
| Heltec WiFi LoRa 32 V3 | Heltec WiFi LoRa 32(V3) | par défaut |
| Heltec WiFi Kit 32 V2 / WiFi LoRa 32 V2 | Heltec WiFi Kit 32 | **Huge APP (3MB No OTA/1MB SPIFFS)** — obligatoire : le programme dépasse 1,2 Mo |

Le modèle est reconnu à la compilation (« ESP32S3 Dev Module » → tour, autre ESP32-S3 → V3, ESP32 → V2) ; un même binaire ne peut pas servir aux deux puces.

### Identification
- **Nom** : choisi depuis le téléphone, gardé en flash, affiché en première ligne de l'écran (« Hello world » tant qu'il n'est pas défini) et publié dans la base.
- **N° de série** : l'adresse MAC d'usine de la puce (12 chiffres hexadécimaux), affichée après « bonjour! » ; c'est la clé `appareil` dans la base.
- **DevEUI** (V3, LoRaWAN) : l'adresse MAC avec `FFFE` au milieu, à déclarer dans TTN.

### Modes de fonctionnement
- **Relevés** : à chaque démarrage et à chaque réveil, puis toutes les 15 min (réglable) si la carte reste éveillée. Ils sont gardés en flash (1000 au plus, ≈ 10 jours à 4 par heure) avec une marque « publié ».
- **Aucune communication** : sur batterie, veille profonde après 5 min sans activité ; réveil toutes les 15 min pour un relevé éclair (sans écran ni Bluetooth), par le bouton ou au retour du secteur.
- **Secteur** : pas de veille, qualité d'air (CCS811) active ; l'écran s'éteint après 5 min sans activité.
- **Wi-Fi** : pas de veille, capteur de qualité d'air maintenu chaud, heure réglée par Internet (NTP), publication sur le serveur de **tous les relevés non publiés**, y compris ceux accumulés hors connexion.
- **LoRaWAN** (V3 et tour, via la passerelle et TTN) : le dernier relevé part toutes les `veille_s` (15 min par défaut), avec la configuration de la carte quand la trame reste dans la limite du débit. Les relevés accumulés hors connexion ne sont pas renvoyés par LoRa (débit et temps d'émission TTN trop limités) : seul le Wi-Fi rattrape le retard. Hors Wi-Fi, le relevé envoyé en LoRa est marqué publié. L'heure est reprise du réseau (DeviceTime) une fois par jour.
- **Liaison locale** (V3 → tour, LoRa 869,525 MHz hors LoRaWAN) : chaque capteur appairé envoie aussi ses relevés à la tour, qui les affiche, les garde en historique et lui renvoie l'heure. Appairage par boutons, sans Bluetooth ; émission par créneaux pour ménager les batteries. Voir `docs/liaison-locale.md` et `docs/tour.md`.

Tout se règle depuis le client web : nom de la carte (Réglages) ; étalonnage pente/décalage de chaque grandeur ; mode de communication, réseau Wi-Fi (recherche depuis la carte), serveur (adresse et clé), période des relevés, broches (Administration).

## Serveur (base PostgreSQL du VPS)

Les cartes en Wi-Fi publient sur `https://domotique.apidev.biz/rest/v1/caravane_releves` (et
`.../caravane_config`) : Node-RED y reproduit l'ancienne API REST de Supabase (mêmes chemins,
201 enregistré, 409 doublon), le firmware n'a donc pas changé. Les relevés LoRa arrivent par TTN
(MQTT, voir `docs/passerelle-ttn.md`).

1. Dans le client web, Administration > Serveur : adresse `https://domotique.apidev.biz`, clé =
   `CARTES_API_KEY` du fichier `~/infra/.env` du VPS, Enregistrer.
2. Visualisation : voir `docs/grafana.md`.

(Dans le firmware et le protocole Bluetooth, les réglages gardent leurs noms d'origine `sb_url` / `sb_cle`.)

## Client téléphone

Page servie par GitHub Pages (Settings > Pages > branche `main`, dossier racine) :
`https://alphulpin.github.io/Caravane/`. Ouvrir dans Chrome sur Android, Bluetooth activé.
Un mode démonstration permet de l'essayer sans carte.
