# Processeur de node de streaming texture et sonde du livelock de flux

## Contexte (le blocage, lu dans crash8.log, Skate3Improved, 2026-11-27)

Le crash de rendu est résolu (`render_null_sub`, voir [[render_resource_lookup]]) : la carte charge jusqu'au jeu
(client state 13, ~30 fps). Le blocage restant n'est plus le rendu : le watchdog de frame du jeu finit par trapper
(`crash: hang watchdog`). Le dump de tous les threads (crash8.log) montre un seul thread actif dans le module :

```
crash: hang watchdog, suspect thread 0x30802 'Job0' (pthread 0x880f50440)
hang backtrace: thread 0x880f50440 '(suspect)' rip 0x800002bac ...   (Job0 garé, attend un verrou)
hang backtrace: thread 0x880f50d40 'Job2' rip e+0x78f5972 ... calls e+0x748d8d1 e+0x748d3d5 e+0x74b5811 e+0x74b8cf6 ...
```

`e+0x74b5811` = `rs_stream_texture_node+0x401` : **Job2 est dans `rs_stream_texture_node`** au moment du trap. Job2
détient le verrou du gestionnaire de flux (`a1+896`), Job0 l'attend, le budget du watchdog explose. Ce n'est pas un
interblocage d'ordre de verrous mais un verrou **tenu trop longtemps** : Job2 retraite sans fin un node dont la
ressource ne devient jamais résidente (chunk de géométrie/mip absent probable).

## IDA (1.29)

| IDA | offset (addr.h) | nom | 16 premiers octets | rôle | confiance |
|---|---|---|---|---|---|
| `0x78B5410` | `0x74b5410` | `rs_stream_texture_node` | `55 48 89 e5 41 57 41 56 41 55 41 54 53 48 81 ec` | traite un node de streaming texture, renvoie 0 quand non résident (node re-enfilé) | sûr |

Pas d'équivalent `addr::` ReSkate (le PC a toutes ses ressources, ce chemin n'y bloque pas).

Disposition lue dans le décompilé de `rs_stream_texture_node(a1=gestionnaire, a2=index node, …)` :
- node = `a1 + 88*a2 + 164968` (0x28468) ;
- pointeur ressource = `*(node + 16)` (node+16, soit `a1 + 88*a2 + 164984`, 0x28478) ;
- octet drapeau à `node + 15` (0x28477) : bit de signe <0 → l'autre classe (`sub_78B58F0`), >=0 → ce processeur ;
- renvoie 0 quand la ressource n'est pas résidente → le node est retraité au tour suivant.

Prologue (confirmé par les octets) : `push rbp; mov rbp,rsp; push r15..r12; push rbx; sub rsp,0x88` = **20 octets**,
sans usage RIP ; l'instruction suivante `48 8b 05 <rel32>` (chargement du canari, RIP-relatif) ne doit pas être
déplacée. Displaced = 20 octets exactement.

## Sonde (`stream_probe`, `src/features/render/stream_node_probe.c`, off par défaut)

Hooke `rs_stream_texture_node` (site addr.h `stream_texture_node`), le transmet inchangé, et compte les appels par
pointeur ressource dans une table à adressage ouvert (4096 entrées). En frame saine chaque node est touché ~1 fois ;
dans la frame bloquée un seul node est retraité des millions de fois pendant que les autres s'arrêtent. Au trap du
watchdog, `crash.c` appelle `stream_probe_dump()` qui logge les plus hauts compteurs : la ressource en tête est le
livelocker. Pour la #1, il dump aussi les 64 premiers octets de l'objet ressource (vtable + GUID de chunk éventuel à
recouper avec `merge_drops.log`).

Armer : `set stream_probe 1` dans la console dev, puis rejouer jusqu'au blocage.

Objectif : nommer la ressource (classe par la vtable, chunk par le GUID) pour corriger le merge à la source — garder
son chunk manquant comme la récupération de chunks de texture/MeshSet existante ([[render_resource_lookup]]).

## À valider sur console

Rien n'est encore testé : la sonde est posée mais `stream_probe` est à 0 par défaut. `à vérifier` tant que je n'ai
pas le log d'un blocage sonde armée.

## Retrait (2026-12-13)

Sonde supprimée du plugin (`stream_node_probe.c`, clé `stream_probe`, entrée `stream_texture_node` de `addr.h`). Le
blocage qu'elle devait nommer est réglé par `chunk_guid_guard` (validé console le 2026-11-28). Restée armée dans
menu.ini, elle coûtait 2 `readable()` (appels système) par nœud traité : sur San Van, 21 mises à jour client par
seconde au lieu de 30 (HUD de perf), 30/s une fois désarmée. Adresse et octets ci-dessus gardés pour mémoire.
