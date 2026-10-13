# CLAUDE.md — ReSkate PS4

## Projet

Portage des fonctionnalités de ReSkate (version PC : https://github.com/Dingo-Shenanigans/ReSkate)
vers skate. sur PS4 jailbreak, sous forme de plugin GoldHEN (`.prx`).
Projet de fan, non affilié à Electronic Arts ni à Full Circle. Licence : GPL-3.0 (dérivé de ReSkate).

Échanges avec moi en français. Code, noms de symboles et commentaires en anglais.

### Infos du jeu

- Title ID : `CUSA37423` (région US, éditeur `UP0006`)
- Version du jeu : **`01.29`**. On travaille maintenant uniquement sur la 1.29 : les versions 1.00 et 1.25 sont abandonnées (fichiers du jeu supprimés, `src/build/ps4-1.25/` retiré).
- Eboot de travail : `1.29/eboot.bin` (Update 1.29 déchiffrée). Adresses : `src/build/ps4-1.29/addr.h`.
- Le projet Ghidra `projects/SkatePS4.gpr` a été analysé sur l'eboot **1.25** : ses adresses ne valent pas pour la 1.29, les revérifier sur l'eboot 1.29. Les fiches `notes/re/` antérieures décrivent la 1.25 (`notes/re/00_build_identity.md`).
- Firmware console : `11.50` actuellement + GoldHEN

### Objectifs, dans l'ordre

Ne pas passer à la phase suivante tant que la précédente ne fonctionne pas sur la console.

1. **Hors ligne** : le jeu démarre et se joue sans les serveurs EA ; profil, skater et progression sauvegardés en local (`/data/ReSkate/`).
2. **Serveur custom** : connexion à ReSkateServer (réimplémentation de la couche réseau client de ReSkate, sockets classiques au lieu de Steam).
3. **Mods** : chargement de fichiers modifiés par redirection de fichiers. La fusion des mods se fait sur PC (`pc/modmerge/`), la console ne charge que le résultat.
4. **Maps custom.**

## Git

- Remote `origin` : `https://git.lbxmb.fr/interverti/orbiskate`
- Sous-module de référence : `reference/ReSkate` → `https://github.com/Dingo-Shenanigans/ReSkate`
- Ne jamais `git push` sans que je le demande explicitement.
- Ne jamais commiter de fichiers du jeu : eboot, `.prx`/`.sprx` du jeu, dumps, `.pkg`, projets Ghidra (`*.gpr`, `*.rep/`). Ils doivent rester dans `.gitignore`.

## Arborescence

```
reference/ReSkate/     # sous-module git du projet PC — LECTURE SEULE
src/plugin/            # point d'entrée du plugin GoldHEN, init, hooks
src/features/          # une fonctionnalité par dossier : offline/, profile/, net/, vfs/
src/build/ps4-<ver>/   # TOUTES les adresses, signatures et patchs liés à un eboot
pc/modmerge/           # outil PC (Linux) de fusion de mods, basé sur Engine/Vfs et Engine/Resource
notes/re/              # notes de reverse : une fiche par fonction identifiée
scripts/ghidra/        # scripts Ghidra du projet (Java, lancés depuis le Script Manager)

# Dossiers locaux, ignorés par git — ne jamais les commiter ni les modifier sans demande :
1.29/                  # eboot.bin déchiffré de l'Update 1.29
input/                 # fichiers du jeu (vide depuis l'abandon de la 1.25)
game/                  # jeu PS4 extrait (vide depuis l'abandon de 1.00/1.25)
projects/              # projet Ghidra analysé (SkatePS4.gpr + SkatePS4.rep)
tools/                 # Ghidra 11.3.2, extensions, bridge MCP et son venv
```

## Environnement Ghidra

- Ghidra **11.3.2**, Java 21 (Temurin), projet `projects/SkatePS4.gpr`.
- Extensions : GhidraOrbis (commit `040eba0`, loader `Orbis ELF`) et GhidraMCP **1.4**. Ghidra-Cpp-Class-Analyzer n'est **pas** installé (ne compile pas sur 11.x).
- Le projet est **déjà entièrement analysé** (environ 4 h 45). Ne jamais relancer d'auto-analyse complète.
- Accès via le MCP `ghidra` (bridge `tools/mcp/GhidraMCP-release-1-4/bridge_mcp_ghidra.py`, `mcp<2`). Ghidra doit être ouvert sur le projet avec GhidraMCPPlugin actif. Si le MCP ne répond pas, demande-moi de vérifier Ghidra au lieu de contourner.
- L'analyse a produit des erreurs `VarnodeContext` sur les registres XMM/ZMM : le décompilé de certaines fonctions SIMD peut être faux, à vérifier dans le désassemblage.
- GhidraMCP 1.4 ne sait pas créer de fonction : pour une ré-analyse locale, écrire un script Ghidra (Java) dans `scripts/ghidra/` et me demander de le lancer depuis le Script Manager.
- Avant de lancer un script Ghidra en headless (`tools/ghidra_11.3.2_PUBLIC/support/analyzeHeadless … -noanalysis`) sur `projects/`, demande-moi de fermer Ghidra et attends ma confirmation. Après exécution, montre-moi la sortie du script.
- Binaire PC de référence (**lecture seule, jamais copié dans le dépôt**) : `/run/media/riwen/zizicaca/bottles-data/data/bottles/bottles/ReSkate/ReSkate/Skate.exe`, SHA-256 `fbce74d5e28ef525dbba2cb4adbebc13405bdbd88f31bc940bca45e4ae88b8f9`, identique au build `20260929` (`supported_build::game_sha256`). Désassemblage avec `objdump` autorisé (image base `0x140000000`).

## Règles absolues

- **Ne jamais inventer une adresse, un offset ou une signature.** Toute adresse ajoutée dans `src/build/` vient du MCP Ghidra et a sa fiche dans `notes/re/` avec la preuve.
- **Aucune adresse dans le code des fonctionnalités.** Uniquement via `addr::<zone>::<nom>`, comme dans ReSkate.
- **Les fonctions du jeu (`local_level_request`, etc.) ne s'appellent que depuis le hook de `client_tick`, sur le thread du jeu.** Jamais depuis le thread de surveillance du plugin ni depuis `plugin_load`.
- **Vérifier les octets avant chaque hook ou patch.** Si les octets lus ne correspondent pas à ceux attendus : ne rien patcher, logger une erreur claire, continuer sans la fonctionnalité.
- **Ne jamais modifier `reference/`.**
- Demander avant de lire tout fichier en dehors du dépôt (seule exception : le `Skate.exe` de référence ci-dessus).
- Une fonctionnalité à la fois, petits commits avec des messages explicites.
- **Tu ne peux pas lancer le jeu.** Après un build, demande-moi de tester et de te coller le log ou le crash. N'affirme jamais qu'une chose fonctionne sans mon retour de test.
- Les tests se font console déconnectée du PSN. Le plugin ne doit jamais contacter les serveurs EA ou PSN.

## Différences PC → PS4 à garder en tête

- L'eboot est en x86-64 mais compilé avec Clang, convention **System V** (arguments dans `rdi, rsi, rdx, rcx, r8, r9`), pas Windows x64 (`rcx, rdx, r8, r9`) comme le `Skate.exe` de référence. Le décompilé de référence et celui de la console ne se lisent pas pareil.
- La disposition des structures et des vtables peut différer : ne jamais recopier un offset de champ depuis la référence sans le vérifier dans le décompilé console.
- Versions différentes : les adresses de référence (`Build/20260929/`) correspondent probablement au patch PC **0.32.2** (29 septembre 2026), alors que la PS4 est en **1.29**. Des fonctions ont pu changer, apparaître ou disparaître entre les deux : une correspondance introuvable peut venir de l'inlining Clang **ou** d'une différence de version, le préciser dans la fiche.
- Pas de Detours, pas de Win32, pas de Steam, pas de D3D12 : utiliser les hooks du SDK de plugins GoldHEN et les API Orbis.

## Méthode de reverse (MCP Ghidra)

Pour chaque fonction à porter :

1. Lire l'implémentation dans `reference/ReSkate/Extension/` et `Engine/Game/`, et l'entrée `addr::` correspondante dans `reference/ReSkate/Engine/Game/Build/20260929/` (namespace `addr = game::build::v20260929`, build Steam `25414733`).
2. Repérer ce qui est stable entre plateformes : strings, noms de types Frostbite (EBX), constantes, hashes, ordre des appels.
3. Retrouver la fonction équivalente dans l'eboot via le MCP Ghidra (strings, xrefs, décompilé).
4. La renommer dans Ghidra avec le préfixe `rs_` et ajouter en commentaire l'entrée `addr::` de référence.
5. Créer la fiche `notes/re/<zone>_<nom>.md` : adresse, 16 premiers octets attendus, preuve, niveau de confiance (`à vérifier` / `probable` / `sûr` / `validé console`). `validé console` est réservé aux adresses testées sur la PS4 : rien ne peut l'obtenir sans mon retour de test.
6. Seulement ensuite, l'ajouter dans `src/build/ps4-<ver>/`. Une adresse `à vérifier` n'est jamais patchée sans test validé.

Ne jamais lancer de ré-analyse complète du programme dans Ghidra. Pour une fonction mal analysée, une ré-analyse locale (désassembler ou créer la fonction à l'adresse) est acceptable, en me le signalant.

## Build

**Compilation de référence : la CI Forgejo** (`.forgejo/workflows/build.yml`, `runs-on: docker`,
conteneur `catthehacker/ubuntu:act-24.04`), déclenchée sur push et pull request vers `main`.
Étapes : `apt-get install clang-18 lld-18`, `scripts/ci/setup-toolchain.sh`, puis `make CC=clang-18 LD_LLD=ld.lld-18`.
Artefact : **`reskate_ps4`** (contient `reskate_ps4.prx`), à télécharger depuis la page du run :
`https://git.lbxmb.fr/interverti/orbiskate/actions` → run → *Artifacts*.
Rien n'est installé sur ma machine : ne pas proposer d'installation système.

Dépendances épinglées (installées dans `tools/`, ignoré par git, par `scripts/ci/setup-toolchain.sh`) :
- OpenOrbis PS4 Toolchain `v0.5.4` (`toolchain-llvm-18.tar.gz`, SHA-256 `3c7cd5bb593ca74fa1c13fd59f3938dc0fc07985167f7275063019e63abe4526`) ;
- GoldHEN Plugins SDK, commit `bcea3c7` (MIT).

```bash
bash scripts/ci/setup-toolchain.sh   # idempotent, même script en CI et en local
make                                 # produit build/reskate_ps4.prx (CC=clang-18 par défaut, LD_LLD=ld.lld)
make clean
```

## Déploiement et logs

Variable d'environnement : `PS4_IP` (IP de la console).

- FTP GoldHEN, port `2121`.
- Plugin copié dans `/data/GoldHEN/plugins/reskate_ps4.prx`.
- Déclaré dans `/data/GoldHEN/plugins.ini` sous la section du Title ID :
  ```ini
  [CUSA37423]
  /data/GoldHEN/plugins/reskate_ps4.prx
  ```
- Logs : klog GoldHEN, `nc $PS4_IP 3232` (port à confirmer).

```bash
make deploy          # envoie le .prx par FTP (à écrire dans le Makefile)
```
