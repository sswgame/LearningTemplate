/**
 * @file EditorInputAction.h
 * @brief 명령이 아닌 에디터 입력 액션(코드가 `EditorInputGUI::wasActionTriggered` · `isActionDown` 으로 읽는 것)의 열거와 이름입니다.
 * @details 열거자와 이름의 목록(`SW_EDITOR_INPUT_ACTION_LIST`)은 단축키 데이터(`Content/editor/resource/input/editor.input.xml`)에서 configure 때 만든다 —
 *          그 맵의 액션 가운데 명령의 액션(`*.commands.xml` 의 `_inputAction`)이 아닌 것이 코드 액션이다. 액션을 더하는 곳은 맵 파일 하나이고, 맵에 없는 열거자는 컴파일되지 않는다.
 *          실행 때 읽은 맵은 에디터가 명령 표를 맞출 때 한 번 더 대조한다(`EditorShortcutMap::collectActionMismatches` — 빌드 뒤 맵만 바꾼 팩, 명령 줄만 남고 등록이 없는 액션).
 *          명령도 코드도 읽지 않는 남은 줄은 쓰지 않는 열거자가 된다. 언리얼은 단축키가 C++ 명령 멤버(`TCommands<>`)를 가리켜 코드가 원본이고, 여기는 단축키가 데이터라 데이터가 원본이다.
 *          코드는 열거자로 묻고 이름(`hashed_string`)은 주인(`EditorShortcutMap`)이 한 번 만든다 — 묻는 곳마다 글을 intern 하지 않는다.
 */
#pragma once
#include "Core/Base/TypeAliases.h"

#include "sw/config/EditorInputActions.gen.h" // SW_EDITOR_INPUT_ACTION_LIST( X ) — X( 열거자, 데이터 이름 ), 이름 차례

#include "Foundation/Reflection/ReflectionEnumMacros.h"

namespace sw::editor
{
    /** @brief 코드가 읽는 에디터 입력 액션입니다. 이름은 `editorinput::getActionName` 입니다. */
    ENUM()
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
