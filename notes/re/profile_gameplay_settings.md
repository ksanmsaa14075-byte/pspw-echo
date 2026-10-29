# Réglages de gameplay appliqués (1.29) — confiance `validé console` pour le getter bool, la recherche du composant et la détection menu (test 2026-10-29), `probable` pour les getters entier / nombre

- Référence : `Extension/Settings/local_gameplay_settings.cpp` (`gameplay_get_bool/number/integer`), `profile.h`
  `gameplay_get_*_contract` (PC `0x804f60`, `0x804fb0`, `0x805000`).
- Plugin : `src/features/profile/gameplay_settings.c` (`local_gameplay_settings=1`), table `save_db_native.c` (location 3).
- Outil : IDA 9.4, `tools/ida/eboot_129.i64` (offset `addr.h` = ea IDA − `0x400000`).

## Fonctions

| IDA ea | `addr.h` | Rôle | Preuve |
|---|---|---|---|
| `0x24e84a0` | `0x20e84a0` | getter bool, carte à `comp+0x50` (racine `+0x60`) | même algorithme que PC `0x804f60` : `[ref]&~4`, index `[asset+0x70]`, descente d'arbre, octet à `nœud+0x24` |
| `0x24e8500` | `0x20e8500` | getter entier, carte `comp+0x80` (racine `+0x90`) | idem PC `0x805000`, `int32` à `nœud+0x24` |
| `0x24e8560` | `0x20e8560` | getter nombre (float, xmm0), carte `comp+0xb0` (racine `+0xc0`) | idem PC `0x804fb0` |
| `0x24e8000` | — | destructeur du composant (vtable `off_BE042A8`) | détruit 9 cartes à `+0x20,+0x50,+0x80,+0xb0,+0xe0,+0x110,+0x140,+0x170,+0x1a0` |

Octets attendus (32) : voir les entrées `gameplay_get_*` de `ADDR_SITES`.

## Écarts avec ReSkate

- Les setters (`set_bool`, `set_integer`, `set_number`, `set_string`) **ne sont pas des fonctions** sur PS4 : introuvables, sans doute
  inlinés. Les natives d'expression autour de `0x25450e0..0x2545cc0` écrivent la carte `comp+0x20` (cache « en attente » de
  l'interface, non prouvé).
- Détection d'édition joueur de ReSkate (`gameplay_expression_kind` 1 : 5 clés d'expression + layout 10 u32, lus en
  `[vm+0x30]`/`[vm+0x38]`/`+0x10`/`+0x20`, mêmes offsets que `profile_onboarding_starter.md`). Les setters n'étant pas
  accrochables, un changement relevé par le tick est au joueur si une de ces expressions a tourné dans les 2 s
  (`GAMEPLAY_EDIT_WINDOW_MS`) ; sinon il est annulé (valeur sauvegardée réécrite dans le nœud), comme les écritures non-joueur
  de ReSkate. Clés et layouts **à vérifier** sur PS4 (données du jeu) : le log signale chaque clé vue et si son layout correspond.
- Les getters sont remplacés entièrement (12 octets `movabs rax; jmp rax`), leur début contient des `jz` courts : pas de trampoline.
- Le nom du réglage est lu en `[asset+0x60]` (offset de ReSkate, **non vérifié** PS4) : le plugin le valide à l'exécution et logue
  les 60 premiers noms (`gameplay settings: kind … name …`) ou un dump de l'asset si illisible.
- Chaînes non gérées.

## Console test 1 (2026-10-29, lu dans le log)

- Les 3 getters sont remplacés (octets OK). Un seul réglage est lu par eux pendant toute la session : `DefaultStanceIsGoofy`
  (bool, index `2815674626`, à +154 s, à l'ouverture des réglages). Le nom en `[asset+0x60]` est donc **bon**.
- Aucun `saved` : la valeur appliquée ne repasse plus par le getter après le changement. Le plugin la relit donc à chaque tick
  (`gameplay_settings_tick`) via le composant trouvé par la table des « realms » (`sub_25467B0` / `sub_25D2AC0` : clé
  `-1089497207`, entité + `[0xc665558]`, drapeau `+0x238`) et enregistre aussi `#index:<nom>` pour retrouver l'index au démarrage.
  Cette recherche du composant est `à vérifier` : le log compare le composant trouvé et celui vu par un getter.

## Console test 3 (2026-10-29, `31d83ef`)

- Lu dans le log : `known from the save` au boot, `restored (first read)` puis `restored (changed by the game)` au changement de zone ;
  l'expression `0x6777763e` tourne avec le layout de ReSkate (`matches ReSkate`).
- Retour joueur : posture regular gardée après relance et changement de zone, pied gauche devant en jeu.

## Console test 5 (2026-10-29, `b82fc19`)

- Lu : `egf_invertxaonboard` / `egf_invertxaoffboard` enregistrés (`first read`), puis restaurés à Summer Camp (valeur appliquée).
- Retour joueur : l'écran Commandes affiche quand même « Oui ». Déduit : l'écran lit la carte bool `comp+0x20` (natives
  `0x25450e0` lecture, `0x2545230` écriture : racine `+0x30`, clé `nœud+0x20`, octet `nœud+0x24`), que le jeu remet aussi par défaut.
  Le plugin la remet maintenant sur la valeur sauvegardée hors action de menu (`à vérifier`). Cartes « en attente » entier/nombre
  non identifiées.

## Setters = expression natives (2026-10-29, IDA)

Les natives d'expression `0x2545000..0x2547300` vont par paires get/set sur les 9 cartes du composant (destructeur `0x24e8000` :
types d'arbre `sub_24F6DF0` bool, `D90` entier, `D30` nombre, `C70` chaîne). Chaque native retrouve le composant par la table des
realms (clé `-1089497207`), fait la recherche par `[asset+0x70]` puis, si la clé manque, l'insère par l'aide de la carte, et écrit
`nœud+0x24`.

| Carte | get (IDA) | set (IDA) | aide d'insertion |
|---|---|---|---|
| `+0x20` bool (écran) | `0x25450e0` | `0x2545230` | `0x250c9a0` |
| `+0x50` bool appliqué | `0x2545380` | `0x25454d0` (`addr.h` `0x21454d0`) | `0x250c9a0` (`0x210c9a0`) |
| `+0x80` entier | `0x2545620` | `0x2545760` (`0x2145760`) | `0x250cbb0` (`0x210cbb0`) |
| `+0xb0` nombre | `0x25458b0` | `0x25459f0` (`0x21459f0`) | `0x250cdc0` (`0x210cdc0`) |
| `+0xe0` chaîne | `0x2545b50` | `0x2545cc0` | `0x2509060` |
| `+0x110/+0x140/+0x170/+0x1a0` | `0x2546e00/2546f70/25470d0/2547240` | `0x2546890/25469e0/2546b30/2546c90` | idem par type |

Ce sont les `gameplay_set_*` de ReSkate (PC : `set_number` est justement le « wrapper d'expression »). Le plugin remplace les 3 set
appliqués (bool, entier, nombre) en entier (charge RIP-relative à +13, pas de trampoline) et refait l'écriture du jeu via son aide
d'insertion : écriture joueur → enregistrée, autre écriture → remplacée par la valeur sauvegardée. Détection joueur : expression
de menu en cours sur le thread (`expression_slot`) ou vue dans les 2 s. `à vérifier` sur console. Chaînes non portées.

Options natives du groupe 0 (LocalPerDevice, caméra) : maintenant enregistrées (location 0) quand l'écriture vient du menu.

## Console test 6 (2026-10-29, `24fe7e4`) — setters `validé console`

- Lu : sites `gameplay_set_*` et `gameplay_map_insert_*` OK ; au chargement, `game write 1.000 replaced by the saved 0.000` pour la
  posture et les deux échanges Carré/Croix ; changements du menu `set by the settings menu, saved` ; `shown value put back`.
- Retour joueur : « ça m'a l'air bon ». Aucune option du groupe 0 enregistrée dans ce log (caméra non changée ou non détectée).
