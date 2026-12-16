# Visualiser les relevés dans Grafana

Grafana tourne sur le VPS : **https://grafana.apidev.biz** (compte administrateur : `GRAFANA_ADMIN_*`
dans `~/infra/.env`). Il lit la base PostgreSQL du VPS avec un compte en lecture seule
(`grafana_lecture` : toute écriture est refusée, une requête est coupée au bout de 30 s).

Rien à installer ni à importer : la source de données « Domotique » et ce tableau de bord sont
chargés automatiquement au démarrage de Grafana (dossier **Caravane**, « Caravane — relevés »).
Le tableau est lu dans le clone de ce dépôt (`~/infra/Caravane/grafana/`) : après un `git pull`,
Grafana le recharge en moins d'une minute.

## Ce qu'il affiche

Pour les cartes et grandeurs choisies (listes « Carte » et « Grandeur » en haut) :
- une rangée de vignettes par carte : libellé court et, en valeur, flèche de tendance + dernière mesure + unité (« ⬈ 19.9 °C »), plus l'âge du dernier relevé. Tendance sur l'heure précédant le dernier relevé (➡ stable, ⬈ ⬊ hausse / baisse, ⬆ ⬇ nette ; seuils par heure : 0,3 °C, 2 %, 0,5 hPa, 20 mV LiPo, 50 mV batterie), détaillée dans l'info-bulle (i) du panneau ;
- une courbe par grandeur (une série par carte) : un nouveau capteur apparaît tout seul dans la liste ; résolution automatique selon la plage (relevés jusqu'à 7 jours, moyennes horaires jusqu'à 90 jours, journalières au-delà, avec min/max en pointillés). Chaque carte est une série séparée (transformation « Partition by values ») : sinon Grafana aligne les horodatages des cartes et intercale des vides qui réduisent les courbes à des points ;
- bandeau secteur / batterie dans le temps ;
- tableau des 200 derniers relevés ;
- les démarrages et changements de configuration, marqués sur les courbes ;
- les nuits à Paris (du coucher au lever du soleil), en bandes sombres sur les courbes : les heures sont
  calculées par la requête elle-même (équation du lever du soleil, précision d'environ une minute), rien
  n'est stocké ni téléchargé. Case « Nuit (Paris) » en haut du tableau pour les masquer.

Il lit la vue `series` (format « appareil / grandeur / date / valeur », voir `docs/donnees.md`).
La liste « Carte » ne montre que les cartes caravane (n° de série à 12 chiffres hexadécimaux) :
la base contient aussi d'autres appareils (four…).

Les relevés sont placés à leur heure de mesure sur la carte (`mesure_le`), ou à leur heure d'arrivée si la carte n'était pas à l'heure : les relevés publiés en retard après une coupure Wi-Fi se rangent donc au bon endroit.

## Modifier le tableau

Le fichier `grafana/caravane-releves.json` est généré par `outils/gen_grafana.py` : modifier le
script, le relancer (`python3 outils/gen_grafana.py`), puis commiter. Une modification faite
directement dans Grafana est possible mais écrasée au prochain changement du fichier.

## Sans Grafana

Console SQL sur le VPS : `cd ~/infra && docker compose exec postgres psql -U admin -d domotique`, puis
par exemple `select * from appareils;` (dernier relevé et nom de chaque carte) ou
`select * from releves order by recu_le desc limit 20;`.
