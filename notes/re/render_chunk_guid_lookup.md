# Lookup de GUID de chunk sans sortie "non trouvé" — cause racine du blocage de flux

## Les deux symptômes (lu dans les logs, Skate3Improved, 2026-11-27)

Même sous-système de flux (`rs_stream_texture_node` → `sub_78B8750`), deux issues selon le run :

- **Hang** (crash8.log) : Job2 tourne sans fin dans le chemin de flux en tenant le verrou `a1+896`, Job0 l'attend, le
  watchdog de frame trappe. Voir [[render_stream_texture_node]].
- **Segfault** (crash_stream.log, state 13, +304994 ms) :
  ```
  crash: signal 11 code 2 addr 0x1251d20ea0 rip e+0x7cd4d59 rax 0x1251d20ea0 rbx 0x1db
    calls e+0x7902594 e+0x748d8d1 e+0x748d3d5 e+0x74b5811 e+0x74b8cf6 ...
  ```
  `e+0x74b5811` = `rs_stream_texture_node+0x401`. `e+0x7cd4d59` (IDA `0x7cd4d59`) est `mov ecx, [rax]` juste après
  `call qword ptr [rax+0C8h]` : le résolveur d'index renvoie un pointeur bidon (`rax = 0x1251d20ea0`) et le déréférence
  crashe. Le dump `rdi -0x80` autour de l'objet contient des noms de pools de qualité (`pools`, `very`, `medium`, `low`,
  `verylow`) : c'est bien un gestionnaire de streaming.

## IDA (1.29) — `rs_chunk_guid_lookup`

| IDA | offset (addr.h) | nom | 16 premiers octets | confiance |
|---|---|---|---|---|
| `0x7CD4C70` | `0x78d4c70` | `rs_chunk_guid_lookup` | `55 48 89 e5 41 57 41 56 41 55 41 54 53 48 83 ec` | sûr (identité) |

Décompilé (System V) :

```c
__int64 rs_chunk_guid_lookup(a1, unsigned int *a2, unsigned int a3, a4, unsigned int a5) {
    v5 = *(a1 + 32*HIWORD(a3) + 984) & ~3;      // le gestionnaire de flux
    if (!v5) return 0;                          // <-- 0 = sentinel "vide", géré par les appelants
    ... (bloc refcount : vfunc[+200] sur a1, InterlockedExchange v5+180/+120, job sub_7CD1970) ...
    v6 = *a2;                                   // a2 = GUID 16 octets (a2[0..3])
    cap = (*(v5+2348) + *(v5+2348)/2 >= 17) ? ... : 16;
    mask = pow2_roundup(cap) - 1;
    step = (*a2 & 0x3E) | 1;
    while (1) {                                 // <-- AUCUNE sortie "non trouvé"
        v10 = mask & v6;
        word = *(uint16*)(*(v5+4600) + 2*v10);  // table d'index WORD
        v12 = (*(**(v5+2248) + 200))(*(v5+2248), word);  // résolveur vfunc +0xC8 : WORD -> ptr GUID
        if (v12[0]==a2[0] && v12[1]==a2[1] && v12[2]==a2[2] && v12[3]==a2[3]) break;  // crash ici si v12 bidon
        v6 = step + v10;
    }
    return (sub_7CB4740(v5+2224, v11=word, a4, a5) << 32) | *(uint)(v5+168) | 0x400000000000000;
}
```

**Cause racine** : la boucle suppose que le GUID est toujours présent (vrai sur PC). Sur PS4, un chunk retiré du build
n'est pas enregistré → le GUID est absent → la boucle sonde tous les slots sans jamais matcher, soit elle tourne (hang),
soit le résolveur renvoie un index hors borne et `v12` pointe dans le vide (segfault). Le GUID manquant est **l'argument
`a2`**. Pas d'équivalent `addr::` ReSkate (le PC a ses chunks).

## Garde (`chunk_guid_guard`, `src/features/render/chunk_guid_guard.c`, on par défaut)

Hooke `rs_chunk_guid_lookup`, rejoue la même sonde **bornée** à la taille de table, chaque déréférencement gardé par
`readable` (donc jamais de segfault pendant la sonde). GUID trouvé → appelle l'original inchangé (qui termine, puisque le
GUID est présent). GUID absent → logge les 16 octets et renvoie `0`, le sentinel "vide" que la fonction renvoie déjà pour
`v5==0`. Empêche hang et crash, et nomme le chunk pour corriger le merge (garder ce chunk comme la récupération
texture/MeshSet, voir [[render_resource_lookup]]).

Octets vérifiés à l'install (sinon pas de patch). Site addr.h `chunk_guid_lookup`.

## Validé console (2026-11-28, Skate3Improved)

`validé console`. Avec le garde (offset addr.h corrigé à `0x78d4c70`), plus de crash ni de hang au state 13 : le niveau
charge et la map est jouable. `orbiskate.log` : `site chunk_guid_lookup at 0x7cd4c70: bytes OK (32)`, garde installé, puis
**un seul** miss :

```
chunk_guid_guard: miss #1 GUID 614dd771 8f6273b5 299700be db8f9fb2 (bytes 71d74d61b573628fbe009729b29f8fdb), returned not-found
```

Ce chunk absent se voit en jeu comme un bloc jaune (texture placeholder) sur le skater. Fix définitif restant : garder ce
chunk (`71d74d61b573628fbe009729b29f8fdb`) dans le merge — il n'apparaît pas dans un `merge_drops.log` (absent de
`/data/OrbiSkate/`), seulement dans ce miss. À recouper avec le merge modmerge (voir [[render_resource_lookup]]).

## Propriétaire du chunk 614dd771 (2026-12-10)

Scan `dropped-chunk owner` (commit `3eb5394`) sur le merge Skate3Improved :
`miss #1 res '' type 957C32B1 size 92 guid at +0x10`. Une seule ressource de ce type dans le `g.res` de la map (aucune
dans celui de Mirage), sans nom dans l'index. Type probablement AtlasTexture (FrostySdk), `probable`. Son GUID de chunk
PS4 à `+0x10` n'était collecté par aucune passe (ni texture `0x6BDE20BA`, ni MeshSet) : le chunk était jeté.
Fix : `merge.cpp` (passe texture de `take()`) lit `+0x10` des ressources `0x957C32B1` dans `tex_chunks`. À valider
console : plus de miss #1, plus de bloc jaune ; vérifier aussi le ToD morning.
Le 2ᵉ GUID cherché (`3e5be02e…`) n'est dans aucune ressource reprise ; non résolu.
