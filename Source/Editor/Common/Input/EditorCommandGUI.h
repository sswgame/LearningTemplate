/**
 * @file EditorCommandGUI.h
 * @brief 커맨드 레지스트리를 ImGui 메뉴에 연결합니다(등록 줄로 다시 만들기 · 메뉴 항목). 단축키는 에디터 입력 맵(`EditorInputActionSubsystem`)이 판정합니다.
 */
#pragma once
#include "Core/Container/string.h"
#include "Core/Foundation/TypeAliases.h"

#include "Editor/Common/EditorExports.h"

namespace sw::editor
{
    struct EditorCommandDesc;
    struct EditorCommandTarget;

    /**
     * @class EditorCommandGUI
     * @brief 에디터 커맨드를 등록하고 메뉴 항목을 그립니다.
     * @details 정의는 등록 줄(`SW_EDITOR_COMMAND`) 하나이고, 메뉴바 · 커맨드 팔레트는 그것을 읽기만 합니다. 커맨드를 하나 더하려면 등록 줄 하나를 넣으면
     *          메뉴 · 팔레트에 함께 나타납니다. 단축키는 그 줄의 입력 액션 이름이 가리키는 `editor.input.xml` 의 액션이 정하고, 메뉴의 단축키 글자도 그 맵에서 만든다 —
     *          키를 두 곳에 적어 라벨과 실제 처리가 어긋나지 않게.
     */
    class SW_EDITOR_API EditorCommandGUI
    {
    public:
        /** @brief 등록 줄을 모두 레지스트리에 다시 올립니다. 중복 id · 같은 액션은 오류로 로그합니다. */
        static void registerDefaults();
        /**
         * @brief 커맨드 등록 줄(`SW_EDITOR_COMMAND`)의 세대가 바뀌었으면 등록 줄로 레지스트리를 다시 만들고, 이번 UI 프레임이 읽을 명령 켜짐 값 묶음을 냅니다(`publishEnabledState`).
         * @details 셸이 UI 프레임을 열기 직전에 부른다(`ImGuiEditor::prepareFrameState` → `EditorBuiltinSubsystems::syncExtensionRegistrations`). 스레드를 나누지 않으므로(사용자 결정)
         *          한 호스트 프레임은 이 준비 → UI 프레임(메뉴 · 패널) → 명령 적용 · 게임 단계 → 씬 틱 순서로 한 스레드에서 돈다 — UI 가 읽는 값을 UI 바로 앞에서 내므로
         *          첫 프레임 · 모듈 리로드로 다시 만든 뒤에도 그 프레임의 메뉴가 바로 켜진다. 계약 테스트 `EditorUIFrameOrderTest`.
         */
        static void syncWithRegistry();

        /** @brief 메뉴 경로의 부모가 `commandmenu::kMainMenuBar` 인 메뉴들을 테이블의 순서대로 메뉴바에 그립니다. */
        static void drawMainMenus();
        /**
         * @brief 커맨드 테이블이 이 경로에 놓은 항목을 순서 · 구분선대로 그립니다. `BeginMenu` · `BeginPopup` 안에서 부릅니다.
         * @details 그 경로에 놓인 커맨드가 없으면 아무것도 그리지 않습니다. 눌린 항목은 실행합니다.
         */
        static void drawMenuItems( string_view menuPath );
        /**
         * @brief 명령 @p desc 를 메뉴 항목 하나로 그리고, 눌렸으면 true 입니다(실행은 부르는 쪽이 한다). 꺼진 명령(@p bEnabled 가 false)은 회색이고 늘 false 입니다.
         * @details 메인 메뉴 · 맥락 메뉴 · 행 메뉴가 모두 여기서 이름표(아이콘 + 이름), 단축키 칸, 설명 툴팁을 만든다. 켜짐을 어디서 읽는지만 부르는 쪽마다 다르다
         *          (메인 메뉴는 프레임 앞 값 묶음, 맥락 메뉴는 연 순간의 대상). 단축키 글은 항목을 그릴 때만 입력 맵에서 짓는다.
         */
        static bool drawCommandMenuItem( const EditorCommandDesc& desc, bool bEnabled );
        /**
         * @brief 행 메뉴(`EditorInputGUI::beginItemContextMenu` 안)에 명령 하나를 대상 @p target 의 항목으로 그립니다. 눌렸으면 다음 프레임 첫머리에 그 대상으로 실행하고(`queueCommand`) true 입니다.
         * @details 켜짐은 그 대상의 활성 조건이다(`drawContextMenu` 와 같은 판정). 표식은 맥락 메뉴와 같은 `menu.<명령 id>` 다.
         *          행에만 뜻이 있는 메뉴(속성 행)가 대상 종류 메뉴의 명령(에셋 칸의 Find References)을 빌릴 때 쓴다. 등록되지 않은 명령 id 는 멈춘다.
         */
        static bool drawCommandMenuItem( string_view commandID, const EditorCommandTarget& target );
        /**
         * @brief 패널 도구줄에 명령 하나를 단추로 그립니다. 눌렸으면 다음 프레임 첫머리에 대상 없이 실행하고(`queueCommand`) true 입니다.
         * @details 아이콘이 있는 명령은 정사각 아이콘 단추, 없으면 이름표 단추다. 툴팁은 "이름 — 설명 (단축키)" 이고, 꺼진 명령은 회색으로 그린다(UI 프레임 앞에서 Model 이 낸 켜짐 값 묶음, `isEnabledInSnapshot`).
         *          이름표 · 꺼짐 · 단축키 글자를 명령 하나에서 읽으므로 메뉴 · 팔레트 · 도구줄이 서로 다른 글을 보이지 않는다
         *          (언리얼 FUICommandInfo 가 메뉴 항목과 툴바 단추를 같은 명령에서 만드는 것과 같다). 표식은 `toolbar.<명령 id>` 다.
         *          없는 명령 id 는 부른 쪽의 잘못이라 멈춘다.
         */
        static bool drawToolbarButton( string_view commandID );
        /**
         * @brief 명령 하나를 아이콘 + 이름표가 있는 단추로 그립니다(빈 상태의 다음 할 일 · 대화 상자). 동작 · 툴팁 · 표식은 `drawToolbarButton` 과 같습니다.
         * @details 도구줄의 상자 없는 아이콘은 빈 패널 한가운데서 단추로 읽히지 않는다(uiaudit — Ability Debugger 의 Play).
         */
        static bool drawCommandButton( string_view commandID );
    };
} // namespace sw::editor
