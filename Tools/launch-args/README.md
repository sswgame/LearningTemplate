# Launch Args

실행 인자를 손으로 적는 대신 고르는 VS Code 확장입니다. 소스에 정의된 전역 변수(`-gv_*`)와 명령줄 인자를 목록으로 보이고, 고른 것을 CMake Tools 디버그 · 실행과 `launch.json` 구성(F5)에 넘깁니다. 디버그와 실행은 CMake Tools 와 디버거가 하고, 이 확장은 "어떤 인자로 띄울지" 를 `cmake.debugConfig` 에 씁니다.

확장 코드는 특정 프로젝트를 모릅니다. 소스에서 무엇을 읽을지는 프로필(JSON) 하나가 정합니다(이 저장소: `"launchArgs.catalog": "Tools/launch-args/Profiles/SwEngine.json"`). 프로필이 없어도 사용자 인자 · 환경 변수 · 프리셋 · 실행 · 디버그는 됩니다.

## 쓰는 법

활동 막대의 **Launch Args** 에서 체크하고 값을 고칩니다. **체크된 항목만 명령줄에 넘어갑니다** — 값을 고치면 자동으로 체크되고, 체크를 풀면 값은 기억한 채 빠집니다. 상태 표시줄의 `인자 3` 은 지금 넘기는 수이고 누르면 패널이 열립니다.

명령은 모두 명령 팔레트(`Launch Args: …`)와 뷰 제목 줄 · 메뉴에 있습니다.

| 명령 | 하는 일 |
| --- | --- |
| `Add or Change an Argument…` | 배타 묶음 · 인자 · 전역 변수 전체를 한 목록에서 이름 · 설명 · 값으로 찾습니다. 켜진 것이 먼저 뜹니다. 플래그는 고르면 켜지고 다시 고르면 꺼지며, 값 항목은 값 고르기로 이어집니다. Esc 까지 되풀이합니다 |
| `Pick a Value From Workspace Files…` | 값이 파일인 항목(시나리오 · 씬)을 작업 폴더의 파일에서 고릅니다. 그 항목의 행에도 **고르기…** 단추가 있습니다 |
| `Load Preset…` · `Save Current Arguments as Preset…` · `Delete Preset…` | 프리셋(실행 인자 프로필)을 불러오고 · 두고 · 지웁니다 |
| `Debug With CMake Tools` | 설정 쓰기를 끝낸 뒤 `cmake.debugTarget` 을 시작합니다 |
| `Run Launch Target Without Shell` | 실행 대상을 셸 없이 띄웁니다(필요하면 먼저 빌드) |
| `Copy Command Line` | 셸에 붙여 넣을 한 줄(따옴표 포함)을 복사합니다 |
| `Turn Off Every Argument` | 체크를 모두 풉니다. 값은 기억합니다 |
| `Rescan Source (reload profile)` | 프로필과 소스를 캐시 없이 처음부터 다시 읽습니다 |
| `Delete Saved State (values · presets · recent values)` | 상태 파일을 지웁니다. 지금 체크된 항목은 남습니다 |

### 값 고르기

값 고르기 목록은 지금 값, 최근 값, 후보, 기본값 순이고 켜진 항목은 끝에 "명령줄에서 빼기" 가 붙습니다. 후보는 열거자(enum) · `true`/`false` · 값 출처의 파일입니다. 목록에 없는 값은 그 자리에서 쳐서 넣습니다(값 종류로 검사). 파일과 열거자는 친 글로 거른 후보가 먼저이고 친 값은 끝 줄("입력한 값 쓰기")이며, 숫자 · 글은 친 값이 첫 줄입니다.

- **값 출처**: 프로필 `value_sources` 가 "이 인자 · 전역 변수의 값은 이 glob 의 파일" 과 경로를 값으로 바꾸는 규칙(`strip_prefix` · `prefix`)을 적습니다. `separator` 가 있으면 여럿을 골라 그 글로 이어 넘깁니다. 이 저장소는 `-scenario`(`Content/game/hub/dev/automation/**/*.scenario.xml` → `dev/game/automation/…`, 엔진 · 에디터도 한 줄씩, 쉼표로 여럿)와 씬 변수(`-gv_firstScene` · `-gv_editorStartupScene` · `-gv_stressTestSceneLoadPath`)를 적어 두었습니다.
- **최근 값**: 실행 · 디버그를 시작할 때 넘어간 값을 항목마다 기억합니다(치는 도중의 값과 true/false · 열거자는 적지 않음). 글 칸의 제안 목록과 값 고르기의 "최근" 줄로 나옵니다. 이 확장의 인자를 받지 않은 디버그 세션은 적지 않고, CMake Tools 의 ▷(디버그 없이 실행)은 확장을 거치지 않아 적히지 않습니다.

### 프리셋

- **내 프리셋**: 지금 고른 것 전체(체크 · 값 · 사용자 인자 · 환경 변수)를 이름 붙여 둡니다. PC 마다 따로입니다.
- **공유 프리셋**: 프로필 `presets` 에 이름 · 설명 · 명령줄 글(`arguments`) · 환경 변수를 적으면 저장소와 함께 갑니다. 목록에 "공유" 로 뜨고 뷰에서는 불러오기만 됩니다. 불러오면 지금 체크를 모두 풀고(값 · 사용자 인자 · 환경 변수는 남음) 그 명령줄을 읽어 들입니다. 카탈로그가 모르는 글은 사용자 인자가 됩니다.

### `launch.json` 구성에서 쓰기

구성에 `"launchArgs": "replace"`(구성의 `args` 대신 패널의 인자) 나 `"append"`(구성의 `args` 뒤에)를 적으면 F5 순간 패널의 인자와 환경 변수가 들어갑니다. 그 칸이 없는 구성은 건드리지 않습니다. CodeLLDB(`lldb`) · MS C++ 디버거(`cppdbg` · `cppvsdbg`)에서 같습니다. CMake Tools 디버그를 CodeLLDB 로 띄울 때(`"cmake.debugConfig": { "type": "lldb" }`)는 환경 변수를 CodeLLDB 모양(`env`)으로 옮깁니다.

## 저장되는 곳

| 무엇 | 어디 |
| --- | --- |
| 체크된 인자 · 환경 변수 | `.vscode/settings.json` 의 `cmake.debugConfig`(주석 · 다른 키는 그대로, 넘길 것이 없으면 칸을 지움). 밖에서 고치면 화면이 따라갑니다 |
| 꺼 둔 값 · 사용자 인자 · 내 프리셋 · 최근 값 | `.vscode/launchArgs.json`(PC 마다 따로) |
| 소스 스캔 결과 캐시 | VS Code 의 작업 영역 저장 폴더(저장소 밖). 고친 시각 · 크기가 그대로인 파일은 다시 읽지 않습니다. 프로필의 스캔 칸이나 확장 판이 바뀌면 버리고, 확장을 소스에서 돌리며 스캔 논리를 고친 때는 `Rescan Source` 로 버립니다 |

## 프로필

설정 `launchArgs.catalog` 에 프로필 객체나 작업 폴더 기준 JSON 경로를 적습니다. 칸의 정의는 [`Profiles/ProfileSchema.json`](Profiles/ProfileSchema.json) 이고(프로필 첫 줄에 `"$schema"` 로 걸면 편집기가 검사하고, 확장도 같은 스키마로 검사해 틀린 칸을 패널의 알림 띠에 보인다), 예는 [`Profiles/SwEngine.json`](Profiles/SwEngine.json)(이 저장소)과 [`Tests/Integration/Fixture/profile.json`](Tests/Integration/Fixture/profile.json)(매크로 이름 · 인자 순서 · `--` 접두사가 다른 작은 프로젝트)입니다.

- `global_variable` — 변수를 정의하는 매크로(`macros`, `tag` 로 분류)와 소스 glob, 타입 → 값 종류(`type_map`). 표에 없는 타입은 같은 이름의 `enum class` 를 찾습니다. 이름공간 안에서 앞머리를 떼고 적은 타입(`GlobalString` = `sw::GlobalString`)도 맞습니다.
- `argument` — 인자를 등록하는 매크로와 파일, 견본 값이 글 인자인 형식(`string_types`), 하나만 고르는 묶음(`exclusive_groups`).
- `command_line` — 접두사와 구분자. `value_sources` · `presets` 는 위 "값 고르기" · "프리셋".
- `module` · `status` · `rules` — 모듈 묶음 이름, 머리글에 보일 CMake 캐시 값, 지금 빌드에서 쓸 수 없는 변수의 알림.

매크로 · 인자 표 · 캐시 규칙을 바꾸면 프로필도 고칩니다. 단위 테스트가 이 저장소의 소스를 `SwEngine.json` 으로 읽어 매크로 호출 수 · 값 출처 · 공유 프리셋을 대조합니다.

## 설치 · 테스트

준비물은 VS Code 와 CMake Tools(`ms-vscode.cmake-tools`), Python 3 입니다. Node.js · npm 은 필요 없습니다(VS Code 안의 Node 로 테스트를 돌리고 VSIX 는 파이썬이 씁니다).

```bash
py -3 -m Scripts vscode-extension install Tools/launch-args              # 단위 테스트 → dist/launch-args-<판>.vsix → 설치
py -3 -m Scripts vscode-extension test Tools/launch-args                 # 단위 테스트(vscode 는 Tests/VscodeStub.js 로 대신한다)
py -3 -m Scripts vscode-extension test --integration Tools/launch-args   # + 격리된 VS Code 확장 호스트(CMake Tools 필요)
```

## 고치는 곳

- **명령**: `package.json` 의 `contributes.commands` 에 `launchArgs.<이름>` 을 더하고 같은 이름 메서드를 `LaunchArgumentController`(상태를 바꾸는 명령)나 `LaunchArgumentPicker`(사용자에게 묻는 명령)에 둡니다. 없으면 켜질 때 오류입니다. 뷰 제목 줄에 보이려면 `menus.view/title` 에 한 줄, 웹뷰 단추는 `data-command` 에 명령 id 를 적습니다. 팔레트 노출은 명령의 `enablement` 가 맡습니다.
- **선택을 고치는 웹뷰 의도**: `Tools/launch-args/Source/SelectionEdit.js` 의 표에 함수 하나.
- **프로필 칸**: `Profiles/ProfileSchema.json` 에 올리고 `CatalogProfile.normalizeProfile` 에서 읽습니다. 편집기와 확장이 같은 스키마로 검사해, 스키마에 없는 키를 쓴 프로필은 "unknown key" 로 알립니다.
- 묻는 창은 `QuickPickPrompt` 가 띄우고 흐름은 `LaunchArgumentPicker`, 목록은 `PickModel` 이 만듭니다 — 통합 테스트는 창 자리에 대본대로 답하는 가짜를 끼웁니다.

## 주의

- 체크된 인자는 git 이 추적하는 `.vscode/settings.json` 에 쓰입니다. 커밋 전에 **모두 빼기** 를 누르거나 그 줄을 빼고 커밋합니다.
- 점(`.`)이 든 인자는 CMake Tools 상태 표시줄의 ▷ 로 띄우지 않습니다 — Windows PowerShell 이 `-gv_screenshot=out.ppm` 을 둘로 쪼갭니다. 패널의 **실행 (셸 없이)** 과 **CMake Tools 로 디버그** 는 셸을 거치지 않습니다.
- 목록이 비면 `launchArgs.catalog` 가 프로필을 가리키는지 보고, 출력 창의 **Launch Args** 채널에서 읽지 못한 항목과 이유를 봅니다.
