# Mettre à jour les cartes sans PC

Le firmware est compilé par GitHub à chaque modification poussée dans `firmware/`. Les cartes V3 et la tour se mettent à jour depuis le téléphone, sans câble. Il suffit du téléphone et d'un accès à Internet : le VPS et l'IDE ne servent pas.

## Comment ça marche

1. **Compilation (GitHub Actions, `.github/workflows/firmware.yml`).** À chaque `push` qui touche `firmware/`, GitHub compile la V3 et la tour ; la V2 se compile dans l'IDE, comme avant. Le cœur ESP32, les bibliothèques et les objets déjà compilés sont gardés en cache d'une compilation à l'autre (quelques minutes de gagnées). Il publie ensuite une version `v<FIRMWARE_VERSION>`, visible dans *Releases* sur la page du dépôt, avec deux fichiers par carte :
   - `CaravaneDemo-<carte>.bin` : la mise à jour sans câble ;
   - `CaravaneDemo-<carte>-complet.bin` : le flashage par câble à l'adresse 0x0 (bootloader, partitions et application).

   Les empreintes SHA-256 figurent dans les notes de la version et dans `SHA256SUMS.txt`.
2. **Choix de la version (page de réglage > Administration > Mise à jour du firmware).** La page lit la liste des versions publiées, propose celles qui existent pour la carte connectée et signale quand une version plus récente est disponible.
3. **Installation (`MiseAJour.cpp`).** La page envoie à la carte l'adresse du fichier, sa taille et son empreinte SHA-256. La carte procède alors ainsi :
   - elle se connecte au Wi-Fi réglé dans Administration, même si elle est en mode LoRa ou « Aucune » ;
   - elle télécharge le fichier dans la partition libre en calculant son empreinte ;
   - elle ne bascule sur le nouveau firmware que si la taille et l'empreinte correspondent, puis redémarre.

   En cas d'échec (Wi-Fi absent, coupure, fichier différent), l'ancien firmware reste en place et la page affiche la raison.

## En caravane

- **Wi-Fi :** activez le partage de connexion du téléphone et réglez son nom et son mot de passe dans Administration > Réseau Wi-Fi. Le mode de communication peut rester en LoRa : la carte n'allume le Wi-Fi que le temps de la mise à jour.
- **Durée :** 1 à 2 minutes pour environ 1,5 Mo. Ne coupez pas l'alimentation pendant l'opération.
- **Après :** reconnectez-vous. Administration > Firmware affiche la nouvelle version.

## Modifier le firmware depuis le téléphone

Demandez la modification à Claude : il modifie le code dans le dépôt, monte la version avec `python3 outils/entetes.py <version>` et pousse. Quelques minutes plus tard, la nouvelle version apparaît dans la page de réglage. L'onglet *Actions* du dépôt montre la compilation, en vert si elle a réussi.

Pensez à **monter la version** à chaque modification. Si la version ne change pas, les fichiers de la version existante sont remplacés, et la page ne signale pas qu'elle est nouvelle.

## Cartes et limites

| Carte | Sans câble | Pourquoi |
|---|---|---|
| Heltec V3 | oui | deux emplacements d'application (table de partitions par défaut, 8 Mo) |
| Tour NM-EPD-420 | oui | schéma « 8M with spiffs (3MB APP/1.5MB SPIFFS) » |
| Heltec V2 | non | le schéma « Huge APP », nécessaire à la taille du firmware, n'a qu'un emplacement ; compilée dans l'IDE seulement |

Les fichiers sont téléchargés uniquement depuis les versions de ce dépôt : la carte refuse toute autre adresse (`MAJ_URL_PREFIXE` dans `Config.h`). La carte ne vérifie pas le certificat HTTPS. L'empreinte, lue par le téléphone auprès de GitHub en HTTPS vérifié, garantit que le fichier installé est bien celui publié.

Si un nouveau firmware démarre mal au point de ne plus offrir le Bluetooth, il faut repasser par le câble.

## Par câble depuis le téléphone (secours)

Avec un câble USB-OTG et l'application web ESP32Tool (<https://jason2866.github.io/esp32tool>, à installer depuis Chrome Android) :

1. téléchargez `CaravaneDemo-<carte>-complet.bin` depuis la page *Releases* ;
2. flashez-le à l'adresse 0x0.

Ce fichier complet remet la carte à neuf : les réglages (nom, Wi-Fi, clés LoRa et serveur, étalonnage) sont effacés et sont à refaire depuis la page. C'est le dernier recours, quand la carte ne démarre plus. Les relevés en mémoire peuvent aussi être perdus.

La reconnaissance de la puce USB des Heltec dépend du téléphone : testez une fois chez vous, avec une carte de test.
