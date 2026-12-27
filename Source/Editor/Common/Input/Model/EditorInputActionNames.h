/**
 * @file EditorInputActionNames.h
 * @brief 명령이 아닌 에디터 입력 액션(코드가 `EditorInputGUI::wasActionTriggered` · `isActionDown` 으로 읽는 것)의 열거와 이름입니다.
 * @details 단축키 데이터(`Content/editor/resource/input/editor.input.xml`)의 액션은 명령의 액션(`*.commands.xml` 의 `_inputAction`)이거나 여기 이름이어야 한다 —
 *          에디터가 명령 표를 맞출 때 둘 다 아닌 액션(오타 · 지운 명령의 남은 줄)과 입력 맵에 없는 여기 이름을 오류로 멈춘다(`EditorDefaultCommands`).
 *          언리얼은 단축키가 C++ 명령 멤버(`TCommands<>`)를 가리켜 오타가 컴파일 오류이고, 여기는 단축키가 데이터라 읽을 때 대조한다.
 *          코드는 열거자로 묻고 이름(`hashed_string`)은 주인(`EditorShortcutMap`)이 한 번 만든다 — 묻는 곳마다 글을 intern 하지 않는다.
 */
#pragma once
#include "Core/Base/TypeAliases.h"

// 열거자와 데이터 이름을 한 목록에서 낸다. 따로 적으면 차례가 어긋나 다른 액션을 읽는다.
#define SW_EDITOR_INPUT_ACTION_LIST( X )                                 \
    X( ConsoleCopySelection, "console.copySelection" )                   \
    X( ContentBrowserNavigateBack, "contentBrowser.navigateBack" )       \
    X( ContentBrowserNavigateForward, "contentBrowser.navigateForward" ) \
    X( HierarchySelectAll, "hierarchy.selectAll" )                       \
    X( HierarchySelectNext, "hierarchy.selectNext" )                     \
    X( HierarchySelectPrevious, "hierarchy.selectPrevious" )             \
    X( PropertyCopyValue, "property.copyValue" )                         \
    X( PropertyPasteValue, "property.pasteValue" )                       \
    X( TileMapBrush, "tileMap.brush" )                                   \
    X( TileMapFill, "tileMap.fill" )                                     \
    X( TileMapLine, "tileMap.line" )                                     \
    X( TileMapPicker, "tileMap.picker" )                                 \
    X( TileMapRect, "tileMap.rect" )                                     \
    X( ViewFrameHovered, "view.frameHovered" )                           \
    X( ViewportFlyBack, "viewport.flyBack" )                             \
    X( ViewportFlyDown, "viewport.flyDown" )                             \
    X( ViewportFlyForward, "viewport.flyForward" )                       \
    X( ViewportFlyLeft, "viewport.flyLeft" )                             \
    X( ViewportFlyRight, "viewport.flyRight" )                           \
    X( ViewportFlyUp, "viewport.flyUp" )                                 \
    X( ViewportFrameSelected, "viewport.frameSelected" )                 \
    X( ViewportGizmoCycle, "viewport.gizmoCycle" )                       \
    X( ViewportGizmoRotate, "viewport.gizmoRotate" )                     \
    X( ViewportGizmoScale, "viewport.gizmoScale" )                       \
    X( ViewportGizmoTranslate, "viewport.gizmoTranslate" )               \
    X( ViewportPlacementRotate, "viewport.placementRotate" )             \
    X( ViewportPlacementRotateBack, "viewport.placementRotateBack" )     \
    X( ViewportRulerHold, "viewport.rulerHold" )                         \
    X( ViewportToggleMaximize, "viewport.toggleMaximize" )               \
    X( ViewportToggleOrthographic, "viewport.toggleOrthographic" )       \
    X( ViewportViewFront, "viewport.viewFront" )                         \
    X( ViewportViewRight, "viewport.viewRight" )                         \
    X( ViewportViewTop, "viewport.viewTop" )                             \
    X( ViewportBookmark1, "viewport.bookmark1" )                         \
    X( ViewportBookmark2, "viewport.bookmark2" )                         \
    X( ViewportBookmark3, "viewport.bookmark3" )                         \
    X( ViewportBookmark4, "viewport.bookmark4" )                         \
    X( ViewportBookmark5, "viewport.bookmark5" )                         \
    X( ViewportBookmark6, "viewport.bookmark6" )                         \
    X( ViewportBookmark7, "viewport.bookmark7" )                         \
    X( ViewportBookmark8, "viewport.bookmark8" )                         \
    X( ViewportBookmark9, "viewport.bookmark9" )                         \
    X( ViewportSetBookmark1, "viewport.setBookmark1" )                   \
    X( ViewportSetBookmark2, "viewport.setBookmark2" )                   \
    X( ViewportSetBookmark3, "viewport.setBookmark3" )                   \
    X( ViewportSetBookmark4, "viewport.setBookmark4" )                   \
    X( ViewportSetBookmark5, "viewport.setBookmark5" )                   \
    X( ViewportSetBookmark6, "viewport.setBookmark6" )                   \
    X( ViewportSetBookmark7, "viewport.setBookmark7" )                   \
    X( ViewportSetBookmark8, "viewport.setBookmark8" )                   \
    X( ViewportSetBookmark9, "viewport.setBookmark9" )

namespace sw::editor
{
    /** @brief 코드가 읽는 에디터 입력 액션입니다. 이름은 `editorinput::getActionName` 입니다. */
    enum class EditorInputAction : uint8
    {
#define SW_EDITOR_INPUT_ACTION_ENUMERATOR( id, text ) id,
        SW_EDITOR_INPUT_ACTION_LIST( SW_EDITOR_INPUT_ACTION_ENUMERATOR )
#undef SW_EDITOR_INPUT_ACTION_ENUMERATOR
        Count,
    };
} // namespace sw::editor

namespace sw::editor::editorinput
{
    inline constexpr uint32 kActionCount = static_cast<uint32>( EditorInputAction::Count );
    /** @brief 씬 뷰 북마크 칸 수입니다(가기 1 ~ 9, 저장 Ctrl+1 ~ 9). */
    inline constexpr uint32 kViewportBookmarkCount = 9;

    /** @brief 열거자 차례의 데이터 이름입니다(입력 맵 대조용). */
    inline constexpr const utf8* kArrActionName[] = {
#define SW_EDITOR_INPUT_ACTION_NAME( id, text ) text,
        SW_EDITOR_INPUT_ACTION_LIST( SW_EDITOR_INPUT_ACTION_NAME )
#undef SW_EDITOR_INPUT_ACTION_NAME
    };
    static_assert( sizeof( kArrActionName ) / sizeof( kArrActionName[0] ) == kActionCount, "a name per editor input action" );
    static_assert( static_cast<uint32>( EditorInputAction::ViewportBookmark9 ) - static_cast<uint32>( EditorInputAction::ViewportBookmark1 ) + 1 == kViewportBookmarkCount,
                   "bookmark actions are contiguous" );
    static_assert( static_cast<uint32>( EditorInputAction::ViewportSetBookmark9 ) - static_cast<uint32>( EditorInputAction::ViewportSetBookmark1 ) + 1 == kViewportBookmarkCount,
                   "set-bookmark actions are contiguous" );

    /** @brief @p action 의 데이터 이름입니다. */
    constexpr const utf8* getActionName( EditorInputAction action )
    {
        return kArrActionName[static_cast<uint32>( action )];
    }
    /** @brief 북마크 칸 @p slot(0 부터)으로 가는 액션입니다. */
    constexpr EditorInputAction getViewportBookmarkAction( uint32 slot )
    {
        return static_cast<EditorInputAction>( static_cast<uint32>( EditorInputAction::ViewportBookmark1 ) + slot );
    }
    /** @brief 북마크 칸 @p slot(0 부터)에 저장하는 액션입니다. */
    constexpr EditorInputAction getViewportSetBookmarkAction( uint32 slot )
    {
        return static_cast<EditorInputAction>( static_cast<uint32>( EditorInputAction::ViewportSetBookmark1 ) + slot );
    }
} // namespace sw::editor::editorinput
