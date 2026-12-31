/**
 * @file EditorToolModeRegistration.h
 * @brief 씬 뷰 도구 모드(선택 · 지형 · 리그 타깃 · 메시 변형 …)의 등록 항목과 등록 줄(`SW_EDITOR_TOOL_MODE`)입니다. ImGui 를 모릅니다.
 * @details 모드는 한 번에 하나만 활성이다(`EditorViewportToolSubsystem`) — 언리얼 에디터 모드(`FEdMode`) · 유니티 `EditorTool` 과 같다. 붓과 기즈모가 같은 클릭을 나눠 받지 않는다.
 *          등록 줄 하나가 모드 막대의 단추, 모드를 켜는 명령(팔레트 · 단축키 창), 모드 전용 키 범위(`EditorKeyScope::mode`)의 이름을 모두 낸다. 모드를 더할 때 고치는 곳은 그 줄 하나다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"

#include "Editor/Base/Commands/EditorCommandInfo.h"
#include "Editor/Base/Commands/EditorCommandSubsystem.h"
#include "Editor/Base/EditorExtensionRegistration.h"

namespace sw::editor
{
    struct EditorViewportVisualizerArgs;

    /**
     * @struct EditorToolModeRegistration
     * @brief 씬 뷰 도구 모드 하나의 등록 항목입니다. `_pID` 는 그 모드 형식의 `kModeID` 이고 모드를 켜는 명령의 id · 자동화 이름표 · 키 범위 이름과 같습니다. `_order` 는 모드 막대의 차례입니다.
     */
    struct EditorToolModeRegistration : EditorExtensionRegistration
    {
        /** @brief 모드가 활성인 동안 프레임마다 화면에 그리고 마우스를 명령으로 내는 함수입니다(View). */
        using ToolFunction = void ( * )( const EditorViewportVisualizerArgs& args );

        SW_EDITOR_EXTENSION_TYPE( "toolMode" );

        const utf8*       _pTitle;   ///< 이름의 영어 원문(현지화 키)
        const utf8*       _pTooltip; ///< 이 모드에서 무엇을 하는지 한 문장(영어 원문, 현지화 키)
        EditorCommandInfo _info;     ///< 아이콘과 모드를 켜는 명령의 배치 · 키
        ToolFunction      _pTool;    ///< nullptr 이면 그리는 도구가 없다(선택 모드 — 변환 기즈모는 뷰포트가 그린다)

        /**
         * @brief 씬 뷰를 모드 @p modeID 로 바꾸라고 부탁합니다. 바뀌는 때는 씬 뷰가 이번 프레임을 다 그린 뒤이고, 끄는 중이면 단추를 뗀 뒤다(`EditorViewportToolSubsystem::applyRequestedMode`).
         * @details 확장 모듈은 내보내지 않은 `EditorViewportToolSubsystem` 대신 이 함수를 부른다.
         */
        SW_EDITOR_API static void activate( string_view modeID );
        /** @brief 등록 줄이 함께 올리는, 모드를 켜는 명령입니다. id 는 모드 id, 이름 · 툴팁은 모드의 것이다. */
        template <typename TMode>
        [[nodiscard]] static constexpr EditorCommandRegistration makeActivateCommand( const utf8* pTitle, const utf8* pTooltip, const EditorCommandInfo& info )
        {
            return EditorCommandRegistration{
                { TMode::kModeID, 0 },
                pTitle,
                pTooltip,
                info,
                EditorCommandSubsystem::toAction<&EditorToolModeRegistration::runActivateCommand<TMode>>(),
                nullptr,
                nullptr,
                EditorCommandEdit::NoScene,
                nullptr
            };
        }
        /** @brief 모드를 켜는 명령의 동작입니다(`makeActivateCommand` 가 쓴다). */
        template <typename TMode>
        static void runActivateCommand()
        {
            activate( TMode::kModeID );
        }
    };
} // namespace sw::editor

/**
 * @brief 씬 뷰 도구 모드 하나를 그 도구의 View .cpp 에서 등록합니다. 모드 막대의 단추와 모드를 켜는 명령(팔레트 · 단축키 창)이 모두 이 줄에서 나온다.
 * @details 도구는 값을 그리고 마우스를 명령으로 내므로 MVVM View 번역 단위에서만 컴파일된다(`EditorViewportVisualizer.h` 의 화면 도구 등록 줄과 같은 까닭).
 * @param TMode    `static constexpr const utf8* kModeID` 가 있는 형식(그 모드의 ViewModel)입니다. id 는 `viewport.mode.<이름>` 꼴이다.
 * @param pTitle   이름의 영어 원문(문자열 리터럴 — 비면 컴파일되지 않는다). 현지화 키이고 수집기(`TextGatherer`)가 이 자리에서 모은다.
 * @param pTooltip 이 모드에서 무엇을 하는지 한 문장으로 적은 영어 원문(문자열 리터럴 — 비면 컴파일되지 않는다).
 * @param order    모드 막대의 차례입니다. 작을수록 왼쪽입니다.
 * @param pTool    모드가 활성인 동안 부르는 함수입니다. 없으면 nullptr 입니다.
 * @param info     아이콘과 모드를 켜는 키(`EditorCommandInfo`)입니다. 키는 씬 뷰 패널 범위에 둔다.
 * @code
 * SW_EDITOR_TOOL_MODE( TerrainBrushViewModel, "Terrain", "Sculpts and paints the terrain by dragging over it", 200, &TerrainBrushToolInternal::process,
 *                      EditorCommandInfo( "Viewport", SW_EDITOR_ICON_NAME( "Heightfield" ) ).inScope( EditorKeyScope::panel( editorpanel::kSceneView ) ).withKey( Key::Digit2, ModifierKey::Shift ) );
 * @endcode
 */
#define SW_EDITOR_TOOL_MODE( TMode, pTitle, pTooltip, order, pTool, info )                                                                                                   \
    static_assert( SW_EDITOR_PANEL_VIEW, "SW_EDITOR_TOOL_MODE: a tool mode draws values and sends commands - register it from an MVVM View file" );                          \
    static_assert( sizeof( "" pTitle "" ) > 1 && sizeof( "" pTooltip "" ) > 1, "editor tool mode " #TMode ": the title and the tooltip must be non-empty string literals" ); \
    SW_EDITOR_REGISTER( EditorToolModeRegistration, TMode, { TMode::kModeID, order }, pTitle, pTooltip, info, pTool );                                                       \
    SW_EDITOR_REGISTER( EditorCommandRegistration, TMode, ::sw::editor::EditorToolModeRegistration::makeActivateCommand<TMode>( pTitle, pTooltip, info ) )
