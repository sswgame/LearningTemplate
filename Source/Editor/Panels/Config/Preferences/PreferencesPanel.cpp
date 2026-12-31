#include "pch.h"

#include "Editor/Panels/Config/Preferences/PreferencesPanel.h"

#include "Core/String/StringBuilder.h"

#include "Editor/Base/Commands/EditorCommandSubsystem.h"
#include "Editor/Base/Config/EditorIconGlyphTable.h"
#include "Editor/Base/Config/EditorPreferencesStore.h"
#include "Editor/Shell/GUI/EditorChrome.h"
#include "Editor/Shell/GUI/Panel/EditorPanelCollectionSubsystem.h"
#include "Editor/Shell/GUI/Theme/EditorThemeUtil.h"
#include "Editor/Shell/Input/EditorAutomationInput.h"
#include "Editor/Shell/Widget/EditorWidgets.h"

#include "Engine/Text/Localization/LocalizedText.h"

#include "Foundation/Reflection/TypeInfo.h"

#include <imgui.h>

namespace sw::editor
{
    namespace
    {
        constexpr float32 kSectionListColumns = 24.0f; ///< 글자 칸 수
    } // namespace

    PreferencesPanel::PreferencesPanel()
        : EditorPanel( EditorPanelOpenState::Closed )
        , _grid{}
        , _model{ SW_DELEGATE_LAMBDA( Delegate<EditInteraction()>, []()
    { return EditorWidgets::getEditInteraction(); } ) }
        , _listHidden{}
    {
    }

    void PreferencesPanel::drawContent()
    {
        // 체크를 먼저 둔다 — 검색 칸이 남은 폭을 다 쓰므로 뒤에 두면 창 밖으로 밀린다.
        (void)EditorWidgets::drawToggle( { EditorToggleType::Checkbox, SW_LOCKEY( "EdLabel", "ModifiedOnly" ) }, _model.editModifiedOnly() ); // 다음 그리드가 읽는다
        EditorAutomationTags::record( "preferences.modifiedOnly" );
        ImGui::SameLine();
        _grid.drawSearchBar( "preferences.search" );

        // 왼쪽: 검색어에 맞는 섹션 목록. 고른 섹션이 걸러지면 모델이 첫 섹션으로 옮긴다.
        const float32 listWidth = EditorChrome::measureTextExtent( EditorTextExtent::ofText( kSectionListColumns, 0.0f ) ).x;
        {
            const ScopedEditorChild childScope = EditorWidgets::beginChild( "##PreferenceSections", EditorSize{ EditorWidth::measured( listWidth ), EditorHeight::inherit() }, ImGuiChildFlags_Borders );
            // 섹션 경로(`<묶음>/<이름>`)의 앞 묶음은 머리글로 한 번만 쓰고 줄에는 끝 이름만 둔다 — 줄마다 "Editor/" 가 되풀이됐다(언리얼 Editor Preferences 의 묶음 목록).
            string_view previousGroup;
            for ( const EditorPreferencesRegistration* pRegistration : _model.refreshVisibleSections( _grid.getFilterText() ) )
            {
                const string_view path{ pRegistration->_pLabel };
                const size_t      slash = path.rfind( '/' );
                const string_view group = slash == string_view::npos ? string_view{} : path.substr( 0, slash );
                if ( group.empty() == false && group != previousGroup )
                    ImGui::SeparatorText( string( group ).c_str() );
                previousGroup             = group;
                const string         leaf = string( slash == string_view::npos ? path : path.substr( slash + 1 ) );
                const ScopedEditorID idScope( pRegistration->_pLabel );
                if ( EditorWidgets::drawSelectable( { leaf.c_str(), _model.findSelected() == pRegistration } ) )
                    _model.selectSection( *pRegistration );
            }
        }
        const EditorPreferencesRegistration* pSelected = _model.findSelected();

        // 오른쪽: 고른 섹션의 그리드. "Modified only" 면 기본값과 같은 프로퍼티를 이미 그린 것으로 넘겨 숨긴다.
        ImGui::SameLine();
        {
            const ScopedEditorChild childScope = EditorWidgets::beginChild( "##PreferenceProperties", EditorSize::inherit() );
            if ( pSelected != nullptr && pSelected->_pfnDrawPage != nullptr )
            {
                pSelected->_pfnDrawPage();
                _model.savePendingChanges( false );
                return;
            }
            if ( pSelected == nullptr || pSelected->_pfnGetType() == nullptr )
            {
                EditorWidgets::drawEmptyHint( SW_LOCKEY( "EditorSettings", "NoSectionMatches" ) );
                _model.savePendingChanges( false );
                return;
            }
            _model.collectHiddenProperties( _listHidden );
            EditorPropertyGridTarget target{};
            target._pInstance = pSelected->_pInstance;
            target._pType     = pSelected->_pfnGetType();
            target._onEdited  = SW_DELEGATE_METHOD( Delegate<void( const PropertyInfo& )>, &PreferencesPanel::onPropertyEdited, this );
            _grid.drawProperties( target, nullptr, _listHidden ); // 고른 섹션은 왼쪽 목록이 보인다 — 같은 이름을 머리글로 다시 쓰지 않는다
            if ( EditorWidgets::drawButton( { EditorButtonType::Text, EditorThemeUtil::makeIconLabel( SW_EDITOR_ICON( "Refresh" ), SW_LOCKEY( "EdButton", "ResetSection" ), "Reset Section" ) } ) )
                _model.resetSelectedSection();
            EditorAutomationTags::record( "preferences.resetSection" );
            EditorWidgets::drawTooltip( SW_LOCKEY( "EditorSettings", "ResetSection" ) );
        }
        _model.flushEdit(); // 놓은 편집을 한 단계로 올린다
        _model.savePendingChanges( false );
    }

    void PreferencesPanel::shutdown()
    {
        _model.savePendingChanges( true );
    }

    void PreferencesPanel::onPanelCollapsed()
    {
        _model.savePendingChanges( false ); // 가려진 탭은 drawContent 가 돌지 않는다 — 지연 저장의 시계는 여기서 본다
    }

    void PreferencesPanel::onPanelClosed()
    {
        _model.closeView();
    }

    void PreferencesPanel::onPropertyEdited( const PropertyInfo& prop )
    {
        StringBuilder<constant::buffer::kMax256> label;
        label.appendFormat( "Edit %#", prop._name.c_str() );
        _model.recordEdited( label.view() );
    }

    SW_EDITOR_PANEL( PreferencesPanel, PreferencesPanel::kPanelID, EditorPanelCategory::Tool, Preferences );
    SW_EDITOR_REGISTER( EditorCommandRegistration, EditorPreferences,
                        EditorCommandRegistration::makeWindowCommand<&EditorPanelCollectionSubsystem::runOpenCommand<PreferencesPanel>>(
                            "editor.preferences", "Preferences...", "Opens the editor preferences window",
                            EditorCommandInfo( "Editor", SW_EDITOR_ICON_NAME( "Settings" ) ).inMenu( EditorMenuType::Edit, 2210 ) ) );
} // namespace sw::editor
