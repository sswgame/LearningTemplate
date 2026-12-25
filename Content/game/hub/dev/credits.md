# 개발 전용 콘텐츠(game) — 에셋 출처

| 파일 | 원본 | 라이선스 |
|------|------|----------|
| `voice/test_line.wav` → `voice/test_line.visemes.xml` | 이 저장소에서 합성(120 Hz 배음 + 두 포먼트 봉우리 모음 넷 · 높은 대역 잡음, 16 kHz 모노) | 이 저장소 |
| `raw/dev/game/textures/post_process/*.png` → `textures/post_process/*.dds` | 일회성 파이썬 스크립트로 만든 후처리 시나리오 텍스처(원본 PNG 가 정본 — 스크립트는 지웠다)(컬러 그레이딩 LUT 띠 · 블룸 먼지 마스크) | 이 저장소 |
| `raw/dev/game/textures/gameart2d/adventure_girl/idle_1.png` → `textures/gameart2d/adventure_girl/idle_1.dds` | GameArt2D "Adventurer Girl - Free Sprites" (<https://www.gameart2d.com/adventurer-girl---free-sprites.html>, 라이선스 <https://www.gameart2d.com/license.html>: Freebies 는 CC0) — 묶음 <https://www.gameart2d.com/uploads/3/0/9/1/30917885/adventure_girl.zip> (SHA-256 `dee3c944f21cac7475d9f107d7055c07a7acdc4f2eb7612be48c2842417749d5`, 2026-12-24 받음)의 `png/Idle (1).png` 를 바이트 그대로(SHA-256 `1e3603deddb95cf9096eed842b4a860cd11f928d24dd186d31fb192c22a459dc`) 이름만 바꿈. 분대전 터치 일러스트 | CC0 1.0 |
| `raw/dev/game/grooms/side_part_bob.abc`(SHA-256 `f25e368104ee4eef412934bdc0bf88bc9ea27618be114058ca072106a9734707`) → `grooms/side_part_bob.groom` | 일회성 스크립트(저장소에 없음)로 만든 옆 가르마 단발 그룸(2400 가닥 × 12 점). 절차로 놓은 뼈대에 Blender 4.5.0 에 든 헤어 노드 에셋 `procedural_hair_node_assets.blend`(Blender Foundation)의 Clump · Frizz 를 걸고 Alembic 으로 내보냈다. 원본: <https://download.blender.org/release/Blender4.5/blender-4.5.0-windows-x64.zip>(SHA-256 `2ee75e9466d293a784fdf020f60fe1309c1e0610ecf73c64f1fc09b01e5eec56`, 2026-12-25 에 받음), 라이선스는 묶음 안 `4.5/datafiles/assets/LICENSE`: <https://creativecommons.org/publicdomain/zero/1.0/> | 노드 CC0 1.0 · 모양 이 저장소 |
| `textures/ies/oval_spot.ies` | 이 저장소에서 합성(LM-63-2002 Type C, 수직각 6 · 수평각 3 의 타원 배광 숫자 표. 실제 기구를 잰 값이 아니다) | 이 저장소 |

- 테스트 머리 · 음성은 얼굴 애니메이션 테스트(`FacialAnimationTest`) 자료입니다 — KayKit 캐릭터에는 모프 타깃이 없습니다.
