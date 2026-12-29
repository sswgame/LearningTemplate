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
                EditorSubsystem::getInEditorScope<EditorInputActionSubsystem>().getShortcuts().formatShortcutLabel( desc._inputAction, outLabel );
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

    void EditorCommandGUI::drawMainMenus()
    {
        const EditorCommandSubsystem& registry = EditorSubsystem::getInEditorScope<EditorCommandSubsystem>();
        for ( const EditorMenu& menu : registry.getMenus() )
        {
            if ( menu._parentPath != commandmenu::kMainMenuBar )
                continue;
            StringBuilder<constant::buffer::kMax128> menuLabel; // "###" 뒤가 ImGui id 라 자르지 않는다
            menuLabel.append( menu._label.c_str() );
            menuLabel.append( "###" ); // 보이는 이름은 언어마다 다르다 — ImGui ID 는 경로 마디로 고정한다
            menuLabel.append( menu._name.c_str() );
            if ( const ScopedEditorMenu subMenu = EditorWidgets::beginMenu( menuLabel.c_str() ) )
                EditorCommandGUIInternal::drawMenu( registry, menu );
        }
    }

    void EditorCommandGUI::drawMenuItems( string_view menuPath )
    {
        const EditorCommandSubsystem& registry = EditorSubsystem::getInEditorScope<EditorCommandSubsystem>();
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
        const EditorCommandDesc* pDesc = EditorSubsystem::getInEditorScope<EditorCommandSubsystem>().find( commandID );
        if ( pDesc == nullptr )
            FatalFormat::reportFatalError( "Menu item names command '%#' which is not registered", string( commandID ).c_str() );
        const bool bPressed = drawCommandMenuItem( *pDesc, EditorCommandSubsystem::isEnabled( *pDesc, target ) );
        EditorAutomationTags::recordFormat( "menu.%#", pDesc->_id.c_str() );
        if ( bPressed )
            EditorSubsystem::getInEditorScope<EditorInputActionSubsystem>().queueCommand( pDesc->_id, target );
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

    bool EditorCommandGUIInternal::drawCommandButton( string_view commandID, bool bIconOnly )
    {
        const EditorCommandSubsystem& registry = EditorSubsystem::getInEditorScope<EditorCommandSubsystem>();
        const EditorCommandDesc*      pDesc    = registry.find( commandID );
        if ( pDesc == nullptr )
            FatalFormat::reportFatalError( "Toolbar button names command '%#' which is not registered", string( commandID ).c_str() );
        EditorInputActionSubsystem& inputActions = EditorSubsystem::getInEditorScope<EditorInputActionSubsystem>();

        const bool bEnabled = registry.isEnabledInSnapshot( static_cast<uint32>( pDesc - registry.getCommands().data() ) );
        // 툴팁은 이름 줄, 설명 줄, 흐린 단축키 순이다. 단추가 툴팁을 띄우는 프레임에만 그린다.
        EditorButtonDesc button{ EditorButtonType::Icon, pDesc->_id.c_str(), false, nullptr, pDesc->_label.c_str() };
        button._pDisabledReason = bEnabled ? nullptr : ""; // 꺼진 명령은 까닭 글이 없어 툴팁을 그대로 보인다
        button._shortcut        = { &EditorCommandGUIInternal::formatShortcut, pDesc };
        button._pTooltipDetail  = pDesc->_tooltip.c_str();
        bool bPressed           = false;
        if ( bIconOnly && pDesc->_icon.empty() == false )
        {
            // 아이콘 모양은 명령 id 를 PushID 한 뒤 아이콘 글자로 단추를 만든다. 옛 ImGui id 와 같다.
            button._pIcon = EditorIconGlyphTable::findGlyphByName( pDesc->_icon.c_str() );
            bPressed      = EditorWidgets::drawButton( button );
        }
        else
        {
            StringBuilder<constant::buffer::kMax128> label;
            EditorCommandSubsystem::formatMenuLabel( *pDesc, label ); // 아이콘 + 이름표(메뉴와 같은 글)
            button._shape = EditorButtonType::Text;
            button._pID   = label.c_str();
            const ScopedEditorID idScope( pDesc->_id.c_str() ); // 글 단추의 id 는 이름표라 명령 id 아래에 둔다(옛 id 그대로)
            bPressed = EditorWidgets::drawButton( button );
        }

        EditorAutomationTags::recordFormat( "toolbar.%#", pDesc->_id.c_str() );

        if ( bPressed )
            inputActions.queueCommand( pDesc->_id, EditorCommandTarget::none() );
        return bPressed;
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

        // 표시 · 배치는 모듈마다 등록한 표시 파일이 정한다 — 다시 만들 때마다 읽는다(모듈 적재 · 해제로 파일 목록이 바뀐다).
        EditorCommandInfoSet texts = EditorCommandInfoSet::loadRegistered();
        EditorCommandSubsystem::appendRegistrations( registry, texts );
        registry.applyMenuLabels( texts );
        texts.reportUnused();

        string report;
        if ( registry.validate( report ) == false )
            SW_LOG_ERROR_ID( "Editor.EditorCommandTableInconsistent", "The editor command table is inconsistent:\n%#", report.c_str() );
        // 명령이 가리키는 액션이 입력 맵에 없으면 그 단축키는 조용히 없는 것이 된다 — 표 · 등록 줄과 editor.input.xml 이 어긋난 것이다.
        const InputMap& inputMap = EditorSubsystem::getInEditorScope<EditorInputActionSubsystem>().getShortcuts().getInputMap();
        for ( const EditorCommandDesc& desc : registry.getCommands() )
        {
            if ( desc._inputAction.empty() == false && inputMap.hasAction( hashed_string( desc._inputAction.c_str() ) ) == false )
                SW_LOG_ERROR_ID( "Editor.CommandNamesInputAction", "Command '%#' names input action '%#' that the editor input map does not have", desc._id.c_str(), desc._inputAction.c_str() );
        }
        // 단축키 데이터의 액션은 명령의 액션이거나 코드 액션이어야 한다 — 둘 다 아니면 오타 · 지운 명령의 남은 줄이라 그 키가 조용히 아무 일도 하지 않는다.
        vector<string> listUnknownAction;
        vector<string> listMissingAction;
        EditorShortcutMap::collectActionMismatches( inputMap.getActionNames(), registry.getCommands(), listUnknownAction, listMissingAction );
        for ( const string& action : listUnknownAction )
        {
            SW_LOG_ERROR_ID( "Editor.InputActionNotCommand", "editor.input.xml action '%#' is neither a command's input action nor a code action (EditorInputAction.h)", action.c_str() );
        }
        for ( const string& action : listMissingAction )
        {
            SW_LOG_ERROR_ID( "Editor.CodeActionNotInInputMap", "Code input action '%#' (EditorInputAction.h) is missing from editor.input.xml", action.c_str() );
        }
        // 코드가 그리는 메뉴 경로에 테이블의 항목이 하나도 없으면 그 메뉴(툴바 팝업)가 비어 있는 채로 뜬다.
        for ( const utf8* pHostedPath : commandmenu::kArrHostedMenuPath )
        {
            if ( registry.findMenu( pHostedPath ) == nullptr )
                SW_LOG_ERROR_ID( "Editor.MenuPathDrawnCode", "Menu path '%#' is drawn by code but no command row uses it - the menu is empty", pHostedPath );
        }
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
