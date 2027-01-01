/**
 * @file EditorInputAction.h
 * @brief 명령이 아닌 에디터 입력 액션(코드가 `EditorInputGUI::wasActionTriggered` · `isActionDown` 으로 읽는 것)의 열거와 이름 · 기본 키 · 범위입니다.
 * @details 액션을 더하는 곳은 열거자 한 줄이다. 입력 맵(`EditorShortcutMap`)과 단축키 창이 이 값을 읽는다. 한 번 눌러 한 동작이 도는 것은 명령(`SW_EDITOR_COMMAND`)으로 만들고,
 *          누르고 있는 동안 · 창이 가진 목록 · 마우스 아래 칸처럼 그 창의 코드가 물어야 하는 것만 여기에 둔다.
 *          코드는 열거자로 묻고 이름(`hashed_string`)은 주인(`EditorShortcutMap`)이 한 번 만든다 — 묻는 곳마다 글을 intern 하지 않는다.
 */
#pragma once
#include "Core/Base/TypeAliases.h"

#include "Editor/Base/Commands/EditorKeyBinding.h"
#include "Editor/Base/Workspace/Layout/EditorPanelID.h"

#include "Engine/Platform/Input/Core/Key.h"
#include "Engine/Platform/Input/Map/ActionBinding.h"
#include "Engine/Platform/Input/RawInputEvent.h"

#include "Foundation/Reflection/ReflectionEnumMacros.h"

namespace sw::editor
{
    /** @brief 코드 입력 액션 하나의 값입니다(`EnumNameCache::getEnumData<EditorInputActionInfo>( action )`). */
    struct EditorInputActionInfo
    {
        const utf8*      _pName{ "" };                       ///< 입력 맵의 액션 이름. 사용자 재배치 파일에 남는 이름이라 바꾸면 그 재배치가 사라진다
        EditorKeyScope   _keyScope{};                        ///< 키가 켜지는 범위
        ActionTrigger    _trigger{ ActionTrigger::Pressed }; ///< 발화 방식
        EditorKeyBinding _arrKey[kEditorKeyBindingCount]{};  ///< 기본 키(빈 칸은 없음)
    };

    /** @brief 코드가 읽는 에디터 입력 액션입니다. 데이터 이름은 `EditorShortcutMap::getActionName` 입니다. */
    ENUM( Data = "EditorInputActionInfo" )
    enum class EditorInputAction : uint8
    {
        // 어느 창에서나 — 읽는 창이 제 조건(포커스 · 호버 · 끌기 중)을 더 본다
        PropertyCopyValue           ENUMERATOR( DisplayName = "Copy Property Value", Tooltip = "Copies the value of the property under the mouse", Data = { "property.copyValue", EditorKeyScope::global(), ActionTrigger::Pressed, { { Key::C, ModifierKey::Ctrl } } } ),
        PropertyPasteValue          ENUMERATOR( DisplayName = "Paste Property Value", Tooltip = "Pastes the copied value into the property under the mouse", Data = { "property.pasteValue", EditorKeyScope::global(), ActionTrigger::Pressed, { { Key::V, ModifierKey::Ctrl } } } ),
        ViewFrameHovered            ENUMERATOR( DisplayName = "Frame View Under Mouse", Tooltip = "Fits the curve, graph or preview view under the mouse to its content", Data = { "view.frameHovered", EditorKeyScope::global(), ActionTrigger::Pressed, { { Key::F } } } ),
        ViewportPlacementRotate     ENUMERATOR( DisplayName = "Rotate Dragged Asset", Tooltip = "Turns the asset being dragged into the scene view one step", Data = { "viewport.placementRotate", EditorKeyScope::global(), ActionTrigger::Pressed, { { Key::Z } } } ),
        ViewportPlacementRotateBack ENUMERATOR( DisplayName = "Rotate Dragged Asset Back", Tooltip = "Turns the asset being dragged into the scene view one step the other way", Data = { "viewport.placementRotateBack", EditorKeyScope::global(), ActionTrigger::Pressed, { { Key::Z, ModifierKey::Shift } } } ),

        // 노드 그래프 — 포커스를 가진 캔버스(`EditorNodeGraph`)가 읽는다
        GraphCopy      ENUMERATOR( DisplayName = "Copy Nodes", Tooltip = "Copies the selected nodes", Data = { "graph.copy", EditorKeyScope::nodeGraph(), ActionTrigger::Pressed, { { Key::C, ModifierKey::Ctrl } } } ),
        GraphCut       ENUMERATOR( DisplayName = "Cut Nodes", Tooltip = "Copies the selected nodes and removes them from the graph", Data = { "graph.cut", EditorKeyScope::nodeGraph(), ActionTrigger::Pressed, { { Key::X, ModifierKey::Ctrl } } } ),
        GraphPaste     ENUMERATOR( DisplayName = "Paste Nodes", Tooltip = "Pastes the copied nodes at the mouse", Data = { "graph.paste", EditorKeyScope::nodeGraph(), ActionTrigger::Pressed, { { Key::V, ModifierKey::Ctrl } } } ),
        GraphDuplicate ENUMERATOR( DisplayName = "Duplicate Nodes", Tooltip = "Adds a copy of the selected nodes next to them", Data = { "graph.duplicate", EditorKeyScope::nodeGraph(), ActionTrigger::Pressed, { { Key::D, ModifierKey::Ctrl } } } ),
        GraphDelete    ENUMERATOR( DisplayName = "Delete Nodes and Links", Tooltip = "Removes the selected nodes, links and comments from the graph", Data = { "graph.delete", EditorKeyScope::nodeGraph(), ActionTrigger::Pressed, { { Key::Delete } } } ),

        // 계층 창
        HierarchySelectAll      ENUMERATOR( DisplayName = "Select All", Tooltip = "Selects every object shown in the hierarchy", Data = { "hierarchy.selectAll", EditorKeyScope::panel( editorpanel::kHierarchy ), ActionTrigger::Pressed, { { Key::A, ModifierKey::Ctrl } } } ),
        HierarchySelectPrevious ENUMERATOR( DisplayName = "Select Previous Row", Tooltip = "Selects the object above in the hierarchy", Data = { "hierarchy.selectPrevious", EditorKeyScope::panel( editorpanel::kHierarchy ), ActionTrigger::Repeat, { { Key::Up } } } ),
        HierarchySelectNext     ENUMERATOR( DisplayName = "Select Next Row", Tooltip = "Selects the object below in the hierarchy", Data = { "hierarchy.selectNext", EditorKeyScope::panel( editorpanel::kHierarchy ), ActionTrigger::Repeat, { { Key::Down } } } ),

        // 콘텐츠 브라우저 · 로그
        ContentBrowserNavigateBack    ENUMERATOR( DisplayName = "Previous Folder", Tooltip = "Goes back to the folder shown before", Data = {
                                                                                                                                         "contentBrowser.navigateBack",
                                                                                                                                         EditorKeyScope::panel( editorpanel::kContentBrowser ),
                                                                                                                                         ActionTrigger::Pressed,
                                                                                                                                         { { Key::Left, ModifierKey::Alt }, { Key::Backspace } }
        } ),
        ContentBrowserNavigateForward ENUMERATOR( DisplayName = "Next Folder", Tooltip = "Goes forward to the folder shown after this one", Data = { "contentBrowser.navigateForward", EditorKeyScope::panel( editorpanel::kContentBrowser ), ActionTrigger::Pressed, { { Key::Right, ModifierKey::Alt } } } ),
        ConsoleCopySelection          ENUMERATOR( DisplayName = "Copy Selected Log Lines", Tooltip = "Copies the selected log lines to the clipboard", Data = { "console.copySelection", EditorKeyScope::panel( editorpanel::kConsole ), ActionTrigger::Pressed, { { Key::C, ModifierKey::Ctrl } } } ),

        // 타일맵 도구(유니티 Tile Palette 의 키)
        TileMapBrush  ENUMERATOR( DisplayName = "Brush Tool", Tooltip = "Paints tiles one cell at a time", Data = { "tileMap.brush", EditorKeyScope::panel( editorpanel::kTileMap ), ActionTrigger::Pressed, { { Key::B } } } ),
        TileMapRect   ENUMERATOR( DisplayName = "Rectangle Tool", Tooltip = "Fills a dragged rectangle with tiles", Data = { "tileMap.rect", EditorKeyScope::panel( editorpanel::kTileMap ), ActionTrigger::Pressed, { { Key::U } } } ),
        TileMapFill   ENUMERATOR( DisplayName = "Fill Tool", Tooltip = "Fills the connected area with tiles", Data = { "tileMap.fill", EditorKeyScope::panel( editorpanel::kTileMap ), ActionTrigger::Pressed, { { Key::G } } } ),
        TileMapPicker ENUMERATOR( DisplayName = "Picker Tool", Tooltip = "Picks the tile under the mouse", Data = { "tileMap.picker", EditorKeyScope::panel( editorpanel::kTileMap ), ActionTrigger::Pressed, { { Key::I } } } ),
        TileMapLine   ENUMERATOR( DisplayName = "Line Tool", Tooltip = "Draws a straight line of tiles", Data = { "tileMap.line", EditorKeyScope::panel( editorpanel::kTileMap ), ActionTrigger::Pressed, { { Key::L } } } ),

        // 씬 뷰
        ViewportFrameSelected      ENUMERATOR( DisplayName = "Frame Selected", Tooltip = "Moves the camera so the selection fills the view", Data = { "viewport.frameSelected", EditorKeyScope::panel( editorpanel::kSceneView ), ActionTrigger::Pressed, { { Key::F } } } ),
        ViewportGizmoTranslate     ENUMERATOR( DisplayName = "Move Tool", Tooltip = "Switches the gizmo to moving the selection", Data = { "viewport.gizmoTranslate", EditorKeyScope::panel( editorpanel::kSceneView ), ActionTrigger::Pressed, { { Key::W } } } ),
        ViewportGizmoRotate        ENUMERATOR( DisplayName = "Rotate Tool", Tooltip = "Switches the gizmo to rotating the selection", Data = { "viewport.gizmoRotate", EditorKeyScope::panel( editorpanel::kSceneView ), ActionTrigger::Pressed, { { Key::E } } } ),
        ViewportGizmoScale         ENUMERATOR( DisplayName = "Scale Tool", Tooltip = "Switches the gizmo to scaling the selection", Data = { "viewport.gizmoScale", EditorKeyScope::panel( editorpanel::kSceneView ), ActionTrigger::Pressed, { { Key::R } } } ),
        ViewportGizmoCycle         ENUMERATOR( DisplayName = "Next Transform Tool", Tooltip = "Switches the gizmo to the next of move, rotate and scale", Data = {
                                                                                                                                                              "viewport.gizmoCycle",
                                                                                                                                                              EditorKeyScope::panel( editorpanel::kSceneView ),
                                                                                                                                                              ActionTrigger::Pressed,
                                                                                                                                                              { { Key::Q }, { Key::Space } }
        } ),
        ViewportToggleMaximize     ENUMERATOR( DisplayName = "Maximize View", Tooltip = "Fills the window with the view, or puts the layout back", Data = { "viewport.toggleMaximize", EditorKeyScope::panel( editorpanel::kSceneView ), ActionTrigger::Pressed, { { Key::Space, ModifierKey::Shift } } } ),
        ViewportViewTop            ENUMERATOR( DisplayName = "Top View", Tooltip = "Looks at the scene from above", Data = { "viewport.viewTop", EditorKeyScope::panel( editorpanel::kSceneView ), ActionTrigger::Pressed, { { Key::Numpad7 } } } ),
        ViewportViewFront          ENUMERATOR( DisplayName = "Front View", Tooltip = "Looks at the scene from the front", Data = { "viewport.viewFront", EditorKeyScope::panel( editorpanel::kSceneView ), ActionTrigger::Pressed, { { Key::Numpad1 } } } ),
        ViewportViewRight          ENUMERATOR( DisplayName = "Right View", Tooltip = "Looks at the scene from the right", Data = { "viewport.viewRight", EditorKeyScope::panel( editorpanel::kSceneView ), ActionTrigger::Pressed, { { Key::Numpad3 } } } ),
        ViewportToggleOrthographic ENUMERATOR( DisplayName = "Perspective / Orthographic", Tooltip = "Switches the view between perspective and orthographic", Data = { "viewport.toggleOrthographic", EditorKeyScope::panel( editorpanel::kSceneView ), ActionTrigger::Pressed, { { Key::Numpad5 } } } ),
        ViewportRulerHold          ENUMERATOR( DisplayName = "Ruler (Hold)", Tooltip = "Measures the distance dragged while held", Data = { "viewport.rulerHold", EditorKeyScope::panel( editorpanel::kSceneView ), ActionTrigger::Down, { { Key::M } } } ),

        // 씬 뷰 카메라 북마크 — 번호 차례로 이어진다(`EditorShortcutMap::getViewportBookmarkAction`)
        ViewportBookmark1    ENUMERATOR( DisplayName = "Go to Camera Bookmark 1", Tooltip = "Moves the camera to bookmark 1", Data = { "viewport.bookmark1", EditorKeyScope::panel( editorpanel::kSceneView ), ActionTrigger::Pressed, { { Key::Digit1 } } } ),
        ViewportBookmark2    ENUMERATOR( DisplayName = "Go to Camera Bookmark 2", Tooltip = "Moves the camera to bookmark 2", Data = { "viewport.bookmark2", EditorKeyScope::panel( editorpanel::kSceneView ), ActionTrigger::Pressed, { { Key::Digit2 } } } ),
        ViewportBookmark3    ENUMERATOR( DisplayName = "Go to Camera Bookmark 3", Tooltip = "Moves the camera to bookmark 3", Data = { "viewport.bookmark3", EditorKeyScope::panel( editorpanel::kSceneView ), ActionTrigger::Pressed, { { Key::Digit3 } } } ),
        ViewportBookmark4    ENUMERATOR( DisplayName = "Go to Camera Bookmark 4", Tooltip = "Moves the camera to bookmark 4", Data = { "viewport.bookmark4", EditorKeyScope::panel( editorpanel::kSceneView ), ActionTrigger::Pressed, { { Key::Digit4 } } } ),
        ViewportBookmark5    ENUMERATOR( DisplayName = "Go to Camera Bookmark 5", Tooltip = "Moves the camera to bookmark 5", Data = { "viewport.bookmark5", EditorKeyScope::panel( editorpanel::kSceneView ), ActionTrigger::Pressed, { { Key::Digit5 } } } ),
        ViewportBookmark6    ENUMERATOR( DisplayName = "Go to Camera Bookmark 6", Tooltip = "Moves the camera to bookmark 6", Data = { "viewport.bookmark6", EditorKeyScope::panel( editorpanel::kSceneView ), ActionTrigger::Pressed, { { Key::Digit6 } } } ),
        ViewportBookmark7    ENUMERATOR( DisplayName = "Go to Camera Bookmark 7", Tooltip = "Moves the camera to bookmark 7", Data = { "viewport.bookmark7", EditorKeyScope::panel( editorpanel::kSceneView ), ActionTrigger::Pressed, { { Key::Digit7 } } } ),
        ViewportBookmark8    ENUMERATOR( DisplayName = "Go to Camera Bookmark 8", Tooltip = "Moves the camera to bookmark 8", Data = { "viewport.bookmark8", EditorKeyScope::panel( editorpanel::kSceneView ), ActionTrigger::Pressed, { { Key::Digit8 } } } ),
        ViewportBookmark9    ENUMERATOR( DisplayName = "Go to Camera Bookmark 9", Tooltip = "Moves the camera to bookmark 9", Data = { "viewport.bookmark9", EditorKeyScope::panel( editorpanel::kSceneView ), ActionTrigger::Pressed, { { Key::Digit9 } } } ),
        ViewportSetBookmark1 ENUMERATOR( DisplayName = "Set Camera Bookmark 1", Tooltip = "Stores the camera spot as bookmark 1", Data = { "viewport.setBookmark1", EditorKeyScope::panel( editorpanel::kSceneView ), ActionTrigger::Pressed, { { Key::Digit1, ModifierKey::Ctrl } } } ),
        ViewportSetBookmark2 ENUMERATOR( DisplayName = "Set Camera Bookmark 2", Tooltip = "Stores the camera spot as bookmark 2", Data = { "viewport.setBookmark2", EditorKeyScope::panel( editorpanel::kSceneView ), ActionTrigger::Pressed, { { Key::Digit2, ModifierKey::Ctrl } } } ),
        ViewportSetBookmark3 ENUMERATOR( DisplayName = "Set Camera Bookmark 3", Tooltip = "Stores the camera spot as bookmark 3", Data = { "viewport.setBookmark3", EditorKeyScope::panel( editorpanel::kSceneView ), ActionTrigger::Pressed, { { Key::Digit3, ModifierKey::Ctrl } } } ),
        ViewportSetBookmark4 ENUMERATOR( DisplayName = "Set Camera Bookmark 4", Tooltip = "Stores the camera spot as bookmark 4", Data = { "viewport.setBookmark4", EditorKeyScope::panel( editorpanel::kSceneView ), ActionTrigger::Pressed, { { Key::Digit4, ModifierKey::Ctrl } } } ),
        ViewportSetBookmark5 ENUMERATOR( DisplayName = "Set Camera Bookmark 5", Tooltip = "Stores the camera spot as bookmark 5", Data = { "viewport.setBookmark5", EditorKeyScope::panel( editorpanel::kSceneView ), ActionTrigger::Pressed, { { Key::Digit5, ModifierKey::Ctrl } } } ),
        ViewportSetBookmark6 ENUMERATOR( DisplayName = "Set Camera Bookmark 6", Tooltip = "Stores the camera spot as bookmark 6", Data = { "viewport.setBookmark6", EditorKeyScope::panel( editorpanel::kSceneView ), ActionTrigger::Pressed, { { Key::Digit6, ModifierKey::Ctrl } } } ),
        ViewportSetBookmark7 ENUMERATOR( DisplayName = "Set Camera Bookmark 7", Tooltip = "Stores the camera spot as bookmark 7", Data = { "viewport.setBookmark7", EditorKeyScope::panel( editorpanel::kSceneView ), ActionTrigger::Pressed, { { Key::Digit7, ModifierKey::Ctrl } } } ),
        ViewportSetBookmark8 ENUMERATOR( DisplayName = "Set Camera Bookmark 8", Tooltip = "Stores the camera spot as bookmark 8", Data = { "viewport.setBookmark8", EditorKeyScope::panel( editorpanel::kSceneView ), ActionTrigger::Pressed, { { Key::Digit8, ModifierKey::Ctrl } } } ),
        ViewportSetBookmark9 ENUMERATOR( DisplayName = "Set Camera Bookmark 9", Tooltip = "Stores the camera spot as bookmark 9", Data = { "viewport.setBookmark9", EditorKeyScope::panel( editorpanel::kSceneView ), ActionTrigger::Pressed, { { Key::Digit9, ModifierKey::Ctrl } } } ),

        // 씬 뷰 비행 — 오른쪽 단추를 누른 동안(Shift 로 빨라지는 것은 카메라가 수정 키로 읽는다)
        ViewportFlyForward ENUMERATOR( DisplayName = "Fly Forward", Tooltip = "Flies the camera forward", Data = { "viewport.flyForward", EditorKeyScope::viewportFlight(), ActionTrigger::Down, { { Key::W } } } ),
        ViewportFlyBack    ENUMERATOR( DisplayName = "Fly Back", Tooltip = "Flies the camera backward", Data = { "viewport.flyBack", EditorKeyScope::viewportFlight(), ActionTrigger::Down, { { Key::S } } } ),
        ViewportFlyRight   ENUMERATOR( DisplayName = "Fly Right", Tooltip = "Flies the camera to the right", Data = { "viewport.flyRight", EditorKeyScope::viewportFlight(), ActionTrigger::Down, { { Key::D } } } ),
        ViewportFlyLeft    ENUMERATOR( DisplayName = "Fly Left", Tooltip = "Flies the camera to the left", Data = { "viewport.flyLeft", EditorKeyScope::viewportFlight(), ActionTrigger::Down, { { Key::A } } } ),
        ViewportFlyUp      ENUMERATOR( DisplayName = "Fly Up", Tooltip = "Flies the camera up", Data = { "viewport.flyUp", EditorKeyScope::viewportFlight(), ActionTrigger::Down, { { Key::E } } } ),
        ViewportFlyDown    ENUMERATOR( DisplayName = "Fly Down", Tooltip = "Flies the camera down", Data = { "viewport.flyDown", EditorKeyScope::viewportFlight(), ActionTrigger::Down, { { Key::Q } } } ),

        Count,
    };
} // namespace sw::editor

namespace sw::editor::editorinput
{
    inline constexpr uint32 kActionCount = static_cast<uint32>( EditorInputAction::Count );
    /** @brief 씬 뷰 북마크 칸 수입니다(가기 1 ~ 9, 저장 Ctrl+1 ~ 9). */
    inline constexpr uint32 kViewportBookmarkCount = 9;

    static_assert( static_cast<uint32>( EditorInputAction::ViewportBookmark9 ) - static_cast<uint32>( EditorInputAction::ViewportBookmark1 ) + 1 == kViewportBookmarkCount,
                   "bookmark actions are contiguous" );
    static_assert( static_cast<uint32>( EditorInputAction::ViewportSetBookmark9 ) - static_cast<uint32>( EditorInputAction::ViewportSetBookmark1 ) + 1 == kViewportBookmarkCount,
                   "set-bookmark actions are contiguous" );

} // namespace sw::editor::editorinput
