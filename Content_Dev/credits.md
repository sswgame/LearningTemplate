# 개발 전용 콘텐츠 — 에셋 출처

| 파일 | 원본 | 라이선스 |
|------|------|----------|
| `raw/dev/models/test_head.gltf` → `models/test_head.*` | 이 저장소에서 합성(구 셋 + 모프 타깃 일곱 · Talk 가중치 클립 · Idle 머리 회전) | 이 저장소 |
| `voice/test_line.wav` → `voice/test_line.visemes.xml` | 이 저장소에서 합성(120 Hz 배음 + 두 포먼트 봉우리 모음 넷 · 높은 대역 잡음, 16 kHz 모노) | 이 저장소 |
| 환경 쇼케이스 식생(`maps/env_showcase.scene.xml` 의 꽃 · 덤불 · 나무 · 바위 레이어) | Quaternius "Stylized Nature MegaKit" — 공용 원본 `raw/common/models/quaternius/nature/`(출처는 `common/credits.md`). 식생 구간 머티리얼은 `common/materials/quaternius/`(foliage.hlsl — 바람 · 페이드). 예전 Kenney Nature Kit 나무 · 덤불 · 꽃 · 그루터기 · 통나무는 지웠다 | CC0 1.0 |
| `heightfields/valley.layerweights` | 일회성 스크립트(저장소에 없음, git 이력)로 만든 절차 생성 데이터. 높이 원본 `raw/common/heightfields/valley*.png` 는 공용 팩이다(출처는 `common/credits.md`) | 이 저장소 |
| `raw/dev/models/avatar_sample_d.vrm` · `raw/dev/textures/extracted/vrm_character_textures/*.png`(임포트가 꺼낸 내장 이미지, 이름은 내용 키) | VRoid Project "AvatarSample_D"(VRoid Studio 알파판 샘플, VRM 0.x) — <https://opengameart.org/content/vroid-studio-cc0-models> 에서 받음. 원 출처 · 조건: <https://vroid.pixiv.help/hc/en-us/articles/4402614652569-Do-VRoid-Studio-s-sample-models-come-with-conditions-of-use>. 텍스처 원본은 모델 임포트가 VRM 에 든 이미지를 그대로 꺼낸 것 | CC0 1.0 |
| `raw/dev/models/crate_medium.glb` | Kenney "Blaster Kit"(묶음 출처는 `common/credits.md`) — 나무 상자(파괴 쇼케이스) | CC0 1.0 |
| `raw/dev/models/brick_wall.gltf` · `raw/dev/models/barrel.gltf` | 이 저장소에서 만든 상자 · 원기둥(파괴 쇼케이스) | 이 저장소 |
| `raw/dev/textures/post_process/*.png` → `textures/post_process/*.dds` | 일회성 파이썬 스크립트로 만든 후처리 시나리오 텍스처(원본 PNG 가 정본 — 스크립트는 지웠다)(컬러 그레이딩 LUT 띠 · 블룸 먼지 마스크) | 이 저장소 |
| `raw/dev/textures/gameart2d/adventure_girl/idle_1.png` → `textures/gameart2d/adventure_girl/idle_1.dds` | GameArt2D "Adventurer Girl - Free Sprites" (<https://www.gameart2d.com/adventurer-girl---free-sprites.html>, 라이선스 <https://www.gameart2d.com/license.html>: Freebies 는 CC0) — 묶음 <https://www.gameart2d.com/uploads/3/0/9/1/30917885/adventure_girl.zip> (SHA-256 `dee3c944f21cac7475d9f107d7055c07a7acdc4f2eb7612be48c2842417749d5`, 2026-12-24 받음)의 `png/Idle (1).png` 를 바이트 그대로(SHA-256 `1e3603deddb95cf9096eed842b4a860cd11f928d24dd186d31fb192c22a459dc`) 이름만 바꿈. 분대전 터치 일러스트 | CC0 1.0 |
| `raw/dev/grooms/side_part_bob.abc`(SHA-256 `f25e368104ee4eef412934bdc0bf88bc9ea27618be114058ca072106a9734707`) → `grooms/side_part_bob.groom` | 일회성 스크립트(저장소에 없음)로 만든 옆 가르마 단발 그룸(2400 가닥 × 12 점). 절차로 놓은 뼈대에 Blender 4.5.0 에 든 헤어 노드 에셋 `procedural_hair_node_assets.blend`(Blender Foundation)의 Clump · Frizz 를 걸고 Alembic 으로 내보냈다. 원본: <https://download.blender.org/release/Blender4.5/blender-4.5.0-windows-x64.zip>(SHA-256 `2ee75e9466d293a784fdf020f60fe1309c1e0610ecf73c64f1fc09b01e5eec56`, 2026-12-25 에 받음), 라이선스는 묶음 안 `4.5/datafiles/assets/LICENSE`: <https://creativecommons.org/publicdomain/zero/1.0/> | 노드 CC0 1.0 · 모양 이 저장소 |
| `textures/twod/*.dds` | 이 저장소에서 코드로 그린 2D 데모 픽셀 아트(스프라이트 · 타일 · 노멀 맵, 커밋 `1fb09535c`) | 이 저장소 |

- 테스트 머리 · 음성은 얼굴 애니메이션 테스트(`FacialAnimationTest`) 자료입니다 — KayKit 캐릭터에는 모프 타깃이 없습니다.
