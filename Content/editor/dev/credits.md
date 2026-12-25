# 개발 전용 콘텐츠(editor) — 에셋 출처

| 파일 | 원본 | 라이선스 |
|------|------|----------|
| `raw/dev/editor/models/avatar/test_head.gltf` → `models/avatar/test_head.*` | 이 저장소에서 합성(구 셋 + 모프 타깃 일곱 · Talk 가중치 클립 · Idle 머리 회전) | 이 저장소 |
| 환경 쇼케이스 식생(`maps/surface/env_showcase.scene.xml` 의 꽃 · 덤불 · 나무 · 바위 레이어) | Quaternius "Stylized Nature MegaKit" — 공용 원본 `raw/common/models/quaternius/nature/`(출처는 `common/credits.md`). 식생 구간 머티리얼은 `common/materials/quaternius/`(foliage.hlsl — 바람 · 페이드). 예전 Kenney Nature Kit 나무 · 덤불 · 꽃 · 그루터기 · 통나무는 지웠다 | CC0 1.0 |
| `heightfields/valley.layerweights` | 일회성 스크립트(저장소에 없음, git 이력)로 만든 절차 생성 데이터. 높이 원본 `raw/common/heightfields/valley*.png` 는 공용 팩이다(출처는 `common/credits.md`) | 이 저장소 |
| `raw/dev/editor/models/avatar/avatar_sample_d.vrm` · `raw/dev/editor/textures/extracted/vrm_character_textures/*.png`(임포트가 꺼낸 내장 이미지, 이름은 내용 키) | VRoid Project "AvatarSample_D"(VRoid Studio 알파판 샘플, VRM 0.x) — <https://opengameart.org/content/vroid-studio-cc0-models> 에서 받음. 원 출처 · 조건: <https://vroid.pixiv.help/hc/en-us/articles/4402614652569-Do-VRoid-Studio-s-sample-models-come-with-conditions-of-use>. 텍스처 원본은 모델 임포트가 VRM 에 든 이미지를 그대로 꺼낸 것 | CC0 1.0 |
| `raw/dev/editor/models/fracture/crate_medium.glb` | Kenney "Blaster Kit"(묶음 출처는 `common/credits.md`) — 나무 상자(파괴 쇼케이스) | CC0 1.0 |
| `raw/dev/editor/models/fracture/brick_wall.gltf` · `raw/dev/editor/models/fracture/barrel.gltf` | 이 저장소에서 만든 상자 · 원기둥(파괴 쇼케이스) | 이 저장소 |

- 테스트 머리 · 음성은 얼굴 애니메이션 테스트(`FacialAnimationTest`) 자료입니다 — KayKit 캐릭터에는 모프 타깃이 없습니다.
