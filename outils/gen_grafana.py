# Génère grafana/caravane-releves.json à partir des vues series / releves / appareils de la base
# PostgreSQL du VPS (~/infra/postgres/schema). Lancer : python3 outils/gen_grafana.py
# Le tableau de bord est chargé automatiquement par le Grafana du VPS (provisioning) :
# source de données « Domotique », uid fixe domotique-pg.
import json, os
ICI = os.path.dirname(os.path.abspath(__file__))
DS = {"type": "grafana-postgresql-datasource", "uid": "domotique-pg"}

def cible(sql, fmt="time_series", ref="A"):
    return {"datasource": DS, "refId": ref, "editorMode": "code", "format": fmt, "rawQuery": True, "rawSql": sql}

pid = [0]
def panneau(typ, titre, x, y, w, h, cibles, defauts=None, opts=None, **autres):
    pid[0] += 1
    p = {"id": pid[0], "type": typ, "title": titre, "datasource": DS,
         "gridPos": {"x": x, "y": y, "w": w, "h": h}, "targets": cibles,
         "fieldConfig": {"defaults": defauts or {}, "overrides": []}, "options": opts or {}}
    # Unité appliquée à une seule colonne : en défaut, elle s'appliquerait aussi au nom de la carte
    # (colonne texte), que Grafana afficherait alors « NaN »
    unite = autres.pop("unite_champ", None)
    if unite:
        p["fieldConfig"]["overrides"].append({
            "matcher": {"id": "byName", "options": unite[0]},
            "properties": [{"id": "unit", "value": unite[1]}]})
    if autres.pop("overrides_minmax", False):
        # minimum / maximum des tranches agrégées : trait fin pointillé, sans remplissage
        p["fieldConfig"]["overrides"].append({
            "matcher": {"id": "byRegexp", "options": ".*· (min|max)$"},
            "properties": [{"id": "custom.lineStyle", "value": {"fill": "dash", "dash": [6, 4]}},
                           {"id": "custom.lineWidth", "value": 1},
                           {"id": "custom.fillOpacity", "value": 0}]})
    p.update(autres)
    return p

ts_def = {"custom": {"lineWidth": 2, "fillOpacity": 8, "showPoints": "never", "spanNulls": False,
                     "drawStyle": "line", "lineInterpolation": "smooth"}}
ts_opts = {"legend": {"displayMode": "list", "placement": "bottom", "showLegend": True},
           "tooltip": {"mode": "multi", "sort": "none"}}
alim = {"mappings": [{"type": "value", "options": {"0": {"text": "Batterie", "color": "orange"},
                                                   "1": {"text": "Secteur", "color": "green"}}}]}
T = "r.horodatage"
CARTE = "coalesce(k.nom, r.appareil)"
JOIN = "releves r left join appareils k using (appareil)"

panels = [
  # Une rangée de vignettes par carte (panneau répété) : libellé court, et en valeur la flèche de
  # tendance, la dernière mesure et son unité (« ⬈ 19.9 °C »). Tendance : pente (régression
  # linéaire) des relevés de l'heure qui précède le dernier relevé, comparée à un seuil propre à la
  # grandeur (en dessous : stable « ➡ » ; au-delà de 3 fois : ⬆ ⬇). Dernière vignette : âge du relevé.
  panneau("stat", "${carte:text}", 0, 0, 24, 4,
          [cible("with derniers as (\n"
                 "  select distinct on (grandeur) grandeur, libelle, unite, valeur, horodatage\n"
                 "  from series\n"
                 "  where appareil = '$carte' and grandeur in ($grandeur)\n"
                 "  order by grandeur, horodatage desc),\n"
                 "pentes as (\n"
                 "  select d.grandeur, count(*) as n,\n"
                 "         regr_slope(s.valeur, extract(epoch from s.horodatage)) * 3600 as par_heure\n"
                 "  from derniers d\n"
                 "  join series s on s.appareil = '$carte' and s.grandeur = d.grandeur\n"
                 "   and s.horodatage > d.horodatage - interval '1 hour'\n"
                 "  group by 1),\n"
                 "seuils as (\n"
                 "  select d.*, p.n, p.par_heure,\n"
                 "         case regexp_replace(d.grandeur, '_[0-9]+$', '')\n"
                 "           when 'temp_c' then 0.3 when 'hum_pct' then 2 when 'press_hpa' then 0.5\n"
                 "           when 'eco2_ppm' then 50 when 'tvoc_ppb' then 20 when 'vbat_mv' then 20\n"
                 "           when 'bat12_mv' then 50 else greatest(abs(d.valeur) * 0.01, 0.01) end as seuil\n"
                 "  from derniers d join pentes p using (grandeur)),\n"
                 "vignettes as (\n"
                 "  select coalesce((select ordre from grandeurs g\n"
                 "                    where g.code = regexp_replace(grandeur, '_[0-9]+$', '')), 900) as rang,\n"
                 "         grandeur as cle, libelle as \"grandeur\",\n"
                 "         case when n < 2 or par_heure is null then ''\n"
                 "              when par_heure >  3 * seuil then '⬆ '\n"
                 "              when par_heure >      seuil then '⬈ '\n"
                 "              when par_heure < -3 * seuil then '⬇ '\n"
                 "              when par_heure <     -seuil then '⬊ '\n"
                 "              else '➡ ' end\n"
                 "         || case when abs(valeur) >= 100 or unite in ('mV', 'dBm', 'ppm', 'ppb') then round(valeur)::text\n"
                 "                 else to_char(valeur, 'FM9990.0') end\n"
                 "         || coalesce(' ' || unite, '') as \"valeur\"\n"
                 "  from seuils\n"
                 "  union all\n"
                 "  select 1000, '', 'Dernier relevé',\n"
                 "         case when a < interval '1 hour' then 'il y a ' || extract(minute from a)::int || ' min'\n"
                 "              when a < interval '2 days' then 'il y a ' || floor(extract(epoch from a) / 3600) || ' h'\n"
                 "              else 'il y a ' || extract(day from a)::int || ' j' end\n"
                 "  from (select now() - max(horodatage) as a from releves where appareil = '$carte') x\n"
                 "  where a is not null)\n"
                 "select \"grandeur\", \"valeur\" from vignettes order by rang, cle", "table")],
          {"color": {"mode": "fixed", "fixedColor": "blue"}},
          {"reduceOptions": {"calcs": ["lastNotNull"], "fields": "/^valeur$/", "values": True},
           "text": {"titleSize": 14, "valueSize": 30},
           "colorMode": "value", "graphMode": "none", "textMode": "value_and_name", "justifyMode": "center",
           "orientation": "auto", "wideLayout": True, "showPercentChange": False},
          repeat="carte", repeatDirection="v",
          description="Flèche : tendance sur l'heure précédant le dernier relevé — ➡ stable, ⬈ ⬊ en hausse / baisse, "
                      "⬆ ⬇ nette (plus de 3 fois le seuil). Seuils par heure : 0,3 °C, 2 %, 0,5 hPa, 50 ppm (CO2), "
                      "20 ppb (COV), 20 mV (LiPo), 50 mV (batterie) ; sinon 1 % de la valeur. "
                      "Pas de flèche s'il y a moins de deux relevés dans l'heure."),
  # Une courbe par grandeur choisie (panneau répété), une série par carte
  # Résolution automatique selon la plage affichée : relevés bruts jusqu'à 7 jours, moyennes
  # horaires jusqu'à 90 jours, journalières au-delà (avec minimum et maximum en pointillés).
  panneau("timeseries", "${grandeur:text}", 0, 4, 12, 8,
          [cible("with plage as (select $__timeTo()::timestamptz - $__timeFrom()::timestamptz as d),\n"
                 "resolution as (\n"
                 "  select case when d <= interval '7 days' then 'brut'\n"
                 "              when d <= interval '90 days' then 'heure' else 'jour' end as r,\n"
                 "         case when d <= interval '7 days' then interval '1 hour'\n"
                 "              when d <= interval '90 days' then interval '3 hours' else interval '2 days' end as trou\n"
                 "  from plage),\n"
                 "points as (\n"
                 "  select s.horodatage as time, s.nom as metric, s.valeur as \"Value\"\n"
                 "  from series s, resolution\n"
                 "  where resolution.r = 'brut'\n"
                 "    and s.appareil in ($carte) and s.grandeur = '$grandeur' and $__timeFilter(s.horodatage)\n"
                 "  union all\n"
                 "  select a.debut, coalesce(k.nom, a.appareil) || m.suffixe,\n"
                 "         case m.suffixe when '' then a.moyenne when ' · min' then a.mini else a.maxi end\n"
                 "  from agregats a\n"
                 "  left join appareils k using (appareil)\n"
                 "  cross join resolution\n"
                 "  cross join (values (''), (' · min'), (' · max')) m(suffixe)\n"
                 "  where a.periode = resolution.r\n"
                 "    and a.appareil in ($carte) and a.grandeur = '$grandeur' and $__timeFilter(a.debut)),\n"
                 "trous as (\n"
                 "  select p.time + interval '1 second' as time, p.metric, null::double precision as value\n"
                 "  from (select time, metric, lead(time) over (partition by metric order by time) as suivant from points) p,\n"
                 "       resolution\n"
                 "  where p.suivant - p.time > resolution.trou)\n"
                 "select * from points\nunion all\nselect * from trous\norder by 2, 1", "table")],
          ts_def, ts_opts, repeat="grandeur", repeatDirection="h", maxPerRow=2,
          overrides_minmax=True,
          transformations=[{"id": "partitionByValues",
                             "options": {"fields": ["metric"], "keepFields": False}}],
          description="Jusqu'à 7 jours : chaque relevé. Jusqu'à 90 jours : moyenne horaire. Au-delà : moyenne journalière. "
                      "En vue agrégée, minimum et maximum de la tranche en pointillés."),
  panneau("state-timeline", "Alimentation", 0, 12, 24, 4,
          [cible("select " + T + " as time, " + CARTE + " as metric,\n"
                 "  case when r.secteur then 1 else 0 end as \"Value\"\n"
                 "from " + JOIN + "\n"
                 "where r.appareil in ($carte) and r.secteur is not null and $__timeFilter(" + T + ")\norder by 2, 1", "table")],
          {**alim, "custom": {"fillOpacity": 80, "lineWidth": 0}},
          {"mergeValues": True, "showValue": "never", "alignValue": "left", "rowHeight": 0.8,
           "legend": {"showLegend": False}},
          transformations=[{"id": "partitionByValues", "options": {"fields": ["metric"], "keepFields": False}}]),
  panneau("table", "Derniers relevés", 0, 16, 24, 9,
          [cible("select " + T + " as \"heure\", " + CARTE + " as \"carte\", r.releve_id as \"n°\", r.source,\n"
                 "  case when r.secteur then 'secteur' else 'batterie' end as \"alim.\",\n"
                 "  r.valeurs::text as \"valeurs\", r.recu_le as \"reçu le\"\n"
                 "from " + JOIN + "\nwhere r.appareil in ($carte) and $__timeFilter(" + T + ")\n"
                 "order by 1 desc\nlimit 200", "table")],
          None, {"showHeader": True, "cellHeight": "sm", "footer": {"show": False}}),
  panneau("table", "Configuration publiée (démarrages, changements, battement quotidien)", 0, 25, 24, 8,
          [cible("select k.recu_le as \"reçu le\", coalesce(nullif(k.config->>'nom', ''), k.appareil) as \"carte\",\n"
                 "  k.evenement as \"événement\", k.config->>'cause' as \"cause\", k.config->>'firmware' as \"firmware\",\n"
                 "  k.config->>'comm' as \"comm.\", (k.config->>'releve_s')::int / 60 as \"relevé (min)\",\n"
                 "  round((k.config->'etat'->>'vbat_mv')::numeric / 1000, 2) as \"LiPo (V)\",\n"
                 "  case (k.config->'etat'->>'secteur')::boolean when true then 'secteur' when false then 'batterie' end as \"alim.\",\n"
                 "  (k.config->'etat'->>'wifi_rssi')::int as \"Wi-Fi (dBm)\",\n"
                 "  (k.config->'etat'->>'temp_puce_c')::numeric as \"puce (°C)\",\n"
                 "  (k.config->'etat'->>'lora_rssi')::numeric as \"LoRa (dBm)\", k.source as \"voie\",\n"
                 "  (select string_agg(e.key || ' ×' || (e.value->>'pente') || ' ' || (e.value->>'decalage'), ', ' order by e.key)\n"
                 "     from jsonb_each(k.config->'etalonnage') e\n"
                 "    where (e.value->>'pente')::float <> 1 or (e.value->>'decalage')::float <> 0) as \"étalonnage (≠ défaut)\"\n"
                 "from config k\nwhere k.appareil in ($carte) and $__timeFilter(k.recu_le)\n"
                 "order by k.recu_le desc\nlimit 100", "table")],
          None, {"showHeader": True, "cellHeight": "sm", "footer": {"show": False}}),
]

# Nuits à Paris (coucher → lever suivant), calculées à la volée (équation du lever du soleil, précision
# ~1 min) : rien n'est stocké ni téléchargé. Une annotation avec fin = une bande sombre sur les courbes.
# Jours calculés jusqu'au lendemain de la fin de plage : la nuit en cours a besoin du lever de demain.
LAT, LON = 48.8566, 2.3522
NUITS = ("with jours as (\n"
         "  select j::date as jour,\n"
         "         extract(epoch from j::date + time '12:00') / 86400 + 2440587.5 - 2451545.0 - " + str(LON) + " / 360 as js\n"
         "  from generate_series($__timeFrom()::timestamptz - interval '1 day', $__timeTo()::timestamptz + interval '1 day', interval '1 day') j),\n"
         "anomalie as (select jour, js, 357.5291 + 0.98560028 * js as m from jours),\n"
         "ecliptique as (\n"
         "  select jour, js, m, m + 1.9148 * sind(m) + 0.02 * sind(2 * m) + 0.0003 * sind(3 * m) + 282.9372 as l\n"
         "  from anomalie),\n"
         "transit as (\n"
         "  select jour, 2451545.0 + js + 0.0053 * sind(m) - 0.0069 * sind(2 * l) as jt,\n"
         "         asind(sind(l) * sind(23.4397)) as decl from ecliptique),\n"
         "soleil as (\n"
         "  select jour, to_timestamp((jt - w / 360 - 2440587.5) * 86400) as lever,\n"
         "         to_timestamp((jt + w / 360 - 2440587.5) * 86400) as coucher\n"
         "  from (select jour, jt, acosd((sind(-0.833) - sind(" + str(LAT) + ") * sind(decl))\n"
         "                              / (cosd(" + str(LAT) + ") * cosd(decl))) as w from transit) t),\n"
         "nuits as (select coucher, lead(lever) over (order by jour) as lever from soleil)\n"
         "select coucher as time, lever as timeend,\n"
         "  'Nuit à Paris : coucher ' || to_char(coucher at time zone 'Europe/Paris', 'HH24:MI')\n"
         "  || ', lever ' || to_char(lever at time zone 'Europe/Paris', 'HH24:MI') as text\n"
         "from nuits where lever is not null")

ANNOT = ("select recu_le as time, coalesce(nullif(config->>'nom', ''), appareil) || ' : ' || evenement as text\n"
         "from config\nwhere appareil in ($carte) and evenement <> 'periodique' and $__timeFilter(recu_le)")
# Cartes caravane seulement (n° de série = MAC, 12 hexa) : la base contient aussi d'autres appareils
var_carte = ("select coalesce(nom, appareil) as __text, appareil as __value from appareils\n"
             "where appareil ~ '^[0-9A-F]{12}$' order by 1")
# Grandeurs vues récemment pour les cartes choisies (y compris celles d'un 2e capteur,
# « Température (frigo) »), dans l'ordre du catalogue
var_grandeur = ("select __text, __value from (\n"
                "  select distinct on (s.grandeur) s.libelle || coalesce(' (' || s.unite || ')', '') as __text,\n"
                "         s.grandeur as __value, coalesce(g.ordre, 999) as ordre\n"
                "  from series s\n"
                "  left join grandeurs g on g.code = regexp_replace(s.grandeur, '_[0-9]+$', '')\n"
                "  where s.appareil in ($carte) and s.horodatage > now() - interval '90 days'\n"
                "  order by s.grandeur, s.horodatage desc) x\n"
                "order by ordre, __value")
def variable(nom, libelle, sql):
    return {"name": nom, "label": libelle, "type": "query", "datasource": DS, "query": sql, "definition": sql,
            "refresh": 1, "multi": True, "includeAll": True,
            "current": {"selected": True, "text": ["All"], "value": ["$__all"]}, "sort": 0}

tableau = {
  "__requires": [{"type": "datasource", "id": "grafana-postgresql-datasource", "name": "PostgreSQL", "version": "1.0.0"},
                 {"type": "grafana", "id": "grafana", "name": "Grafana", "version": "11.0.0"}],
  "title": "Caravane — relevés", "uid": "caravane-releves",
  "description": "Relevés des cartes caravane (dépôt alphulpin/Caravane)", "tags": ["caravane"],
  "timezone": "browser", "editable": True, "graphTooltip": 1, "refresh": "5m",
  "time": {"from": "now-2d", "to": "now"}, "schemaVersion": 39, "version": 3,
  "templating": {"list": [variable("carte", "Carte", var_carte), variable("grandeur", "Grandeur", var_grandeur)]},
  "panels": panels,
  # Changements de configuration marqués sur les courbes
  # et nuits (coucher → lever à Paris) en bandes sombres ; décochables en haut du tableau
  "annotations": {"list": [{
    "name": "Configuration", "enable": True, "iconColor": "purple", "datasource": DS,
    "target": {"refId": "Anno", "editorMode": "code", "format": "table", "rawQuery": True, "rawSql": ANNOT}}, {
    "name": "Nuit (Paris)", "enable": True, "iconColor": "#3f51b5", "datasource": DS,
    "target": {"refId": "Nuits", "editorMode": "code", "format": "table", "rawQuery": True, "rawSql": NUITS}}]},
}
json.dump(tableau, open(os.path.join(ICI, "..", "grafana", "caravane-releves.json"), "w"), ensure_ascii=False, indent=2)
requetes = [t["rawSql"] for p in panels for t in p["targets"]] + [var_carte, var_grandeur, ANNOT, NUITS]
json.dump(requetes, open("/tmp/requetes.json", "w"))
print(len(panels), "panneaux,", len(requetes), "requêtes")
