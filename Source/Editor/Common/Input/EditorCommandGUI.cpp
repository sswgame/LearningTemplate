/**
 * @file EditorCommandGUI.cpp
 * @brief 커맨드 레지스트리를 ImGui 의 메뉴 항목 · 명령 단추로 드러냅니다(MVVM View — 레지스트리 · 입력 맵만 본다). 기본 커맨드의 등록 줄은 `EditorDefaultCommands.cpp` 다.
 */
#include "pch.h"

#include "Editor/Common/Input/EditorCommandGUI.h"

#include "Core/String/StringBuilder.h"

#include "Editor/Common/Commands/EditorCommandSubsystem.h"
#include "Editor/Common/Config/EditorIconGlyphTable.h"
#include "Editor/Common/Input/EditorAutomationInput.h"
#include "Editor/Common/Input/EditorInputActionSubsystem.h"
#include "Editor/Common/Widgets/EditorWidgets.h"

#include "Engine/Localization/LocalizedText.h"

#include <imgui.h>

namespace sw::editor
{
    namespace
    {
        struct EditorCommandGUIInternal
        {
            /** @brief 명령 단추 하나(도구줄 아이콘 또는 아이콘 + 이름표). 정의는 `EditorCommandGUI::drawToolbarButton` 아래. */
            static bool drawCommandButton( string_view commandID, bool bIconOnly );

            /** @brief 명령(@p pContext 는 `EditorCommandDesc`)의 단축키 글을 만듭니다. 단추가 툴팁을 띄울 때만 부른다. */
            static void formatShortcut( const void* pContext, string& outLabel )
            {
                const EditorCommandDesc& desc = *static_cast<const EditorCommandDesc*>( pContext );
                getInEditorScope<EditorInputActionSubsystem>().getShortcuts().formatShortcutLabel( desc._inputAction, outLabel );
            }

            // ------------------------------------------------------------------------------
            // 4) ImGui 연결 — 메뉴 항목. 단축키 글자는 에디터 입력 맵에서 만든다
            // ------------------------------------------------------------------------------
            /** @brief 커맨드 @p commandIndex 를 메뉴 항목으로 그립니다. 켜짐은 프레임 앞에서 Model 이 낸 값 묶음에서 읽는다(View 는 씬 · 세션을 읽지 않는다). 눌렸으면 커맨드를 요청합니다. */
            static void drawCommandItem( const EditorCommandSubsystem& registry, uint32 commandIndex )
            {
                const EditorCommandDesc& desc = registry.getCommands()[commandIndex];
                if ( EditorCommandGUI::drawCommandMenuItem( desc, registry.isEnabledInSnapshot( commandIndex ) ) )
                    (void)getInEditorScope<EditorCommandSubsystem>().request( desc._id, EditorCommandTarget::none() ); // 씬 편집은 게임 스레드가 실행한다
            }

            /** @brief 메뉴 하나의 항목을 구분선과 함께 그립니다. */
            static void drawMenu( const EditorCommandSubsystem& registry, const EditorMenu& menu )
            {
                for ( const EditorMenuItem& item : menu._listItem )
                {
                    if ( item._bSeparatorBefore )
                        ImGui::Separator();
                    drawCommandItem( registry, item._commandIndex );
                }
            }
        };
    } // namespace
} // namespace sw::editor

namespace sw::editor
{
    void EditorCommandGUI::drawMainMenus()
    {
        const EditorCommandSubsystem& registry = getInEditorScope<EditorCommandSubsystem>();
        for ( const EditorMenu& menu : registry.getMenus() )
        {
            if ( menu._parentPath != commandmenu::kMainMenuBar )
                continue;
            StringBuilder<constant::buffer::kMax128> menuLabel; // "###" 뒤가 ImGui id 라 자르지 않는다
            menuLabel.append( menu._label.c_str() );
            menuLabel.append( "###" ); // 보이는 이름은 언어마다 다르다 — ImGui ID 는 경로 마디로 고정한다
            menuLabel.append( menu._name.c_str() );
            if ( const EditorMenuScope subMenu = EditorWidgets::beginMenu( menuLabel.c_str() ) )
                EditorCommandGUIInternal::drawMenu( registry, menu );
        }
    }

    void EditorCommandGUI::drawMenuItems( string_view menuPath )
    {
        const EditorCommandSubsystem& registry = getInEditorScope<EditorCommandSubsystem>();
        const EditorMenu*             pMenu    = registry.findMenu( menuPath );
        if ( pMenu != nullptr )
            EditorCommandGUIInternal::drawMenu( registry, *pMenu );
    }

    bool EditorCommandGUI::drawCommandMenuItem( const EditorCommandDesc& desc, bool bEnabled )
    {
        StringBuilder<constant::buffer::kMax128> menuLabel;
        EditorCommandSubsystem::formatMenuLabel( desc, menuLabel );
        const bool bPressed = EditorWidgets::drawMenuItem( {
            menuLabel.c_str(),
            false,
            bEnabled ? nullptr : "",
            { &EditorCommandGUIInternal::formatShortcut, &desc }
        } );
        EditorWidgets::drawTooltip( desc._tooltip.c_str() );
        return bPressed;
    }

    bool EditorCommandGUI::drawCommandMenuItem( string_view commandID, const EditorCommandTarget& target )
    {
        const EditorCommandDesc* pDesc = getInEditorScope<EditorCommandSubsystem>().find( commandID );
        if ( pDesc == nullptr )
            reportFatalError( "Menu item names command '%#' which is not registered", string( commandID ).c_str() );
        const bool bPressed = drawCommandMenuItem( *pDesc, EditorCommandSubsystem::isEnabled( *pDesc, target ) );
        EditorAutomationMarks::recordFormat( "menu.%#", pDesc->_id.c_str() );
        if ( bPressed )
            getInEditorScope<EditorInputActionSubsystem>().queueCommand( pDesc->_id, target );
        return bPressed;
    }

    bool EditorCommandGUI::drawToolbarButton( string_view commandID )
    {
        return EditorCommandGUIInternal::drawCommandButton( commandID, true );
    }

    bool EditorCommandGUI::drawCommandButton( string_view commandID )
    {
        return EditorCommandGUIInternal::drawCommandButton( commandID, false );
    }
} // namespace sw::editor

namespace sw::editor
{
    bool EditorCommandGUIInternal::drawCommandButton( string_view commandID, bool bIconOnly )
    {
        const EditorCommandSubsystem& registry = getInEditorScope<EditorCommandSubsystem>();
        const EditorCommandDesc*      pDesc    = registry.find( commandID );
        if ( pDesc == nullptr )
            reportFatalError( "Toolbar button names command '%#' which is not registered", string( commandID ).c_str() );
        EditorInputActionSubsystem& inputActions = getInEditorScope<EditorInputActionSubsystem>();

        const bool bEnabled = registry.isEnabledInSnapshot( static_cast<uint32>( pDesc - registry.getCommands().data() ) );
        // 툴팁은 이름 줄, 설명 줄, 흐린 단축키 순이다. 단추가 툴팁을 띄우는 프레임에만 그린다.
        EditorButtonDesc button{ EditorButtonShape::Icon, pDesc->_id.c_str(), false, nullptr, pDesc->_label.c_str() };
        button._pDisabledReason = bEnabled ? nullptr : ""; // 꺼진 명령은 까닭 글이 없어 툴팁을 그대로 보인다
        button._shortcut        = { &EditorCommandGUIInternal::formatShortcut, pDesc };
        button._pTooltipDetail  = pDesc->_tooltip.c_str();
        bool bPressed           = false;
        if ( bIconOnly && pDesc->_iconName.empty() == false )
        {
            // 아이콘 모양은 명령 id 를 PushID 한 뒤 아이콘 글자로 단추를 만든다. 옛 ImGui id 와 같다.
            button._pIcon = EditorIconGlyphTable::findGlyphByName( pDesc->_iconName.c_str() );
            bPressed      = EditorWidgets::drawButton( button );
        }
        else
        {
            StringBuilder<constant::buffer::kMax128> label;
            EditorCommandSubsystem::formatMenuLabel( *pDesc, label ); // 아이콘 + 이름표(메뉴와 같은 글)
            button._shape = EditorButtonShape::Text;
            button._pID   = label.c_str();
            const EditorIDScope idScope( pDesc->_id.c_str() ); // 글 단추의 id 는 이름표라 명령 id 아래에 둔다(옛 id 그대로)
            bPressed = EditorWidgets::drawButton( button );
        }

        EditorAutomationMarks::recordFormat( "toolbar.%#", pDesc->_id.c_str() );

        if ( bPressed )
            inputActions.queueCommand( pDesc->_id, EditorCommandTarget::none() );
        return bPressed;
    }
} // namespace sw::editor
