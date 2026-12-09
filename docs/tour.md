# Tour de contrôle (NM-EPD-420-BW)

Écran e-paper 4,2" posé dans la caravane : heure, date, température et humidité intérieures, historique 24 h. Plus tard : affichage des autres cartes reçues en LoRa direct.

Croquis : `firmware/TourBeta/TourBeta.ino` (version bêta 0.1).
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
| Bouton BOOT | 0 | actif bas, réveille la carte |
| Bouton USER | 45 | actif bas, ne peut pas réveiller la carte |

## Compilation

- IDE Arduino 2.x, paquet esp32 d'Espressif 3.x.
- Outils : carte **ESP32S3 Dev Module**, Flash Size **16MB**, partition 16 Mo, PSRAM **OPI PSRAM**, USB CDC On Boot **Enabled**.
- Bibliothèques : **GxEPD2** (Jean-Marc Zingg), **U8g2_for_Adafruit_GFX** (olikraus), **Adafruit AHTX0** (+ dépendances Adafruit GFX, BusIO, Unified Sensor).
- Copier `secrets.h.exemple` en `secrets.h` (ignoré par git) et renseigner le Wi-Fi pour la mise à l'heure NTP, ou laisser vide (heure de compilation).

## Fonctionnement (bêta 0.1)

- Réveil chaque minute, mesure, rafraîchissement partiel, veille profonde.
- Rafraîchissement complet au démarrage, à chaque heure pile et sur appui de BOOT.
- Historique : un point toutes les 15 min, 96 points (24 h), en mémoire RTC (perdu si la batterie est débranchée).
- Heure : NTP au démarrage puis une tentative par jour ; à défaut, heure de compilation.

## Batterie

- LiPo 1 cellule, connecteur 2 points au pas de 1,25 mm. **Polarité : BAT+ côté pastille ronde (repère CN2), GND de l'autre côté** — vérifier au multimètre, beaucoup de batteries du commerce sont câblées à l'inverse.
- Logement : 30 × 35 mm, 6 mm de profondeur. Format visé : 502030 ou 503030 (5 mm d'épaisseur).
- Chargeur LGS4056H (linéaire, jusqu'à 1 A) : le courant est fixé par R18 (RPROG). À mesurer avant d'utiliser une batterie de moins de 500 mAh (courant de charge ≤ capacité).
- Charge par la prise USB-C, LED CHG allumée pendant la charge, LED Done en fin de charge.
