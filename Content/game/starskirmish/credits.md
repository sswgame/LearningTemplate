# RTS 매치 — 에셋 출처

| 파일 | 원본 | 라이선스 |
|------|------|----------|
| `raw/game/starskirmish/models/kaykit_space/*` · `raw/game/starskirmish/textures/kaykit_space.png` | KayKit "Space Base Bits 1.0" (<https://github.com/KayKit-Game-Assets/KayKit-Space-Base-Bits-1.0>, 커밋 `6dfbcac9927d06283752c4defd4882cfe0d29666`) — 지형 다섯(`terrain_low` · `terrain_tall` · `terrain_slope` · `terrain_slope_inner_corner` · `terrain_slope_outer_corner`) · 바위 넷(`rock_a` · `rock_b` · `rocks_a` · `rocks_b`) — 씬에 견본으로만 둔다 · 아틀라스 `spacebits_texture.png`. 경로 `addons/kaykit_space_base_bits/Assets/gltf/`. `Assets/LICENSE.txt` 원문 "License: (Creative Commons Zero, CC0)". 만든 이 Kay Lousberg | CC0 1.0 |
| 절벽 바위(`starskirmish/prefabs/cliff_rock_*.prefab.xml`) | Quaternius "Stylized Nature MegaKit" — 공용 원본 `raw/common/models/quaternius/nature/` 의 Rock_Medium_1 · 2 · 3(출처는 `common/credits.md`) | CC0 1.0 |
| `starskirmish/prefabs/` 의 유닛 · 건물 모델 | Kenney "Space Kit" — 공용 원본 `raw/common/models/kenney/space_kit/`(출처는 `common/credits.md`) | CC0 1.0 |

- KayKit Space Base(`raw/game/starskirmish/models/kaykit_space/`)는 `.gltf` + `.bin` 이고 색은 아틀라스(`raw/game/starskirmish/textures/kaykit_space.png`, 원본 `spacebits_texture.png` 바이트 그대로)에서 읽는다. 파일 이름을 소문자로 바꾸느라
  `.gltf` 안의 버퍼 `uri` 만 새 `.bin` 이름으로 고쳤다. 키트 배치 오프셋이 없으므로 임포트 규칙 `StarSkirmish_KayKitSpaceBase` 가 먼저 맞아 옮기지 않는다.
