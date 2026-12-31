/**
 * @file EditorCommandInfo.h
 * @brief 에디터 명령의 표시 · 배치 값(분류 · 아이콘 · 메뉴 · 맥락 메뉴 · 팔레트 · 기본 키)입니다. 명령의 등록 줄(`SW_EDITOR_COMMAND`)이 이름 · 툴팁과 함께 적는다.
 * @details 명령 하나를 더할 때 고치는 곳은 등록 줄 하나다. 언리얼 `FUICommandInfo` 도 이름 · 설명 · 기본 키를 코드의 `UI_COMMAND` 한 줄에 둔다.
 *          이름 · 툴팁의 영어 원문이 현지화 키이고(`EditorDataLocalization::localize`), 수집기(`TextGatherer`)가 등록 줄에서 모은다.
 */
#pragma once
#include "Core/Base/Constants.h"
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"

#include "Editor/Base/Commands/EditorCommandTarget.h"
#include "Editor/Base/Commands/EditorKeyBinding.h"
#include "Editor/Base/Config/EditorIconName.h"

#include "Foundation/Reflection/ReflectionEnumMacros.h"
#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw::editor
{
    /** @brief 명령이 놓이는 메뉴입니다. `ViewportAlign` 만 메뉴바가 아니라 씬 뷰 도구 모음의 팝업이 그린다(`EditorCommandInfo::isMenuBarMenu`). */
    ENUM()
    enum class EditorMenuType : uint8
    {
        None          ENUMERATOR( Hidden ) = 0, ///< 어느 메뉴에도 놓지 않는다
        File          ENUMERATOR( DisplayName = "File" ),
        Edit          ENUMERATOR( DisplayName = "Edit" ),
        Window        ENUMERATOR( DisplayName = "Window" ),
        Build         ENUMERATOR( DisplayName = "Build" ),
        Play          ENUMERATOR( DisplayName = "Play" ),
        Help          ENUMERATOR( DisplayName = "Help" ),
        ViewportAlign ENUMERATOR( DisplayName = "Align" ),
        Count,
    };

    /**
     * @struct EditorCommandInfo
     * @brief 명령 하나의 표시 · 배치입니다. 필요한 칸만 이어서 적습니다.
     * @code EditorCommandInfo( "Scene", SW_EDITOR_ICON_NAME( "FolderOpen" ) ).inMenu( EditorMenuType::File, 1110 ).withKey( Key::O, ModifierKey::Ctrl ) @endcode
     */
    struct EditorCommandInfo
    {
        const utf8*             _pCategory{ "" };                              ///< 팔레트 · 단축키 창의 묶음
        EditorIconName          _icon{};                                       ///< 비면 아이콘이 없다
        EditorMenuType          _menu{ EditorMenuType::None };                 ///< 놓이는 메뉴
        int32                   _menuOrder{ 0 };                               ///< 메뉴 안의 차례. 백의 자리(`kMenuGroupSpan`)가 바뀌면 구분선이 들어간다
        EditorCommandTargetType _contextMenu{ EditorCommandTargetType::None }; ///< 놓이는 맥락 메뉴(대상 종류)
        int32                   _contextMenuOrder{ 0 };                        ///< 맥락 메뉴 안의 차례
        EditorKeyScope          _keyScope{ EditorKeyScope::global() };         ///< 키가 켜지는 범위
        EditorKeyBinding        _arrKey[kEditorKeyBindingCount]{};             ///< 기본 키(빈 칸은 없음)
        uint8                   _bPaletteVisible : 1;                          ///< 커맨드 팔레트에 나온다 — 대상 없이 부를 수 있는 명령이다

        /** @brief 메뉴 차례를 묶는 폭입니다. 이웃한 두 항목의 `차례 / kMenuGroupSpan` 이 다르면 사이에 구분선이 들어갑니다. */
        static constexpr int32 kMenuGroupSpan = 100;

        constexpr EditorCommandInfo()
            : _bPaletteVisible{ SW_TRUE }
        {
        }
        constexpr explicit EditorCommandInfo( const utf8* pCategory, EditorIconName icon = {} )
            : _pCategory{ pCategory }
            , _icon{ icon }
            , _bPaletteVisible{ SW_TRUE }
        {
        }

        /** @brief 메뉴 @p menu 의 @p order 자리에 놓습니다. */
        [[nodiscard]] constexpr EditorCommandInfo inMenu( EditorMenuType menu, int32 order ) const
        {
            EditorCommandInfo info = *this;
            info._menu             = menu;
            info._menuOrder        = order;
            return info;
        }
        /** @brief @p type 맥락 메뉴의 @p order 자리에 놓습니다. 대상이 있어야 뜻이 있으므로 팔레트에서는 빠진다(둘 다 놓으려면 `alsoInPalette`). */
        [[nodiscard]] constexpr EditorCommandInfo inContextMenu( EditorCommandTargetType type, int32 order ) const
        {
            EditorCommandInfo info = *this;
            info._contextMenu      = type;
            info._contextMenuOrder = order;
            info._bPaletteVisible  = SW_FALSE;
            return info;
        }
        /** @brief 맥락 메뉴 명령을 팔레트에도 놓습니다(대상 없이 불러도 선택에 작용하는 명령). */
        [[nodiscard]] constexpr EditorCommandInfo alsoInPalette() const
        {
            EditorCommandInfo info = *this;
            info._bPaletteVisible  = SW_TRUE;
            return info;
        }
        /** @brief 팔레트에서 뺍니다(팔레트를 여는 명령 자신). */
        [[nodiscard]] constexpr EditorCommandInfo hiddenInPalette() const
        {
            EditorCommandInfo info = *this;
            info._bPaletteVisible  = SW_FALSE;
            return info;
        }
        /** @brief 키가 켜지는 범위를 정합니다. 부르지 않으면 전역이다. */
        [[nodiscard]] constexpr EditorCommandInfo inScope( EditorKeyScope scope ) const
        {
            EditorCommandInfo info = *this;
            info._keyScope         = scope;
            return info;
        }
        /** @brief 기본 키를 더합니다. 두 번 부르면 둘째 키이고, 세 번째는 상수식에서 컴파일되지 않는다(배열 밖). */
        [[nodiscard]] constexpr EditorCommandInfo withKey( Key key, ModifierKey modifierMask = ModifierKey::None ) const
        {
            EditorCommandInfo info  = *this;
            uint32            index = 0;
            while ( info._arrKey[index].isBound() )
            {
                ++index;
            }
            info._arrKey[index] = EditorKeyBinding{ key, modifierMask };
            return info;
        }

        /** @brief 메인 메뉴바가 그리는 메뉴면 true 입니다. 아니면 코드가 제자리에서 그린다(`EditorCommandGUI::drawMenuItems`). */
        static constexpr bool isMenuBarMenu( EditorMenuType menu ) { return menu != EditorMenuType::None && menu != EditorMenuType::ViewportAlign; }
    };
} // namespace sw::editor
