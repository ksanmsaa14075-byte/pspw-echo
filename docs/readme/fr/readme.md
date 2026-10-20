<img src="../../../assets/orbiskate_banner.png" alt="OrbiSkate" width="100%">

<h1 align="center">OrbiSkate</h1>

<p align="center"><b>Jouer à skate. sur PS4 jailbreak, sans les serveurs d'EA.</b></p>

<p align="center">
  <a href="https://git.lbxmb.fr/interverti/orbiskate/actions"><img src="https://img.shields.io/badge/build-Forgejo%20CI-609926?logo=forgejo&logoColor=white" alt="Build"></a>
  <img src="https://img.shields.io/badge/platform-PS4%20%7C%20GoldHEN-0070d1?logo=playstation&logoColor=white" alt="Platform">
  <img src="https://img.shields.io/badge/game-1.29-0a8aff" alt="Game update">
  <a href="../../../LICENSE"><img src="https://img.shields.io/badge/license-GPL--3.0-blue" alt="License"></a>
  <img src="https://img.shields.io/badge/status-en%20d%C3%A9veloppement-orange" alt="Status">
</p>

<p align="center">
  <a href="#feuille-de-route">Feuille de route</a> ·
  <a href="#prérequis">Prérequis</a> ·
  <a href="#installation">Installation</a> ·
  <a href="#compilation">Compilation</a> ·
  <a href="../../../README.md">🇬🇧 English</a>
</p>

OrbiSkate est un plugin GoldHEN (`.prx`) qui porte les fonctionnalités de
[ReSkate](https://github.com/Dingo-Shenanigans/ReSkate), le projet PC, vers skate. sur PS4.

> [!WARNING]
> En cours de développement. OrbiSkate est un plugin expérimental à un stade précoce : attendez-vous à des plantages et sauvegardez vos données.
> C'est un projet de fan, non affilié à Electronic Arts ni à Full Circle.

## Feuille de route

Une phase ne commence que lorsque la précédente fonctionne sur console.

| Phase | Objectif | État |
|---|---|---|
| 1. Hors ligne | Le jeu démarre et se joue sans les serveurs d'EA. Profil, skater et progression sont sauvegardés en local dans `/data/OrbiSkate/`. | En cours |
| 2. Serveur custom | Notre propre backend (`backend/`) remplace ReSkateServer et Steam : comptes (une console est liée à un compte par un code court saisi sur une page web), sessions de jeu et relais UDP. Le côté plugin (connexion, transport par le relais) est en cours d'écriture ; faire passer les skaters des joueurs par le relais n'est pas encore fait. | En cours |
| 3. Mods | Chargement de fichiers modifiés par redirection de fichiers. Les mods sont fusionnés sur PC, la console ne charge que le résultat. | Prévu |
| 4. Maps custom | | Prévu |

## Prérequis

- Une PS4 sous GoldHEN (développé sur le firmware 11.50).
- skate. `CUSA37423` (US). Mises à jour du jeu :
  - **1.29** : la seule version stable et bien prise en charge.
  - **1.30** : cassée.
  - **1.25** : plus développée, peut être instable.

  Le plugin vérifie les octets du jeu et se désactive s'ils ne correspondent pas.
- La console déconnectée du PSN pendant les tests. Le plugin ne contacte jamais les serveurs d'EA ni du PSN.

## Installation

1. Téléchargez l'artefact `orbiskate-<version>` correspondant à la mise à jour du jeu (ex. `orbiskate-1.29`) du dernier run réussi sur la
   [page Actions](https://git.lbxmb.fr/interverti/orbiskate/actions).
2. Copiez `orbiskate.prx` dans `/data/GoldHEN/plugins/` sur la console (FTP GoldHEN, port `2121`).
3. Déclarez-le dans `/data/GoldHEN/plugins.ini` :

   ```ini
   [CUSA37423]
   /data/GoldHEN/plugins/orbiskate.prx
   ```

4. Lancez le jeu. Aucune configuration n'est nécessaire.

## Configuration

Chaque fonctionnalité a une valeur par défaut intégrée : le plugin fonctionne sans fichier de configuration.
Les clés et leurs valeurs par défaut sont listées dans `RS_CONFIG` dans [`src/core/config.c`](../../../src/core/config.c). Elles changent souvent tant que la phase 1 est en cours.

Pour changer une valeur, pour un test, créez `/data/OrbiSkate/config.ini` avec une ligne `clé=1` (activé) ou `clé=0` (désactivé) par option.
`#` commence un commentaire. Les clés absentes du fichier gardent leur valeur par défaut.

Le plugin écrit son log dans `/data/OrbiSkate/orbiskate.log` et dans le klog de GoldHEN.

## Compilation

La compilation de référence est la CI Forgejo ([`.forgejo/workflows/build.yml`](../../../.forgejo/workflows/build.yml)), à chaque push et pull request vers `main`.

Pour compiler en local (Linux, `clang-18` et `ld.lld`) :

```bash
bash scripts/ci/setup-toolchain.sh   # toolchain OpenOrbis et SDK GoldHEN épinglés, installés dans tools/
make                                 # produit build/1.29/orbiskate.prx (GAME_VER=1.25|1.29|1.30, défaut 1.29)
```

## Organisation du dépôt

<details>
<summary>Afficher l'arborescence</summary>

```
src/plugin/            point d'entrée du plugin GoldHEN (plugin_load, ordre d'init)
src/core/              log, options RS_CONFIG, lectures mémoire protégées, sites d'adresses, patchs et hooks
src/runtime/           tick client, requêtes de niveau, menu (session join), hooks d'expressions, diagnostics
src/features/boot/     démarrage hors ligne : patchs OnlineEnabled, préparation du personnage, chunks PlayGo
src/features/profile/  profil local : base de sauvegarde (un fichier par table), réglages, tenues, onboarding, news
src/features/progression/  challenges, missions, déclencheurs d'entitlements, quartiers
src/build/ps4-<ver>/   toutes les adresses et signatures liées à un eboot (1.25, 1.29, 1.30)
pc/catalog/            outil PC : catalogue des challenges (challenges.json) depuis le cache de contenu ReSkate
notes/re/              notes de reverse, une fiche par fonction identifiée
reference/ReSkate/     le projet PC, en sous-module git en lecture seule
scripts/ci/            installation de la toolchain, commune à la CI et au build local
```

</details>

## Crédits et licence

OrbiSkate est dérivé de [ReSkate](https://github.com/Dingo-Shenanigans/ReSkate) par Dingo Shenanigans et publié
sous licence [GPL-3.0](../../../LICENSE). Compilé avec l'[OpenOrbis PS4 Toolchain](https://github.com/OpenOrbis/OpenOrbis-PS4-Toolchain)
et le [GoldHEN Plugins SDK](https://github.com/GoldHEN/GoldHEN_Plugins_SDK).

skate. est une marque d'Electronic Arts. Aucun fichier du jeu n'est distribué avec ce projet.
