# 공용 팩 — 에셋 출처

묶음(Kenney Interface Sounds · Impact Sounds · Blaster Kit · Quaternius · KayKit · Poly Haven …)마다 출처 · 라이선스 · 해시는 이 파일 한 곳이다. 같은 묶음을 쓰는 게임의 credits 는 파일과 묶음 이름만 적고 여기를 가리킨다.

기본 글꼴(Pretendard)과 화면 아이콘(IconPark)은 엔진 팩에 있다. 출처와 라이선스 전문(OFL-1.1 · Apache-2.0)은 `Content/engine/resource/credits.md` 다.

**Quaternius 라이선스 확인(2026-11-08).** 아래 Quaternius 묶음 여덟(Universal Base Characters · Universal Animation Library 1 · 2 · Stylized Nature · Medieval Village · Fantasy Props MegaKit · Sci-Fi Essentials Kit · Modular Character Outfits - Fantasy)은 각 묶음 페이지(itch.io · quaternius.com/packs)가 "Free to use in personal, educational and commercial projects. (CC0 License)" 로 밝힌다. quaternius.com/license.html 의 QAL v1.0(8/28/2026, 원본 재배포 금지)은 7 절에서 이미 받은 에셋에 소급하지 않는다고 적는다. 새로 받는 Quaternius 묶음은 그 묶음 페이지가 CC0 일 때만 들인다 — QAL 묶음은 원본을 저장소에 둘 수 없으니 다른 CC0 출처를 쓴다.

| 파일 | 원본 | 라이선스 |
|------|------|----------|
| `raw/common/models/quaternius/bodies/superhero_*_fullbody.gltf` · `*.bin` · `raw/common/textures/quaternius/bodies/*.png` | Quaternius "Universal Base Characters" Standard(무료판, <https://quaternius.itch.io/universal-base-characters>) — `Base Characters/Godot - UE` 의 glTF 둘과 텍스처. 텍스처는 `raw/common/textures/` 로 옮겨 glTF 의 uri 를 고쳤고, 파일 이름은 소문자로 바꿨다(묶음 glTF 가 `*_normal_png.png` 로 가리키던 노멀 둘은 `*_normal.png` 로 — 노멀 텍스처 규칙이 이름 꼬리로 고른다). 쓰지 않는 사본(`*_BaseColor_png.png`)은 뺐다 | CC0 1.0 |
| `raw/common/models/quaternius/outfits/*.gltf` · `*.bin` · `raw/common/models/quaternius/hair/*` | Quaternius "Modular Character Outfits - Fantasy" Standard(무료판, <https://quaternius.com>) — 마을 사람 옷(농부 · 레인저, 레인저 두건 포함)과 머리카락 · 눈썹 · 수염. 몸과 같은 UBC 리그다 | CC0 1.0 |
| `raw/common/models/quaternius/animations/ual1_standard.glb` · `ual2_standard.glb` | Quaternius "Universal Animation Library" 1 · 2 Standard(무료판, <https://quaternius.itch.io/universal-animation-library>, <https://quaternius.itch.io/universal-animation-library-2>) — `Unreal-Godot/UAL*_Standard.glb`(위 기본 캐릭터와 같은 뼈대의 클립 묶음) | CC0 1.0 |
| `raw/common/models/quaternius/animations/ubc_two_hand_rifle.glb` | 이 저장소에서 두 CC0 원본을 합친 클립 둘(2026-12-25). 몸 · 뼈대 · 척추 · 오른팔은 위 UAL1 의 `Pistol_Aim_Neutral` · `Pistol_Shoot`, 왼 쇄골 · 왼손가락은 Mesh2Motion `static/assets/human/animations/rifle-fire.glb` 의 `Rifle_Fire` 첫 자세이고, 왼팔은 손바닥이 총열 아래를 받치게 풀었다. 원본 <https://github.com/Mesh2Motion/mesh2motion-app/tree/342da14956893dab0d2a4687588c2ce09f423e01> (SHA-256 `eb94aed2543bf06f74482b697e69cb0badbf57d98fdb13ef82af859dfd7d2d30`) — README 가 아트 에셋(모델 · 리그 · 애니메이션)을 CC0 로 밝힌다(`LICENSE-CC0.MD`) | CC0 1.0 |
| `raw/common/models/quaternius/nature/*.gltf` · `*.bin` · `raw/common/textures/quaternius/nature/*.png` | Quaternius "Stylized Nature MegaKit" Standard(무료판, <https://quaternius.itch.io/stylized-nature-megakit>) — `glTF/` 에서 나무 · 덤불 · 꽃 · 바위 17 개와 그 텍스처. 텍스처를 `raw/common/textures/` 로 옮겨 uri 를 고쳤고 파일 이름을 소문자로 바꿨다 | CC0 1.0 |
| `raw/common/models/quaternius/village/*.gltf` · `*.bin` · `raw/common/textures/quaternius/village/*.png` | Quaternius "Medieval Village MegaKit" Standard(무료판, <https://quaternius.itch.io/medieval-village-megakit>) — `glTF/` 에서 나무 울타리 · 수레 3 개와 그 텍스처(위와 같이 옮김) | CC0 1.0 |
| `raw/common/models/quaternius/props/*.gltf` · `*.bin` · `raw/common/textures/quaternius/props/*.png` | Quaternius "Fantasy Props MegaKit" Standard(무료판, <https://quaternius.itch.io/fantasy-props-megakit>) — `Exports/glTF/` 에서 벤치 · 통 · 상자 · 물약 · 동전 · 깃발 6 개와 그 텍스처(위와 같이 옮김) | CC0 1.0 |
| `raw/common/models/quaternius/scifi/enemy_*.gltf` · `*.bin` · `*.clips.json` · `raw/common/textures/quaternius/scifi/t_enemies*.png` | Quaternius "Sci-Fi Essentials Kit" Standard — `glTF/` 의 Enemy_QuadShell · Enemy_Trilobite(스킨 · 클립 포함)와 그 텍스처. `*.clips.json`(공격 클립의 Impact 알림)은 이 저장소에서 더했다 | CC0 1.0 |
| `raw/common/models/quaternius/scifi/gun_*.gltf` · `*.bin` · `raw/common/textures/quaternius/scifi/*.png` | Quaternius "Sci-Fi Essentials Kit" Standard(무료판, <https://quaternius.com>) — `glTF/` 의 Gun_Rifle · Gun_Pistol · Gun_Sniper 와 그 텍스처(이름은 소문자로, 그림 경로는 raw/common/textures 로, 메시 마디에 Y -90 도 회전을 넣어 총열을 엔진 규약 -Z 로 옮김) | CC0 1.0 |
| `sounds/kenney/interface_sounds/*.ogg` | Kenney "Interface Sounds" 1.0 (<https://kenney.nl/assets/interface-sounds>) — `Audio/*.ogg` 가운데 40 개 | CC0 1.0 |
| `sounds/kenney/impact_sounds/*.ogg` | Kenney "Impact Sounds" (<https://kenney.nl/assets/impact-sounds>) — `Audio/*.ogg` 가운데 95 개 | CC0 1.0 |
| `sounds/kenney/rpg_audio/*.ogg` | Kenney "RPG Audio" (<https://kenney.nl/assets/rpg-audio>) — `Audio/*.ogg` 가운데 40 개 | CC0 1.0 |
| `sounds/kenney/scifi_sounds/*.ogg` | Kenney "Sci-fi Sounds" (<https://kenney.nl/assets/sci-fi-sounds>) — `Audio/*.ogg` 가운데 29 개 | CC0 1.0 |
| `sounds/rubber_duck/sfx100v2/*.ogg` | OpenGameArt "100 CC0 SFX #2" — 만든 이 rubberduck (<https://opengameart.org/content/100-cc0-sfx-2>) — 스위치 2 개 · 금속 타격 2 개 | CC0 1.0 |
| `sounds/rubber_duck/creature_sfx/*.ogg` | OpenGameArt "80 CC0 creature SFX" — 만든 이 rubberduck (<https://opengameart.org/content/80-cc0-creature-sfx>) — 괴물 울음 3 개 · 비명 1 개 · 사람 소리 1 개 | CC0 1.0 |
| `sounds/bretbernhoft/static/*.ogg` | OpenGameArt "Frequency Static Sound Effects" — 만든 이 bretbernhoft (<https://opengameart.org/content/frequency-static-sound-effects>) — `static5.wav` 의 0.4 초를 잘라 Ogg Vorbis 로 바꿈 | CC0 1.0 |
| `music/subspaceaudio/chiptune_adventures/*.ogg` | OpenGameArt "4 Chiptunes (Adventure)" — 만든 이 Juhani Junkala(SubspaceAudio) (<https://opengameart.org/content/4-chiptunes-adventure>) — OGG 묶음의 첫 곡 Stage 1(리듬 미니게임) | CC0 1.0 |
| `music/cynicmusic/battle_theme/battle_theme_a.ogg` | OpenGameArt "Battle Theme A" — 만든 이 cynicmusic (<https://opengameart.org/content/battle-theme-a>), 2026-12-25 받음 — mp3 를 Ogg Vorbis 로 바꿈(라디오 방송 · 법정 대화) | CC0 1.0 |
| `dev/game/music/everything_is_free/hydrogen/hydrogen_synth.ogg` · `hydrogen_drums.ogg` | Software-Entwicklungskit "Hydrogen"(앨범 "Everything is Free", <https://github.com/ichbinsoftware/everythingisfree>, 커밋 `e1d0d5c0422d2626c211d5d877e6f69c37ce8712`, 라이선스 <https://creativecommons.org/publicdomain/zero/1.0/>, 2026-12-24 받음) — `src/1.Hydrogen/` 의 `1.Hydrogen_Stem_MINILOGUE SYNTH.m4a`(SHA-256 `2b4e24917505b49517b95fdd459eec0aa6b9967c320a2fb1fc2fbcae1a2c4974`) · `1.Hydrogen_Stem_MAIN DRUMS.m4a`(SHA-256 `81099782a9fbfe30085d2227fbcfad6b719e5d18d88fbe253e2b0fdaf2adaf99`)의 124 ~ 147 마디(132 BPM · 4/4, 2094545 프레임, 48 kHz 스테레오)를 PyAV 19.1.0 으로 풀어 python-soundfile 0.14.0 으로 Ogg Vorbis(`compression_level` 0.6)로 바꿈. 결과 SHA-256 `262981bd3117b73d0d79256d56bb0e4ce1eca2f6ddc2f7fd62329af5b46a6c4a` · `85b7e9e92f8e82811a63738d45e0482abadb6befb535cfb6ab258309c9361002` | CC0 1.0 |
| `sounds/usc_optical/skids/classic_car_skid.ogg` | Internet Archive "SSE Library: VEHICLES" — USC Optical Sound Effects Library 의 테이프(Craig Smith 제공) (<https://archive.org/details/SSE_Library_VEHICLES>) — `SKID/VEHSkid_Classic car skid_CS_USC.wav` 의 1.4 초를 잘라 Ogg Vorbis 로 바꿈 | CC0 1.0 |
| `sounds/kenney/music_jingles/*.ogg` | OpenGameArt "85 Short Music Jingles" — 만든 이 Kenney (<https://opengameart.org/content/85-short-music-jingles>), 2026-12-25 받음 | CC0 1.0 |
| `sounds/rubber_duck/rpg_sfx/*.ogg` | OpenGameArt "80 CC0 RPG SFX" — 만든 이 rubberduck (<https://opengameart.org/content/80-cc0-rpg-sfx>), 2026-12-25 받음 | CC0 1.0 |
| `sounds/rubber_duck/bang_sfx/*.ogg` | OpenGameArt "25 CC0 bang / firework SFX" — 만든 이 rubberduck (<https://opengameart.org/content/25-cc0-bang-firework-sfx>), 2026-12-25 받음 | CC0 1.0 |
| `sounds/rubber_duck/breaking_sfx/*.ogg` | OpenGameArt "75 CC0 breaking / falling / hit SFX" — 만든 이 rubberduck (<https://opengameart.org/content/75-cc0-breaking-falling-hit-sfx>), 2026-12-25 받음 | CC0 1.0 |
| `sounds/star_ninjas/sword/*.ogg` | OpenGameArt "20 Sword Sound Effects (Attacks and Clashes)" — 만든 이 StarNinjas (<https://opengameart.org/content/20-sword-sound-effects-attacks-and-clashes>), 2026-12-25 받음 | CC0 1.0 |
| `sounds/artisticdude/swishes/*.ogg` | OpenGameArt "Swishes Sound Pack" — 만든 이 artisticdude (<https://opengameart.org/content/swishes-sound-pack>), 2026-12-25 받음 | CC0 1.0 |
| `sounds/independent_nu/hits/*.ogg` | OpenGameArt "37 hits/punches" — 만든 이 Independent.nu (<https://opengameart.org/content/37-hitspunches>), 2026-12-25 받음 | CC0 1.0 |
| `sounds/hael_db/yells/*.ogg` | OpenGameArt "Male Grunt/Yelling sounds" — 만든 이 HaelDB (<https://opengameart.org/content/male-gruntyelling-sounds>), 2026-12-25 받음 | CC0 1.0(페이지의 OGA-BY 3.0 · CC0 가운데 CC0) |
| `sounds/bart/free_firearm_library/*.ogg` | OpenGameArt "The Free Firearm Sound Library" — 만든 이 bart(올린 이) (<https://opengameart.org/content/the-free-firearm-sound-library>), 2026-12-25 받음 | CC0 1.0 |
| `sounds/usc_optical/{alarms,animals,bells,bullets,chains,crowds,dirt_sand,doors,fight,fire,rocks,tools,water,weapons,wind,wood}/*.ogg` | Internet Archive "SSE Library" 열여섯 묶음 — USC Optical Sound Effects Library 의 테이프(Craig Smith 제공) (<https://archive.org/details/SSE_Library_ANIMALS> 처럼 `SSE_Library_<폴더 이름 대문자>`), 2026-12-27 받음 — wav 38 개에서 소리 한 덩어리나 몇 초를 잘라 모노 Ogg Vorbis 로 바꿈(농장 · 서부 · 사원 · 격투 · 탈출 미니게임용 가축 · 말 · 채찍 · 돌 · 문 · 종 · 사이렌 · 관중). 묶음마다 메타데이터의 `licenseurl` 이 CC0 다 | CC0 1.0 |
| `music/komiku/poupis_incredible_adventures/*.ogg` | Komiku "Poupi's Incredible Adventures !" (<https://loyaltyfreakmusic.com/music/poupis-incredible-adventures/>, 만든 이의 사이트가 CC-0 로 표시), 2026-12-27 받음 — mp3 70 곡 가운데 아홉 곡을 Ogg Vorbis 로 바꿈. 동봉 `Licence CC0.txt` 는 Content ID 등록 같은 사유화를 하지 말라고 당부한다 | CC0 1.0 |
| `music/komiku/{its_time_for_adventure_vol1,its_time_for_adventure_vol2,its_time_for_adventure_vol3,its_time_for_adventure_vol4,its_time_for_adventure_vol5,tale_on_the_late,the_adventure_goes_on_vol1,incredible_kart_game,ultra_person_vol1}/*.ogg` | Komiku 앨범 아홉(<https://loyaltyfreakmusic.com/music/time-for-adventure-vol-1/> · `its-time-for-adventure-vol-2` ~ `vol-5` · `tale-on-the-late` · `the-adventure-goes-on-vol-1` · `incredible-kart-game` · `ultra-person-vol1`, 만든 이의 사이트가 앨범마다 CC-0 로 표시), 2026-12-27 받음 — mp3 123 곡 가운데 32 곡을 Ogg Vorbis 로 바꿈(대전 · 전술 · 모험 · 농장 · 서부 · 탈출 · 도시 미니게임의 배경 음악과 승패 징글). 여덟 앨범은 동봉 `Licence CC0.txt` 가 있고 Incredible Kart Game 은 페이지 표시뿐이다. 만든 이의 FAQ 는 Content ID 등록과 스트리밍 배급사 제출을 하지 말라고 적는다 | CC0 1.0 |
| `sounds/beatscribe/fanfares/*.ogg` | Beatscribe "homebrew_vgm" (<https://github.com/Beatscribe/homebrew_vgm/tree/5a82f88b87bb442499685c494b7a96278121b4c7>), 2026-12-27 받음 — `SNES/ogg/*.ogg` 18 개(승리 · 패배 · 보스 등장 · 보물 · 시간 임박 팡파르, 바이트 그대로). 저장소에 LICENSE 파일은 없고 README 가 CC0 를 밝힌다 | CC0 1.0 |
| `raw/common/models/kenney/nature_kit/*.glb` | Kenney "Nature Kit" 2.1 (<https://kenney.nl/assets/nature-kit>) — 여러 게임이 쓰는 밭 흙 둘(`crops_dirt_row` · `crops_dirt_single`). 묶음 <https://kenney.nl/media/pages/assets/nature-kit/37ac38a37b-1677698939/kenney_nature-kit.zip> (SHA-256 `fa7974a0d342bfe63c38664ba9f8ec1a4aab8ea25f099bdc56870e33588c4d9d`) 의 `Models/GLTF format/<원본 이름>.glb`, `License.txt` 원문 "License: (Creative Commons Zero, CC0)" | CC0 1.0 |
| `raw/common/textures/blaster/blaster_colormap.png` | Kenney "Blaster Kit" (<https://kenney.nl/assets/blaster-kit>) — 팔레트 텍스처(활 · 화살이 `blaster_palette` 머티리얼로 쓴다. 총 모델은 Sci-Fi Essentials 로 바꿨다) | CC0 1.0 |
| `raw/common/models/kaykit/*.glb` · `raw/common/textures/kaykit/kaykit_knight.png` · `raw/common/textures/kaykit/kaykit_rogue.png` · `raw/common/textures/kaykit/kaykit_skeleton.png` | KayKit "Character Pack: Adventurers 1.0" (<https://github.com/KayKit-Game-Assets/KayKit-Character-Pack-Adventures-1.0>) — 캐릭터 `knight` · `rogue`(41 관절 리그 · 클립 76 — 무기 · 방패는 본에 붙은 `parts/*.mesh`), 그리고 "Character Pack: Skeletons 1.0" (<https://github.com/KayKit-Game-Assets/KayKit-Character-Pack-Skeletons-1.0>) — `skeleton_minion` · `skeleton_warrior` · `skeleton_rogue`(클립 95) · 무기 `skeleton_axe` · `skeleton_blade` · `skeleton_shield_small_a`. 만든 이 Kay Lousberg (www.kaylousberg.com) | CC0 1.0 |
| `raw/common/models/kaykit/furniture/*` · `raw/common/textures/kaykit/kaykit_furniture.png` | KayKit "Furniture Bits 1.0" (<https://github.com/KayKit-Game-Assets/KayKit-Furniture-Bits-1.0>, 만든 이 Kay Lousberg) — `addons/*/Assets/gltf/` 에서 쓰는 모델만. 이름을 소문자 `_` 로 바꾸고 glTF 의 버퍼 · 그림 uri 를 고쳤다(정점 바이트 그대로). 압축 SHA-256 `973ba87b154d7e734531253314df07e8b1bf2d76cda2a79dc63ee9bc07af9a02`, 2026-12-24 받음, 동봉 `LICENSE.txt` "License: (Creative Commons Zero, CC0)" (<https://github.com/KayKit-Game-Assets/KayKit-Furniture-Bits-1.0/blob/main/LICENSE.txt>) | CC0 1.0 |
| `raw/common/models/kaykit/restaurant/*` · `raw/common/textures/kaykit/kaykit_restaurant.png` | KayKit "Restaurant Bits 1.0" (<https://github.com/KayKit-Game-Assets/KayKit-Restaurant-Bits-1.0>) — 변환은 위 Furniture Bits 와 같다. 압축 SHA-256 `83abc343a8bc5f275e5bec99e544a8fa2b66e9e49ee24af4fa446042fc321c07`, 2026-12-24 받음, `LICENSE.txt` CC0 (<https://github.com/KayKit-Game-Assets/KayKit-Restaurant-Bits-1.0/blob/main/LICENSE.txt>) | CC0 1.0 |
| `raw/common/models/kaykit/dungeon/*` · `raw/common/textures/kaykit/kaykit_dungeon.png` | KayKit "Dungeon Remastered 1.0" (<https://github.com/KayKit-Game-Assets/KayKit-Dungeon-Remastered-1.0>) — `addons/*/Assets/gltf/` 의 GLB(바이트 그대로, 이름만 소문자 `_`)와 `Assets/texture/dungeon_texture.png`. 압축 SHA-256 `8e92aa460f5be4252dff0cf030f92846ab74b875ce4756076ecce75b5d0c9bee`, 2026-12-24 받음, `LICENSE.txt` CC0 (<https://github.com/KayKit-Game-Assets/KayKit-Dungeon-Remastered-1.0/blob/main/LICENSE.txt>) | CC0 1.0 |
| `raw/common/models/kaykit/medieval/*` · `raw/common/textures/kaykit/kaykit_medieval.png` | KayKit "Medieval Hexagon Pack 1.0" (<https://github.com/KayKit-Game-Assets/KayKit-Medieval-Hexagon-Pack-1.0>) — 변환은 위 Furniture Bits 와 같다. 압축 SHA-256 `abe5b0c00456ab66a82883a6b16e860c419d822db5597596efccb09e57820c42`, 2026-12-24 받음, `LICENSE.txt` CC0 (<https://github.com/KayKit-Game-Assets/KayKit-Medieval-Hexagon-Pack-1.0/blob/main/LICENSE.txt>) | CC0 1.0 |
| `raw/common/models/kaykit/halloween/*` · `raw/common/textures/kaykit/kaykit_halloween.png` | KayKit "Halloween Bits 1.0" (<https://github.com/KayKit-Game-Assets/KayKit-Halloween-Bits-1.0>) — 변환은 위 Furniture Bits 와 같다. 압축 SHA-256 `dcef4652aa47155fa9506717645a9b236c5c7f44c0a57fc9634ff933fd931c88`, 2026-12-24 받음, `LICENSE.txt` CC0 (<https://github.com/KayKit-Game-Assets/KayKit-Halloween-Bits-1.0/blob/main/LICENSE.txt>) | CC0 1.0 |
| `raw/common/models/kaykit/city/*` · `raw/common/textures/kaykit/kaykit_city.png` | KayKit "City Builder Bits 1.0" (<https://github.com/KayKit-Game-Assets/KayKit-City-Builder-Bits-1.0>) — 변환은 위 Furniture Bits 와 같다. 압축 SHA-256 `0d1a41ef653751fcd718a57531c29d600be61eb71700cb7f062f75cdea0d7e0b`, 2026-12-24 받음, `LICENSE.txt` CC0 (<https://github.com/KayKit-Game-Assets/KayKit-City-Builder-Bits-1.0/blob/main/LICENSE.txt>) | CC0 1.0 |
| `raw/common/models/kaykit/knight/knight_cape_chain.glb` | 이 저장소에서 생성 — 위 `knight.glb` 의 `Knight_Cape` 메시(정점 · 법선 · UV · 인덱스)를 `rigs/kaykit/knight/knight_cape.skeleton.xml` 사슬 뼈 `cape0`~`cape3` 에 묶은 스킨드 glb. 정점 높이를 위 · 아래 두 뼈에 선형으로 나눠 가중치를 주고(`StressTestScene.cpp` 의 `createCapeSkinnedCopy` 와 같은 규칙) 역바인드는 뼈 모델 자리의 이동이다. 일회성 파이썬 스크립트로 한 번 만들었고(스크립트는 저장소에 두지 않는다 — git 이력 `3edb95697^:Scripts/dev/MakeSkinnedCape.py`) 결과 glb 만 둔다 | 이 저장소 |
| `raw/common/models/kaykit/adventurers/ubc_cape_chain.glb` | 이 저장소에서 생성 — 위 `knight_cape_chain.glb` 를 축마다 0.5 · 0.85 · 0.55 배로 줄인 것(정점 · 마디 이동 · 역바인드 이동을 같은 배율로, 법선은 역배율 뒤 정규화). UBC 몸(Quaternius 기본 캐릭터)의 어깨 폭에 맞춘 망토다. 일회성 스크립트로 한 번 만들었고 결과 glb 만 둔다 | 이 저장소 |
| `raw/common/models/quaternius/hair/hair_long_chain.glb` | 이 저장소에서 생성 — 위 Quaternius `hair_long.gltf`(CC0)의 메시(정점 · 법선 · UV · 인덱스)를 머리 사슬 뼈 `hair0`~`hair3`(정수리 뒤 → 뒷머리 끝, 모델 자리)에 다시 묶은 스킨드 glb. 뒷머리(-Z 쪽)일수록 사슬에, 높이로 이웃 두 뼈에 선형으로 나누고 앞머리 · 옆 얼굴 쪽은 뿌리 `hair0` 에 둔다. 역바인드는 뼈 모델 자리의 이동이다. 일회성 스크립트로 한 번 만들었고 결과 glb 만 둔다 | CC0 1.0 |
| `raw/common/models/quaternius/bodies/superhero_female_bust.glb` · `outfits/garment/garment_stockings.glb` · `outfits/garment/garment_top.glb` | 이 저장소에서 생성 — 위 Quaternius `superhero_female_full_body.gltf`(CC0)에 가슴 본 넷(`bust_l` · `bust_tip_l` · `bust_r` · `bust_tip_r`, spine_03 아래)과 모프 `Bust` 를 더한 몸, 그 몸의 다리(높이 0.8 m 아래)와 몸통 · 위팔을 잘라 노멀 쪽으로 2.5 mm · 6 mm 띄운 스타킹 · 상의(UV · 가중치 · 뼈대는 몸과 같다). 일회성 스크립트로 한 번 만들었고 결과 glb 만 둔다 | CC0 1.0 |
| `raw/common/models/kaykit/knight/knight_merge_helmet.glb` · `knight_merge_shield_round.glb` · `knight_merge_sword.glb` | 이 저장소에서 생성 — 위 `knight.glb` 의 본에 붙은 강체 부품(`Knight_Helmet` · `Round_Shield` · `1H_Sword`)의 정점을 바인드 포즈 모델 공간으로 옮겨 부모 본(`head` · `handslot.l` · `handslot.r`) 하나에 가중치 1 로 묶은 스킨드 glb(관절 · 역바인드는 knight 와 같다 — 병합 부품이 몸과 같은 리그를 따른다). 일회성 파이썬 스크립트로 한 번 만들었고 스크립트는 저장소에 두지 않는다 | 이 저장소 |
| `dev/game/textures/toon_showcase/toon_ramp_step.dds` · `toon_face_shadow.dds` · `palette_midtones.dds` | 이 저장소에서 생성 — 일회성 스크립트(저장소에 없음)로 만든 3 단 램프와 얼굴 그림자 문턱 지도(툰 기능 장면) | CC0 1.0 |
| `textures/makeup/freckles.dds` · `blush.dds` · `lipstick.dds` · `mascara.dds` · `face_flush.dds` · `face_flush_male.dds` · `no_flush.dds` | 이 저장소에서 생성 — `Scripts/assets/bake_assets.py`(식과 고정 씨앗만 쓴다) | CC0 1.0 |
| `textures/dye/t_ranger_dye_mask.dds` · `t_peasant_dye_mask.dds` | 이 저장소에서 생성 — `Scripts/assets/bake_assets.py`(Quaternius CC0 옷의 색 · ORM 텍스처와 UV 로 만든다) | CC0 1.0 |
| `raw/common/models/props/bow.glb` · `raw/common/models/props/arrow.glb` | 일회성 스크립트(저장소에 없음, git 이력)로 만든 페어드 애니메이션 샘플용 합성 활 · 화살(클립 `Bow_Shoot_Bow` · `Bow_Idle` · `Arrow_Nock` · `Arrow_Hidden`) | 이 저장소 |
| `raw/common/models/polyhaven/*.gltf` · `*.bin` · `raw/common/textures/polyhaven/<에셋>/*_2k.jpg` | Poly Haven 스캔 모델(<https://polyhaven.com/models>) 여덟 — `barrel_03`(Serhii Khromov) · `concrete_road_barrier`(Amal Kumar) · `industrial_pastic_container`(Galo Benivegna — 원본 이름의 오타 그대로) · `metal_jerrycan`(Sean Buckley) · `old_military_crate`(Jack Mava) · `power_box_01`(Rico Cilliers, Yann Kervran) · `propane_tank`(Slinc) · `wooden_crate_01`(James Ray Cock). 받은 것은 `api.polyhaven.com/files/<에셋>` 의 `gltf` 2k 묶음(gltf · bin · `diff` · `nor_gl` · `arm` JPG)이고, 이미지는 `raw/common/textures/polyhaven/<에셋>/` 로 옮겨 glTF 의 `uri` 를 그 상대 경로로 고쳤다(그 밖엔 바이트 그대로) | CC0 1.0 |
| `raw/common/models/kenney/space_kit/*.glb` | Kenney "Space Kit" (<https://kenney.nl/assets/space-kit>) — RTS 매치(starskirmish)의 우주선 다섯 · 격납고 셋 · 발전기 · 안테나 · 구조물 · 착륙장 · 포탑 둘 · 결정 · 분화구 | CC0 1.0 |
| `raw/common/textures/h3r2tic/tony_mc_mapface/lut_tone_tonymcmapface.png` | Tomasz Stachowiak "Tony McMapface" (<https://github.com/h3r2tic/tony-mc-mapface>, 커밋 `0f249d366c9e960aa9828818786a6d5900fd85d9`, 2026-12-11 받음) — `shader/tony_mc_mapface.dds`(48³ RGB9E5 3D LUT, SHA-256 `a492a9f4dd981e05ff5f1edbf6775ac26b8c8bbeaaecc8b48207873bf46dbdf0`)를 `py -3 -m Scripts bake-tone-lut --dds … --out …` 로 2304×48 LUT 띠(sRGB 부호화 8 비트)로 옮겼다. 결과 SHA-256 `b6b1a6f0fd98ba371cbc3e9b21a5acc4e643002cd2a45a1a59e288521dc5b3e4`. 톤 곡선 `ToneCurve::LUT` 이 읽는다 | MIT(MIT · Apache-2.0 이중 라이선스 가운데 MIT, 고지는 아래) |
| `raw/game/models/wild_west/deer.glb` | Quaternius "Ultimate Animated Animals"(묶음 페이지 <https://quaternius.com/packs/ultimateanimatedanimals.html> 의 라이선스 칸 CC0)의 사슴. 묶음의 Google Drive 가 받기 한도라 Poly Pizza 의 작가 계정 사본(<https://poly.pizza/m/T6Cs7tmMHJ>, "Licence":"CC0 1.0")을 받았다(<https://static.poly.pizza/4b6c2a41-43c7-404c-ae37-e8c4645ff93b.glb>, 2026-12-24, SHA-256 `fabf360b22eaccccd056ee99d698a9562d15aa245821f96e4fbad6db3751604e`). 바이트 그대로다 | CC0 1.0 |
| `raw/game/models/wild_west/wolf.glb` | Quaternius "Animal Pack Vol.2"(<https://opengameart.org/content/animated-animales-low-poly>, License CC0)의 `FBX/Wolf.fbx`. 묶음 <https://opengameart.org/sites/default/files/Animal%20Pack%20Vol.2%20by%20%40Quaternius.zip>(2026-12-24, SHA-256 `6d8f6789d65dbdb352ebad98a4209f26b41b384e87d81bc05e9ca76139db1248`). FBX2glTF 0.13.1 로 glTF 로 바꾸고, +X 를 보던 모델이라 `RootNode` 에 Y -90 도 회전과 이동 (-0.36, 0, 0.56) 을 넣어 glTF 앞(+Z) · 발밑 가운데에 맞췄다. 결과 SHA-256 `0de3f8df4062608c52ddcdcdb7622f38fbc5784d0f8a43e2c3ef17f0ff6f4b10` | CC0 1.0 |
| `raw/common/heightfields/valley.png` · `valley_holes.png` | 일회성 스크립트(저장소에 없음, git 이력)로 만든 절차 생성 높이 · 구멍 마스크(testbed 지형 맵 넷과 카트 경기 서킷이 함께 쓴다) | 이 저장소 |

- 파일마다 받는 주소 · 압축 안 경로 · SHA-256 · 라이선스 원문 인용은 `audio.sources.json` 이 정본이다. 받고 대조하는 스크립트는 저장소에 없다(git 이력).
- Kenney 묶음은 동봉 `License.txt` 원문으로 CC0 인지 확인했다("License: (Creative Commons Zero, CC0) http://creativecommons.org/publicdomain/zero/1.0/"). 페이지에도 "Creative Commons CC0" 가 있다.
- "4 Chiptunes (Adventure)" 는 페이지의 License 칸(CC0)과 동봉 `INFO.txt` 원문("These music tracks have been released under CC0 creative commons license. You can do anything you want with these tunes.")으로 확인했다.
- "Hydrogen" 은 저장소 `LICENSE`(CC0 1.0 Universal 전문)와 `src/1.Hydrogen/README.md` 원문("All audio stems, artwork, lyrics, and information in this directory are released under Creative Commons Zero v1.0 Universal (CC0 1.0)")으로 확인했다.
- 2026-12-25 에 받은 OpenGameArt 묶음은 페이지의 License 칸(CC0)으로 확인했고, Kenney 징글은 동봉 `license.txt` 도 "License (CC0)" 다.
- wav · flac · mp3 로 배포된 것은 python-soundfile(libsndfile)로 Ogg Vorbis(`compression_level` 0.6)로 바꿨다. 효과음은 모노로 합치고 앞뒤 침묵을 자르며, 48 kHz 를 넘으면 절반으로 줄인다.
  원본 해시(`source_sha256`) · 변환 매개변수 · 도구 버전은 `audio.sources.json` 의 `convert` 에 있다.
- 저장소에는 Ogg Vorbis 만 둔다. 파일 이름은 원본의 camelCase · 공백 · 기호를 소문자 `_` 로 바꾼 것이다(곡은 앞의 "Juhani Junkala [Chiptune Adventures] " 를 뗐다).
  배포 원본이 ogg 인 팩은 바이트가 그대로다.
- 오디오 이벤트(`AudioEventLibrary`)는 게임 팩마다 등록하고 클립은 이 폴더의 파일을 바로 가리킨다 — 같은 파일을 게임 팩에 복사하지 않는다.
- CC0 는 표기 의무가 없지만 고마움을 적어 둡니다 — Kenney (www.kenney.nl), Juhani Junkala(SubspaceAudio).

- Tony McMapface 는 README 의 License 절("dual licensed under EITHER OF … Apache License, Version 2.0 … MIT license … at your option")과 저장소의 `LICENSE-MIT`(SHA-256 `b00743beb398b2dac3fbc451e780b9f4cb0e9bdc04a27ff448e919b3bf1dc32a`) · `LICENSE-APACHE` 로 확인했고 MIT 를 고른다. MIT 는 저작권 표시와 허가 글을 사본에 함께 두라고 하므로 원문을 옮긴다.

  ```text
  Copyright (c) 2023 Tomasz Stachowiak

  Permission is hereby granted, free of charge, to any
  person obtaining a copy of this software and associated
  documentation files (the "Software"), to deal in the
  Software without restriction, including without
  limitation the rights to use, copy, modify, merge,
  publish, distribute, sublicense, and/or sell copies of
  the Software, and to permit persons to whom the Software
  is furnished to do so, subject to the following
  conditions:

  The above copyright notice and this permission notice
  shall be included in all copies or substantial portions
  of the Software.

  THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF
  ANY KIND, EXPRESS OR IMPLIED, INCLUDING BUT NOT LIMITED
  TO THE WARRANTIES OF MERCHANTABILITY, FITNESS FOR A
  PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT
  SHALL THE AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY
  CLAIM, DAMAGES OR OTHER LIABILITY, WHETHER IN AN ACTION
  OF CONTRACT, TORT OR OTHERWISE, ARISING FROM, OUT OF OR
  IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER
  DEALINGS IN THE SOFTWARE.
  ```

- 캐릭터 키트(위 표의 `raw/common/models/` · `raw/common/textures/` 행)는 Shooter3D 에서 옮겨 왔다 — 데이터(`materials/kaykit_*` · `blaster_palette` · `rigs/` · `characters/` · `prefabs/` · `animation/` · `definitions/{appearance,catalogs/common.items.xml}`)가 함께 왔다.
  원본은 `raw/common/models/` · `raw/common/textures/` 에 두고, 엔진이 읽는 `models/*.mesh` · `textures/*.dds` 는 `App --import-models` · `App --import-textures` 가 만든다(스탬프는 각 폴더의 `import.stamp`).
  활 · 화살은 한 장의 팔레트 텍스처(`blaster_colormap`)에서 색을 읽는다.
- KayKit 캐릭터는 스킨드 모델이라 `App --import-models` 가 `models/kaykit/<이름>.mesh` 와 옆 폴더 `models/kaykit/<이름>/`(스켈레톤 `<이름>.skeleton.xml` ·
  본에 붙은 무기 · 투구 · 망토 `parts/*.mesh` · 클립 표 `<이름>.animset.xml`)를 만든다. 파일 이름은 원본의 `kaykit_` 접두어를 뗀 것이다. 원본 GLB 에 든 아틀라스
  텍스처(`knight_texture` · `rogue_texture` · `skeleton_texture`)는 `raw/common/textures/kaykit/kaykit_knight.png` · `kaykit_rogue.png` · `kaykit_skeleton.png` 로 꺼냈다(바이트 그대로). CC0 는 표기 의무가 없지만 고마움을 적어 둡니다 — Kay Lousberg.
- Poly Haven 은 모든 에셋이 CC0 다(<https://polyhaven.com/license> — "Our assets are all licensed as CC0, which is effectively Public Domain"). 원본 바이너리(JPG · bin)는 Git LFS 에 둔다(`.gitattributes`).
  모델은 `App --import-models` 가 `models/polyhaven/<에셋>.mesh` 와 PBR 머티리얼 `models/polyhaven/<에셋>/materials/*.material`(견본 `engine/materials/default/pbr_material.material`)을 만든다. CC0 는 표기 의무가 없지만 고마움을 적어 둡니다 — Poly Haven 과 위 만든 이들.
- Kenney Space Kit 원본 glb(`raw/common/models/kenney/space_kit/` — 유닛 · 건물 16 개)는 내려받은 그대로다(UniGLTF 출력이라 씬 루트로 자식 노드를 적어 glTF 2.0 을 어기지만, 임포터가 맨 위 조상으로 바꿔 읽고 경고한다). 모델 노드마다 키트 배치용 오프셋 (2, 0, 1.5) 이 들어 있어, 임포트 규칙
  (`Config/Editor/ModelImportConfig.json` 의 `StarSkirmish_KitLayoutOffset`, `translation: [-2, 0, -1.5]`)이 그것을 지워 모델 원점(바닥 가운데)이 엔진 원점에 온다. 경계 상자 중심(`recenter: xz`)은 발전기 · 결정 · 포탑처럼
  모양이 치우친 모델을 최대 6 cm 옮기므로 쓰지 않는다. 텍스처가 없고 색은 키트 머티리얼 색을 정점 색으로 굽는다(게임은 주인 색을 곱한다).

## poly.pizza CC0 모델(2026-12-24 받음)

`raw/common/models/poly_pizza/` 다. poly.pizza 모델 페이지가 [CC0 1.0](https://creativecommons.org/publicdomain/zero/1.0/) 으로 표시한 것만 받았다(GLB 주소는 `https://static.poly.pizza/<id>.glb`). 변환: 노드 · 스킨(Idle 0 초 자세)을 정점에 굽고 머티리얼 색 · 텍스처를 정점 색으로 옮겨 내장 도형의 단위 상자에 맞췄다. KayKit · 저장소 모델도 같은 변환을 거쳤다.

| 파일 | 원본 — 만든 이 | 페이지 | 원본 GLB SHA-256 |
| --- | --- | --- | --- |
| `artillery_shell.gltf` | Bomb — Quaternius | <https://poly.pizza/m/qGUAks6IHQ> | `7f72112a995cde6d68c6ae891ba9f4ec292ca0a1c38599c73d851a66e66ddf90` |
| `battle_drone.gltf` | Robot Enemy Flying — Quaternius | <https://poly.pizza/m/lF3jeRJwiH> | `7e3a27532b43807b375e3d3ad9cbe1f7e20d8bb723f2dcc2a3c9efb38da73a5b` |
| `lever.gltf` | Lever — Quaternius | <https://poly.pizza/m/KfauRUSZer> | `97e5345e623f3827d4d9962a1924bf98b65e8f9dbafddf2ae28f47a772491936` |
| `spring.gltf` | Spring — Quaternius | <https://poly.pizza/m/vKySckBbyb> | `5ac89d36b8d748e6b2fe6974d4d8cc19b04682835b38c8b6dd90496e367184e5` |
| `floor_button.gltf` | Button — Quaternius | <https://poly.pizza/m/WYOhrWUZLA> | `a6fa42f57da306707eb3f9f579b89dd360a8d3c7e4b99bda42b59d88cadf4df7` |
| `rule_person.gltf` | Man — Quaternius, 색을 뺌 | <https://poly.pizza/m/HMnuH5geEG> | `dad8fa3ca2bc7760892f9ff47f544941179e50acb2aa772cf9f035154a37fc58` |

## 종족 외형 귀 · 뿔 · 꼬리(2026-12-24 받음)

`raw/common/models/poly_pizza/race_{ear,horn,tail}.gltf` 다. 원본은 poly.pizza 모델 페이지가 CC0 1.0 으로 표시한 Quaternius 모델이고(라이선스 <https://creativecommons.org/publicdomain/zero/1.0/>, GLB 주소 `https://static.poly.pizza/<uuid>.glb`), 부위만 떼어 곧게 세운 뒤(귀 · 뿔은 중심선을 펴고 +x 반쪽을 거울상으로 붙여 좌우 대칭) 원뿔의 단위 상자에 축마다 맞췄다. 정점 색은 흰색이라 색은 프리팹 머티리얼이 정한다.

| 파일 | 원본 · 떼어 낸 부위 | 페이지 · GLB uuid | 원본 GLB SHA-256 |
| --- | --- | --- | --- |
| `race_ear.gltf` | Fox — Quaternius, 왼 귀(귀 뼈가 걸린 삼각형을 y=2.33 · x=0.23 평면에서 자르고 세운 자세의 아래 32%를 다시 자름) | <https://poly.pizza/m/Bc97C66HKi> · `e18e86df-1692-48d8-ac6e-1e25ab4ad574` | `9917771e1414c46557b011cbaaee6de82a827605008227a364c3862f0be62ddc` |
| `race_horn.gltf` | Bull — Quaternius, 따로 된 뿔 성분 하나 | <https://poly.pizza/m/a8PIIYwF7r> · `5704ef69-2c27-4de8-a942-70a29458af21` | `545642d15d4d062efb45915ac6e776c2b5921ff89de3544f65e450bbfd16ce16` |
| `race_tail.gltf` | Fox — Quaternius, 꼬리 뼈 가중치 0.7 초과 삼각형 | 위 Fox | 위 Fox |

## 픽셀 글꼴(2026-12-26 받음)

픽셀 미니게임의 UI 테마(`ui/styles/galmuri.uistyle.xml` · `neodgm.uistyle.xml`)가 쓴다. 파일 이름만 바꿨다(바이트는 그대로 — 글자를 덜어내지 않았다). 라이선스는 배포처의 라이선스 파일과 글꼴 name 표의 라이선스 칸(OFL 1.1)으로 확인했다.

| 파일 | 원본 | 라이선스 | SHA-256 |
| --- | --- | --- | --- |
| `fonts/galmuri11.ttf` | Lee Minseo "Galmuri" 2.40.4 (<https://github.com/quiple/galmuri/releases/tag/v2.40.4>) — `Galmuri-v2.40.4.zip`(SHA-256 `c8b3d9861a62ae73c8b1178091401cd79994812437ef386413f6dd54856e60e7`)의 `Galmuri11.ttf` | OFL-1.1(<https://github.com/quiple/galmuri/blob/71e1cacf1437a11220307120e63e30bc275312d4/ofl.md>, 예약 이름 선언 없음, "quiple" 은 만든 이의 상표) | `e24256f42e43713d2ea086a1e1669d78b968f5b3cc547e5c157f0606ffa5def1` |
| `fonts/neodgm.ttf` | Eunbin Jeong (Dalgona.) "Neo둥근모" 1.601 (<https://github.com/neodgm/neodgm/releases/tag/v1.601>) — `neodgm.ttf`. 원본 둥근모꼴은 김중태가 1990년대에 퍼블릭 도메인으로 공개했다(글꼴 name 표) | OFL-1.1(<https://github.com/neodgm/neodgm/blob/cbe9a3c6b7067c62612570ee1261b39a31e5061b/LICENSE.txt>, 예약 이름 Neo둥근모 · Neo둥근모 Code · NeoDunggeunmo · NeoDunggeunmo Code) | `77305267996073aae07bad9313dad2e306a4128e55bfafbed4c41558fee57b4d` |

### Galmuri 라이선스 고지 (OFL-1.1)

```text
Copyright (c) 2019–2025 Lee Minseo (quiple@quiple.dev)

This font software is licensed under the SIL Open Font License, Version 1.1.
This license is copied below, and is also available with a FAQ at:
https://openfontlicense.org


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

### Neo둥근모 라이선스 고지 (OFL-1.1)

```text
Copyright (c) 2017-2021, Eunbin Jeong (Dalgona.) <project-neodgm@dalgona.dev>
with Reserved Font Name "Neo둥근모",
                        "Neo둥근모 Code",
                        "NeoDunggeunmo",
                        and "NeoDunggeunmo Code".

This Font Software is licensed under the SIL Open Font License, Version 1.1.
This license is copied below, and is also available with a FAQ at:
http://scripts.sil.org/OFL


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
