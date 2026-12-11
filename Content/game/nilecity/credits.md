# 나일 도시 — 에셋 출처

| 파일 | 원본 | 라이선스 |
|------|------|----------|
| `raw/game/nilecity/models/statue_*.glb` · `raw/game/nilecity/models/crops_*.glb` | Kenney "Nature Kit" 2.1 (<https://kenney.nl/assets/nature-kit>) — 조각상 넷(`statue_obelisk` · `statue_head` · `statue_column` · `statue_block`) · 밭(`crops_wheat_stage_a` · `crops_wheat_stage_b` — 밭 흙은 공용 `raw/common/models/kenney_nature_kit/`). 색 상자(`nilecity/prefabs/blockbuilding.prefab.xml`)로 그리는 밭 · 조각상 자리용. 묶음 <https://kenney.nl/media/pages/assets/nature-kit/37ac38a37b-1677698939/kenney_nature-kit.zip> (SHA-256 `fa7974a0d342bfe63c38664ba9f8ec1a4aab8ea25f099bdc56870e33588c4d9d`), `License.txt` 원문 "License: (Creative Commons Zero, CC0)" | CC0 1.0 |
| `raw/game/nilecity/models/building_type_*.glb` · `raw/game/nilecity/models/fence_low.glb` · `raw/game/nilecity/models/path_short.glb` · `raw/game/nilecity/models/planter.glb` · `raw/game/nilecity/textures/suburban_colormap.png` | Kenney "City Kit (Suburban)" (<https://kenney.nl/assets/city-kit-suburban>) — 집 여덟 종 · 낮은 울타리 · 보도 · 화분 | CC0 1.0 |

- 나일 도시 미니게임(`nilecity/`)의 모델은 모두 한 장의 팔레트 텍스처(`suburban_colormap`)에서 색을 읽는다. 게임은 `PrimitiveLook::_texturePath` 로 그것을 걸고,
  서비스 건물은 색을 곱해 종류를 보인다. Nature Kit 모델(조각상 · 밭)은 텍스처 없이 키트 머티리얼 색을 정점 색으로 굽는다.
  밭 · 조각상은 아직 색 상자로 그린다. 건물 표(`CityBuildingViewComponent::hasModel`)에 이 메시를 이어야 쓰인다.
