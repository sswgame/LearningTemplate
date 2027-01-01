# EditorUI

UI 스레드는 나누지 않고 MVVM 까지 간다(비동기화로도 응답이 기준을 넘으면 다시 연다). 뷰모델 칸 모델은 리플렉션 칸 하나다. 소스 관리는 Git 만 붙인다.

## MVVM: View, ViewModel, 모델

| 층 | 자리 | 하는 일 | 하지 않는 일 |
| --- | --- | --- | --- |
| Model | `Base/Workspace` · `Base/Commands` · `Engine/*` | 씬 · 에셋 · 에디터 명령 · 작업 공간 | — |
| ViewModel | `Panels/<Panel>/Model/<Name>ViewModel.{h,cpp}` | 모델을 읽고 쓰는 패널 코드는 이것뿐이다. `gather( <Name>ViewState& )` 가 값만 담은 상태를 채우고, 의도는 명령 메서드로 들어온다 | **헤더**에 `imgui.h`(CMake 의 `#error`) · 모델 헤더를 include 한다(전방 선언) |
| ViewState | ViewModel 옆 | 값만: 문자열 · 수 · 열거 · id · 행 구조체 벡터 | 씬을 가리키는 포인터 · 참조를 쥔다 |
| View | `Panels/<Panel>/<Name>Panel.{h,cpp}` | ImGui 호출, ViewState 읽기, ViewModel 명령 부르기 | 모델 · 씬 · 서비스 헤더를 include 한다 |

**린트 `layers` 가 강제한다**: View 파일(`Config/Build/Layers/EditorLayers.toml` 의 `[panelViewGuard]`, 확장 모듈은 `Model` 밖 .cpp 이고 빠질 것은 `[extensionViewExempt]`)은 `patterns` 헤더와, `[panelViewAllowedFolders]` 밖의 `Engine/` · `Dev/` · `Game/` 에 닿으면 진다(헤더를 거친 include 도). `[panelViewAllowed]` 는 허용하는 값 헤더를 이유와 함께 적는다. 뷰 층의 `Model` 밖 파일은 모두 View 이고, 빠질 파일만 `[panelViewExempt]` 에 까닭과 함께 적는다.

- **프레임마다 `gather` 한 번, `drawContent` 맨 위에서 `EditorPanel::gatherViewState( viewModel, args… )` 로.** 벡터가 저장 공간을 다시 쓰도록 상태는 패널 멤버에 둔다. 상태가 모델에서만 오는 ViewModel 은 `uint64 getGatherGeneration() const` 를 내놓아 안 바뀐 프레임은 gather 를 건너뛴다. 프레임마다 뷰 입력(스크롤 · 클립 영역)을 받는 것은 내놓지 않는다.
- **패널 등록은 `SW_EDITOR_PANEL( 클래스, "이름", "툴팁", 묶음, 차례, 아이콘 )` 한 줄이다**(패널의 .cpp). 탭 · 빈 상태 그림 · Panel 메뉴의 묶음(`EditorPanelCategory`) · 창 열기 명령(팔레트 · 단축키 창)이 모두 여기서 나오고 이름 · 툴팁은 현지화 키로 모인다. 메인 메뉴나 기본 키에도 놓을 창은 마지막 칸에 아이콘 대신 `EditorCommandInfo` 를 적는다. 패널 클래스에 이름 상수나 `getPanelTitle` 재정의를 두지 않는다.
- **명령은 의도로 이름 짓는 메서드**(`setLayerInitiallyActive( name, bOn )`)이고 포인터 없이 id · 값을 받는다. View 에서 바꾸는 길은 이것뿐이다. 게임 스레드가 가진 엔진 상태(렌더 타깃 크기 · 플레이 세션)를 바꾸는 명령은 엔진을 직접 부르지 않고 `EditorUICommandQueueSubsystem` 에 `EditorUICommand` 를 올린다.
- **등록하는 명령은 View 밖에 둔다**: 동작이 있는 `SW_EDITOR_COMMAND` 와 `SW_DEV_COMMAND` 는 View TU 에서 컴파일되지 않는다 — `Model/` 이나 `Base/Commands` 에 둔다. View 가 등록하는 것은 하위 메뉴 명령(동작이 `nullptr` 인 `SW_EDITOR_COMMAND`)뿐이고, 창 열기 명령은 패널 등록 줄(`SW_EDITOR_PANEL`)이 함께 올린다. 결과를 창이 보여야 하는 명령은 ViewModel 에 요청 값을 올린다(`postRequest`).
- **문서 편집은 되돌리기 스택을 지난다**(`SW_UNDO_STEP`, 씬을 더럽힘으로 표시). 씬 설정은 `EditorSceneSettingsCommands::apply`, 오브젝트는 `EditorSceneCommands` · `EditorTransaction`. 보기만 바꾸는 명령은 기록하지 않고 주석으로 그렇게 적는다.
- **헤드리스 테스트**는 데이터를 고치는 ViewModel 명령마다 둔다: `Test<Name>ViewModel.cpp`(위치는 [FolderLayout](FolderLayout.md) 3 절)가 지역 `CommandStack`(`ScopedEditorScope`)으로 실행 → 되돌리기 한 단계 → 되돌리기 → 다시 하기를 본다. `App --test` 가 아니라 `App --test-editor -unattended` 에서 돈다([Test/Integration/README](../../Test/Integration/README.md)).
- **문서 패널**: 에셋 파일 하나를 고치는 패널은 `EditorDocumentPanel` 에서, 문서 경로가 없는 패널은 `EditorStateDocumentPanel` 에서 파생한다. 경로 · 읽기와 저장 · 옮김 · 되돌리기 · 자동 저장 사본은 창 없는 `EditorDocument`(`Base/Workspace/Undo`)가 들고, 패널은 그리기와 글을 주고받는 재정의만 둔다. 문서를 뷰모델이 들면 `EditorModelDocumentPanel<모델, 기반>` 에서 파생해 모델을 쥐고(창구 걸기 · 읽기 · 되돌리기 글을 다시 적지 않는다. 모델을 패널이 만들지 않으면 그 아래 층 `EditorModelDocumentPanelBase` 에 모델만 내준다), 미리보기 옆 편집 칸은 `EditorPreviewPanel::drawPreviewViewportBesideEditor` · `beginPreviewEditor` 로 놓는다.
- **그래프 편집기**: 그래프 사본과 편집은 모델이 든다. 노드 목록을 가진 그래프는 `EditorGraphEditModel` 파생(노드 이름이 열쇠면 `EditorNamedGraphEditModel`, 노드 · 링크가 `_id` 를 가지면 `EditorGraphAssetEditModel`)이고, 그 밖(행동 트리 · 카탈로그 그래프)은 `EditorGraphEditState` 를 멤버로 든다. 고름 · 놓기 · 노드 id 표 · 미룬 편집 이름은 `EditorGraphEditState` 한 곳에만 둔다. 문서 패널은 `EditorModelDocumentPanel<모델, EditorGraphDocumentPanel>` 이다. 기반이 다른 그래프 편집기(미리보기 패널인 머티리얼 그래프, 씬 컴포넌트를 고치는 기믹 그래프)는 같은 캔버스 `EditorNodeGraph` 를 멤버로 들고 `shutdown` 에서 놓는다. 모듈 사본 걸기는 캔버스 생성자가 받은 `&ax::NodeEditor::SetCurrentEditor` 로 캔버스가 하니 패널은 `SetCurrentEditor` 를 부르지 않는다. 패널은 `beginModelGraph` → 노드마다 `placeModelNode` → `applyModelRemovals` → `syncModelLayout` → `followModelSelection` 차례로 캔버스와 모델을 맞춘다.
- **이름**: `…ViewModel` · `…EditModel` 은 [NamingCpp](NamingCpp.md) 용어 표를 따르고 이름만 `…Model` 로 두지 않는다. 같이 쓰는 순수 규칙은 제 이름(`…Util`, `…Rules`)을 지킨다.
- **View 가 쓸 수 있는 공용 창구**: `EditorSubsystem::findInEditorScope<T>`(`Editor/Base/EditorSubsystem.h`, 없으면 멈춰도 되는 자리는 `EditorSubsystem::getInEditorScope<T>`)로 여는 `EditorPanelCollectionSubsystem` · `EditorCommandSubsystem` · `EditorInputActionSubsystem` · `EditorSourceControlSubsystem` · `EditorPopupSubsystem`, `EditorPanel::allowsSceneEdits`, `EditorPaths::getAssetPaths`, 뷰포트 이미지는 `EditorViewSurface`. 에디터 서비스는 그 소유 클래스의 정적 찾기로 열고, 찾기만 하는 ViewModel 은 두지 않는다. 패널 하나가 필요한 엔진 서비스는 그 ViewModel 의 **비공개** 정적 함수로 찾고 View 는 서비스를 보지 않는다. 엔진 서비스 헤더는 `[panelViewGuard] patterns` 에 올려 View 에서 막는다(Audio · UI · RHI 장치 · 사용자 설정). 허용 폴더(`[panelViewAllowedFolders]`)를 새로 열 때 그 폴더의 서비스 헤더를 함께 올린다.
- **ViewModel 헤더는 가볍게**: 값 헤더만. 되돌리기 배선의 소유 객체는 전방 선언한 `unique_ptr` 이다. 공용 GUI 헤더(`EditorPanel.h` · `EditorPanelCollectionSubsystem.h` · `EditorPreviewPanel.h` · `EditorDocumentPanel.h`)는 막힌 폴더에 닿지 않게 둔다.
- **트리와 긴 목록**: ViewModel 이 펼침 상태(`SetNextItemOpen` 을 넣고 `TreeNodeEx` 결과를 명령으로 돌려받는다)를 쥐고, 구조가 바뀔 때까지 납작하게 편 행을 캐시하며, 화면에 보이는 행만 세부를 채운다(`HierarchyViewModel`). 끝이 없는 납작 목록은 `EditorVirtualList` 로 그리고, `ImGuiListClipper` 를 그대로 쓰거나(린트 `conventions` 강제) 모든 행을 그리지 않는다.
- **인스펙터 확장**(`IComponentInspector`)은 `EditorPropertyGridTarget` 을 값으로 받고 컴포넌트 포인터를 받지 않으며 컴포넌트 헤더를 include 하지 않는다. 값은 편집 모델에서 오고 등록은 `SW_EDITOR_REGISTER( EditorInspectorRegistration, … )`. 확장이 직접 그리는 칸은 이름 목록 대신 그 멤버에 `PROPERTY( Inspector = Custom )` 을 적는다.
- **속성 격자**(`Shell/Widget/PropertyGrid`, ViewModel `Model/PropertyGridViewModel`): View 는 행 id 만 쥐고 명령은 행 id 를 받는다(`setRowValue` · `setPropertyText` · `setAssetPath` · 컨테이너 · 맵 명령 …). 위젯은 그린 직후 쓰기 명령 **앞에서** `PropertyGridUndo::trackRow` 를 부른다. 값 구조를 바꾸는 편집은 모든 행을 그린 뒤 돈다. 그리기 함수(`IPropertyDrawer::draw( const PropertyValueRow&, PropertyGridViewModel& )`)는 편집을 명령으로 돌려주고, 필요한 씬 읽기는 `Model/` 의 값 수집기가 한다.
- **AssetTypeActions 와 뷰포트 시각화도 같은 모양으로 나눈다**: 등록 · 배치는 `Model/`, 시각화는 `EditorVisualizerDrawList` 에 모아(`EditorVisualizerRegistration::_pGather`) 값만 그린다. 마우스를 받는 도구는 아래 도구 모드이고, 선택한 것의 손잡이(콜라이더 · 볼륨 크기)만 `SW_EDITOR_VISUALIZER_TOOL`(View TU 에서만)로 등록한다. 둘 다 Model 에서 그려 명령을 돌려보내며, 집기는 `EditorViewportPickViewModel` 에서 id 를 받는다.
- **씬 뷰의 도구는 모드다**(언리얼 에디터 모드, 유니티 `EditorTool`): 도구의 View .cpp 에 `SW_EDITOR_TOOL_MODE( ViewModel 형식, "이름", "툴팁", 차례, 그리는 함수, EditorCommandInfo( … ) )` 한 줄. 모드는 한 번에 하나만 켜지고(`EditorViewportToolSubsystem`) 선택 모드가 아니면 변환 기즈모와 선택 손잡이가 쉰다. 모드 막대의 단추 · 모드를 켜는 명령(팔레트 · 단축키 창)이 이 줄에서 나온다. 도구마다 켬 · 끔 토글을 두지 않는다 — 붓과 기즈모가 같은 클릭을 함께 받는다. 패널이 도구를 켤 때는 `EditorToolModeRegistration::activate` 를 부른다.

## 숫자가 아니라 토큰

- 색 · 간격 · 모서리 · 테두리 · 글꼴 · 아이콘 크기는 `Content/editor/resource/theme/<name>.tokens.json` 에서만 온다. 코드는 키를 부른다: `SW_THEME_COLOR( "Base.TextMuted" )`, `SW_THEME_METRIC( "Spacing.ItemSpacingY" )`. 세트는 `_base`(부모 파일 이름 `"dark.tokens.json"`, 모든 JSON 설정과 같은 규칙 `PlatformConfigOverride::applyBaseFile`)와 제 `_name` · `_displayName`, 다른 키만 적는다. 토큰은 바탕 세트(`_base` 가 없는 `dark.tokens.json` 하나)에 한 줄로 더하고, 아이콘은 `fonts/sw_editor_icons.glyphs.xml` 에 한 줄로 더한다. 코드가 쓰는 이름 목록은 configure 가 그 데이터에서 만든다(`Scripts/generators/config_headers.py`). 바탕 세트를 둘 두지 않는다(생성기가 멈춘다).
- 세트마다 키가 같다(로드 때 검사, 단위 테스트 `EditorThemeKeys`). 새 키는 다섯 파일에 한 커밋으로 넣는다.
- 여러 패널에서 보이는 결함은 한 번에 고친다 — 토큰, `EditorThemeUtil`, 공용 위젯(`EditorWidgets` · `EditorChrome`)에서. 패널마다 `PushStyleColor` 나 크기 리터럴을 쓰는 것은 틀린 고침이다.
- 공용 모양을 쓴다: 도구 모음 `EditorCommandGUI::drawToolbarButton`(대화상자는 `drawCommandButton`, 툴팁 · 단축키는 명령에서 온다), 묶음 `drawToolbarSeparator`, 그 밖의 버튼 · 토글 `EditorWidgets::drawButton( EditorWidgets::ButtonDesc )`(모양은 `EditorButtonType`, 툴팁 있는 글 단추는 `EditorWidgets::ButtonDesc::labeled`, 보기 옵션 팝업은 `Filter` 아이콘의 `Icon` 버튼), 들어가면 앞 항목 옆에 놓는 단추는 `drawInlineButton`(폭을 desc 에서 잰다. `sameLineIfFits( measureSmallButton( 글 ) )` 을 손으로 짝짓지 않는다), 검색 줄 `drawFilterBar`(칸만은 `drawSearchField`), 빈 상태 `drawEmptyState` · `drawEmptyHint` · `drawNoSearchResultHint`, 상태 `drawPanelStatus`, 개수 `drawCountLabel`, 다중 선택의 혼합 값 표시 `drawMixedMark`, 잘린 이름 `drawClampedLabel`, 너비 `EditorChrome::setNextItemWidthColumns`.
- 라벨은 짧게 두고 긴 글은 툴팁(`drawPropertyRowLabel` · `drawInlineLabel` · `drawTooltip` · `drawHelpMarker`), 드문 설정은 `beginAdvancedSection` 아래에 둔다. 라벨은 왼쪽(`drawTextField` · `drawTextFieldMultiline` · `beginCombo`)이고 보이는 라벨이 있는 `ImGui::BeginCombo` 는 쓰지 않는다.
- 버튼은 `drawButton` 을 지난다(ImGui 버튼은 아래 "입력과 맥락 메뉴" 의 가드가 막는다). `EditorWidgets::inputInt` · `dragFloat` · `combo` … 은 `EditorWidgets::WidgetID`(`SW_WIDGET_ID( "##…" )` 는 컴파일 때 검사, 또는 `EditorWidgets::WidgetID::fromString`)를 받는다.

## 에디터의 앱 화면 규칙

- **강조색은 데이터와 선택에만**(선택한 행 · 탭, 대화상자의 주 동작, 그린 계열, 조치가 필요한 상태). 틀 · 머리글 · 도구 모음에는 쓰지 않는다.
- **켜진 토글은 중립 단계**(`Base.ToggleActive`)이고 강조색으로 채우지 않는다.
- **글꼴은 하나의 그로테스크**, 고정폭은 로그 · ID · 코드에만. 크기는 `Typography.*`, 패널마다 제목 크기를 두지 않는다.
- **상태색은 상태에만**(`Signal.*`): 객체당 빨간 표시는 많아야 하나, 0 은 0 으로 쓰고 없음은 회색 줄표.
- **표**: 줄무늬 없음, 문장형 회색 머리글, 숫자는 오른쪽 정렬.
- **빛 번짐 · 그라디언트 · 그림자는** 놓인 패널에 쓰지 않는다. 그림자는 떠 있는 것에만.
- **빈 영역은 틀을 둔다.** 왜 비었고 다음에 무엇을 할지 한 문장으로 적는다.
- 대비: 글자 ≥ 4.5:1(`Base.TextMuted` 포함), 아이콘 · 초점 ≥ 3:1, high_contrast 글자 ≥ 7:1.

## 캡처

- 화면 확인은 `editor/ui_audit.scenario.xml`(패널 하나씩) · `editor/ui_capture.scenario.xml`(기본 배치를 dark · light · high_contrast × 모든 백엔드) 캡처 PNG 로 한다. `<CaptureEditorUI maxClippedWindows="N"/>` 이 마젠타(문턱 0) · 잘린 창을 센다. 그림이 렌더러에서 나오는 캡처(미리보기 · 썸네일 · 씬 뷰)만 `everyBackend="true"` 를 적어 모든 백엔드에서 돈다.

## 검토 체크리스트

PNG 를 하나씩 원래 크기로 본다. 결함마다 한 줄: `우선순위 | 패널 | 파일 | 결함 | 고친 곳`. P0 쓸 수 없음, P1 읽기 어렵거나 오해함, P2 일관성, P3 다듬기. P0 · P1 은 뿌리에서 고치고 다시 캡처한다.

| 항목 | 결함 |
| --- | --- |
| 잘림 | 줄임표나 툴팁 없이 글자 · 아이콘이 잘림, `maxClippedWindows` 가 센 창, 값보다 좁은 열 · 콤보 |
| 겹침 | 두 위젯이 1px 이상 겹침, 슬라이더 · 라벨 위에 값이 그려짐 |
| 정렬 | 한 열의 라벨과 칸이 1px 넘게 어긋남, 세로 가운데에서 벗어남, 한 패널의 라벨 열 너비가 다름 |
| 간격 | `Spacing.*` 토큰이 아닌 간격, 한 패널에서 같은 관계에 두 간격 |
| 앱 화면 규칙 | "에디터의 앱 화면 규칙" 의 대비 · 글꼴 · 빈 영역을 어김 |
| 강조 과다 | 틀 · 머리글 · 켜진 토글에 강조색 채움, 데이터 · 상태 밖에서 색상 계열이 둘 이상 |
| 오류 상태 | 색만으로 알림, 원인 · 해결 없음, `Signal.Error` 색이 아님 |
| 일관성 | 같은 역할 버튼의 높이가 다름, 한 동작이 패널마다 다르게 불림, 한 용도의 아이콘 크기가 다름, 내부 변수 이름이 라벨 |
| 빠진 그림 | 마젠타, 두부 글리프, 글자 대신 보이는 현지화 키 |

그림 한 장으로 판정할 수 없는 것(탭 순서 · 초점 가시성 · 24×24 클릭 영역)은 "판정 안 함" 으로 적는다.

## 편집 규칙

- 있는 기능을 새로 만들지 않는다. 범용 시각 편집 프레임워크를 만들지 않는다 — 데이터 의미로 도구를 고르고, 같은 결합이 반복될 때만 공용 헬퍼.
- 미리보기 전용 사본을 두지 않는다. 선택 · 문서가 바뀌면 끌기를 끝내고, 빠른 끌기는 Undo 한 단계. 사라진 본 · 소켓 참조는 조용히 버리지 않고 표시한다.
- 창 메시지를 날것으로 미뤄 ImGui 가 큐에서 읽게 하지 않는다 — 번역은 창을 가진 스레드에서.
- 자동 저장은 원본을 덮지 않는다.
- 첫 그리기가 느린 패널은 동기 준비를 `onPanelOpened` 가 띄우는 잡으로, Model 이 `isReady()`, View 는 준비 전 한 줄. 시간 문턱은 시나리오 판정에 넣지 않는다.

## 입력과 맥락 메뉴

패널은 *무엇*(대상의 명령, 끌어오기 종류)을 선언하고 *언제*는 한 곳에서 정한다. `EditorInputGUI` 는 맥락 메뉴 · 끌어놓기 페이로드 · 입력 중 편집 키만 갖는다.

- **명령 하나를 더할 때 고치는 곳은 등록 줄 하나다**(사용자 결정 2026-12-26, 언리얼 `UI_COMMAND`): `SW_EDITOR_COMMAND( 이름, id, 라벨, 툴팁, EditorCommandInfo( 분류, 아이콘 ).inMenu( … ).withKey( … ), … )`. 라벨 · 툴팁은 영어 원문 리터럴이고(수집기가 모은다, 번역은 `ko.translation.xml`) 비면 컴파일이 멈춘다. 메뉴 · 팔레트 · 단축키 창 · 도구 모음 · 툴팁이 모두 이 줄에서 나온다. 데이터 파일이나 이름 표를 따로 두지 않는다.
- **툴팁은 명령 이름을 되풀이하지 않고** 무엇이 어떻게 바뀌는지 한 문장으로 적는다. 여러 명령이 같은 라벨을 쓰면(Delete · Rename) 툴팁이 대상을 말한다.
- **누르고 있는 키 · 화면 안에서만 뜻이 있는 키**(날기 · 기즈모 전환 · 책갈피)는 명령이 아니라 `EditorInputAction` 의 열거자다. 열거자 한 줄에 이름 · 툴팁 · 범위 · 방아쇠 · 기본 키를 적고 `EditorInputGUI` 로 묻는다.
- **열거형 하나를 고르는 명령들**(붓의 하위 도구)은 열거자에 이름 · 툴팁 · 키를 적고(`ENUM( Data = "EditorKeyBinding" )`) `EditorEnumCommandFactory::make<&정하는 함수>` 등록 줄 하나로 펼친다(본보기 `TerrainBrushMode`). 하위 도구를 더할 때 고치는 곳은 열거자 하나다.
- **기본 키는 켜지는 범위(`EditorKeyScope`)와 함께 정한다.** 우선순위는 씬 뷰 날기 → 씬 뷰 모드 → 초점 패널 → 노드 그래프 캔버스 → 전역이고, 한 범위에서 같은 키를 두 번 쓰면 단위 테스트 `RegisteredCommandsAreDescribedAndDoNotShareKeys` 가 진다. 창 하나에서만 뜻이 있는 키는 `inScope( EditorKeyScope::panel( … ) )`, 도구 모드 하나에서만 뜻이 있는 키는 `EditorKeyScope::mode( ViewModel::kModeID )`, 모든 그래프 편집기에서 같은 키는 `EditorKeyScope::nodeGraph()` 를 적는다. 모드를 켜는 키는 Shift+숫자(씬 뷰 범위), 모드 안의 하위 도구는 Alt+숫자다. 전역 키는 게임 뷰에서도 도니 게임 입력 맵이 쓰는 키(F1 등)와 겹치지 않게 고른다.
- **단추 · 메뉴 · 토글의 단축키는 글에 적지 않고 붙인다**: desc 의 `_shortcut`(desc 없이 그린 항목은 `EditorWidgets::drawTooltip` 의 둘째 인자)에 `EditorButtonShortcut::ofCommand( 명령 id )` · `ofAction( EditorInputAction )` 을 준다. 사용자가 바꾼 키가 그대로 보인다. 현지화 글에도 키 이름을 적지 않는다. 키 목록은 `Help > Keyboard Shortcuts`(Ctrl+/)가 범위별로 보여 준다.

| 규칙 | |
| --- | --- |
| R1 | 맥락 메뉴는 **뗄 때** 열리고, 누른 뒤 `dragThreshold` 를 넘었거나 뷰를 날리거나 밀었으면 열리지 않는다 |
| R2 | 선택 밖의 항목에서 열면 그것을 선택하고, 안이면 다중 선택을 유지하며, 빈 곳은 선택을 유지한다 |
| R3 | 메뉴는 선택 전체에 작용한다. 단일 대상 명령(이름 바꾸기)은 다중 선택에서 꺼진다 |
| R4 | 메뉴 항목은 명령 id 를 가리킨다. 라벨 · 켜짐 상태 · 단축키 글은 명령에서 온다 — `"Ctrl+D"` 를 손으로 적지 않는다 |
| R5 | 대상 종류 하나에 메뉴 하나, 어느 패널이 열어도 같다. 패널에만 있는 항목은 그 종류의 구역에 넣는다 |
| R6 | 핵심 항목은 확장 없이 열리고, 켜진 항목이 없는 메뉴는 열리지 않는다 |
| R7 | 뷰포트와 2D 캔버스: 오른쪽 끌기는 날기(2D 는 이동), Alt+오른쪽 끌기는 궤도 · 확대, 문턱 아래로 떼면 메뉴 |
| R8 | 메뉴 항목이 아닌 숨은 오른쪽 클릭 동작은 없다 |
| R9 | 게임 뷰는 오른쪽 버튼을 게임에 넘긴다 |
| R10 | 속성 칸에서 가운데 클릭(끌기 문턱 아래)은 기본값으로 되돌린다. 기본값과 다를 때만, 되돌리기 한 단계(`EditorInputGUI::kResetToDefaultButton`, `EditorWidgets::beginResetToDefaultGroup` · `ScopedEditorChrome::finishResetToDefaultGroup`). 상속하는 데이터에서 기본값은 물려받은 값이다 |
| R11 | 끌어놓기 대상은 강조하기 **전에** 페이로드 종류, 그다음 내용으로 거른다(`EditorInputGUI::peekPayload` · `EditorWidgets::peekAssetDrag`). 받는 대상이 없으면 미리보기를 흐리게 한다. 놓기는 모델 명령 하나 = 되돌리기 한 단계. OS 파일 끌어놓기는 `GenericWindow::registerFileDropHandler` 로 `EditorFileDrop` 에 들어오고, 경로는 믿지 않는다(절대 경로, `..` 없음, 일반 파일, 가져올 수 있는 확장자, 크기 · 개수 한도) |
| R12 | 끌 수 있는 목록 행은 누를 때가 아니라 끌기 문턱 아래로 뗄 때 선택한다(`wasItemClickedWithoutDrag`) |
| R13 | 속성 붙여넣기는 클립보드가 칸의 형식으로 읽힐 때만 켜진다(`canPasteText`). 칸 위의 Ctrl+C · Ctrl+V 는 행 메뉴의 복사 · 붙여넣기(`property.copyValue` · `property.pasteValue`)이고, 에셋 칸의 메뉴는 에셋으로 찾아가기 · 참조 찾기를 더한다 |

린트가 막는다: `code-patterns` 의 `imgui_calls` 가 에디터 코드의 ImGui 입력 · 팝업 · 끌어놓기 · 입력 위젯 · 버튼 · Push/Begin 직접 호출을 낸다. 묶음마다 감싼 파일만 예외다(`IMGUI_CALL_OWNERS`). 가드 헤더(`[[deprecated]]` 재선언 + 강제 include)는 두지 않는다(사용자 결정 2026-12-23): 서명이 어긋나면 금지가 조용히 풀리고 구성 · 빌드에 헤더가 붙는다. 끌기 페이로드는 POD 하나 `{type, uint64 id}`(`EditorDragPayload`)이고 이름이 아니라 종류로 받는다. 명령은 대상(`EditorCommandTarget`)을 받아 다음 프레임 시작에 돈다(`queueCommand`).
