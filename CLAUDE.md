# CLAUDE.md — OrbiSkate

## Projet

Portage des fonctionnalités de ReSkate (version PC : https://github.com/Dingo-Shenanigans/ReSkate)
vers skate. sur PS4 jailbreak, sous forme de plugin GoldHEN (`.prx`).
Projet de fan, non affilié à Electronic Arts ni à Full Circle. Licence : GPL-3.0 (dérivé de ReSkate).

Échanges avec moi en français. Code, noms de symboles et commentaires en anglais.

### Infos du jeu

- Title ID : `CUSA37423` (région US, éditeur `UP0006`)
- Versions du jeu prises en charge, choisies au build (`make GAME_VER=…`) :
  - **`1.29`** : la seule version stable et bien prise en charge (build par défaut). Adresses : `src/build/ps4-1.29/addr.h`.
  - **`1.30`** : cassée. Eboot de travail : `1.30/eboot.bin` (Update 1.30 déchiffrée). Adresses : `src/build/ps4-1.30/addr.h`.
  - **`1.25`** : plus développée, peut être instable (son `addr.h` date d'avant la refonte 1.29). Adresses : `src/build/ps4-1.25/addr.h`.
    Les fonctionnalités sans adresse 1.25 (challenges, `replay_onboarding`, hook `models_publish`) sont exclues à la compilation.
- Le code propre à une version se fait par `#if defined(PS4_VERSION_125|130)` (1.29 par défaut) ou `#if defined(ADDR_…)` dans `src/plugin/main.c`.
- **On travaille sur la 1.29.** Les fiches de `notes/re/` donnent des adresses 1.29 (sauf mention 1.25). `notes/re/00_port_130.md` ne sert qu'à la 1.30.
- L'étape 3b des challenges (`local_challenges`) est bloquée en 1.30 : les types reflétés ActivityData et Criterion ont changé (voir `00_port_130.md`).
- Firmware console : `11.50` actuellement + GoldHEN

### Objectifs

La phase 1 fonctionne sur la console. Les phases 2 (en ligne), 3 (mods) et 4 (maps custom) sont en cours en parallèle ;
dans chacune, une étape n'est validée qu'après test sur la console.

1. **Hors ligne** : le jeu démarre et se joue sans les serveurs EA ; profil, skater et progression sauvegardés en local (`/data/OrbiSkate/`).
2. **Serveur custom** : connexion à ReSkateServer (réimplémentation de la couche réseau client de ReSkate, sockets classiques au lieu de Steam).
3. **Mods** : chargement de fichiers modifiés par redirection de fichiers. La fusion des mods se fait dans le plugin (`src/modmerge/`, port du merge ReSkate), qui décode les données du jeu avec l'Oodle de l'eboot et écrit des blocs CAS non compressés ; le launcher ne fait que télécharger et ranger les mods.
4. **Maps custom.**

## Git

- Remote `origin` : `https://git.lbxmb.fr/interverti/orbiskate`
- Sous-module de référence : `reference/ReSkate` → `https://github.com/Dingo-Shenanigans/ReSkate`
- Dépôt public des fichiers hors `.prx` : `https://git.lbxmb.fr/interverti/orbiskate-assets` (icône de notification,
  `challenges.json`, `cosmetics.json`, `travel/`, binaire du backend). Le plugin les télécharge (`RS_ASSETS_URL`,
  `src/core/download.h`).
- Le canal de mise à jour du plugin vit dans les **releases** de ce dépôt, jamais dans l'arbre ni dans les assets : le
  workflow de release remplit la release du tag fixe `update` avec `updates.txt` (URL compilée, `RS_UPDATE_CHANNEL_URL`),
  qui nomme le `.prx` de la release `v<version>`, elle figée. Rien de tout ça n'est commité.
- Autorisation permanente : après chaque commit de correctif ou de fonctionnalité, `git push origin main`, puis attendre la CI
  et déployer l'artefact sur la console (`scripts/wait_ci_deploy.sh <sha court>`), sans demander.
  Jamais de push forcé, jamais vers une autre branche ou un autre remote sans demande.
- Ne jamais commiter de fichiers du jeu : eboot, `.prx`/`.sprx` du jeu, dumps, `.pkg`, bases IDA (`*.i64`, `*.idb`). Ils doivent rester dans `.gitignore`.

## Arborescence

```
reference/ReSkate/     # sous-module git du projet PC — LECTURE SEULE
src/plugin/            # point d'entrée du plugin GoldHEN (plugin_load, ordre d'init)
src/core/              # log, config RS_CONFIG, lectures mémoire, sites/patchs/hooks ; common.h inclus partout
src/runtime/           # client_tick, requêtes de niveau, menu (session join), hooks d'expressions, diagnostics
src/features/          # une zone par dossier : boot/, profile/ (dont save_db*.c, une table par fichier), progression/
src/build/ps4-<ver>/   # TOUTES les adresses, signatures et patchs liés à un eboot
backend/               # serveur en ligne (Go) : comptes, sessions, relais UDP ; egg Pterodactyl/Calagopus ; voir backend/README.md
src/modmerge/          # fusion de mods dans le plugin (port de Engine/Vfs et Engine/Resource), compilée en C++20 avec exceptions
notes/re/              # notes de reverse : une fiche par fonction identifiée
docs/readme/fr/        # README en français (le README.md racine est en anglais)

# Dossiers locaux, ignorés par git — ne jamais les commiter ni les modifier sans demande :
1.30/                  # eboot.bin déchiffré de l'Update 1.30
input/                 # fichiers du jeu (vide depuis l'abandon de la 1.25)
game/                  # jeu PS4 extrait (vide depuis l'abandon de 1.00/1.25)
tools/                 # toolchain de build (OpenOrbis, SDK GoldHEN, make_fself, Go 1.27.3 dans go-dl/) et bases IDA (ida/eboot_129.i64, ida/eboot_130.i64)
```

## Environnement IDA

- IDA **9.4**, base de travail `tools/ida/eboot_129.i64` (eboot 1.29, **déjà entièrement analysée**). `eboot_130.i64` ne sert qu'à la 1.30. Ne jamais relancer d'auto-analyse complète.
- Dans la base 1.29, offset module (`addr.h`) = adresse IDA − `0x400000`.
- Accès via le MCP `ida` (plugin `ida-mcp`, installé dans Claude) : décompilé, désassemblage, xrefs, strings, renommage, et `execute_python` pour l'IDAPython. Si aucune base n'est ouverte dans la GUI, ouvre `tools/ida/eboot_129.i64` en headless (`open_database`) ; si le MCP lui-même ne répond pas, demande-moi de vérifier IDA au lieu de contourner.
- Ghidra est abandonné (projet, outils et scripts supprimés).
- Binaire PC de référence (**lecture seule, jamais copié dans le dépôt**) : `/run/media/riwen/zizicaca/bottles-data/data/bottles/bottles/ReSkate/ReSkate/Skate.exe`, SHA-256 `fbce74d5e28ef525dbba2cb4adbebc13405bdbd88f31bc940bca45e4ae88b8f9`, identique au build `20260929` (`supported_build::game_sha256`). Désassemblage avec `objdump` autorisé (image base `0x140000000`).

## Règles absolues

- **Ne jamais inventer une adresse, un offset ou une signature.** Toute adresse ajoutée dans `src/build/` vient du MCP IDA et a sa fiche dans `notes/re/` avec la preuve.
- **Aucune adresse dans le code des fonctionnalités.** Uniquement via `addr::<zone>::<nom>`, comme dans ReSkate.
- **Les fonctions du jeu (`local_level_request`, etc.) ne s'appellent que depuis le hook de `client_tick`, sur le thread du jeu.** Jamais depuis le thread de surveillance du plugin ni depuis `plugin_load`.
  Exception autorisée : depuis un hook appelé par le jeu, sur le thread qui l'appelle, quand le jeu attend le résultat tout de suite (comme ReSkate, ex. `load_cosmetic`).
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

## Méthode de reverse (MCP IDA)

Pour chaque fonction à porter :

1. Lire l'implémentation dans `reference/ReSkate/Extension/` et `Engine/Game/`, et l'entrée `addr::` correspondante dans `reference/ReSkate/Engine/Game/Build/20260929/` (namespace `addr = game::build::v20260929`, build Steam `25414733`).
2. Repérer ce qui est stable entre plateformes : strings, noms de types Frostbite (EBX), constantes, hashes, ordre des appels.
3. Retrouver la fonction équivalente dans l'eboot via le MCP IDA (strings, xrefs, décompilé).
4. La renommer dans IDA avec le préfixe `rs_` et ajouter en commentaire l'entrée `addr::` de référence.
5. Créer la fiche `notes/re/<zone>_<nom>.md` : adresse, 16 premiers octets attendus, preuve, niveau de confiance (`à vérifier` / `probable` / `sûr` / `validé console`). `validé console` est réservé aux adresses testées sur la PS4 : rien ne peut l'obtenir sans mon retour de test.
6. Seulement ensuite, l'ajouter dans `src/build/ps4-<ver>/`. Une adresse `à vérifier` n'est jamais patchée sans test validé.

Ne jamais lancer de ré-analyse complète du programme dans IDA. Pour une fonction mal analysée, une ré-analyse locale (désassembler ou créer la fonction à l'adresse) est acceptable, en me le signalant.

## Build

**Compilation de référence : la CI Forgejo** (`.forgejo/workflows/build.yml`, `runs-on: docker`,
conteneur `catthehacker/ubuntu:act-24.04`), déclenchée sur push et pull request vers `main`.
Étapes : `apt-get install clang-18 lld-18`, `scripts/ci/setup-toolchain.sh`, puis `make CC=clang-18 LD_LLD=ld.lld-18`.
La CI ne construit que la 1.29 pour l'instant (matrice `game_ver`, 1.25 et 1.30 retirées). Artefact : **`orbiskate-1.29`**
(contient `orbiskate.prx`), à télécharger depuis la page du run :
`https://git.lbxmb.fr/interverti/orbiskate/actions` → run → *Artifacts*.

**Release** : tag `v<RS_VERSION>` (`.forgejo/workflows/release.yml`) → build 1.29, release `v<version>` avec
`orbiskate.prx` et `updates.txt` en assets, puis rafraîchissement de la release du tag `update`. Le workflow exige le
secret `ORBISKATE_TOKEN` (PAT `write:repository`) : c'est lui qui met un vrai nom sur la release (le jeton automatique des
Actions signe `Ghost`), et sans lui le run s'arrête avant de rien créer. Le plugin lit son `updates.txt` à chaque démarrage, télécharge le `.prx` qu'il nomme, le vérifie et
l'installe aussitôt (`src/features/update/`, staging dans `/data/OrbiSkate/update/`) : le démarrage suivant du jeu lance la
nouvelle version. La version se change uniquement dans `src/core/version.h` ; hors tag, aucune release n'est créée.
À chaque release, le launcher homebrew suit la même version que le plugin : `RS_VERSION` est la source unique.
`Launcher/src/config.h` fait `#define LAUNCHER_VERSION RS_VERSION` (version affichée dans l'UI) et `Launcher/Makefile`
dérive `VERSION` de `src/core/version.h` (param.sfo / gp4 du pkg). Ne jamais figer un numéro de version en dur dans le
launcher : bumper `src/core/version.h` suffit à aligner plugin, UI du launcher et pkg.
Rien n'est installé sur ma machine : ne pas proposer d'installation système.

Dépendances épinglées (installées dans `tools/`, ignoré par git, par `scripts/ci/setup-toolchain.sh`) :
- OpenOrbis PS4 Toolchain `v0.5.4` (`toolchain-llvm-18.tar.gz`, SHA-256 `3c7cd5bb593ca74fa1c13fd59f3938dc0fc07985167f7275063019e63abe4526`) ;
- GoldHEN Plugins SDK, commit `bcea3c7` (MIT).

```bash
bash scripts/ci/setup-toolchain.sh   # idempotent, même script en CI et en local
make                                 # produit build/1.29/orbiskate.prx (CC=clang-18 par défaut, LD_LLD=ld.lld)
make GAME_VER=1.30                   # produit build/1.30/orbiskate.prx (GAME_VER=1.25|1.29|1.30, défaut 1.29)
make clean
```

## Déploiement et logs

Variable d'environnement : `PS4_IP` (IP de la console).

- FTP GoldHEN, port `2121`.
- Plugin copié dans `/data/GoldHEN/plugins/orbiskate.prx`.
- Déclaré dans `/data/GoldHEN/plugins.ini` sous la section du Title ID :
  ```ini
  [CUSA37423]
  /data/GoldHEN/plugins/orbiskate.prx
  ```
- Logs : klog GoldHEN, `nc $PS4_IP 3232` (port à confirmer).

```bash
make deploy GAME_VER=1.29   # envoie build/1.29/orbiskate.prx par FTP (PRX=chemin pour un artefact CI)
```
