# Pipeline de backport (skate. 1.25 → firmware inférieur)

Script : `scripts/backport/backport.py --target <fw> [--build]`. Date : 2026-10-09.
Niveau de confiance : **11.50 = validé console** (retour utilisateur du 2026-10-09 : le jeu démarre et tourne avec le PKG `work/pkg/bp_1150_pkg`, SHA-256 `7bd46fdb6cbdee28593da3f20e6ac3056ae8345fc73d30ea19c13c15bc82e73d`), **tout le reste = non fait / non vérifié**.

Historique des erreurs console résolues (11.50) :
1. « Données corrompues » / `PRX_SCE_MODULE_LOAD_ERROR` sur `libSceFios2.prx` → étape 2 (phdrs pairs).
2. `CE-34878-0` = `PRX_NOT_RESOLVED_FUNCTION` (thread `Job0`, `BrF 0x0a1909f0` = stub de `fCWdlnmB1Ks`) → étape 6 (stubs).

## Étapes (chacune est vérifiée par le script, arrêt à la première erreur)

1. **SDK** : remplacer `0x12508001` (SDK de l'Update 1.25) par la valeur cible dans l'eboot et dans les 8 `.prx`.
   - Preuve : les fichiers du jeu de base 1.00 portent `0x11508011` aux mêmes endroits (`game/Base/Image0`).
   - Le champ `PT_SCE_MODULE_PARAM+0x10` des `.prx` vaut 0 : ce n'est pas lui. Le champ `0x12508001` apparaît 1 fois par module à un offset de la forme `0x…010` (ex. `0x68010` dans `libSceFios2`, `0x138010` dans `Engine`), et 2 fois dans `libSceFios2` (second champ à `0x53b7`, que le jeu de base 1.00 porte aussi à `0x11508011`). Le segment exact qui contient le premier champ n'a pas été identifié.
2. **Nombre pair de program headers** : sur la console 11.50, les 4 modules à nombre **impair** de phdrs (`libSceFios2`, `libSceS3DConversion`, `libSceNpCppWebApi`, `Engine.Render.Core2.PlatformPs4`) sont installés avec tout à zéro après `0x4000`. Les 4 à nombre pair (`libc`, `libSceHand`, `libSceFace`, `libSceNpToolkit2`) sont intacts (comparés en FTP, test du 2026-10-08/09). Corrélation 8/8, **cause non prouvée**. Correctif : ajouter un `PT_NOTE` vide (comme `libSceHand`) quand le nombre est impair.
3. **Signature fSELF** : `tools/bin/make_fself` (Rust, magic `4F153D1D`). `.prx` : `paid=4035225266123964433` (`0x3800000000000011`, défaut OpenOrbis), `ptype=1`. Eboot : arguments par défaut (c'est ce qui a démarré en exec sur la console). Ne **pas** utiliser `work/tools/make_fself_batch.py` : il produit le magic `5414F5EE` (PS5).
   - `make_fself` n'accepte que des entiers **décimaux** pour `PAID` et `PROGRAM_TYPE` (les chaînes `0x…` sont ignorées en silence).
4. **Vérification SELF** : magic PS4, nombre pair de phdrs, chaque entrée de données du SELF égale au segment ELF, plus de `0x12508001` dans le fichier.
5. **GP4 + PKG** : `PkgTool.Core pkg_build` (nécessite OpenSSL 1.1 : `work/tools/sslcompat/`, compilé depuis 1.1.1w, SHA-256 officiel vérifié) puis `pkg_validate` (37 lignes `[OK]` attendues).

6. **Stubs d'import non résolus** (`UNRESOLVED_STUBS` dans le script) : sur 11.50, `fCWdlnmB1Ks` (vaddr `0x9d909f0`, runtime `0xa1909f0`) n'est pas résolu → crash. Les 6 octets `ff 25 0a bb c8 01` sont remplacés par `b8 ff ff ff ff c3` (`mov eax,-1 ; ret`) ; même traitement pour `oARLr0ca9N8` (vaddr `0x9d90950`, octets `ff 25 5a bb c8 01`), **non prouvé manquant** mais sans effet s'il est présent. Le script relit les octets avant de patcher et refuse s'ils diffèrent. Adresse ELF = adresse Ghidra − `0x1000000`. Seul appelant des deux : `FUN_06d79cc0` (init contrôleur), qui ignore un retour non nul.
   - **Vérifié avec le MCP Ghidra (2026-10-09)** : `get_xrefs_to` (tous types de références) sur les deux stubs, adresses Ghidra `0x0ad909f0` (`fCWdlnmB1Ks`, fonction de 6 octets) et `0x0ad90950` (`oARLr0ca9N8`) : une seule référence chacune, `UNCONDITIONAL_CALL` depuis `FUN_06d79cc0` (`0x06d7a168` et `0x06d7a186`). Aucun autre appelant ni référence de données. La contrainte « retour non nul ignoré » n'a pas été revérifiée dans le décompilé.

## Ce qui n'est PAS fait

- **6.72 et 5.05** : la valeur SDK n'a jamais été lue dans un vrai fichier (le script refuse de deviner). 40 NID manquants en 6.72, 47 en 5.05 (`work/backport/missing_public.json`), dont des cas bloquants (`sceKernelConfiguredFlexibleMemorySize`, `sceGnmGetGpuCoreClockFrequency`, `sceKernelIsProspero`, `sceSysmoduleGetModuleInfoForUnwind`). Le guide psxhax décrit en plus : trou mémoire de l'eboot (segment `0x61000010`), `param.sfo`, et pour les titres EA des stubs `31 C0 C3` (flatz). Rien de cela n'est testable sans console 5.05/6.72.
- **9.00** : 2 NID manquants (`libScePad`), fiche `backport_libscepad_nids.md`.
- **Autres NID** : d'autres imports non résolus peuvent encore exister selon les chemins de jeu non encore exercés ; chaque palier de firmware plus bas en ajoutera (voir `work/backport/missing_public.json`).
- Le klog GoldHEN perd des lignes pendant le gel du shell : relire `app0` en FTP **pendant** l'écran d'erreur est plus fiable.
