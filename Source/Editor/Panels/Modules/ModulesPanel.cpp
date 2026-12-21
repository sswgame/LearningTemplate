#include "pch.h"

#include "Editor/Panels/Modules/ModulesPanel.h"

#include "Core/Container/EnumArray.h"

#include "Editor/Common/Commands/Diagnostics/EditorModuleDetail.h"
#include "Editor/Common/Commands/EditorCommandSubsystem.h"
#include "Editor/Common/GUI/EditorChrome.h"
#include "Editor/Common/GUI/Panel/EditorPanelRegistrySubsystem.h"
#include "Editor/Common/GUI/Theme/EditorThemeUtil.h"
#include "Editor/Common/Input/EditorAutomationInput.h"
#include "Editor/Common/Input/EditorInputGUI.h"
#include "Editor/Common/Widgets/EditorVirtualList.h"
#include "Editor/Common/Widgets/EditorWidgets.h"
#include "Editor/Common/Widgets/Model/EditorListFilter.h"

#include "Engine/Localization/LocalizedText.h"
#include "Engine/Localization/TextFormatter.h"

#include <imgui.h>

namespace sw::editor
{
    namespace
    {
        struct ModulesPanelInternal
        {
            static constexpr EditorPanelSize kInitialSize = EditorPanelSize::ofText( 96.0f, 33.0f ); ///< 떠 있는 창으로 처음 열 때의 크기(글자 칸 · 줄)
        };
    } // namespace

    ModulesPanel::ModulesPanel()
        : EditorPanel( EditorPanelOpenState::Closed, ModulesPanelInternal::kInitialSize )
        , _model{}
        , _openPreview{}
        , _filter{}
        , _listShown{}
    {
    }

    void ModulesPanel::onPanelOpened()
    {
        // 카탈로그는 처음 열 때 한 번 읽는다. 다시 연 패널은 앞 결과를 그대로 쓴다(새로 고침은 단추).
        if ( _model.isReady() == false )
            _model.requestReload();
    }

    void ModulesPanel::drawContent()
    {
        _model.pollReload();
        if ( _model.isReady() == false )
        {
            EditorWidgets::drawEmptyHint( SW_LOCKEY( "EditorSettings", "ReadingModules" ) );
            return;
        }
        if ( _model.getLoadError().empty() == false )
        {
            EditorThemeUtil::textError( _model.getLoadError().c_str() );
            // 매니페스트를 고친 뒤 다시 읽을 길이 있어야 한다 — 없으면 오류가 다시 시작할 때까지 남는다.
            if ( EditorWidgets::drawButton( { EditorButtonShape::SmallText, SW_LOCKEY( "EdVerb", "Refresh" ) } ) )
                _model.requestReload();
            EditorWidgets::drawTooltip( SW_LOCKEY( "EditorSettings", "RefreshModules" ) );
            return;
        }
        if ( _model.hasChangedSinceStart() )
        {
            EditorThemeUtil::textWarning( SW_LOCKEY( "EditorSettings", "ModuleSetChanged" ) );
            if ( EditorWidgets::drawInlineButton( EditorButtonDesc::labeled( EditorButtonShape::SmallText, SW_LOCKEY( "EdText", "Build" ), SW_LOCKEY( "EditorSettings", "BuildModules" ) ) ) )
                (void)ModulesViewModel::requestBuildAll(); // 막혀 있으면 빌드 상태 표시가 알린다
        }
        if ( EditorWidgets::drawButton( { EditorButtonShape::SmallText, SW_LOCKEY( "EdVerb", "Refresh" ) } ) )
            _model.requestReload();
        EditorWidgets::drawTooltip( SW_LOCKEY( "EditorSettings", "RefreshModules" ) );
        ImGui::SameLine();
        EditorWidgets::drawSearchField( "##ModuleFilter", _filter, SW_LOCKEY( "EditorSettings", "SearchModulesHint" ), EditorWidth::fill(), false, "modules.search" );
        drawFilters();
        const EditorListFilter filter{ _filter.c_str() };

        // 테이블과 상세를 위아래로 나눈다 — 상세가 있으면 테이블은 남은 높이의 60% 를 쓴다
        const float32 listHeight = _model.getSelectedModule().empty() ? 0.0f : ImGui::GetContentRegionAvail().y * 0.6f;
        {
            const EditorChildScope childScope = EditorWidgets::beginChild( "##ModuleList", EditorSize{ EditorWidth::inherit(), EditorHeight::measured( listHeight ) } );
            uint32                 shownCount{ 0 };
            for ( const ModuleKind kind : ModulesViewModel::kArrKindOrder )
            {
                if ( _model.isKindVisible( kind ) == false )
                    continue;
                const EditorTreeNodeScope section = EditorWidgets::drawTreeNode( { EditorTreeNodeShape::Header, LocalizedText::findEnum( kind ), EditorTreeNodeFlags::DefaultOpen } );
                if ( section.isOpen() == false )
                    continue;
                const EditorTableScope table = EditorWidgets::beginTable( LocalizedText::findEnum( kind ),
                                                                          { EditorTableColumn::fixed( "On", EditorWidth::px( EditorPx{ 32.0f } ) ),
                                                                            { "Module" },
                                                                            EditorTableColumn::fixed( "Version", EditorWidth::px( EditorPx{ 64.0f } ) ),
                                                                            { "Status" } },
                                                                          ImGuiTableFlags_RowBg | ImGuiTableFlags_BordersInnerV );
                if ( table.isOpen() == false )
                    continue;
                // 거르기는 문자열 비교만이라 프레임마다 한다. 버전 글 · 켜짐 · 꺼진 까닭은 카탈로그를 받을 때 한 번 만든 줄(`ModuleRow`)에서 읽는다.
                _listShown.clear();
                for ( const ModuleRow& row : _model.getRows() )
                {
                    const ModuleManifest& manifest = *row._pManifest;
                    const bool            bListed  = manifest._kind == kind && filter.matchesAny( { manifest._name, manifest._description } ) && _model.matchesStateFilter( row._bActive );
                    if ( bListed )
                        _listShown.push_back( &row );
                }
                shownCount += static_cast<uint32>( _listShown.size() );
                EditorVirtualList virtualList( static_cast<int32>( _listShown.size() ) ); // 줄 수가 모듈 수만큼 늘어도 보이는 줄만 그린다
                while ( virtualList.step() )
                {
                    for ( int32 rowIndex = virtualList.getBegin(); rowIndex < virtualList.getEnd(); ++rowIndex )
                    {
                        const ModuleRow&      row      = *_listShown[static_cast<size_t>( rowIndex )];
                        const ModuleManifest& manifest = *row._pManifest;
                        const EditorIDScope   idScope( manifest._name.c_str() );
                        ImGui::TableNextRow();
                        ImGui::TableSetColumnIndex( 0 );
                        bool       bOn     = row._bActive;
                        const bool bLocked = ModulesViewModel::isLocked( kind );
                        {
                            const EditorChromeScope disabledScope = EditorChrome::beginDisabled( bLocked );
                            if ( EditorWidgets::drawToggle( { EditorToggleShape::Checkbox, "##On", &bOn } ) )
                                requestToggle( manifest._name, bOn );
                            EditorAutomationMarks::recordFormat( "modules.toggle.%#", manifest._name.c_str() );
                        }
                        EditorWidgets::drawTooltip( bLocked ? SW_LOCKEY( "EditorSettings", "ModuleLocked" ) : SW_LOCKEY( "EditorSettings", "ModuleToggle" ) );
                        ImGui::TableSetColumnIndex( 1 );
                        if ( EditorWidgets::drawSelectable( { manifest._name.c_str(), _model.getSelectedModule() == manifest._name } ) )
                            _model.selectModule( manifest._name );
                        EditorAutomationMarks::recordFormat( "modules.row.%#", manifest._name.c_str() ); // 시나리오가 행을 골라 상세 절(modules.detail)을 연다(검색 칸으로 거른 뒤 보이는 줄)
                        EditorWidgets::drawTooltip( manifest._description.c_str() );
                        ImGui::TableSetColumnIndex( 2 );
                        ImGui::TextDisabled( "%s", row._version.c_str() );
                        ImGui::TableSetColumnIndex( 3 );
                        // 켜진 행은 상태 칸을 비운다 — 앞 칸의 체크가 이미 말한다. 꺼진 까닭만 적는다(언리얼 Plugins 창도 켜짐을 체크 하나로만 보인다).
                        if ( row._bActive == false )
                            ImGui::TextDisabled( "%s", SW_LOCKEYFORMAT( "EdFormat", "ModuleOff", TextArgumentList().addText( "reason", row._inactiveReason ) ).c_str() );
                    }
                }
            }
            if ( shownCount == 0 && filter.isActive() )
                EditorWidgets::drawNoSearchResultHint( filter.getText() );
        }
        drawDetail();
        _openPreview.openIfRequested( "Confirm Module Change" );
        drawPreview();
    }

    void ModulesPanel::drawPreview()
    {
        const EditorPopupScope popupScope = EditorWidgets::beginCenteredModal( "Confirm Module Change" );
        if ( popupScope.isOpen() == false )
            return;
        const string&                      pendingModule     = _model.getPendingModule();
        const vector<ModuleInactiveEntry>& listNewlyInactive = _model.getNewlyInactive();
        const vector<string>&              listNewlyActive   = _model.getNewlyActive();
        ImGui::Text( "%s: %s -> %s", SW_LOCKEY( "EditorSettings", "ModuleChangeTarget" ), pendingModule.c_str(), _model.isPendingEnabled() ? "On" : "Off" );
        if ( listNewlyInactive.empty() && listNewlyActive.empty() )
            ImGui::TextDisabled( "%s", SW_LOCKEY( "EditorSettings", "ModuleChangeNoCascade" ) );
        if ( listNewlyInactive.empty() == false )
        {
            ImGui::SeparatorText( SW_LOCKEY( "EditorSettings", "ModuleChangeTurnsOff" ) );
            for ( const ModuleInactiveEntry& entry : listNewlyInactive )
            {
                if ( entry._name == pendingModule )
                    ImGui::BulletText( "%s", entry._name.c_str() );
                else
                    ImGui::BulletText( "%s (%s)", entry._name.c_str(), entry._reason.c_str() ); // 의존 연쇄로 함께 꺼진다
            }
        }
        if ( listNewlyActive.empty() == false )
        {
            ImGui::SeparatorText( SW_LOCKEY( "EditorSettings", "ModuleChangeTurnsOn" ) );
            for ( const string& name : listNewlyActive )
            {
                ImGui::BulletText( "%s", name.c_str() );
            }
        }
        ImGui::Spacing();
        const EditorWidgets::ConfirmChoice choice = EditorWidgets::drawConfirmCancel( { SW_LOCKEY( "EdVerb", "Apply" ), "modules.apply", "modules.cancel" } );
        if ( choice == EditorWidgets::ConfirmChoice::Confirm )
            _model.applyPending();
        else if ( choice == EditorWidgets::ConfirmChoice::Cancel )
            _model.cancelPending();
    }

    void ModulesPanel::drawFilters()
    {
        constexpr float32 kComboColumns = 20.0f; ///< 글자 칸 수
        const float32     comboWidth    = EditorChrome::measureColumns( kComboColumns );
        EditorWidth::measured( comboWidth ).applyToNextItem();
        const int32 kindFilter   = _model.getKindFilter();
        const utf8* pKindPreview = kindFilter < 0 ? SW_LOCKEY( "EditorSettings", "ModuleKindAll" ) : LocalizedText::findEnum( static_cast<ModuleKind>( kindFilter ) );
        if ( const EditorMenuScope combo = EditorWidgets::beginCombo( "##ModuleKindFilter", pKindPreview ) )
        {
            if ( EditorWidgets::drawSelectable( { SW_LOCKEY( "EditorSettings", "ModuleKindAll" ), kindFilter < 0 } ) )
                _model.setKindFilter( constant::invalid_index::kInt32 );
            for ( const ModuleKind kind : ModulesViewModel::kArrKindOrder )
            {
                if ( EditorWidgets::drawSelectable( { LocalizedText::findEnum( kind ), kindFilter == static_cast<int32>( kind ) } ) )
                    _model.setKindFilter( static_cast<int32>( kind ) );
            }
        }
        EditorWidgets::drawTooltip( SW_LOCKEY( "EditorSettings", "ModuleKindFilter" ) );
        ImGui::SameLine();
        const utf8* arrStateName[] = { SW_LOCKEY( "EditorSettings", "ModuleStateAll" ), SW_LOCKEY( "EditorSettings", "ModuleStateOn" ),
                                       SW_LOCKEY( "EditorSettings", "ModuleStateOff" ) };
        EditorWidth::measured( comboWidth ).applyToNextItem();
        uint32 stateFilter = static_cast<uint32>( _model.getStateFilter() );
        if ( EditorWidgets::comboIndex( "##ModuleStateFilter", arrStateName[stateFilter], kEnumCount<ModuleStateFilter>, [&arrStateName]( uint32 index )
        { return arrStateName[index]; }, stateFilter ) )
            _model.setStateFilter( static_cast<ModuleStateFilter>( stateFilter ) );
        EditorWidgets::drawTooltip( SW_LOCKEY( "EditorSettings", "ModuleStateFilter" ) );
    }

    void ModulesPanel::drawDetail()
    {
        EditorModuleDetail detail;
        if ( _model.makeSelectedDetail( detail ) == false )
            return; // 고른 것이 없거나 새로 고침으로 사라졌다
        ImGui::SeparatorText( detail._name.c_str() );
        EditorAutomationMarks::record( "modules.detail" );
        if ( detail._description.empty() == false )
            ImGui::TextWrapped( "%s", detail._description.c_str() );
        ImGui::Text( "%s: %s", SW_LOCKEY( "EditorSettings", "ModuleVersion" ), detail._version.c_str() );
        ImGui::Text( "%s: %s", SW_LOCKEY( "EditorSettings", "ModuleDefaultState" ), detail._bEnabledByDefault ? "On" : "Off" );
        if ( detail._bHasOverride )
            ImGui::Text( "%s: %s", SW_LOCKEY( "EditorSettings", "ModuleOverride" ), detail._bOverrideEnabled ? "On" : "Off" );
        else
            ImGui::Text( "%s: %s", SW_LOCKEY( "EditorSettings", "ModuleOverride" ), SW_LOCKEY( "EditorSettings", "ModuleOverrideNone" ) );

        const ModuleManifest* pManifest = _model.getCatalog().findManifest( detail._name );
        const bool            bLocked   = pManifest == nullptr || ModulesViewModel::isLocked( pManifest->_kind );
        {
            const EditorChromeScope disabledScope = EditorChrome::beginDisabled( detail._bHasOverride == false || bLocked );
            if ( EditorWidgets::drawButton( { EditorButtonShape::SmallText, SW_LOCKEY( "EditorSettings", "ModuleResetOverride" ) } ) )
                requestToggle( detail._name, detail._bEnabledByDefault ); // 기본과 같아지면 setOverride 가 줄을 지운다
            EditorAutomationMarks::record( "modules.reset" );
        }
        EditorWidgets::drawTooltip( SW_LOCKEY( "EditorSettings", "ModuleResetOverrideTip" ) );

        // 의존은 클릭하면 그 모듈로 상세를 옮긴다(언리얼 Plugins 상세의 의존 링크)
        string                                  jumpTo;
        fixed_string<constant::buffer::kMax128> treeLabel;
        treeLabel.assignFormatTruncated( "%# (%#)", SW_LOCKEY( "EditorSettings", "ModuleDependencies" ), static_cast<int32>( detail._listDependency.size() ) );
        if ( const EditorTreeNodeScope node = EditorWidgets::drawTreeNode( { EditorTreeNodeShape::Node, treeLabel.c_str(), EditorTreeNodeFlags::DefaultOpen, "##Dependencies" } ) )
        {
            for ( const string& name : detail._listDependency )
            {
                const bool bActive = _model.getResolution().isActive( name );
                if ( EditorWidgets::drawSelectable( { name.c_str() } ) )
                    jumpTo = name;
                ImGui::SameLine();
                ImGui::TextDisabled( "%s", bActive ? "On" : "Off" );
            }
        }
        treeLabel.assignFormatTruncated( "%# (%#)", SW_LOCKEY( "EditorSettings", "ModuleDependents" ), static_cast<int32>( detail._listDependent.size() ) );
        if ( const EditorTreeNodeScope node = EditorWidgets::drawTreeNode( { EditorTreeNodeShape::Node, treeLabel.c_str(), EditorTreeNodeFlags::DefaultOpen, "##Dependents" } ) )
        {
            for ( const string& name : detail._listDependent )
            {
                const bool bActive = _model.getResolution().isActive( name );
                if ( EditorWidgets::drawSelectable( { name.c_str() } ) )
                    jumpTo = name;
                ImGui::SameLine();
                ImGui::TextDisabled( "%s", bActive ? "On" : "Off" );
            }
        }
        if ( jumpTo.empty() == false )
            _model.selectModule( jumpTo );
    }

    void ModulesPanel::requestToggle( const string& moduleName, bool bEnabled )
    {
        if ( _model.requestToggle( moduleName, bEnabled ) )
            _openPreview.request(); // 그래프가 깨지면 모델이 로그를 남기고 묻지 않는다
    }

    uint32 ModulesPanel::getPreviewNewlyInactiveCount()
    {
        const ModulesPanel* pPanel = getInEditorScope<EditorPanelRegistrySubsystem>().findPanel<ModulesPanel>(); // 필수 서비스: 없으면 버그(getInEditorScope 가 멈춘다)
        if ( pPanel == nullptr || pPanel->_model.hasPending() == false )
            return 0u; // 패널이 없거나 미리보기를 묻고 있지 않다
        return static_cast<uint32>( pPanel->_model.getNewlyInactive().size() );
    }

    SW_EDITOR_PANEL( ModulesPanel, ModulesPanel::kPanelID, EditorPanelCategory::Tool, Modules );
} // namespace sw::editor
