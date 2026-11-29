# Câblage

Le firmware reconnaît la carte à la compilation (puce ESP32-S3 → V3, ESP32 → V2). Référence : `firmware/CaravaneDemo/Config.h`. Les broches du bus I2C des capteurs et du contact secteur se règlent depuis le téléphone (Administration > Broches) ; la liste des capteurs (type, adresse, nom, grandeurs, étalonnage) aussi (section Capteurs, bouton « Détecter »). Capteurs I2C pris en charge : BME280, BMP280 (0x76/0x77), Si7021/HTU21D, HDC1080 (0x40), CCS811 (0x5A/0x5B) ; plus un pont diviseur sur une entrée analogique (batterie 12 V).

## Heltec WiFi LoRa 32 V3 (ESP32-S3)

### Capteurs CJMCU-8128 (CCS811 + HDC1080 + BMP280)
Second bus I2C (`Wire1`, 100 kHz) : le premier (`Wire`, GPIO17/18) est pris par l'écran OLED.

| CJMCU-8128 | Heltec V3 | Connecteur |
|---|---|---|
| VCC | Ve (3,3 V commuté par GPIO36, coupé en veille) | J2 broche 3 ou 4 |
| GND | GND | J2 broche 1 |
| SDA | GPIO41 | J3 broche 15 |
| SCL | GPIO42 | J3 broche 16 |
| WAK | GND (CCS811 toujours éveillé) | — |
| INT, RST, ADD | non branchés | — |

### Contact secteur
Contact sec du relais 230 V entre **GPIO7** (J2 broche 12) et GND. Fermé = secteur présent ; non branché = batterie. Réveille la carte en veille profonde.

### Mesures internes
- LiPo : pont 390 kΩ / 100 kΩ sur GPIO1, activé par GPIO37 (actif haut sur V3.2, bas sur V3/V3.1 — détection automatique).
- Bouton USER/PRG : GPIO0 (réveil). LED blanche : GPIO35 (allumée pendant une connexion Bluetooth).

## Heltec WiFi Kit 32 V2 / WiFi LoRa 32 V2 (ESP32)

| Fonction | Broche |
|---|---|
| Écran OLED | SDA GPIO4, SCL GPIO15, RST GPIO16 |
| Vext (LOW = alimenté) | GPIO21 |
| LED blanche | GPIO25 |
| Bouton PRG | GPIO0 |
| Capteurs CJMCU (défaut) | **SDA GPIO4, SCL GPIO15 : même bus que l'écran** (câblage de la carte de prototypage V2), à 100 kHz |
| Contact secteur (défaut) | **GPIO32** (broche RTC : peut réveiller la carte) |
| Tension LiPo | non gérée |

Le contact secteur ne réveille la carte en veille que s'il est sur une broche RTC : GPIO0, 2, 4, 12 à 15, 25 à 27, 32 à 39 (34 à 39 sans résistance de tirage interne : à éviter ici).

### Carte de prototypage V2
Avec la V2, la carte de prototypage s'utilise telle quelle : la CJMCU branchée sur son connecteur I2C (SDA 04, SCL 15) est sur le bus de l'écran, ce que le firmware gère. Le contact secteur se branche sur le trou « 32 » de JP2.

### Correspondance des connecteurs V2 → V3 (même position)

D'après les tableaux de brochage Heltec (WiFi LoRa 32 V2 et V3), en supposant la broche 1 de chaque connecteur au même bout — **à vérifier sur la carte avant de couper une piste** (par exemple : régler SDA/SCL depuis le téléphone et regarder si « Détecter » trouve les capteurs).

| Position | V2 | V3 | Remarque V3 |
|---|---|---|---|
| J2-1…8 | GND, 5V, Vext, Vext, RX, TX, RST, GPIO0 | identiques (Vext = Ve) | |
| J2-9 / 10 | 22 / 19 | 36 / 35 | Vext / LED : à éviter |
| J2-11 / 12 | 23 / 18 | 34 / 33 | réservées (flash) |
| J2-13 / 14 | 5 / **15 (SCL)** | 47 / **48** | libres : SCL compatible |
| J2-15 / 16 | 2 / **4 (SDA)** | 26 / **21** | **21 = reset de l'écran : SDA à déplacer** |
| J2-17 / 18 | 17 / 16 | 20 / 19 | libres |
| J3-1…3 | GND, 3V3, 3V3 | identiques | |
| J3-4…6 | 36, 37, 38 | 37, 46, 45 | mesure batterie / broches de démarrage |
| J3-7 / 8 / 9 / 10 | 39 / 34 / 35 / 32 | 42 / 41 / 40 / 39 | libres (I2C par défaut : 41 SDA, 42 SCL) ; 39 ne réveille pas la carte |
| J3-11 / 12 | 33 / 25 | 38 / 1 | réservée / mesure LiPo |
| J3-13…18 | 26, 27, 14, 12, 13, 21 | 2, 3, 4, 5, 6, 7 | entrées analogiques ADC1, libres (3 : démarrage) |

Entrée analogique commune (pont diviseur) : J3-15 (V2 GPIO14, ADC2 : seulement Wi-Fi coupé ; V3 GPIO4, ADC1) ou J3-17 (V2 GPIO13 / V3 GPIO6). Contact secteur sur V3 : J3-18 (GPIO7) ; sur V2 cette position est GPIO21 = commande Vext, ne pas y brancher le relais.
