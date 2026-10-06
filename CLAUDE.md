# CLAUDE.md — ReSkate PS4

## Projet

Portage des fonctionnalités de ReSkate (version PC : https://github.com/Dingo-Shenanigans/ReSkate)
vers skate. sur PS4 jailbreak, sous forme de plugin GoldHEN (`.prx`).
Projet de fan, non affilié à Electronic Arts ni à Full Circle. Licence : GPL-3.0 (dérivé de ReSkate).

Échanges avec moi en français. Code, noms de symboles et commentaires en anglais.

### Infos du jeu (à remplir)

- Title ID : `CUSAxxxxx`
- Version du jeu : `x.xx`
- Firmware console : `x.xx` + GoldHEN `x.x`

### Objectifs, dans l'ordre

Ne pas passer à la phase suivante tant que la précédente ne fonctionne pas sur la console.

1. **Hors ligne** : le jeu démarre et se joue sans les serveurs EA ; profil, skater et progression sauvegardés en local (`/data/ReSkate/`).
2. **Serveur custom** : connexion à ReSkateServer (réimplémentation de la couche réseau client de ReSkate, sockets classiques au lieu de Steam).
3. **Mods** : chargement de fichiers modifiés par redirection de fichiers. La fusion des mods se fait sur PC (`tools/modmerge/`), la console ne charge que le résultat.
4. **Maps custom.**

## Git

- Remote `origin` : `https://git.lbxmb.fr/interverti/reskate-ps4`
- Sous-module de référence : `reference/ReSkate` → `https://github.com/Dingo-Shenanigans/ReSkate`
- Ne jamais `git push` sans que je le demande explicitement.
- Ne jamais commiter de fichiers du jeu : eboot, `.prx`/`.sprx` du jeu, dumps, `.pkg`, projets Ghidra (`*.gpr`, `*.rep/`). Ils doivent rester dans `.gitignore`.

## Arborescence

```
reference/ReSkate/     # sous-module git du projet PC — LECTURE SEULE
src/plugin/            # point d'entrée du plugin GoldHEN, init, hooks
src/features/          # une fonctionnalité par dossier : offline/, profile/, net/, vfs/
src/build/ps4-<ver>/   # TOUTES les adresses, signatures et patchs liés à un eboot
tools/modmerge/        # outil PC (Linux) de fusion de mods, basé sur Engine/Vfs et Engine/Resource
notes/re/              # notes de reverse : une fiche par fonction identifiée
```

## Règles absolues

- **Ne jamais inventer une adresse, un offset ou une signature.** Toute adresse ajoutée dans `src/build/` vient du MCP Ghidra et a sa fiche dans `notes/re/` avec la preuve.
- **Aucune adresse dans le code des fonctionnalités.** Uniquement via `addr::<zone>::<nom>`, comme dans ReSkate.
- **Vérifier les octets avant chaque hook ou patch.** Si les octets lus ne correspondent pas à ceux attendus : ne rien patcher, logger une erreur claire, continuer sans la fonctionnalité.
- **Ne jamais modifier `reference/`.**
- Une fonctionnalité à la fois, petits commits avec des messages explicites.
- **Tu ne peux pas lancer le jeu.** Après un build, demande-moi de tester et de te coller le log ou le crash. N'affirme jamais qu'une chose fonctionne sans mon retour de test.
- Les tests se font console déconnectée du PSN. Le plugin ne doit jamais contacter les serveurs EA ou PSN.

## Différences PC → PS4 à garder en tête

- L'eboot est en x86-64 mais compilé avec Clang, convention **System V** (arguments dans `rdi, rsi, rdx, rcx, r8, r9`), pas Windows x64 (`rcx, rdx, r8, r9`) comme le `Skate.exe` de référence. Le décompilé de référence et celui de la console ne se lisent pas pareil.
- La disposition des structures et des vtables peut différer : ne jamais recopier un offset de champ depuis la référence sans le vérifier dans le décompilé console.
- Pas de Detours, pas de Win32, pas de Steam, pas de D3D12 : utiliser les hooks du SDK de plugins GoldHEN et les API Orbis.

## Méthode de reverse (MCP Ghidra)

Pour chaque fonction à porter :

1. Lire l'implémentation dans `reference/ReSkate/Extension/` et `Engine/Game/`, et l'entrée `addr::` correspondante dans `reference/ReSkate/Engine/Game/Build/25414733/`.
2. Repérer ce qui est stable entre plateformes : strings, noms de types Frostbite (EBX), constantes, hashes, ordre des appels.
3. Retrouver la fonction équivalente dans l'eboot via le MCP Ghidra (strings, xrefs, décompilé).
4. La renommer dans Ghidra avec le préfixe `rs_` et ajouter en commentaire l'entrée `addr::` de référence.
5. Créer la fiche `notes/re/<zone>_<nom>.md` : adresse, 16 premiers octets attendus, preuve, niveau de confiance (`sûr` / `probable` / `à vérifier`).
6. Seulement ensuite, l'ajouter dans `src/build/ps4-<ver>/`. Une adresse `à vérifier` n'est jamais patchée sans test validé.

Ne jamais lancer de ré-analyse complète du programme dans Ghidra : le projet est déjà analysé.

## Build

```bash
export OO_PS4_TOOLCHAIN=/opt/OpenOrbis/PS4Toolchain   # à adapter
make                 # produit build/reskate_ps4.prx
make clean
```

## Déploiement et logs

Variable d'environnement : `PS4_IP` (IP de la console).

- FTP GoldHEN, port `2121`.
- Plugin copié dans `/data/GoldHEN/plugins/reskate_ps4.prx`.
- Déclaré dans `/data/GoldHEN/plugins.ini` sous la section du Title ID :
  ```ini
  [CUSAxxxxx]
  /data/GoldHEN/plugins/reskate_ps4.prx
  ```
- Logs : klog GoldHEN, `nc $PS4_IP 3232` (port à confirmer).

```bash
make deploy          # envoie le .prx par FTP (à écrire dans le Makefile)
```
