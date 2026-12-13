# mods — codecs des blocs CAS que l'eboot 1.29 décode

Référence PC : `reference/ReSkate/Engine/Resource/cas_codec.cpp` (`decode_cas` : 0x00, 0x02, 0x09, 0x0F, 0x11, 0x15,
0x19 ; zstd à dictionnaire refusé). Pas d'entrée `addr::` : ReSkate décode dans son propre code.
Rien de tout ça n'est patché ni appelé par le plugin : la fiche dit seulement ce que le merge peut écrire dans le patch.

Confiance : **probable** (décompilé IDA, jamais essayé sur console avec un bloc autre que brut ou Oodle).

| Adresse IDA | Offset module | Nom IDA | 16 premiers octets |
|---|---|---|---|
| 0x7CD8EC0 | 0x78D8EC0 | `rs_cas_block_header_read` | `55 48 89 e5 41 57 41 56 41 55 41 54 53 48 83 ec` |
| 0x7CEB8A0 | 0x78EB8A0 | `rs_cas_decode_job_setup` | `55 48 89 e5 41 57 41 56 41 55 41 54 53 48 83 ec` |
| 0x7CEBF90 | 0x78EBF90 | `rs_cas_block_decode` | `55 48 89 e5 41 57 41 56 41 55 41 54 53 48 81 ec` |
| 0x9E85200 | 0x9A85200 | `rs_zstd_decompress` | `55 48 89 e5 41 57 41 56 41 55 41 54 53 48 81 ec` |
| 0x688FEE0 | 0x648FEE0 | `rs_lz4_decompress_safe` | `55 48 89 e5 41 57 41 56 41 55 41 54 53 48 83 ec` |
| 0x9DFD000 | 0x99FD000 | `rs_zlib_inflate_init2` | `b8 fe ff ff ff 48 85 ff 0f 84 ae 01 00 00 48 83` |
| 0x9DFD1C0 | 0x99FD1C0 | `rs_zlib_inflate` | `55 48 89 e5 41 57 41 56 41 55 41 54 53 48 81 ec` |
| 0x4CAC00 | 0xCAC00 | `rs_oodle_lz_decompress` (déjà nommé) | `55 48 89 e5 41 57 41 56 41 55 41 54 53 48 83 e4` |

## Preuve

- `rs_cas_block_header_read` lit l'en-tête de 8 octets par `movbe` : u32 BE (24 bits bas = taille décodée, octet haut
  non nul = dictionnaire), octet 4 = codec (7 bits) rangé en `a2+40`, octet 5 (quartet haut 0x7, quartet bas = bits
  16-19 de la taille encodée), u16 BE octets 6-7.
- `rs_cas_decode_job_setup` met `codec << 24 | flag` dans le job (+52) ; flag = `request flags & 1`, forcé à 0 quand la
  taille encodée est ≥ la taille décodée (copie brute).
- `rs_cas_block_decode` (appelée par 0x7CEB8A0 et 0x7CEC9A0) aiguille sur le codec :
  - 15 : `rs_zstd_decompress`, DCtx sur la pile, maxWindow `134217729` = (1<<27)+1, test BMI2 par cpuid,
    dictionnaire 0 (aucun) ;
  - 9 : `rs_lz4_decompress_safe(src, dst, srcSize, dstCap)` ;
  - 0x11 à 0x1A (masques `0x2AA0000` et 1011) : Oodle, `sub_4C9B50` puis `rs_oodle_lz_decompress` ;
  - 2 : zlib, `rs_zlib_inflate_init2` (windowBits 15) puis `rs_zlib_inflate`.
- Tampons de décodage : 65552 octets (0x10010). **Un bloc ne dépasse pas 64 Kio décodés.**

## Conséquences pour le merge (`src/modmerge/`)

- Les blocs Oodle stockés des mods PC (tous ≤ 0x10000 décodés, relevé 2026-12-13) sont lisibles tels quels par le jeu.
- zstd sans dictionnaire et LZ4 sont des sorties possibles pour l'encodeur du merge (aujourd'hui brut seulement).
- Les offsets de mip du header de texture (`texture_ps4.cpp`, `block_offset`) supposent des blocs bruts de 64 Kio :
  compresser une texture demande des offsets calculés sur la taille encodée de chaque bloc.
