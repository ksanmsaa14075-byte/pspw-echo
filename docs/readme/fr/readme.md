<img src="../../../assets/orbiskate_banner.png" alt="OrbiSkate" width="100%">

<h1 align="center">OrbiSkate</h1>

<p align="center"><b>Jouer à skate. sur PS4 jailbreak sans les serveurs d'EA, seul ou en ligne entre amis.</b></p>

<p align="center">
  <a href="https://git.lbxmb.fr/interverti/orbiskate/actions"><img src="https://img.shields.io/badge/build-Forgejo%20CI-609926?logo=forgejo&logoColor=white" alt="Build"></a>
  <img src="https://img.shields.io/badge/platform-PS4%20%7C%20GoldHEN-0070d1?logo=playstation&logoColor=white" alt="Platform">
  <img src="https://img.shields.io/badge/game-1.29-0a8aff" alt="Game update">
  <a href="../../../LICENSE"><img src="https://img.shields.io/badge/license-GPL--3.0-blue" alt="License"></a>
  <img src="https://img.shields.io/badge/status-b%C3%AAta%20ouverte-orange" alt="Status">
</p>

<p align="center">
  <a href="#feuille-de-route">Feuille de route</a> ·
  <a href="#prérequis">Prérequis</a> ·
  <a href="#installation">Installation</a> ·
  <a href="#jouer">Jouer</a> ·
  <a href="#compilation">Compilation</a> ·
  <a href="../../../README.md">🇬🇧 English</a>
</p>

OrbiSkate est un plugin GoldHEN (`.prx`) qui porte les fonctionnalités de
[ReSkate](https://github.com/Dingo-Shenanigans/ReSkate), le projet PC, vers skate. sur PS4.

> [!WARNING]
> **Bêta ouverte.** OrbiSkate est un plugin expérimental en bêta ouverte et cherche des contributeurs actifs :
> attendez-vous à des plantages et sauvegardez vos données. C'est un projet de fan, non affilié à Electronic Arts ni à Full Circle.

## Feuille de route

La phase 1 fonctionne sur console ; les phases 2 à 4 avancent maintenant en parallèle.

| Phase | Objectif | État |
|---|---|---|
| 1. Hors ligne | Le jeu démarre et se joue sans les serveurs d'EA. Profil, skater et progression sont sauvegardés en local dans `/data/OrbiSkate/`. | ✅ Terminé |
| 2. En ligne | Notre propre backend ([`backend/`](../../../backend/README.md)) remplace ReSkateServer et Steam : comptes, liaison des consoles, sessions de jeu et relais UDP qui transporte les skaters des joueurs. | 🚧 En cours |
| 3. Mods | Chargement de fichiers modifiés par redirection de fichiers. Le launcher télécharge les mods, le plugin les fusionne sur la console. | 🚧 En cours |
| 4. Maps custom | Charger et partager des maps absentes du jeu. | 🚧 En cours |

### La phase 2 en détail

| Fonctionnalité | État |
|---|---|
| Compte et liaison de la console (code court saisi sur la page web) | ✅ Marche sur console |
| Sessions : navigateur, création (nom, nombre de joueurs, mot de passe), rejoindre, expulser et fermer | ✅ Marche sur console |
| Relais UDP | ✅ Marche sur console |
| Skaters des autres joueurs, animés, à 20 poses par seconde | ✅ Marche sur console |
| Leurs tenues | ✅ Marche sur console |
| Leurs planches | ✅ Marche sur console |
| Objets posés dans une session, partagés par tous | ✅ Marche sur console |
| Nametags (nom et distance au-dessus de chaque joueur) | ✅ Marche sur console |
| Chat texte et journal de session (en bas à droite, le touchpad sert à taper) | ✅ Marche sur console |
| Carte PLAYERS dans le menu | ✅ Marche sur console |
| Design de leurs planches et mouvement du deck (16 os) | ✅ Marche sur console |
| Tout le monde sur la map de l'hôte | ✅ Marche sur console |
| Regarder un joueur (spectateur) | ✅ Marche sur console |
| Chat vocal de proximité (micro du casque) | 🧪 Écrit, pas encore testé (micro et sortie audio ouverts sur console) |
| Collisions entre joueurs | ✅ Marche sur console |
| Sons du skater des autres joueurs | 🔍 Reverse en cours |
| Leurs effets visuels | ⏳ Pas commencé |
| Joueurs lointains allégés (performances) | ⏳ Pas commencé |

## Prérequis

- Une PS4 sous GoldHEN (développé sur le firmware 11.50).
- skate. `CUSA37423` (US). Mises à jour du jeu :
  - **1.29** : la seule version stable et bien prise en charge.
  - **1.30** : cassée.
  - **1.25** : plus développée, peut être instable.

  Le plugin vérifie les octets du jeu avant chaque patch et désactive une fonctionnalité s'ils ne correspondent pas.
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

## Jouer

### Le menu

Appuyez sur **L3 + R3** en jeu (modifiable dans Réglages > Contrôles : L2 + flèche droite ou votre propre combinaison) pour ouvrir le menu OrbiSkate (une notification le rappelle au démarrage). On y trouve les outils du
skater (freecam, vue à la première personne, noclip, etc.), la map, l'heure et la météo, et la page **ONLINE**.

### En ligne

1. Sur la page **ONLINE**, activez **Online**.
2. La première fois, la console affiche un code de 6 caractères (en notification et dans le menu).
   Ouvrez la page web d'OrbiSkate, créez un compte ou connectez-vous, et saisissez le code sous « Link a console ». La console reste liée.
3. Créez une session (elle prend la map où vous êtes) ou rejoignez-en une depuis le navigateur de sessions.

Le journal de la session et les messages des autres joueurs s'affichent en bas à droite ; le **touchpad** ouvre le clavier du système
pour parler. Maintenez **L1+R1** et appuyez sur **D-pad haut / bas** pour remonter dans les 100 dernières lignes (le jeu ne reçoit aucune touche pendant ce temps). Le chat vocal demande un casque avec micro : activez **Voice chat** sur la page **ONLINE**. Dans une session, **INVITE** à côté d'un ami (STATUS > FRIENDS) lui envoie une notification et un bouton **JOIN** sur SESSION > INVITES.
Les joueurs ne se percutent que si les deux ont activé la collision de groupe (**SETTINGS > GAMEPLAY > Skater collision** dans le menu OrbiSkate).

### Statut Discord

Comme sur ReSkate, votre profil Discord peut afficher où vous skatez (« On San Vansterdam ») et si vous êtes en solo ou en
session, avec le nombre de joueurs. Pas besoin d'**Online**, seulement d'une connexion internet.

1. Sur la page **ONLINE**, carte **DISCORD**, appuyez sur **Link Discord**.
2. Ouvrez **discord.com/activate** connecté à votre compte Discord et saisissez le code affiché (notification et menu).
   La console reste liée à ce compte ; **Unlink Discord** l'oublie.

**Discord status** coupe l'affichage sans délier. Pour quitter, utilisez **QUIT GAME** sur la page d'accueil du menu (deux
appuis) : le statut Discord est effacé aussitôt, puis le jeu se ferme. Fermé autrement (bouton PS, mode repos), la PS4 ne
laisse pas le plugin l'effacer, et Discord ne le retire que 20 minutes plus tard.

### 60 fps (éditeur de replay désactivé)

Les 60 fps viennent d'un `initfs_Gen4b` optimisé réalisé par [Pooka](https://git.lbxmb.fr/pooka), pas du plugin. C'est une donnée
du jeu : il n'est donc pas fourni ici. Installez-le sur la console avec le plugin **AFR** de GoldHEN (Application File Redirector).
Créez le dossier du jeu sous `/data/GoldHEN/AFR/` (`CUSA37423`) et placez-y `initfs_Gen4b`, au chemin où le jeu le charge ; AFR
sert alors ce fichier à la place de celui des données du jeu. La carte FRAME RATE du menu ne fait que l'indiquer.

Cet initfs rapproche nettement le jeu des 60 fps, mais il **désactive l'éditeur de replay** : l'ouvrir fait planter le jeu et le
bloque à 30 fps. Pooka enquête dessus ; en attendant, n'ouvrez pas l'éditeur de replay.

### Réglages

Chaque fonctionnalité a une valeur par défaut intégrée, listée dans `RS_CONFIG` dans [`src/core/config.c`](../../../src/core/config.c) :
le plugin fonctionne sans fichier de configuration. Les options changées dans le menu sont gardées dans `/data/OrbiSkate/menu.ini`.

Le plugin écrit son log dans `/data/OrbiSkate/orbiskate.log` et dans le klog de GoldHEN.

### Mises à jour

À chaque démarrage du jeu, puis toutes les six heures, le plugin lit l'asset `updates.txt` de la
[release du canal de mise à jour](https://git.lbxmb.fr/interverti/orbiskate/releases/tag/update) et compare la version qui
s'y trouve avec la sienne. Quand une version plus récente est publiée pour la même mise à jour du jeu, il la télécharge
depuis la release de cette version, vérifie son SHA-256 et l'installe tout de suite : la copie que cette session a déjà chargée
reste vivante, donc **le démarrage suivant du jeu lance la nouvelle version**. La version précédente est gardée en
`/data/GoldHEN/plugins/orbiskate.prx.bak` : si une nouvelle version ne démarre pas, recopiez ce fichier par FTP par-dessus
`orbiskate.prx`.

Les notifications du chargement disent quelle version tourne, comment ouvrir le menu, puis le résultat de la vérification :
`version 0.1.0 - already up to date`, ou `version 0.2.0 - updating` puis `Relaunch your game to apply the update`.

La page HOME affiche la version et l'état de la vérification ; **Croix** relance une vérification tout de suite.
`update_check=0` désactive la vérification et `auto_update=0` se contente d'annoncer une nouvelle version (voir `RS_CONFIG`
ci-dessous). Seul un plugin installé sous `/data/GoldHEN/plugins/orbiskate.prx` est mis à jour tout seul : sous un autre nom,
la mise à jour est ignorée.

## Compilation

La compilation de référence est la CI Forgejo ([`.forgejo/workflows/build.yml`](../../../.forgejo/workflows/build.yml)), à chaque push et pull request vers `main`.

Pour compiler en local (Linux, `clang-18` et `ld.lld`) :

```bash
bash scripts/ci/setup-toolchain.sh   # toolchain OpenOrbis et SDK GoldHEN épinglés, installés dans tools/
make                                 # produit build/1.29/orbiskate.prx (GAME_VER=1.25|1.29|1.30, défaut 1.29)
```

Le backend est un seul programme Go ; voir [`backend/README.md`](../../../backend/README.md) pour le compiler et l'héberger.

### Publier une version

La version vit dans [`src/core/version.h`](../../../src/core/version.h) : augmentez `RS_VERSION` et `RS_VERSION_HEX`,
commitez, puis poussez le tag `v<version>`. Le [workflow de release](../../../.forgejo/workflows/release.yml) compile la mise à
jour 1.29 du jeu, refuse un tag qui ne correspond pas à la version, publie la release `v<version>` avec `orbiskate.prx`
et `updates.txt` en assets, puis remplace les assets de la release du canal `update`. Le manifeste que lit la console et le
build qu'il nomme sont donc des assets de release : rien n'est commité dans l'arbre, et aucun autre dépôt n'est à mettre à
jour.

Il lui faut un secret `ORBISKATE_TOKEN` : un jeton d'accès personnel (`write:repository`) créé dans
`Settings → Applications`. C'est le propriétaire du jeton qui signe la release, donc un jeton personnel affiche un vrai nom
là où le jeton automatique des Actions afficherait `Ghost`. Sans lui, le workflow s'arrête avant de créer quoi que ce soit.

Le backend est publié à part : `make -C backend dist`, publiez le binaire dans le dépôt d'assets, puis réinstallez le serveur
depuis le panel (son egg télécharge le binaire à l'installation).

## Organisation du dépôt

<details>
<summary>Afficher l'arborescence</summary>

```
src/plugin/                point d'entrée du plugin GoldHEN (plugin_load, ordre d'init)
src/core/                  log, options RS_CONFIG, lectures mémoire protégées, sites d'adresses, patchs et hooks
src/runtime/               tick client, requêtes de niveau, menu (session join), hooks d'expressions, diagnostics
src/features/boot/         démarrage hors ligne : patchs OnlineEnabled, préparation du personnage, chunks PlayGo
src/features/profile/      profil local : base de sauvegarde (un fichier par table), réglages, tenues, onboarding, news
src/features/progression/  challenges, missions, déclencheurs d'entitlements, quartiers, voyages
src/features/online/       client du backend : liaison, sessions, relais, map de l'hôte
src/features/multiplayer/  les autres joueurs : skaters, planches, tenues, objets, nametags, spectateur, voix, collisions
src/features/skater/       freecam, première personne, noclip, sans chute et autres outils du skater
src/features/world/        heure, brouillard, foule
src/features/debug_ui/     le menu en jeu (Dear ImGui)
src/build/ps4-<ver>/       toutes les adresses et signatures liées à un eboot (1.25, 1.29, 1.30)
backend/                   backend en ligne (Go) : comptes, liaison des consoles, sessions, relais UDP
pc/catalog/                outils PC : catalogues des challenges, cosmétiques et voyages depuis le cache de contenu ReSkate
notes/re/                  notes de reverse, une fiche par fonction identifiée
reference/ReSkate/         le projet PC, en sous-module git en lecture seule
scripts/                   installation de la toolchain CI, déploiement sur la console
```

</details>

## Contribuer

OrbiSkate est en **bêta ouverte** et cherche activement des contributeurs. Pas besoin d'une PS4 jailbreak pour aider :
le reverse engineering, le backend Go, les outils de mods PC, la documentation et les rapports de bugs sont tout aussi utiles.

- Dépôt et suivi des issues : <https://git.lbxmb.fr/interverti/orbiskate/issues>
- Ouvrez une issue avant un changement important ; gardez une pull request par fonctionnalité et précisez ce qui a été testé sur console.
- Les notes de reverse sont dans [`notes/re/`](../../../notes/re/) ; la méthode de travail est décrite dans [`CLAUDE.md`](../../../CLAUDE.md).

## Crédits et licence

OrbiSkate est dérivé de [ReSkate](https://github.com/Dingo-Shenanigans/ReSkate) par Dingo Shenanigans et publié
sous licence [GPL-3.0](../../../LICENSE). Compilé avec l'[OpenOrbis PS4 Toolchain](https://github.com/OpenOrbis/OpenOrbis-PS4-Toolchain),
le [GoldHEN Plugins SDK](https://github.com/GoldHEN/GoldHEN_Plugins_SDK) et [Dear ImGui](https://github.com/ocornut/imgui).

### Personnes

- [interverti](https://git.lbxmb.fr/interverti)
- [Ex](https://git.lbxmb.fr/Exxx)
- [wra111th](https://git.lbxmb.fr/WRA111TH) — a corrigé shadPS4 pour que skate. puisse tourner.
- [Pooka](https://git.lbxmb.fr/pooka) — a réalisé un initfs optimisé.

skate. est une marque d'Electronic Arts.

---

Ce projet a été réalisé à l'aide d'agents IA (principalement Claude, IA locale, Big Pickle (Open Code)).
