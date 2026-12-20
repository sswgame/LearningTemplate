# 사격장 — 에셋 출처

| 파일 | 원본 | 라이선스 |
|------|------|----------|
| `raw/game/shooter3d/textures/crosshair.png` | Kenney "Starter Kit FPS" `sprites/crosshair.png` | CC0 1.0 |
| `raw/game/shooter3d/textures/hitmarker.png` | Kenney "Starter Kit FPS" `sprites/hit.png` | CC0 1.0 |
| `raw/game/shooter3d/models/kaykit_dungeon/*.glb` · `raw/game/shooter3d/textures/kaykit_dungeon.png` | KayKit "Dungeon Remastered 1.0" (<https://github.com/KayKit-Game-Assets/KayKit-Dungeon-Remastered-1.0>, 커밋 `b0ca9bd96a8072ab36a3a5464f00ed1e06a16d07`) — 벽 다섯(`wall` · `wall_half` · `wall_corner` · `wall_doorway` · `wall_broken`) · 바닥 둘 · 기둥 둘(`pillar` · `column`) · 엄폐물(`barrier*` 넷 · `crates_stacked` · `box_large` · `box_small` · `barrel_large` · `barrel_small` · `keg`), 큐브 벽 · 엄폐물(`Wall_*` · `Cover_*`) 자리용 · 아틀라스 `Assets/texture/dungeon_texture.png`. 경로 `addons/kaykit_dungeon_remastered/Assets/gltf/<이름>.gltf.glb`. `Assets/LICENSE.txt` 원문 "License: (Creative Commons Zero, CC0)". 만든 이 Kay Lousberg | CC0 1.0 |
| `raw/game/shooter3d/textures/polyhaven/<에셋>/*_2k.jpg` | Poly Haven 스캔 텍스처(<https://polyhaven.com/textures>) 셋 — `concrete_floor_worn_001`(Dimitrios Savva · Rico Cilliers, 3 m) · `concrete_block_wall`(Charlotte Baglioni, 2 m) · `container_side`. `api.polyhaven.com/files/<에셋>` 의 2k JPG 셋(`diff` · `nor_gl` · `arm`, MD5 대조) | CC0 1.0 |

- 사격장의 스프라이트 원본: <https://github.com/KenneyNL/Starter-Kit-FPS> (커밋 `185fd2326d74a5cf858cffc616f87cf9696f9cc0`). 에셋(2D 스프라이트 · 3D 모델 · 소리)은
  [CC0](https://creativecommons.org/publicdomain/zero/1.0/), 코드는 MIT 입니다. 우리는 스프라이트 둘만 옮겼고 코드는 쓰지 않았습니다.
- 원본은 `raw/game/shooter3d/models/` · `raw/game/shooter3d/textures/` 에 두고, 엔진이 읽는 `game/shooter3d/models/*.mesh` · `game/shooter3d/textures/*.dds` 는 `App --import-models` ·
  `App --import-textures` 가 같은 콘텐츠 경로(`Content/`)에 만든다. 파일 이름은 원본의 camelCase · `-` 를 소문자 `_` 로 바꾼 것이다.
- KayKit Dungeon 모델은 `models/kaykit_dungeon/<이름>.mesh` 로 임포트된다(원본의 `.gltf.glb` 를 `.glb` 로 줄인 이름). 색은 `textures/kaykit_dungeon.dds` 에서
  읽는다. 맵(`shooter3d/maps/arena.scene.xml`)은 이 메시를 경기장 밖 전시 줄(`Cc0.*`)에만 둔다.
- 사격장 아레나의 바닥 · 벽 · 엄폐물(블로커 크기 큐브)은 Poly Haven 스캔 텍스처(`materials/floor` · `wall` · `cover.material` — 월드 좌표 타일링, 출처는 위 표)이고, 소품(`Ph.*`)은
  Poly Haven 스캔 모델이다 — 원본과 출처는 공용 팩(`common/credits.md`)에 있다.
