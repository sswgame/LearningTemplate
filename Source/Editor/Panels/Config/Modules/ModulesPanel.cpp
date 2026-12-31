#include "pch.h"

#include "Editor/Panels/Config/Modules/ModulesPanel.h"

#include "Core/Container/EnumArray.h"

#include "Editor/Base/Commands/Diagnostics/EditorModuleDetail.h"
#include "Editor/Base/Commands/EditorCommandSubsystem.h"
#include "Editor/Shell/GUI/EditorChrome.h"
#include "Editor/Shell/GUI/Panel/EditorPanelCollectionSubsystem.h"
#include "Editor/Shell/GUI/Theme/EditorThemeUtil.h"
#include "Editor/Shell/Input/EditorAutomationInput.h"
#include "Editor/Shell/Input/EditorInputGUI.h"
#include "Editor/Shell/Widget/EditorVirtualList.h"
#include "Editor/Shell/Widget/EditorWidgets.h"
#include "Editor/Shell/Widget/Model/EditorListFilter.h"

#include "Engine/Text/Localization/LocalizedText.h"
#include "Engine/Text/Localization/TextFormatter.h"
#include "Engine/UI/Menu/ConfirmDialogScreen.h"

#include <imgui.h>

namespace sw::editor
{
    namespace
    {
        constexpr float32          kListHeightRatio         = 0.6f;  ///< 상세가 있을 때 표가 쓰는 높이의 비
        constexpr float32          kEnabledColumnWidth      = 32.0f; ///< 논리 px
        constexpr float32          kVersionColumnWidth      = 64.0f;
        constexpr EditorTextExtent kModulesPanelInitialSize = EditorTextExtent::ofText( 96.0f, 33.0f ); ///< 떠 있는 창으로 처음 열 때의 크기(글자 칸 · 줄)
    } // namespace

    ModulesPanel::ModulesPanel()
        : EditorPanel( EditorPanelOpenState::Closed, kModulesPanelInitialSize )
        , _model{}
        , _openPreview{}
        , _filter{}
    {
    }

    void ModulesPanel::onPanelOpened()
    {
        // 카탈로그는 처음 열 때 한 번 읽는다. 표는 빌드가 실행 파일에 넣은 것이라 다시 읽을 것이 없다.
        if ( _model.isReady() == false )
            _model.applyModuleTable( ModuleCatalog::getBuildTableText() );
    }

    void ModulesPanel::drawContent()
    {
        if ( _model.getLoadError().empty() == false )
        {
            EditorThemeUtil::textError( _model.getLoadError().c_str() );
            return;
        }
        if ( _model.hasChangedSinceStart() )
        {
            EditorThemeUtil::textWarning( SW_LOCKEY( "EditorSettings", "ModuleSetChanged" ) );
            if ( EditorWidgets::drawInlineButton( EditorWidgets::ButtonDesc::labeled( EditorButtonType::SmallText, SW_LOCKEY( "EdText", "Build" ), SW_LOCKEY( "EditorSettings", "BuildModules" ) ) ) )
                (void)ModulesViewModel::requestBuildAll(); // 막혀 있으면 빌드 상태 표시가 알린다
        }
        EditorWidgets::drawSearchField( "##ModuleFilter", _filter, SW_LOCKEY( "EditorSettings", "SearchModulesHint" ), EditorWidth::fill(), false, "modules.search" );
        drawFilters();
        const EditorListFilter filter{ _filter.c_str() };

        // 테이블과 상세를 위아래로 나눈다 — 상세가 있으면 테이블은 남은 높이의 60% 를 쓴다
        const float32 listHeight = _model.getSelectedModule().empty() ? 0.0f : ImGui::GetContentRegionAvail().y * kListHeightRatio;
        {
            const ScopedEditorChild childScope = EditorWidgets::beginChild( "##ModuleList", EditorSize{ EditorWidth::inherit(), EditorHeight::measured( listHeight ) } );
            uint32                  shownCount{ 0 };
            for ( uint32 typeIndex = 0; typeIndex < SW_COUNT_OF( ModulesViewModel::kArrTypeOrder ); ++typeIndex )
            {
                const ModuleType type = ModulesViewModel::kArrTypeOrder[typeIndex];
                if ( _model.isTypeVisible( type ) == false )
                    continue;
                const ScopedEditorTreeNode section = EditorWidgets::drawTreeNode( { EditorTreeNodeType::Header, LocalizedText::findEnum( type ), EditorTreeNodeFlags::DefaultOpen } );
                if ( section.isOpen() == false )
                    continue;
                const ScopedEditorTable table = EditorWidgets::beginTable( LocalizedText::findEnum( type ),
                                                                           { EditorWidgets::TableColumn::fixed( "On", EditorWidth::px( EditorPx{ kEnabledColumnWidth } ) ),
                                                                             { "Module" },
                                                                             EditorWidgets::TableColumn::fixed( "Version", EditorWidth::px( EditorPx{ kVersionColumnWidth } ) ),
                                                                             { "Status" } },
                                                                           ImGuiTableFlags_RowBg | ImGuiTableFlags_BordersInnerV );
                if ( table.isOpen() == false )
                    continue;
                // 거른 줄은 ViewModel 이 검색 글 · 필터 · 카탈로그가 바뀐 때에만 다시 짓는다. 버전 글 · 켜짐 · 꺼진 까닭은 카탈로그를 받을 때 한 번 만든 줄(`ModulesViewModel::ModuleRow`)에서 읽는다.
                const vector<const ModulesViewModel::ModuleRow*>& listShown = _model.syncShownRows( typeIndex, _filter.c_str() );
                shownCount += static_cast<uint32>( listShown.size() );
                EditorVirtualList virtualList( static_cast<int32>( listShown.size() ) ); // 줄 수가 모듈 수만큼 늘어도 보이는 줄만 그린다
                while ( virtualList.step() )
                {
                    for ( int32 rowIndex = virtualList.getBegin(); rowIndex < virtualList.getEnd(); ++rowIndex )
                    {
                        const ModulesViewModel::ModuleRow& row      = *listShown[static_cast<size_t>( rowIndex )];
                        const ModuleManifest&              manifest = *row._pManifest;
                        const ScopedEditorID               idScope( manifest._name.c_str() );
                        ImGui::TableNextRow();
                        ImGui::TableSetColumnIndex( 0 );
                        bool       bOn     = row._bActive;
                        const bool bLocked = ModulesViewModel::isLocked( type );
                        {
                            const ScopedEditorChrome disabledScope = EditorChrome::beginDisabled( bLocked );
                            if ( EditorWidgets::drawToggle( { EditorToggleType::Checkbox, "##On", &bOn } ) )
                                requestToggle( manifest._name, bOn );
                            EditorAutomationTags::recordFormat( "modules.toggle.%#", manifest._name.c_str() );
                        }
                        EditorWidgets::drawTooltip( bLocked ? SW_LOCKEY( "EditorSettings", "ModuleLocked" ) : SW_LOCKEY( "EditorSettings", "ModuleToggle" ) );
                        ImGui::TableSetColumnIndex( 1 );
                        if ( EditorWidgets::drawSelectable( { manifest._name.c_str(), _model.getSelectedModule() == manifest._name } ) )
                            _model.selectModule( manifest._name );
                        EditorAutomationTags::recordFormat( "modules.row.%#", manifest._name.c_str() ); // 시나리오가 행을 골라 상세 절(modules.detail)을 연다(검색 칸으로 거른 뒤 보이는 줄)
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
        const ScopedEditorPopup popupScope = EditorWidgets::beginCenteredModal( "Confirm Module Change" );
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
        const optional<ConfirmDialogResult> choice = EditorWidgets::drawConfirmCancel( { SW_LOCKEY( "EdVerb", "Apply" ), "modules.apply", "modules.cancel" } );
        if ( choice == ConfirmDialogResult::Accepted )
            _model.applyPending();
        else if ( choice == ConfirmDialogResult::Cancelled )
            _model.cancelPending();
    }

    void ModulesPanel::drawFilters()
    {
        constexpr float32 kComboColumns = 20.0f; ///< 글자 칸 수
        const float32     comboWidth    = EditorChrome::measureColumns( kComboColumns );
        EditorWidth::measured( comboWidth ).applyToNextItem();
        const int32 typeFilter   = _model.getTypeFilter();
        const utf8* pTypePreview = typeFilter < 0 ? SW_LOCKEY( "EditorSettings", "ModuleTypeAll" ) : LocalizedText::findEnum( static_cast<ModuleType>( typeFilter ) );
        if ( const EditorWidgets::ScopedMenu combo = EditorWidgets::beginCombo( "##ModuleTypeFilter", pTypePreview ) )
        {
            if ( EditorWidgets::drawSelectable( { SW_LOCKEY( "EditorSettings", "ModuleTypeAll" ), typeFilter < 0 } ) )
                _model.setTypeFilter( constant::InvalidIndex::kInt32 );
            for ( const ModuleType type : ModulesViewModel::kArrTypeOrder )
            {
                if ( EditorWidgets::drawSelectable( { LocalizedText::findEnum( type ), typeFilter == static_cast<int32>( type ) } ) )
                    _model.setTypeFilter( static_cast<int32>( type ) );
            }
        }
        EditorWidgets::drawTooltip( SW_LOCKEY( "EditorSettings", "ModuleTypeFilter" ) );
        ImGui::SameLine();
        static constexpr auto kArrStateKey  = EnumArray<ModuleStateFilter, const utf8*>::makeKeyed( {
            {ModuleStateFilter::All, SW_LOCKEYREF( "EditorSettings", "ModuleStateAll" )},
            { ModuleStateFilter::On, SW_LOCKEYREF( "EditorSettings",  "ModuleStateOn" )},
            {ModuleStateFilter::Off, SW_LOCKEYREF( "EditorSettings", "ModuleStateOff" )},
        } );
        const auto            findStateName = []( uint32 index )
        {
            const utf8* const pKey = kArrStateKey[static_cast<ModuleStateFilter>( index )];
            return LocalizedText::find( pKey, pKey );
        };
        EditorWidth::measured( comboWidth ).applyToNextItem();
        uint32 stateFilter = static_cast<uint32>( _model.getStateFilter() );
        if ( EditorWidgets::comboIndex( "##ModuleStateFilter", findStateName( stateFilter ), kEnumCount<ModuleStateFilter>, findStateName, stateFilter ) )
            _model.setStateFilter( static_cast<ModuleStateFilter>( stateFilter ) );
        EditorWidgets::drawTooltip( SW_LOCKEY( "EditorSettings", "ModuleStateFilter" ) );
    }

    void ModulesPanel::drawDetail()
    {
        EditorModuleDetail detail;
        if ( _model.tryMakeSelectedDetail( detail ) == false )
            return; // 고른 것이 없거나 새로 고침으로 사라졌다
        ImGui::SeparatorText( detail._name.c_str() );
        EditorAutomationTags::record( "modules.detail" );
        if ( detail._description.empty() == false )
            ImGui::TextWrapped( "%s", detail._description.c_str() );
        ImGui::Text( "%s: %s", SW_LOCKEY( "EditorSettings", "ModuleVersion" ), detail._version.c_str() );
        ImGui::Text( "%s: %s", SW_LOCKEY( "EditorSettings", "ModuleDefaultState" ), detail._bEnabledByDefault ? "On" : "Off" );
        if ( detail._bHasOverride )
            ImGui::Text( "%s: %s", SW_LOCKEY( "EditorSettings", "ModuleOverride" ), detail._bOverrideEnabled ? "On" : "Off" );
        else
            ImGui::Text( "%s: %s", SW_LOCKEY( "EditorSettings", "ModuleOverride" ), SW_LOCKEY( "EditorSettings", "ModuleOverrideNone" ) );

        const ModuleManifest* pManifest = _model.getCatalog().findManifest( detail._name );
        const bool            bLocked   = pManifest == nullptr || ModulesViewModel::isLocked( pManifest->_type );
        {
            const ScopedEditorChrome disabledScope = EditorChrome::beginDisabled( detail._bHasOverride == false || bLocked );
            if ( EditorWidgets::drawButton( { EditorButtonType::SmallText, SW_LOCKEY( "EditorSettings", "ModuleResetOverride" ) } ) )
                requestToggle( detail._name, detail._bEnabledByDefault ); // 기본과 같아지면 setOverride 가 줄을 지운다
            EditorAutomationTags::record( "modules.reset" );
        }
        EditorWidgets::drawTooltip( SW_LOCKEY( "EditorSettings", "ModuleResetOverrideTip" ) );

        // 의존은 클릭하면 그 모듈로 상세를 옮긴다(언리얼 Plugins 상세의 의존 링크)
        string jumpTo;
        drawModuleLinks( SW_LOCKEY( "EditorSettings", "ModuleDependencies" ), "##Dependencies", detail._listDependency, jumpTo );
        drawModuleLinks( SW_LOCKEY( "EditorSettings", "ModuleDependents" ), "##Dependents", detail._listDependent, jumpTo );
        if ( jumpTo.empty() == false )
            _model.selectModule( jumpTo );
    }

    void ModulesPanel::drawModuleLinks( const utf8* pTitle, const utf8* pTreeID, const vector<string>& listName, string& outJumpTo )
    {
        fixed_string<constant::buffer::kMax128> treeLabel;
        formatstring( treeLabel, "%# (%#)", pTitle, static_cast<int32>( listName.size() ) );
        const ScopedEditorTreeNode node = EditorWidgets::drawTreeNode( { EditorTreeNodeType::Node, treeLabel.c_str(), EditorTreeNodeFlags::DefaultOpen, pTreeID } );
        if ( node.isOpen() == false )
            return;
        for ( const string& name : listName )
        {
            const bool bActive = _model.getResolution().isActive( name );
            if ( EditorWidgets::drawSelectable( { name.c_str() } ) )
                outJumpTo = name;
            ImGui::SameLine();
            ImGui::TextDisabled( "%s", bActive ? "On" : "Off" );
        }
    }

    void ModulesPanel::requestToggle( const string& moduleName, bool bEnabled )
    {
        if ( _model.requestToggle( moduleName, bEnabled ) )
            _openPreview.request(); // 그래프가 깨지면 모델이 로그를 남기고 묻지 않는다
    }

    uint32 ModulesPanel::getPreviewNewlyInactiveCount()
    {
        const ModulesPanel* pPanel = EditorSubsystem::getInEditorScope<EditorPanelCollectionSubsystem>().findPanel<ModulesPanel>(); // 필수 서비스: 없으면 버그(getInEditorScope 가 멈춘다)
        if ( pPanel == nullptr || pPanel->_model.hasPending() == false )
            return 0u; // 패널이 없거나 미리보기를 묻고 있지 않다
        return static_cast<uint32>( pPanel->_model.getNewlyInactive().size() );
    }

    SW_EDITOR_PANEL( ModulesPanel, "Modules", "Turns game and editor modules on and off and shows what depends on them", EditorPanelCategory::Config, 430, SW_EDITOR_ICON_NAME( "Component" ) );
} // namespace sw::editor
