/**
 * @file EditorCommandGUI.cpp
 * @brief 커맨드 레지스트리를 등록 줄로 다시 만들고 ImGui 의 메뉴 항목 · 명령 단추로 드러냅니다(MVVM View — 레지스트리 · 입력 맵만 본다). 기본 커맨드의 등록 줄은 `EditorDefaultCommands.cpp` 다.
 */
#include "pch.h"

#include "Editor/Shell/Input/EditorCommandGUI.h"

#include "Core/Log/Logger.h"
#include "Core/String/StringBuilder.h"

#include "Editor/Base/Commands/EditorCommandInfo.h"
#include "Editor/Base/Commands/EditorCommandSubsystem.h"
#include "Editor/Base/Config/EditorIconGlyphTable.h"
#include "Editor/Base/Localization/EditorDataLocalization.h"
#include "Editor/Shell/Input/EditorAutomationInput.h"
#include "Editor/Shell/Input/EditorInputActionSubsystem.h"
#include "Editor/Shell/Widget/EditorWidgets.h"

#include "Engine/Text/Localization/LocalizedText.h"

#include "Foundation/Reflection/EnumNameCache.h"

#include <imgui.h>

namespace sw::editor
{
    namespace
    {
        struct EditorCommandGUIInternal
        {
            /** @brief 명령(@p pContext 는 `EditorCommandDesc`)의 단축키 글을 만듭니다. 단추가 툴팁을 띄울 때만 부른다. */
            static void formatShortcut( const void* pContext, string& outLabel )
            {
                const EditorCommandDesc& desc = *static_cast<const EditorCommandDesc*>( pContext );
                EditorSubsystem::getInEditorScope<EditorInputActionSubsystem>().getShortcuts().formatShortcutLabel( desc._id, outLabel );
            }

            // ------------------------------------------------------------------------------
            // 4) ImGui 연결 — 메뉴 항목. 단축키 글자는 에디터 입력 맵에서 만든다
            // ------------------------------------------------------------------------------
            /** @brief 커맨드 @p commandIndex 를 메뉴 항목으로 그립니다. 켜짐은 프레임 앞에서 Model 이 낸 값 묶음에서 읽는다(View 는 씬 · 세션을 읽지 않는다). 눌렸으면 커맨드를 요청합니다. */
            static void drawCommandItem( const EditorCommandSubsystem& registry, uint32 commandIndex )
            {
                const EditorCommandDesc& desc = registry.getCommands()[commandIndex];
                if ( EditorCommandGUI::drawCommandMenuItem( desc, registry.isEnabledInSnapshot( commandIndex ) ) )
                    (void)EditorSubsystem::getInEditorScope<EditorCommandSubsystem>().request( desc._id, EditorCommandTarget::none() ); // 씬 편집은 게임 스레드가 실행한다
            }

            /** @brief 단추가 부르는 명령입니다. 등록되지 않은 id 는 멈춘다. */
            static const EditorCommandDesc& getButtonCommand( string_view commandID )
            {
                const EditorCommandDesc* pDesc = EditorSubsystem::getInEditorScope<EditorCommandSubsystem>().find( commandID );
                if ( pDesc == nullptr )
                    FatalFormat::reportFatalError( "Toolbar button names command '%#' which is not registered", string( commandID ).c_str() );
                return *pDesc;
            }

            /** @brief 명령 단추 하나를 그립니다. 켜짐 · 설명 · 단축키 · 표식 · 실행은 모양(@p button)과 상관없이 같다. */
            static bool drawButtonShape( const EditorCommandDesc& desc, EditorWidgets::ButtonDesc button )
            {
                const EditorCommandSubsystem& registry = EditorSubsystem::getInEditorScope<EditorCommandSubsystem>();
                const bool                    bEnabled = registry.isEnabledInSnapshot( static_cast<uint32>( &desc - registry.getCommands().data() ) );
                // 툴팁은 이름 줄, 설명 줄, 흐린 단축키 순이다. 단추가 툴팁을 띄우는 프레임에만 그린다.
                button._pDisabledReason = bEnabled ? nullptr : ""; // 꺼진 명령은 까닭 글이 없어 툴팁을 그대로 보인다
                button._shortcut        = { &formatShortcut, &desc };
                button._pTooltipDetail  = desc._tooltip.c_str();
                const ScopedEditorID idScope( desc._id.c_str() ); // 글 단추의 id 는 이름표라 명령 id 아래에 둔다(옛 id 그대로)
                const bool           bPressed = EditorWidgets::drawButton( button );
                EditorAutomationTags::recordFormat( "toolbar.%#", desc._id.c_str() );
                if ( bPressed )
                    EditorSubsystem::getInEditorScope<EditorInputActionSubsystem>().queueCommand( desc._id, EditorCommandTarget::none() );
                return bPressed;
            }

            /** @brief 메뉴 하나의 항목을 구분선과 함께 그립니다. */
            static void drawMenu( const EditorCommandSubsystem& registry, const EditorCommandSubsystem::Menu& menu )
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

    void EditorCommandGUI::drawMainMenus()
    {
        const EditorCommandSubsystem& registry = EditorSubsystem::getInEditorScope<EditorCommandSubsystem>();
        for ( const EditorCommandSubsystem::Menu& menu : registry.getMenus() )
        {
            if ( EditorCommandInfo::isMenuBarMenu( menu._menu ) == false )
                continue;
            StringBuilder<constant::buffer::kMax128> menuLabel; // "###" 뒤가 ImGui id 라 자르지 않는다
            menuLabel.append( LocalizedText::findEnum( menu._menu ) );
            menuLabel.append( "###" ); // 보이는 이름은 언어마다 다르다 — ImGui ID 는 열거자 이름으로 고정한다
            menuLabel.append( EnumNameCache::getEnumName( menu._menu ) );
            if ( const EditorWidgets::ScopedMenu subMenu = EditorWidgets::beginMenu( menuLabel.c_str() ) )
                EditorCommandGUIInternal::drawMenu( registry, menu );
        }
    }

    void EditorCommandGUI::drawMenuItems( EditorMenuType menu )
    {
        const EditorCommandSubsystem&       registry = EditorSubsystem::getInEditorScope<EditorCommandSubsystem>();
        const EditorCommandSubsystem::Menu* pMenu    = registry.findMenu( menu );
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
        const EditorCommandDesc* pDesc = EditorSubsystem::getInEditorScope<EditorCommandSubsystem>().find( commandID );
        if ( pDesc == nullptr )
            FatalFormat::reportFatalError( "Menu item names command '%#' which is not registered", string( commandID ).c_str() );
        const bool bPressed = drawCommandMenuItem( *pDesc, EditorCommandSubsystem::isEnabled( *pDesc, target ) );
        EditorAutomationTags::recordFormat( "menu.%#", pDesc->_id.c_str() );
        if ( bPressed )
            EditorSubsystem::getInEditorScope<EditorInputActionSubsystem>().queueCommand( pDesc->_id, target );
        return bPressed;
    }

    bool EditorCommandGUI::drawCommandButton( string_view commandID )
    {
        const EditorCommandDesc&                 desc = EditorCommandGUIInternal::getButtonCommand( commandID );
        StringBuilder<constant::buffer::kMax128> label;
        EditorCommandSubsystem::formatMenuLabel( desc, label ); // 아이콘 + 이름표(메뉴와 같은 글)
        return EditorCommandGUIInternal::drawButtonShape( desc, EditorWidgets::ButtonDesc{ EditorButtonType::Text, label.c_str(), false, nullptr, desc._label.c_str() } );
    }

    bool EditorCommandGUI::drawCommandIcon( string_view commandID, bool bOn )
    {
        const EditorCommandDesc& desc = EditorCommandGUIInternal::getButtonCommand( commandID );
        return EditorCommandGUIInternal::drawButtonShape( desc, EditorWidgets::ButtonDesc{ EditorButtonType::Icon, "##icon", bOn, EditorIconGlyphTable::findGlyphByName( desc._icon ), desc._label.c_str() } );
    }

    // ------------------------------------------------------------------------------
    // 등록 줄(`SW_EDITOR_COMMAND`)로 레지스트리 다시 만들기 — 기본 커맨드의 등록 줄은 `EditorDefaultCommands.cpp` 다
    // ------------------------------------------------------------------------------
    void EditorCommandGUI::registerDefaults()
    {
        // 컨텍스트가 없으면 메뉴가 통째로 비고 단축키가 동작하지 않는다 — 조용히 반환하지 않고 필수 서비스 조회가 모든 구성에서 멈춘다.
        EditorCommandSubsystem& registry = EditorSubsystem::getInEditorScope<EditorCommandSubsystem>();
        registry.clear();
        registry.markSynced( NamedEntryRegistry<EditorCommandRegistration>::getList().getGeneration(), EditorDataLocalization::getRevision() );

        EditorCommandSubsystem::appendRegistrations( registry );

        string report;
        if ( registry.validate( report ) == false )
            SW_LOG_ERROR_ID( "Editor.EditorCommandTableInconsistent", "The editor command table is inconsistent:\n%#", report.c_str() );
        EditorSubsystem::getInEditorScope<EditorInputActionSubsystem>().getShortcuts().rebuild( registry.getCommands() );
    }

    void EditorCommandGUI::syncWithRegistry()
    {
        EditorCommandSubsystem& registry   = EditorSubsystem::getInEditorScope<EditorCommandSubsystem>();
        const uint32            generation = NamedEntryRegistry<EditorCommandRegistration>::getList().getGeneration();
        if ( registry.isSyncedWith( generation, EditorDataLocalization::getRevision() ) == false )
            registerDefaults();
        // 이번 UI 프레임의 메뉴 · 단추가 읽는다 — 판정(씬 · 선택 · 세션 읽기)은 Model 이 UI 앞에서 한 번 한다.
        registry.publishEnabledState();
    }
} // namespace sw::editor
