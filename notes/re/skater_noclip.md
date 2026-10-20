# Skater noclip and load screen exit (1.29)

Confiance : **à vérifier** (adresses et octets relus dans `eboot_129.i64` le 2026-10-20, jamais testés sur console).
Origine : travail de Ex (archive `orbiskaterepo.rar`), sans fiche d'origine ; les tables d'octets de Ex étaient tronquées ou fausses
au-delà du 17e octet, remplacées par les 32 octets lus dans IDA.

| site | offset (IDA - 0x400000) | 16 premiers octets |
|---|---|---|
| `load_screen_exit` (RimeLoadScreen exit) | `0x7a29210` | `55 48 89 e5 41 57 41 56 41 55 41 54 53 48 83 ec` |
| `physics_core_step` | `0x822fd90` | `55 48 89 e5 41 56 53 48 89 fb 48 8b bf 20 04 00` |
| `physics_update` | `0x8230660` | `55 48 89 e5 41 56 53 48 89 fb 48 8b bf b0 03 00` |
| `skater_motion` | `0x82581d0` | `55 48 89 e5 41 57 41 56 41 54 53 48 81 ec a0 00` |

Hooks : `probe_load_screen_exit` (observation seule), `noclip_hooks` (désactivés par défaut). Le vol (`noclip`) ne s'arme que par un menu,
qui n'existe pas encore (l'overlay ImGui de Ex dépendait du SDK officiel et n'est pas repris).
Les offsets de champs de `noclip.c` (core +0x430/+0x438/+0x3c0, rig +0x4640...) viennent de Ex et ne sont pas revérifiés.
