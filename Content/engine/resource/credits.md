# 엔진 팩 — 에셋 출처

| 파일 | 원본 | 라이선스 |
|------|------|----------|
| `fonts/kenney_future.ttf` · `fonts/kenney_future_narrow.ttf` | Kenney "Kenney Fonts" (<https://kenney.nl/assets/kenney-fonts>) — `Kenney Future.ttf` · `Kenney Future Narrow.ttf` | CC0 1.0 |
| `fonts/pretendard_regular.otf` · `fonts/pretendard_bold.otf` | Kil Hyung-jin "Pretendard" 1.3.9 (<https://github.com/orioncactus/pretendard/releases/tag/v1.3.9>, 2026-12-25 받음) — `Pretendard-1.3.9.zip`(SHA-256 `04be351a74d6bf7d60c480a3087e51d185485d35a52023142af1df19eb8c428a`)의 `Pretendard-Regular.otf` · `Pretendard-Bold.otf`. 파일 이름만 바꿨다(바이트는 그대로) | OFL-1.1(예약 이름 Pretendard, 전문은 아래) |
| `fonts/ui_icons.ttf` | ByteDance "IconPark" 커밋 `8dc132da4c85671ba6a5962c87aa2bdafbf158e9` (<https://github.com/bytedance/IconPark>, 2026-12-25 받음, 압축 SHA-256 `4069dbb6ccd8ebc67cf2451b633a8f900283baedae1d6a2c75ec01354ccbe479`)의 `source/` SVG 넷에서 만듦(아래 "IconPark 에서 옮긴 글리프") | Apache-2.0(고친 파일, 전문은 아래) |
| `raw/engine/textures/terrain/terrain_detail.png` | 일회성 스크립트(저장소에 없음, git 이력)로 만든 절차 생성 데이터 | 이 저장소 |
| `raw/engine/textures/prototype/grid_dark.png` · `raw/engine/textures/prototype/grid_light.png` · `raw/engine/textures/prototype/grid_orange.png` | Kenney "Prototype Textures" 1.0 (<https://kenney.nl/assets/prototype-textures>) — `PNG/Dark/texture_02.png` · `PNG/Light/texture_02.png` · `PNG/Orange/texture_02.png` 를 1024 → 512 로 줄임(Lanczos) | CC0 1.0 |
| `raw/engine/textures/perlin.png` | 일회성 스크립트(저장소에 없음, git 이력)로 만든 이음매 없는 Perlin 잡음(채널마다 다른 씨앗) | 이 저장소 |
| `raw/engine/textures/random/grass.jpg` | ambientCG "Grass001" (<https://ambientcg.com/a/Grass001>) — `Grass001_1K-JPG_Color.jpg` 를 1024 → 512 로 줄임(Lanczos, JPEG 품질 92) | CC0 1.0 |
| `raw/engine/textures/sky/*.hdr` | Poly Haven HDRI 2K (<https://polyhaven.com/hdris>) — `autumn_field_puresky`(맑은 낮) · `overcast_soil_puresky`(흐림) · `belfast_sunset_puresky`(석양) · `moonless_golf`(야간)의 `<이름>_2k.hdr` 에서 이름의 `_2k` 만 뺌(바이트는 그대로) | CC0 1.0 |
| `raw/engine/textures/surfaces/*/*.jpg` | Poly Haven 재질 1K JPG (<https://polyhaven.com/textures>) — `asphalt_02`(albedo · normal) · `brown_mud_leaves_01`(albedo) · `sand_01`(normal · rough) 의 `_diff_1k` · `_nor_gl_1k` · `_rough_1k` 를 `_albedo` · `_normal` · `_rough` 로 이름만 바꿈(바이트는 그대로, AO · 변위 맵은 넣지 않음) | CC0 1.0 |
| `raw/engine/textures/ui/kenney_input_prompts/*/*.png` | Kenney "Input Prompts" 1.5A (<https://kenney.nl/assets/input-prompts>) — `PlayStation Series` 의 `Default/playstation_stick_l.png` 하나, 폴더 이름은 소문자 `_` | CC0 1.0 |
| `raw/engine/textures/particles/kenney_particle/*.png` | Kenney "Particle Pack" 1.1 (<https://kenney.nl/assets/particle-pack>) — `PNG (Transparent)/*.png` 가운데 8 장(목록은 `textures.sources.json`, Rotated · 검은 배경판 · Unity 패키지는 넣지 않음) | CC0 1.0 |
| `raw/engine/textures/pixel/zelda_like/*.png` | ArMM1998 "Zelda-like tilesets and sprites" (<https://opengameart.org/content/zelda-like-tilesets-and-sprites>) — `gfx_3.zip` 의 `Overworld` · `character` 를 소문자 이름으로(바이트는 그대로) | CC0 1.0 |
| `raw/engine/textures/pixel/puny_world/*.png` | Shade "16x16 Puny World Tileset" (<https://opengameart.org/content/16x16-puny-world-tileset>) — `punyworld-overworld-tileset.png` 를 `puny_world.png` 로(바이트는 그대로) | CC0 1.0 |
| `raw/engine/textures/pixel/puny_characters/*.png` | Shade "Puny Characters" (<https://opengameart.org/content/puny-characters>) — `puny-characters.zip` 의 `Mage-Cyan` 을 소문자 `_` 이름으로(바이트는 그대로) | CC0 1.0 |
| `textures/missing.dds` | 일회성 스크립트(저장소에 없음, git 이력)로 만든 누락 표시 체커(마젠타 · 검정) | 이 저장소 |
| `textures/loading.dds` | 일회성 스크립트(저장소에 없음, git 이력)로 만든 로드 중 표시(고른 중간 회색) | 이 저장소 |
| `textures/test/quadrants.dds` | 일회성 스크립트(저장소에 없음, git 이력)로 만든 네 칸 테스트 텍스처 | 이 저장소 |
| `textures/test/mask_r8.dds` | 일회성 스크립트(저장소에 없음, git 이력)로 만든 1 채널 R8 마스크(왼쪽 반 255 · 오른쪽 반 96) | 이 저장소 |
| `textures/test/checker.dds` · `textures/test/pixel_stripes.dds` | 이 저장소에서 만든 테스트 패턴(체커 · 줄무늬 — 커밋 `6361d2d54` · `bb857b284`) | 이 저장소 |

- 내려받은 묶음의 `License.txt` 원문으로 CC0 인지 확인했다("License: (Creative Commons Zero, CC0)"). 파일 이름은 원본의 공백을 소문자 `_` 로 바꾼 것이다(바이트는 그대로).
- 저장소에는 라틴(Kenney) · 한글(Pretendard) 글꼴만 둔다(라이선스는 docs/agents/FolderLayout.md "5 콘텐츠"). 한자 · 가나 · 아랍 문자는 OS 시스템 글꼴로 대체한다. 넣지 않은 한글 글꼴과 까닭은 `Content/common/resource/asset_sources.md` 에 있다.
- 이 문서는 빌드가 `THIRD_PARTY_NOTICES.txt` 에 붙인다(`Scripts/generators/third_party_notices.py`). 라이선스 전문을 여기서 지우면 배포물의 고지가 빠진다.
- ambientCG 는 라이선스 페이지 원문으로 CC0 인지 확인했다("Creative Commons CC0 1.0 Universal License").
- Poly Haven 은 라이선스 페이지(<https://polyhaven.com/license>) 원문으로 CC0 인지 확인했다("Our assets are all licensed as CC0" · "You do not need to give credit or attribution when using them" · "You can redistribute them").
- Kenney Input Prompts 는 `License.txt` 의 "License: (Creative Commons Zero, CC0)", Particle Pack 은 "License (Creative Commons Zero, CC0)" 원문과 CC0 1.0 주소(`creativecommons.org/publicdomain/zero/1.0/`)로 확인했다.
- 픽셀 아트(`pixel/`)는 OpenGameArt 세 팩이 공식 페이지의 라이선스 칸("License(s): CC0" — CC0 하나만, CC BY 병기 없음)으로 확인했다. 16 px 세트만 들였다(496 아이콘 팩 · CC BY 팩은 넣지 않는다).
- `sky/` · `surfaces/` · `ui/kenney_*` · `particles/` · `pixel/` 원본의 정본 목록은 `textures.sources.json`(원본 URL · SHA-256 · 라이선스 인용, 칸은 공용 팩 `audio.sources.json` 과 같다)이다. 받는 스크립트는 저장소에 없다(git 이력). 목록의 해시와 라이선스 인용이 증빙이다.
- CC0 는 표기 의무가 없지만 고마움을 적어 둡니다 — Kenney (www.kenney.nl), ambientCG (ambientcg.com), Poly Haven (polyhaven.com), ArMM1998 · Shade (opengameart.org).

## IconPark 에서 옮긴 글리프

| 자리 | 코드포인트 | IconPark 원본 | 원본 SHA-256 |
|------|-----------|---------------|--------------|
| 되감기 | U+E000 | `source/Arrows/undo.svg` | `d2ead1bcabf3cc59fbf2292ae496dac2049526289fa02d6b7a1d3f2c568e403b` |
| 카메라 | U+E001 | `source/Hardware/videocamera.svg` | `d82b5c5e8cbdf95f71e837d55653c045ff6b6ef588b6258a5b3af69cd99e0ad0` |
| 열기 | U+E002 | `source/Office/folder-open.svg` | `c999486fd3c1f413f81f18e62557c57df02d677f8617c29e8eb829abb111ce75` |
| 닫기 | U+E003 | `source/Character/close.svg` | `15fb94b3efd0d768721cdd5be17a9ac5e7938a54edd1302fca7399e2d9267e54` |

고친 것(Apache-2.0 4 절 (b)): 채움 색을 버리고(IconPark 의 outline 모양) 48 격자의 4 단위 획을 윤곽으로 펼쳐 합친 뒤 em 960 의 TrueType 글꼴 `SW UI Icons` 로 묶었다(fontTools 4.69.1 · skia-pathops 0.9.2, 일회성 스크립트라 저장소에 없음). 글꼴의 name 테이블에도 저작권 · 고친 사실 · 라이선스가 있다. 원본 저장소에 NOTICE 파일은 없다. 브랜드 로고(`source/Brand`)는 쓰지 않는다.

## Pretendard 라이선스 고지 (OFL-1.1)

```text
Copyright (c) 2021, Kil Hyung-jin (https://github.com/orioncactus/pretendard),
with Reserved Font Name 'Pretendard'.

Copyright 2014-2021 Adobe (http://www.adobe.com/),
with Reserved Font Name 'Source'.
Source is a trademark of Adobe in the United States and/or other countries.

Copyright (c) 2016 The Inter Project Authors (https://github.com/rsms/inter),
with Reserved Font Name 'Inter'.

Copyright 2021 The M+ FONTS Project Authors (https://github.com/coz-m/MPLUS_FONTS),
with Reserved Font Name 'M PLUS 1'.

This Font Software is licensed under the SIL Open Font License, Version 1.1.
This license is copied below, and is also available with a FAQ at:
https://scripts.sil.org/OFL


-----------------------------------------------------------
SIL OPEN FONT LICENSE Version 1.1 - 26 February 2007
-----------------------------------------------------------

PREAMBLE
The goals of the Open Font License (OFL) are to stimulate worldwide
development of collaborative font projects, to support the font creation
efforts of academic and linguistic communities, and to provide a free and
open framework in which fonts may be shared and improved in partnership
with others.

The OFL allows the licensed fonts to be used, studied, modified and
redistributed freely as long as they are not sold by themselves. The
fonts, including any derivative works, can be bundled, embedded, 
redistributed and/or sold with any software provided that any reserved
names are not used by derivative works. The fonts and derivatives,
however, cannot be released under any other type of license. The
requirement for fonts to remain under this license does not apply
to any document created using the fonts or their derivatives.

DEFINITIONS
"Font Software" refers to the set of files released by the Copyright
Holder(s) under this license and clearly marked as such. This may
include source files, build scripts and documentation.

"Reserved Font Name" refers to any names specified as such after the
copyright statement(s).

"Original Version" refers to the collection of Font Software components as
distributed by the Copyright Holder(s).

"Modified Version" refers to any derivative made by adding to, deleting,
or substituting -- in part or in whole -- any of the components of the
Original Version, by changing formats or by porting the Font Software to a
new environment.

"Author" refers to any designer, engineer, programmer, technical
writer or other person who contributed to the Font Software.

PERMISSION & CONDITIONS
Permission is hereby granted, free of charge, to any person obtaining
a copy of the Font Software, to use, study, copy, merge, embed, modify,
redistribute, and sell modified and unmodified copies of the Font
Software, subject to the following conditions:

1) Neither the Font Software nor any of its individual components,
in Original or Modified Versions, may be sold by itself.

2) Original or Modified Versions of the Font Software may be bundled,
redistributed and/or sold with any software, provided that each copy
contains the above copyright notice and this license. These can be
included either as stand-alone text files, human-readable headers or
in the appropriate machine-readable metadata fields within text or
binary files as long as those fields can be easily viewed by the user.

3) No Modified Version of the Font Software may use the Reserved Font
Name(s) unless explicit written permission is granted by the corresponding
Copyright Holder. This restriction only applies to the primary font name as
presented to the users.

4) The name(s) of the Copyright Holder(s) or the Author(s) of the Font
Software shall not be used to promote, endorse or advertise any
Modified Version, except to acknowledge the contribution(s) of the
Copyright Holder(s) and the Author(s) or with their explicit written
permission.

5) The Font Software, modified or unmodified, in part or in whole,
must be distributed entirely under this license, and must not be
distributed under any other license. The requirement for fonts to
remain under this license does not apply to any document created
using the Font Software.

TERMINATION
This license becomes null and void if any of the above conditions are
not met.

DISCLAIMER
THE FONT SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND,
EXPRESS OR IMPLIED, INCLUDING BUT NOT LIMITED TO ANY WARRANTIES OF
MERCHANTABILITY, FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT
OF COPYRIGHT, PATENT, TRADEMARK, OR OTHER RIGHT. IN NO EVENT SHALL THE
COPYRIGHT HOLDER BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER LIABILITY,
INCLUDING ANY GENERAL, SPECIAL, INDIRECT, INCIDENTAL, OR CONSEQUENTIAL
DAMAGES, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING
FROM, OUT OF THE USE OR INABILITY TO USE THE FONT SOFTWARE OR FROM
OTHER DEALINGS IN THE FONT SOFTWARE.
```

## IconPark 라이선스 고지 (Apache-2.0)

```text
                                 Apache License
                           Version 2.0, January 2004
                        http://www.apache.org/licenses/

   TERMS AND CONDITIONS FOR USE, REPRODUCTION, AND DISTRIBUTION

   1. Definitions.

      "License" shall mean the terms and conditions for use, reproduction,
      and distribution as defined by Sections 1 through 9 of this document.

      "Licensor" shall mean the copyright owner or entity authorized by
      the copyright owner that is granting the License.

      "Legal Entity" shall mean the union of the acting entity and all
      other entities that control, are controlled by, or are under common
      control with that entity. For the purposes of this definition,
      "control" means (i) the power, direct or indirect, to cause the
      direction or management of such entity, whether by contract or
      otherwise, or (ii) ownership of fifty percent (50%) or more of the
      outstanding shares, or (iii) beneficial ownership of such entity.

      "You" (or "Your") shall mean an individual or Legal Entity
      exercising permissions granted by this License.

      "Source" form shall mean the preferred form for making modifications,
      including but not limited to software source code, documentation
      source, and configuration files.

      "Object" form shall mean any form resulting from mechanical
      transformation or translation of a Source form, including but
      not limited to compiled object code, generated documentation,
      and conversions to other media types.

      "Work" shall mean the work of authorship, whether in Source or
      Object form, made available under the License, as indicated by a
      copyright notice that is included in or attached to the work
      (an example is provided in the Appendix below).

      "Derivative Works" shall mean any work, whether in Source or Object
      form, that is based on (or derived from) the Work and for which the
      editorial revisions, annotations, elaborations, or other modifications
      represent, as a whole, an original work of authorship. For the purposes
      of this License, Derivative Works shall not include works that remain
      separable from, or merely link (or bind by name) to the interfaces of,
      the Work and Derivative Works thereof.

      "Contribution" shall mean any work of authorship, including
      the original version of the Work and any modifications or additions
      to that Work or Derivative Works thereof, that is intentionally
      submitted to Licensor for inclusion in the Work by the copyright owner
      or by an individual or Legal Entity authorized to submit on behalf of
      the copyright owner. For the purposes of this definition, "submitted"
      means any form of electronic, verbal, or written communication sent
      to the Licensor or its representatives, including but not limited to
      communication on electronic mailing lists, source code control systems,
      and issue tracking systems that are managed by, or on behalf of, the
      Licensor for the purpose of discussing and improving the Work, but
      excluding communication that is conspicuously marked or otherwise
      designated in writing by the copyright owner as "Not a Contribution."

      "Contributor" shall mean Licensor and any individual or Legal Entity
      on behalf of whom a Contribution has been received by Licensor and
      subsequently incorporated within the Work.

   2. Grant of Copyright License. Subject to the terms and conditions of
      this License, each Contributor hereby grants to You a perpetual,
      worldwide, non-exclusive, no-charge, royalty-free, irrevocable
      copyright license to reproduce, prepare Derivative Works of,
      publicly display, publicly perform, sublicense, and distribute the
      Work and such Derivative Works in Source or Object form.

   3. Grant of Patent License. Subject to the terms and conditions of
      this License, each Contributor hereby grants to You a perpetual,
      worldwide, non-exclusive, no-charge, royalty-free, irrevocable
      (except as stated in this section) patent license to make, have made,
      use, offer to sell, sell, import, and otherwise transfer the Work,
      where such license applies only to those patent claims licensable
      by such Contributor that are necessarily infringed by their
      Contribution(s) alone or by combination of their Contribution(s)
      with the Work to which such Contribution(s) was submitted. If You
      institute patent litigation against any entity (including a
      cross-claim or counterclaim in a lawsuit) alleging that the Work
      or a Contribution incorporated within the Work constitutes direct
      or contributory patent infringement, then any patent licenses
      granted to You under this License for that Work shall terminate
      as of the date such litigation is filed.

   4. Redistribution. You may reproduce and distribute copies of the
      Work or Derivative Works thereof in any medium, with or without
      modifications, and in Source or Object form, provided that You
      meet the following conditions:

      (a) You must give any other recipients of the Work or
          Derivative Works a copy of this License; and

      (b) You must cause any modified files to carry prominent notices
          stating that You changed the files; and

      (c) You must retain, in the Source form of any Derivative Works
          that You distribute, all copyright, patent, trademark, and
          attribution notices from the Source form of the Work,
          excluding those notices that do not pertain to any part of
          the Derivative Works; and

      (d) If the Work includes a "NOTICE" text file as part of its
          distribution, then any Derivative Works that You distribute must
          include a readable copy of the attribution notices contained
          within such NOTICE file, excluding those notices that do not
          pertain to any part of the Derivative Works, in at least one
          of the following places: within a NOTICE text file distributed
          as part of the Derivative Works; within the Source form or
          documentation, if provided along with the Derivative Works; or,
          within a display generated by the Derivative Works, if and
          wherever such third-party notices normally appear. The contents
          of the NOTICE file are for informational purposes only and
          do not modify the License. You may add Your own attribution
          notices within Derivative Works that You distribute, alongside
          or as an addendum to the NOTICE text from the Work, provided
          that such additional attribution notices cannot be construed
          as modifying the License.

      You may add Your own copyright statement to Your modifications and
      may provide additional or different license terms and conditions
      for use, reproduction, or distribution of Your modifications, or
      for any such Derivative Works as a whole, provided Your use,
      reproduction, and distribution of the Work otherwise complies with
      the conditions stated in this License.

   5. Submission of Contributions. Unless You explicitly state otherwise,
      any Contribution intentionally submitted for inclusion in the Work
      by You to the Licensor shall be under the terms and conditions of
      this License, without any additional terms or conditions.
      Notwithstanding the above, nothing herein shall supersede or modify
      the terms of any separate license agreement you may have executed
      with Licensor regarding such Contributions.

   6. Trademarks. This License does not grant permission to use the trade
      names, trademarks, service marks, or product names of the Licensor,
      except as required for reasonable and customary use in describing the
      origin of the Work and reproducing the content of the NOTICE file.

   7. Disclaimer of Warranty. Unless required by applicable law or
      agreed to in writing, Licensor provides the Work (and each
      Contributor provides its Contributions) on an "AS IS" BASIS,
      WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or
      implied, including, without limitation, any warranties or conditions
      of TITLE, NON-INFRINGEMENT, MERCHANTABILITY, or FITNESS FOR A
      PARTICULAR PURPOSE. You are solely responsible for determining the
      appropriateness of using or redistributing the Work and assume any
      risks associated with Your exercise of permissions under this License.

   8. Limitation of Liability. In no event and under no legal theory,
      whether in tort (including negligence), contract, or otherwise,
      unless required by applicable law (such as deliberate and grossly
      negligent acts) or agreed to in writing, shall any Contributor be
      liable to You for damages, including any direct, indirect, special,
      incidental, or consequential damages of any character arising as a
      result of this License or out of the use or inability to use the
      Work (including but not limited to damages for loss of goodwill,
      work stoppage, computer failure or malfunction, or any and all
      other commercial damages or losses), even if such Contributor
      has been advised of the possibility of such damages.

   9. Accepting Warranty or Additional Liability. While redistributing
      the Work or Derivative Works thereof, You may choose to offer,
      and charge a fee for, acceptance of support, warranty, indemnity,
      or other liability obligations and/or rights consistent with this
      License. However, in accepting such obligations, You may act only
      on Your own behalf and on Your sole responsibility, not on behalf
      of any other Contributor, and only if You agree to indemnify,
      defend, and hold each Contributor harmless for any liability
      incurred by, or claims asserted against, such Contributor by reason
      of your accepting any such warranty or additional liability.

   END OF TERMS AND CONDITIONS

   APPENDIX: How to apply the Apache License to your work.

      To apply the Apache License to your work, attach the following
      boilerplate notice, with the fields enclosed by brackets "[]"
      replaced with your own identifying information. (Don't include
      the brackets!)  The text should be enclosed in the appropriate
      comment syntax for the file format. We also recommend that a
      file or class name and description of purpose be included on the
      same "printed page" as the copyright notice for easier
      identification within third-party archives.

   Copyright 2019-present Bytedance Inc.

   Licensed under the Apache License, Version 2.0 (the "License");
   you may not use this file except in compliance with the License.
   You may obtain a copy of the License at

       http://www.apache.org/licenses/LICENSE-2.0

   Unless required by applicable law or agreed to in writing, software
   distributed under the License is distributed on an "AS IS" BASIS,
   WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
   See the License for the specific language governing permissions and
   limitations under the License.
```
