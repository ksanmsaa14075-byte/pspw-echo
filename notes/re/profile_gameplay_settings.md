# Réglages de gameplay appliqués (1.29) — confiance `à vérifier` (non testé sur console)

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
- Pas de détection d'édition joueur (clés d'expression et layouts de ReSkate non vérifiés sur PS4) : un changement vu pendant que
  le monde est chargé depuis plus de 10 s (`GAMEPLAY_SETTLE_MS`) est enregistré, un changement plus tôt (initialisation du jeu)
  est annulé en réécrivant la valeur sauvegardée dans le nœud. **Heuristique**.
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
