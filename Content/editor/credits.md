# 에디터 팩 — 에셋 출처

| 파일 | 원본 | 라이선스 |
|------|------|----------|
| `fonts/sw_editor_icons.ttf` 의 U+E000 ~ U+E062 | 이 저장소가 직접 그렸다(생성기는 3edb95697 에서 지웠다 — 이름 → 코드포인트는 `fonts/sw_editor_icons.glyphs.xml`) | 이 저장소(CC0 1.0) |
| `fonts/sw_editor_icons.ttf` 의 U+E063 ~ U+E07C | Phosphor Icons 2.1.2 (<https://phosphoricons.com>, npm `@phosphor-icons/web` 2.1.2 <https://registry.npmjs.org/@phosphor-icons/web/-/web-2.1.2.tgz>, SHA-256 `40e3096099ca818c047979cece6a3764944d5200c67b64092f7bcd8bcd1d2b08`, 2026-12-25 받음) — `src/fill/Phosphor-Fill.ttf`(SHA-256 `a53f5d2630cab5e3b7536ecb9d69d71519a2190298c22b1f8d770dd37bc2940a`) · `src/bold/Phosphor-Bold.ttf`(SHA-256 `10a0a1cb4f8156a420f9f84cf34c4e9871e58ed2ddea1f6a8079ad07243a7fb2`)에서 글리프 26 개를 fontTools 로 옮겼다. 윤곽은 그대로이고 세로만 -64 유닛 옮겼다(Phosphor 의 em 상자 -64 ~ 960 을 이 글꼴의 -128 ~ 896 에 맞춤). 글리프마다의 원본 이름은 아래 표 | MIT (<https://github.com/phosphor-icons/web/blob/master/LICENSE>, 고지는 아래) |
| `raw/editor/textures/splash.png` | 이 저장소가 그린 SW 모노그램 스플래시(앱 아이콘 `Source/Host/App/Windows/app.ico` 와 같은 그림) | 이 저장소 |

- 아이콘 폰트의 name 테이블에도 두 구간의 저작권 · 라이선스가 적혀 있다.
- 아이콘 폰트의 U+F00D · U+F058 · U+F05A · U+F06A · U+F071 자리 글리프는 지금 쓰지 않는다. 그 그림도 이 저장소가 그렸다.
- CC0 아이콘 묶음(Kenney Game Icons · Fontoicons · cc0-icons)은 에디터 개념(레이어 · 계층 · 소스 관리 · 프로파일러 …)을 덮지 못해 MIT 묶음을 고지와 함께 쓴다.

## Phosphor Icons 에서 옮긴 글리프

| 이름 | 코드포인트 | Phosphor 굵기 / 이름 |
|------|-----------|----------------------|
| History | U+E063 | bold / clock-counter-clockwise |
| Faders | U+E064 | fill / faders |
| Database | U+E065 | fill / database |
| SourceControl | U+E066 | fill / git-branch |
| Layers | U+E067 | fill / stack |
| Sliders | U+E068 | fill / sliders-horizontal |
| Hierarchy | U+E069 | fill / tree-view |
| Keyboard | U+E06A | fill / keyboard |
| ListChecks | U+E06B | bold / list-checks |
| Memory | U+E06C | fill / memory |
| Users | U+E06D | fill / users |
| Calendar | U+E06E | fill / calendar-dots |
| Log | U+E06F | fill / scroll |
| Package | U+E070 | fill / package |
| Gauge | U+E071 | fill / gauge |
| Flask | U+E072 | fill / flask |
| User | U+E073 | fill / user-circle |
| Fog | U+E074 | fill / cloud-fog |
| ArrowLeft | U+E075 | bold / arrow-left |
| ArrowRight | U+E076 | bold / arrow-right |
| ViewTiles | U+E077 | fill / squares-four |
| ViewList | U+E078 | bold / list-bullets |
| Import | U+E079 | bold / download-simple |
| Locate | U+E07A | bold / crosshair |
| Cursor | U+E07B | fill / cursor-click |
| Help | U+E07C | fill / question |

## Phosphor Icons 라이선스 고지 (MIT)

```
MIT License

Copyright (c) 2020-2021 Phosphor Icons

Permission is hereby granted, free of charge, to any person obtaining a copy
of this software and associated documentation files (the "Software"), to deal
in the Software without restriction, including without limitation the rights
to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
copies of the Software, and to permit persons to whom the Software is
furnished to do so, subject to the following conditions:

The above copyright notice and this permission notice shall be included in all
copies or substantial portions of the Software.

THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE
SOFTWARE.
```
