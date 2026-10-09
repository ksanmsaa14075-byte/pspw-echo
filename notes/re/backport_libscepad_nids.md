# Backport 9.00 : NID libScePad manquants (fCWdlnmB1Ks, oARLr0ca9N8)

Source : `work/backport/missing_public.json` (palier 9.00, 2 NID, libScePad, importés par `eboot.bin`).
Date : 2026-10-08. Méthode : xrefs MCP Ghidra, lecture seule. Confiance : **probable** (pas de nom de fonction confirmé).

## Adresses (Ghidra, base 0x1000000)

| NID | Stub PLT | Slot GOT | Écrivain du slot |
|---|---|---|---|
| fCWdlnmB1Ks | 0x0ad909f0 | 0x0d003050 | — |
| oARLr0ca9N8 | 0x0ad90950 | 0x0d003058 | FUN_010aa360 : `MOV dword ptr [0x0d003058],0x0` à 0x010ac909 (init de champ, **pas** un résolveur GOT) |

Appelants :
- 0x0ad909f0 : appelé depuis FUN_06d79cc0 (0x06d79cc0, vérifié) à 0x06d7a168.
- 0x0ad90950 : appelé depuis FUN_06d79cc0 à 0x06d7a186.

## Rôle (preuve : décompilé FUN_06d79cc0)

FUN_06d79cc0 = init contrôleur `[InputMan] EAController` (PS4 controller). Après `scePadGetControllerInformation` :
- `fCWdlnmB1Ks(handle, &flag)` : si retour 0 et flag ≠ 0 → type contrôleur = 0x1e ;
- `oARLr0ca9N8(handle, &flag)` : si retour 0 et flag ≠ 0 → type contrôleur = 0x1d (PSVita).
- Le type alimente le `switch` (3 = PS4, 4 = PS5, 0x18 = wheel, 0x1d = Vita, 0x1e = autre).

Donc : détection de type de manette. Ce n'est pas le chemin hors ligne du profil.

## Ce qui reste à faire
- Trouver le nom réel des deux fonctions (Ghidra les affiche comme NID brut) : `scePadIs...`, à confirmer dans ps4libdoc (branche 9.00).
- **Correction (2026-10-09, validé console 11.50)** : `fCWdlnmB1Ks` n'est **pas résolu en 11.50** et son appel plante le jeu (`PRX_NOT_RESOLVED_FUNCTION`, thread `Job0`, `BrF 0x0a1909f0` = stub, retour `0x617a16d` dans `FUN_06d79cc0`). Le stub (`ff 25 0a bb c8 01`) est remplacé par `mov eax,-1 ; ret` dans `scripts/backport/backport.py` et le jeu tourne (retour utilisateur). Mon hypothèse précédente « pas de crash » était fausse. `oARLr0ca9N8` : stub patché aussi, non prouvé manquant.
- FUN_010aa360 (0x010aa360-0x010ae1cd) : dump headless 0x010ac7c0-0x010aca40 (scripts/ghidra/RsDumpRange.java, lecture seule, Ghidra fermé). Séquence répétée : init d'un objet global (0x0d003020, 0x0d003090, 0x0d003120, 0x0d0030b0), insertion dans une liste chaînée (tête 0x0d3b6d88), appel 0x0ad8e820. Ce 0x0d003058 est un champ d'objet global, pas une cible d'import. Le « slot GOT » de la version précédente était faux.
- Lié au dump : 0x0d003050 (fCWdlnmB1Ks) est aussi dans la zone de ce même objet 0x0d003020, son appelant n'a pas été vérifié.

Aucune adresse à patcher. Pas de `src/build/` pour ces entrées.
