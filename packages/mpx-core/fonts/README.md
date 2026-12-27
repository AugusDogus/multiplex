# Fonts drawn by the consoles

All are licensed under the SIL Open Font License 1.1. No font file is in this repository or in any build: what is drawn comes from data made by the scripts below, and the licenses here cover that data. Keep them with anything that ships it.

| Font                   | Version | File and SHA-256                                                                                                                                                                   | Used by                                                                                                                               |
| ---------------------- | ------- | ---------------------------------------------------------------------------------------------------------------------------------------------------------------------------------- | ------------------------------------------------------------------------------------------------------------------------------------- |
| Inter                  | 4.1     | `InterVariable.ttf` `4989b125924991b90d05b2d16e0e388c48f7d5bb8b30539bbf9c755278d0ccaf`                                                                                             | `scripts/generate-font-atlas.py` to `include/mpx_font_atlas.h`, and `scripts/generate-cjk-outlines.py` to `src/mpx_cjk.c.letters.bin` |
| Noto Sans CJK (Medium) | 2.004   | [`NotoSansCJK-Medium.ttc`](https://github.com/notofonts/noto-cjk/raw/Sans2.004/Sans/OTC/NotoSansCJK-Medium.ttc) `197d5e1e019faca33a4d55931c7d68b8056f3b97cb862049f5cb8de9efdfb8ce` | `scripts/generate-cjk-outlines.py` to `src/mpx_cjk.c.bin`                                                                             |
| Noto Sans Armenian     | 2.008   | [`NotoSansArmenian[wght].ttf`](https://github.com/notofonts/armenian/releases/tag/NotoSansArmenian-v2.008) `e979dfaed56ddb4bfd05121958b25425eb7593253d64b6b3654c77c11c5cda94`      | `scripts/generate-cjk-outlines.py` to `src/mpx_cjk.c.letters.bin`                                                                     |
| Noto Sans Georgian     | 2.005   | [`NotoSansGeorgian[wght].ttf`](https://github.com/notofonts/georgian/releases/tag/NotoSansGeorgian-v2.005) `42f4a8bf4fe0af8afd91ee3c19e81e14f1bc74ddbd9b6a59a4182f67a596adb4`      | `scripts/generate-cjk-outlines.py` to `src/mpx_cjk.c.letters.bin`                                                                     |

- Inter: Copyright 2016 The Inter Project Authors. License: `Inter-OFL.txt`.
- Noto Sans CJK: Copyright 2014-2021 Adobe, with Reserved Font Name "Source". License: `NotoSansCJK-OFL.txt`.
- Noto Sans Armenian and Noto Sans Georgian: Copyright 2022 The Noto Project Authors. Licenses: `NotoSansArmenian-OFL.txt`, `NotoSansGeorgian-OFL.txt`.

`generate-cjk-outlines.py` downloads its fonts, refuses any other, and writes the same bytes on every machine. `mpx_cjk.c.bin` and `mpx_cjk.c.letters.bin` are in the repository because the console images have neither Python nor the fonts.
