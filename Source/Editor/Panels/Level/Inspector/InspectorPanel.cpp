#include "pch.h"

#include "Editor/Panels/Level/Inspector/InspectorPanel.h"

#include "Core/String/FormatString.h"

#include "Editor/Base/Commands/EditorCommandSubsystem.h"
#include "Editor/Base/Commands/EditorCommandTarget.h"
#include "Editor/Base/Config/EditorIconGlyphTable.h"
#include "Editor/Panels/Level/Inspector/Model/IComponentInspector.h"
#include "Editor/Shell/GUI/EditorChrome.h"
#include "Editor/Shell/GUI/Panel/EditorPanelCollectionSubsystem.h"
#include "Editor/Shell/GUI/Theme/EditorThemeUtil.h"
#include "Editor/Shell/GUI/Theme/Model/EditorComponentIconRow.h"
#include "Editor/Shell/Input/EditorAutomationInput.h"
#include "Editor/Shell/Input/EditorInputGUI.h"
#include "Editor/Shell/Widget/EditorComponentMenu.h"
#include "Editor/Shell/Widget/EditorWidgets.h"
#include "Editor/Shell/Widget/PropertyGrid/PropertyGridUndo.h"

#include "Engine/Data/Content/AssetIndex.h"
#include "Engine/Text/Localization/LocalizedText.h"
#include "Engine/Text/Localization/TextFormatter.h"

#include "Foundation/Reflection/TypeInfo.h"
#include "Foundation/Reflection/TypeRegistry.h"

#include <imgui.h>
#include <imgui_internal.h>

namespace sw::editor
{
    namespace
    {
        struct InspectorPanelInternal
        {
            static constexpr float32 kScrollTargetRatio = 0.25f; ///< 찾아간 컴포넌트를 보이는 영역의 위에서 1/4 자리에 둔다

            static InspectorPanel* findInspectorPanel()
            {
                const EditorPanelCollectionSubsystem* const pPanels = EditorSubsystem::findInEditorScope<EditorPanelCollectionSubsystem>();
                return pPanels != nullptr ? pPanels->findPanel<InspectorPanel>() : nullptr;
            }

            /** @brief 프리셋 하위 메뉴는 인스펙터가 프리셋 목록 · 이름 칸을 들고 있어 그 창이 있을 때 켜진다. */
            static bool canShowPresets( const EditorCommandTarget& target )
            {
                return findInspectorPanel() != nullptr && InspectorViewModel::hasTargetComponent( target );
            }

            static void drawPresetsSubmenu( const EditorCommandTarget& target )
            {
                InspectorPanel* const pPanel = findInspectorPanel();
                if ( pPanel != nullptr )
                    pPanel->drawComponentPresetItems( target );
            }

            /** @brief 고른 것이 없다는 안내입니다. 패널 아이콘 대신 고르기(포인터) 그림을 둔다. */
            static void drawNothingSelected()
            {
                (void)EditorWidgets::drawEmptyState( SW_EDITOR_ICON( "Cursor" ), SW_LOCKEY( "EdCommon", "NothingSelected" ), nullptr );
            }
        };
    } // namespace

    SW_EDITOR_PANEL( InspectorPanel, "Inspector", "Edits the components and properties of the selection", EditorPanelCategory::Core, 10, SW_EDITOR_ICON_NAME( "Info" ) );
    // 컴포넌트 메뉴의 Presets 하위 메뉴(나머지 항목은 `EditorGameObjectCommands.cpp`).
    SW_EDITOR_COMMAND( ComponentPresets, "inspector.component.presets", "Presets", "Saves this component as a preset or applies a saved one",
                       EditorCommandInfo( "Scene" ).inContextMenu( EditorCommandTargetType::Component, 400 ), nullptr, &InspectorPanelInternal::canShowPresets, NoScene, &InspectorPanelInternal::drawPresetsSubmenu );

    InspectorPanel::InspectorPanel()
        : _propertyGrid{}
        , _viewModel{}
        , _state{}
        , _multiTagCombo{}
        , _nameEditBuffer{}
        , _listPreset{}
        , _nameEditObjectID{ 0 }
        , _cardsDrawnObjectID{ 0 }
        , _addComponentSearch{}
        , _presetNameBuffer{}
        , _importEditBuffer{}
        , _importShownBuffer{}
        , _importEditKey{}
    {
    }

    void InspectorPanel::drawContent()
    {
        gatherViewState( _viewModel, _state );
        _propertyGrid.setFavorites( &_viewModel.editFavorites() );
        _propertyGrid.setActionFavorites( &_viewModel.editActionFavorites() );
        const ScopedEditorStyle inspectorStyle = EditorWidgets::pushInspectorStyle();
        drawSelectionSection();
        _propertyGrid.endFrame(); // 모두 펼치기 · 접기 요청은 이번 프레임의 머리에만 적용하고, 닫힌 편집 구간을 되돌리기에 남긴다

        // Undo 와 Redo 단축키는 여기서 처리하지 않는다. edit.undo 와 edit.redo 커맨드가 유일한 처리자다.
        // ImGui 의 IsKeyPressed 는 소비되지 않으므로 여기서도 받으면 전역 처리기(EditorCommandGUI)와 함께
        // 두 번 되돌리게 된다.
    }

    void InspectorPanel::drawSelectionSection()
    {
        // 머리 글과 자물쇠를 한 줄에 두고 그 아래에 구분선 — drawSectionHeader 는 구분선까지 그려 자물쇠가 다음 줄로 밀렸다(ui_audit 00).
        ImGui::AlignTextToFramePadding();
        ImGui::TextUnformatted( SW_LOCKEY( "EdText", "Selection" ) );
        // 잠그면 선택이 바뀌어도 현재 오브젝트를 계속 보여 준다. 유니티 Inspector 의 자물쇠에 해당하며, 언리얼에서는 Details 창을 여러 개 여는 것과 같은 용도다.
        ImGui::SameLine( ImGui::GetContentRegionAvail().x - ImGui::GetFrameHeight() );
        const bool bLocked = _state._lockedObjectID != 0;
        if ( EditorWidgets::drawButton( { EditorButtonType::StateIcon, "##inspectorLock", bLocked, SW_EDITOR_ICON( "Lock" ), SW_LOCKEY( "EditorInspector", "LockedToObject" ),
                                          SW_EDITOR_ICON( "Unlock" ), SW_LOCKEY( "EditorInspector", "FollowingSelection" ) } ) )
            _viewModel.toggleLock();
        EditorAutomationTags::record( "inspector.lock" );
        ImGui::Separator();

        switch ( _state._content )
        {
            case InspectorContent::Preview:
            {
                drawPreviewSelection();
                return;
            }
            case InspectorContent::PreviewEmpty:
            {
                drawPreviewTitle();
                InspectorPanelInternal::drawNothingSelected();
                return;
            }
            case InspectorContent::Multi:
            {
                drawMultiSelection();
                return;
            }
            case InspectorContent::NothingSelected:
            {
                InspectorPanelInternal::drawNothingSelected();
                return;
            }
            case InspectorContent::ImportParams:
            {
                drawImportParams();
                return;
            }
            case InspectorContent::NoActiveScene:
            {
                drawEmptyState( SW_LOCKEY( "EdCommon", "NoActiveScene" ) );
                return;
            }
            case InspectorContent::SelectionGone:
            {
                drawEmptyState( SW_LOCKEY( "EditorInspector", "SelectionGone" ) );
                return;
            }
            case InspectorContent::Single:
            {
                break;
            }
        }

        drawPlayModeBanner();
        drawGameObjectHeader();

        ImGui::Spacing();
        ImGui::Separator();

        if ( _state._prefabPath.empty() == false )
            drawPrefabLinkSection();
        drawSceneAssemblySection();

        _propertyGrid.drawSearchBarWithOptions( SW_LOCKEY( "EditorInspector", "SearchTooltip" ) );
        ImGui::Spacing();
        drawFavoritesSection();

        drawObjectProperties( EditorPropertyGridScope::MainScene );
        drawComponentCards( InspectorCardPolicy::makeSingle( EditorPropertyGridScope::MainScene ) );
    }

    void InspectorPanel::drawObjectProperties( EditorPropertyGridScope scope )
    {
        if ( _state._bHasObjectType == SW_FALSE )
            return;
        const EditorPropertyGridTarget objectTarget = EditorPropertyGridTarget::makeSceneTarget( scope, _state._objectID, 0 );
        _propertyGrid.drawProperties( objectTarget, "Reflected Properties", {} );
        ImGui::SeparatorText( SW_LOCKEY( "EdSection", "Methods" ) );
        _propertyGrid.drawMethodsAndEvents( objectTarget, PropertyGridMemberList::Methods );
    }

    void InspectorPanel::drawPlayModeBanner() const
    {
        // 플레이 중에도 값은 고칠 수 있다(유니티의 플레이 모드 편집). Stop 이 스냅샷으로 되돌리며, 남기려면 Keep Simulation Changes 를 쓴다.
        // 구조 편집(컴포넌트 추가, 프리팹)은 씬 명령이 플레이 중에 스스로 거절한다.
        if ( _state._bSceneEditsAllowed == SW_TRUE )
            return;
        EditorWidgets::drawChip( SW_LOCKEY( "EdWidget", "PlayMode" ), SW_THEME_COLOR( "Signal", "Warning" ) );
        ImGui::SameLine();
        ImGui::TextDisabled( "%s", SW_LOCKEY( "EdText", "EditsRevertOnStopPlayKeepSimulationChanges" ) );
    }

    void InspectorPanel::drawMultiSelection()
    {
        ImGui::TextColored( EditorColorUtil::toImVec4( SW_THEME_COLOR( "Signal", "Info" ) ), "%s", SW_LOCKEYFORMAT( "EdFormat", "ObjectsSelected", TextArgumentList().addInteger( "objectCount", static_cast<int64>( _state._selectedCount ) ) ).c_str() );
        ImGui::TextDisabled( "%s", SW_LOCKEYFORMAT( "EdFormat", "Primary", TextArgumentList().addText( "name", _state._objectName.c_str() ) ).c_str() );

        drawPlayModeBanner();

        // 활성은 모든 선택에 적용한다. 값이 섞여 있으면 혼합으로 표시하고, 체크는 주 선택의 값을 따른다.
        bool bActive = _state._bActive == SW_TRUE;
        if ( _state._bActiveMixed == SW_TRUE )
        {
            EditorWidgets::drawMixedMark();
            EditorChrome::sameLineIfFits( EditorChrome::measureCheckbox( SW_LOCKEY( "EdLabel", "Active" ) ) );
        }
        if ( EditorWidgets::drawToggle( { EditorToggleType::Checkbox, SW_LOCKEY( "EdLabel", "Active" ), &bActive } ) )
            _viewModel.setMultiActive( bActive );
        drawMultiTags();

        _propertyGrid.drawSearchBarWithOptions( SW_LOCKEY( "EditorInspector", "SearchTooltip" ) );
        drawFavoritesSection(); // 다중 선택의 즐겨찾기는 주 선택 오브젝트 기준이다
        drawComponentCards( InspectorCardPolicy::makeMulti() );
    }

    void InspectorPanel::drawMultiTags()
    {
        // 목록을 통째로 입히면 오브젝트마다 다른 태그가 지워지므로, 태그 하나씩 선택 전부에 붙이고 뗀다.
        ImGui::TextUnformatted( SW_LOCKEY( "EdText", "Tags" ) );
        for ( const InspectorMultiSelection::TagRow& row : _state._listTag )
        {
            const utf8* const    pTagName = row._tag.c_str();
            const ScopedEditorID idScope( pTagName );
            EditorWidgets::drawChip( pTagName, SW_THEME_COLOR( "Signal", "Success" ) );
            if ( row._objectCount < _state._selectedCount )
            {
                ImGui::SameLine();
                fixed_string<constant::buffer::kMax32> countText;
                formatstring( countText, "%#/%#", row._objectCount, _state._selectedCount );
                EditorWidgets::drawMixedMark( countText.c_str() );
                if ( EditorWidgets::drawInlineButton( { EditorButtonType::SmallText, SW_LOCKEY( "EditorInspector", "AddTagToAll" ) } ) )
                    _viewModel.setMultiTag( row._tag, true );
                EditorAutomationTags::recordFormat( "inspector.tags.addToAll.%#", pTagName );
            }
            if ( EditorWidgets::drawInlineButton( { EditorButtonType::SmallText, SW_LOCKEY( "EdVerb", "Remove" ) } ) )
                _viewModel.setMultiTag( row._tag, false );
            EditorAutomationTags::recordFormat( "inspector.tags.remove.%#", pTagName );
        }

        EditorWidgets::drawPropertyRowLabel( SW_LOCKEY( "EditorInspector", "AddTag" ) );
        TagID picked{};
        if ( _multiTagCombo.draw( "##addTag", {}, picked ) && picked.isValid() )
            _viewModel.setMultiTag( picked, true );
        EditorAutomationTags::record( "inspector.tags.add" );
    }

    void InspectorPanel::drawFavoritesSection()
    {
        if ( _state._listFavorite.empty() )
            return;
        ImGui::SeparatorText( SW_LOCKEY( "EditorInspector", "FavoritesSection" ) );
        EditorAutomationTags::record( "inspector.favorites" );
        for ( const EditorPropertyGridTarget& target : _state._listFavorite )
        {
            // 같은 타입의 컴포넌트가 둘이면 id 가 겹치므로 컴포넌트 id 로 나눈다(오브젝트 자신은 0).
            const ScopedEditorID idScope( target._componentID );
            _propertyGrid.drawFavoriteProperties( target );
        }
        ImGui::Spacing();
    }

    void InspectorPanel::drawImportParams()
    {
        InspectorImportEditModel& importParams = _viewModel.editImportParams();
        ImGui::TextUnformatted( importParams.getAssetID().c_str() );
        ImGui::SeparatorText( SW_LOCKEY( "EditorInspector", "ImportSettings" ) );
        // 출처 줄: 맞은 폴더 규칙 이름, 없으면 기본값. 강조색은 쓰지 않는다 — 예외 칸만 값 옆의 글로 가른다(app-screens: 색은 데이터 · 선택에만).
        ImGui::TextDisabled( "%s", SW_LOCKEY( "EditorInspector", "ImportRule" ) );
        ImGui::SameLine();
        ImGui::TextUnformatted( importParams.getRuleName().empty() ? SW_LOCKEY( "EditorInspector", "ImportDefaultRule" ) : importParams.getRuleName().c_str() );
        if ( importParams.getError().empty() == false )
            ImGui::TextWrapped( "%s", importParams.getError().c_str() );
        EditorAutomationTags::record( "inspector.import" );

        // 고치기는 행을 다 그린 뒤 한 번 — 쓰기가 서술을 다시 읽게 해 행 목록이 바뀐다.
        string pendingKey;
        string pendingValue;
        bool   bPendingRevert = false;
        // Source 열은 Revert 단추 너비다
        if ( const ScopedEditorTable table = EditorWidgets::beginTable( "##importSettings",
                                                                        {
                                                                            {   "Key", ImGuiTableColumnFlags_WidthStretch},
                                                                            { "Value", ImGuiTableColumnFlags_WidthStretch},
                                                                            {"Source",   ImGuiTableColumnFlags_WidthFixed}
        },
                                                                        ImGuiTableFlags_SizingStretchProp | ImGuiTableFlags_RowBg ) )
        {
            for ( const InspectorImportEditModel::Row& row : importParams.getRows() )
            {
                const ScopedEditorID idScope( row._key.c_str() );
                ImGui::TableNextRow();
                ImGui::TableNextColumn();
                ImGui::AlignTextToFramePadding();
                if ( row._bOverride != SW_FALSE )
                    ImGui::TextUnformatted( row._key.c_str() );
                else
                    ImGui::TextDisabled( "%s", row._key.c_str() );
                ImGui::TableNextColumn();
                // 치는 칸만 패널의 버퍼를 쓰고, 나머지 칸은 프레임마다 값에서 뜬다(되돌리기 · 바깥 편집이 바로 보인다).
                // 버퍼는 `string` 이다. 고정 버퍼는 긴 값을 잘라 보였고, 그 칸을 고치면 잘린 글이 서술에 써졌다.
                const bool bEditing = _importEditKey == row._key;
                if ( bEditing == false )
                    _importShownBuffer = row._valueText;
                string& buffer = bEditing ? _importEditBuffer : _importShownBuffer;
                EditorWidth::fill().applyToNextItem();
                EditorWidgets::inputText( SW_WIDGET_ID( "##value" ), buffer );
                if ( ImGui::IsItemDeactivatedAfterEdit() && buffer != row._valueText )
                {
                    pendingKey   = row._key;
                    pendingValue = buffer;
                }
                if ( ImGui::IsItemActive() )
                {
                    if ( bEditing == false )
                        _importEditBuffer = buffer;
                    _importEditKey = row._key;
                }
                else if ( bEditing )
                {
                    _importEditKey.clear();
                }
                EditorAutomationTags::recordFormat( "inspector.import.%#", row._key.c_str() );
                ImGui::TableNextColumn();
                if ( row._bOverride != SW_FALSE )
                {
                    if ( EditorWidgets::drawButton( { EditorButtonType::SmallText, SW_LOCKEY( "EditorInspector", "RevertImportOverride" ) } ) )
                    {
                        pendingKey     = row._key;
                        bPendingRevert = true;
                    }
                    EditorWidgets::drawTooltip( SW_LOCKEY( "EditorInspector", "RevertImportOverrideTooltip" ) );
                    EditorAutomationTags::recordFormat( "inspector.import.revert.%#", row._key.c_str() );
                }
            }
        }
        if ( pendingKey.empty() == false )
        {
            _importEditKey.clear();
            // 지면 모델이 이유를 `getError` 에 둔다 — 다음 프레임에 위 줄로 보인다.
            if ( bPendingRevert )
                (void)importParams.clearOverride( pendingKey );
            else
                (void)importParams.setOverride( pendingKey, pendingValue );
        }
        drawMaterialRemap();
    }

    void InspectorPanel::drawMaterialRemap()
    {
        InspectorImportEditModel&        importParams = _viewModel.editImportParams();
        const vector<ModelMaterialSlot>& listSlot     = importParams.getMaterialSlots();
        if ( listSlot.empty() )
            return;
        ImGui::SeparatorText( SW_LOCKEY( "EditorInspector", "MaterialRemap" ) );
        EditorAutomationTags::record( "inspector.materials" );
        // 고치기는 행을 다 그린 뒤 한 번 — 쓰기가 서술을 다시 읽게 해 슬롯 표가 바뀐다. 지면 모델이 이유를 `getError` 에 둔다.
        bool   bPendingExtract = false;
        bool   bPendingClear   = false;
        string pendingSlot; // 비면 모든 슬롯
        if ( EditorWidgets::drawButton( { EditorButtonType::Text, SW_LOCKEY( "EditorInspector", "ExtractMaterials" ) } ) )
            bPendingExtract = true;
        EditorWidgets::drawTooltip( SW_LOCKEY( "EditorInspector", "ExtractMaterialsTooltip" ) );
        EditorAutomationTags::record( "inspector.materials.extract" );
        ImGui::SameLine();
        if ( EditorWidgets::drawButton( { EditorButtonType::Text, SW_LOCKEY( "EditorInspector", "ClearMaterialRemaps" ) } ) )
            bPendingClear = true;
        EditorWidgets::drawTooltip( SW_LOCKEY( "EditorInspector", "ClearMaterialRemapTooltip" ) );
        EditorAutomationTags::record( "inspector.materials.clearAll" );
        if ( const ScopedEditorTable table = EditorWidgets::beginTable( "##materialRemap",
                                                                        {
                                                                            {    "Slot", ImGuiTableColumnFlags_WidthStretch},
                                                                            {"Material", ImGuiTableColumnFlags_WidthStretch},
                                                                            {   "Remap",   ImGuiTableColumnFlags_WidthFixed}
        },
                                                                        ImGuiTableFlags_SizingStretchProp | ImGuiTableFlags_RowBg ) )
        {
            for ( const ModelMaterialSlot& slot : listSlot )
            {
                const ScopedEditorID idScope( slot._slot.c_str() );
                ImGui::TableNextRow();
                ImGui::TableNextColumn();
                ImGui::AlignTextToFramePadding();
                ImGui::TextUnformatted( slot._slot.c_str() );
                ImGui::TableNextColumn();
                if ( slot._material.empty() )
                {
                    ImGui::TextDisabled( "%s", SW_LOCKEY( "EditorInspector", "MaterialFromModel" ) );
                }
                else
                {
                    // 리맵은 GUID 참조다 — 풀린 경로를 보이고, 풀리지 않으면(지운 에셋) 참조 글 그대로 보인다.
                    ImGui::TextUnformatted( AssetIndex::toCurrentPath( slot._material ).c_str() );
                }
                EditorAutomationTags::recordFormat( "inspector.materials.%#", slot._slot.c_str() );
                ImGui::TableNextColumn();
                if ( slot._material.empty() == false )
                {
                    if ( EditorWidgets::drawButton( { EditorButtonType::SmallText, SW_LOCKEY( "EditorInspector", "RevertImportOverride" ) } ) )
                    {
                        pendingSlot   = slot._slot;
                        bPendingClear = true;
                    }
                    EditorWidgets::drawTooltip( SW_LOCKEY( "EditorInspector", "ClearMaterialRemapTooltip" ) );
                    EditorAutomationTags::recordFormat( "inspector.materials.clear.%#", slot._slot.c_str() );
                }
            }
        }
        if ( bPendingExtract )
            (void)importParams.extractMaterials();
        else if ( bPendingClear )
            (void)importParams.clearMaterialRemap( pendingSlot );
    }

    void InspectorPanel::drawPreviewTitle() const
    {
        EditorWidgets::drawChip( SW_LOCKEY( "EdWidget", "Preview" ), SW_THEME_COLOR( "Base", "Accent" ) );
        ImGui::SameLine();
        ImGui::TextDisabled( "%s", _state._previewSceneName.c_str() );
    }

    void InspectorPanel::drawPreviewSelection()
    {
        drawPreviewTitle();
        ImGui::TextUnformatted( _state._objectName.c_str() );
        ImGui::Separator();
        _propertyGrid.drawSearchBarWithOptions( SW_LOCKEY( "EditorInspector", "SearchTooltip" ) );
        drawObjectProperties( EditorPropertyGridScope::FocusedPreview );
        // 구조 편집(추가 · 제거)도 메인과 같은 명령(`EditorSceneCommands`)이다 — 기록은 오브젝트가 사는 씬이 고른 창의 스택에 간다(`EditorTransaction`).
        drawComponentCards( InspectorCardPolicy::makeSingle( EditorPropertyGridScope::FocusedPreview ) );
    }

    void InspectorPanel::drawSceneAssemblySection()
    {
        const bool bInstanceRelated = _state._bInstanceRelated == SW_TRUE;
        if ( bInstanceRelated == false && _state._listDataLayer.empty() )
            return;

        if ( bInstanceRelated )
        {
            EditorWidgets::drawChip( SW_LOCKEY( "EdWidget", "SceneInstance" ), SW_THEME_COLOR( "Base", "Accent" ) );
            EditorWidgets::drawTooltip( SW_LOCKEY( "EditorInspector", "SceneInstance" ) );
            ImGui::SameLine();
            ImGui::TextDisabled( "%s", _state._instanceLabel.c_str() );
            if ( EditorWidgets::drawButton( { EditorButtonType::Text, SW_LOCKEY( "EdText", "ApplyInstanceOverrides" ) } ) )
                _viewModel.applyInstanceOverrides();
            EditorWidgets::drawTooltip( SW_LOCKEY( "EditorInspector", "ApplyInstanceOverrides" ) );
        }

        // 멤버의 레이어는 내부 씬의 씬 오브젝트와 앵커가 정한다 — gather 가 줄을 비운다.
        if ( _state._listDataLayer.empty() == false )
        {
            ImGui::TextDisabled( "%s", SW_LOCKEY( "EdText", "DataLayers" ) );
            for ( const InspectorViewState::DataLayerRow& layer : _state._listDataLayer )
            {
                const ScopedEditorID idScope( layer._name.c_str() );
                bool                 bOnLayer = layer._bOn == SW_TRUE;
                if ( EditorWidgets::drawToggle( { EditorToggleType::Checkbox, layer._name.c_str(), &bOnLayer } ) )
                    _viewModel.setDataLayer( _state._objectID, layer._name, bOnLayer );
            }
        }
        ImGui::Separator();
    }

    void InspectorPanel::drawPrefabLinkSection()
    {
        EditorWidgets::drawChip( SW_LOCKEY( "EdWidget", "Prefab" ), SW_THEME_COLOR( "Base", "Accent" ) );
        EditorWidgets::drawTooltip( SW_LOCKEY( "EditorInspector", "PrefabInstance" ) );
        ImGui::SameLine();
        ImGui::TextDisabled( "%s", _state._prefabPath.c_str() );

        if ( EditorWidgets::drawButton( { EditorButtonType::Text, SW_LOCKEY( "EdText", "ApplyToPrefab" ) } ) )
            _viewModel.applyToPrefab( _state._objectID );
        EditorWidgets::drawTooltip( SW_LOCKEY( "EditorInspector", "ApplyToPrefab" ) );

        if ( EditorWidgets::drawInlineButton( { EditorButtonType::Text, SW_LOCKEY( "EdText", "RevertToPrefab" ) } ) )
            _viewModel.revertToPrefab( _state._objectID );
        EditorWidgets::drawTooltip( SW_LOCKEY( "EditorInspector", "RevertToPrefab" ) );

        if ( EditorWidgets::drawInlineButton( { EditorButtonType::Text, SW_LOCKEY( "EdText", "Unlink" ) } ) )
            _viewModel.unlinkPrefab( _state._objectID );
        EditorWidgets::drawTooltip( SW_LOCKEY( "EditorInspector", "UnlinkPrefab" ) );

        // 중첩 부품이면 바깥 인스턴스의 프리팹에도 적용할 수 있다 — 부품의 수정이 바깥 프리팹의 노드 오버라이드(`<Part>` 포함)가 된다.
        if ( _state._bHasOuter == SW_TRUE )
        {
            if ( EditorWidgets::drawButton( { EditorButtonType::Text, SW_LOCKEY( "EdText", "ApplyToOuterPrefab" ) } ) )
                _viewModel.applyToOuterPrefab( _state._objectID );
            EditorWidgets::drawTooltip( SW_LOCKEY( "EditorInspector", "ApplyToOuterPrefab" ) );
            ImGui::SameLine();
            ImGui::TextDisabled( "%s: %s", _state._outerName.c_str(), _state._outerPrefabPath.c_str() );
        }

        ImGui::Separator();
    }

    void InspectorPanel::drawComponentCards( const InspectorCardPolicy& rules )
    {
        ImGui::SeparatorText( SW_LOCKEY( "EdSection", "Components" ) );
        const TypeRegistry& registry      = PropertyGridViewModel::getTypeRegistry();
        const bool          bSingleObject = rules.isSingleObject();
        // 방금 고른 오브젝트에서 처음 보는 형식은 배치를 짓고 행을 처음 그리는 값이 크다. 그런 카드를 하나 그렸으면 나머지는 다음 프레임에 잇는다.
        // 이미 지은 형식뿐이면 한 프레임에 다 그리고, 보던 오브젝트의 카드를 펼치거나 검색 글을 바꿀 때는 나누지 않는다(아래 카드가 깜박인다).
        const bool   bNewObject         = _cardsDrawnObjectID != _state._objectID;
        const uint32 layoutRebuildCount = _propertyGrid.getLayoutRebuildCount();
        bool         bScrolled{ false };
        // 카드는 gather 의 사본이라 아래에서 컴포넌트를 제거해도 순회가 깨지지 않는다. 제거하면 이번 프레임은 거기서 멈춘다.
        for ( uint32 index = 0; index < static_cast<uint32>( _state._listComponent.size() ); ++index )
        {
            if ( bNewObject && _propertyGrid.getLayoutRebuildCount() != layoutRebuildCount )
            {
                drawPreparingContent();
                return; // 스크롤 요청도 남긴다 — 아래 카드가 없으면 스크롤 끝이 짧아 자리가 어긋난다
            }
            const InspectorComponentCard& card = _state._listComponent[index];
            // 카드 헤더 앞에 컴포넌트 아이콘을 둔다. 유니티 Inspector 와 언리얼 Details 의 컴포넌트 헤더에 해당한다
            fixed_string<constant::buffer::kMax128> cardTitle;
            formatstring( cardTitle, "%#  %#", EditorComponentIconRow::findRow( registry.findType( card._typeName ) )._pGlyph, card._title.c_str() );
            // 체크박스는 컴포넌트 자기 비트다. 실효값(소유 오브젝트의 계층 활성까지 포함)을 읽어 그대로 다시 쓰면
            // 꺼진 부모 아래의 컴포넌트는 인스펙터에 보이기만 해도 자기 비트가 꺼지므로 주의한다. 쓰는 것도 값이 바뀐 때 한 번이다(아래).
            const bool bWasActive = card._bSelfActive == SW_TRUE;
            bool       bActive    = bWasActive;
            bool       bRemove{ false };
            const bool bScrollTo = card._bScrollTo == SW_TRUE;

            if ( bScrollTo )
            {
                ImGui::SetNextItemOpen( true );
                bScrolled = true;
            }
            else if ( _propertyGrid.getOpenAllRequest() != OpenAllRequest::None )
            {
                ImGui::SetNextItemOpen( _propertyGrid.getOpenAllRequest() == OpenAllRequest::ExpandAll ); // 보기 옵션의 모두 펼치기 · 접기는 컴포넌트 카드에도 적용한다
            }

            // 다중 선택 카드는 주 선택의 컴포넌트라 활성 칸 · 제거 · 맥락 메뉴를 두지 않는다(선택 전부에 닿지 않는다).
            if ( const ScopedEditorTreeNode cardScope = EditorWidgets::beginComponentCard( cardTitle.c_str(), card._componentID, bSingleObject ? &bActive : nullptr,
                                                                                           bSingleObject ? &bRemove : nullptr, card._bAccent == SW_TRUE ) )
            {
                if ( bScrollTo )
                    ImGui::SetScrollHereY( InspectorPanelInternal::kScrollTargetRatio );
                if ( bSingleObject )
                    drawComponentContextMenu( card._componentID );

                if ( rules._bMultiEdit == SW_TRUE )
                    _viewModel.setCurrentMultiComponent( index );
                drawComponentSection( card, rules );
                if ( rules._bMultiEdit == SW_TRUE )
                    _viewModel.setCurrentMultiComponent( InspectorViewModel::kNoMultiComponent );
            }
            if ( bActive != bWasActive )
                _viewModel.setComponentActive( _state._objectID, card._componentID, bActive );

            if ( bRemove )
            {
                _viewModel.removeComponent( _state._objectID, card._componentID );
                break;
            }
        }
        _cardsDrawnObjectID = _state._objectID;
        if ( bScrolled )
            _viewModel.clearScrollTo();

        if ( rules._bMultiEdit == SW_TRUE && _state._unsharedCount > 0 )
            ImGui::TextDisabled( "%s", SW_LOCKEYFORMAT( "EdFormat", "ComponentSAreNot", TextArgumentList().addInteger( "componentCount", static_cast<int64>( _state._unsharedCount ) ) ).c_str() );
        if ( bSingleObject )
        {
            // 컴포넌트 목록 끝의 Add Component 다. 유니티 Inspector 맨 아래, 언리얼 Details 의 Add 에 해당하며 Hierarchy 메뉴와 같은 목록이다.
            ImGui::Spacing();
            drawAddComponentButton();
        }
    }

    void InspectorPanel::drawAddComponentButton()
    {
        static constexpr const utf8*     kPopupID          = "InspectorAddComponent";
        static constexpr const utf8*     kMarkPrefix       = "inspector.addComponent";
        const EditorThemeUtil::IconLabel label             = EditorThemeUtil::makeIconLabel( SW_EDITOR_ICON( "Plus" ), SW_LOCKEY( "EdButton", "AddComponent" ), "Add Component" ); // 자기 버퍼를 든 값이라 그리는 동안 붙잡아 둔다
        constexpr float32                kMaxButtonColumns = 31.0f;                                                                                                                ///< 글자 칸 수
        const float32                    buttonWidth       = MathUtil::min( ImGui::GetContentRegionAvail().x, EditorChrome::measureColumns( kMaxButtonColumns ) );
        ImGui::SetCursorPosX( ImGui::GetCursorPosX() + ( ImGui::GetContentRegionAvail().x - buttonWidth ) * 0.5f );
        const bool bOpen = EditorWidgets::drawButton( EditorWidgets::ButtonDesc::sizedText( label, EditorSize{ EditorWidth::measured( buttonWidth ), EditorHeight::inherit() } ) );
        EditorAutomationTags::record( kMarkPrefix );
        if ( bOpen )
        {
            _addComponentSearch.clear();
            EditorInputGUI::openPopup( kPopupID );
        }
        if ( const ScopedEditorPopup popupScope = EditorInputGUI::beginPopup( kPopupID ) )
        {
            // 목록은 고른 종류 이름만 돌려주고, 더하기는 ViewModel 명령이 한다(되돌리기 한 단계).
            const hashed_string typeName = EditorComponentMenu::drawComponentTypeList( _addComponentSearch, kMarkPrefix, ImGui::IsWindowAppearing() );
            if ( typeName.empty() == false )
            {
                if ( _viewModel.addComponent( typeName ) )
                    ImGui::CloseCurrentPopup();
                else
                    SW_LOG_WARNING_ID( "InspectorPanel.CouldNotAddComponent", "Could not add the component: '%#' is no longer in the scene", _state._objectName.c_str() );
            }
        }
    }

    void InspectorPanel::drawComponentContextMenu( uint64 componentID )
    {
        // 계층 창의 컴포넌트 행 · 미리보기 카드와 같은 메뉴다(`scene.component.*` 와 프리셋 하위 메뉴). 선택은 오브젝트 단위라 컴포넌트 선택을 바꾸지 않는다.
        EditorInputGUI::ContextMenuSubject subject{};
        subject._pPopupID  = "CompCardCtx";
        subject._type      = EditorCommandTargetType::Component;
        subject._hoveredID = componentID;
        (void)EditorInputGUI::drawContextMenu( subject ); // 열렸는지는 쓰지 않는다
    }

    void InspectorPanel::drawComponentPresetItems( const EditorCommandTarget& target )
    {
        const bool bPresetSaved = EditorWidgets::drawNameSaveRow( SW_WIDGET_ID( "##presetName" ), SW_LOCKEY( "EditorInspector", "PresetNameHint" ), _presetNameBuffer ) &&
                                  _viewModel.saveComponentPreset( target, _presetNameBuffer.c_str() );
        if ( bPresetSaved )
            _presetNameBuffer.clear();
        ImGui::Separator();

        _viewModel.gatherPresets( target, _listPreset );
        for ( const InspectorPresetRow& preset : _listPreset )
        {
            if ( EditorWidgets::drawMenuItem( { preset._displayName.c_str() } ) )
                _viewModel.loadComponentPreset( target, preset._file );
        }
        if ( _listPreset.empty() )
            ImGui::TextDisabled( "%s", SW_LOCKEY( "EdText", "NoSavedPresets" ) );
    }

    void InspectorPanel::drawGameObjectHeader()
    {
        ImGui::TextUnformatted( SW_LOCKEYFORMAT( "EdFormat", "GameObjectID", TextArgumentList().addInteger( "objectID", static_cast<int64>( _state._objectID ) ) ).c_str() );

        // 편집 중이 아니면 오브젝트 이름으로 채운다. 편집 중인 텍스트를 멤버로 보관해야 입력란을 떠난 프레임(ImGui 가 버퍼에 쓰지 않는다)에도 적용할 수 있다.
        // Enter 를 누르거나 다른 곳을 눌러 떠나도 적용한다(유니티와 언리얼). Esc 는 ImGui 가 텍스트를 되돌려 편집 없음으로 끝난다.
        const bool bEditingName = ImGui::GetActiveID() == ImGui::GetID( "##Name" ) && _nameEditObjectID == _state._objectID;
        if ( bEditingName == false )
        {
            _nameEditBuffer   = _state._objectName.c_str();
            _nameEditObjectID = _state._objectID;
        }
        EditorWidgets::drawPropertyRowLabel( SW_LOCKEY( "EdField", "NameAlt" ) );
        const bool bEnter         = EditorWidgets::inputText( SW_WIDGET_ID( "##Name" ), _nameEditBuffer, ImGuiInputTextFlags_EnterReturnsTrue );
        const bool bLeftAfterEdit = ImGui::IsItemDeactivatedAfterEdit();
        if ( bEnter || bLeftAfterEdit )
            _viewModel.renameObject( _nameEditObjectID, _nameEditBuffer.c_str() ); // 빈 이름 · 같은 이름은 ViewModel 이 거른다
        EditorAutomationTags::record( "inspector.name" );
        EditorWidgets::drawTooltip( SW_LOCKEY( "EditorInspector", "ObjectName" ) );

        bool bActive = _state._bActive == SW_TRUE;
        if ( EditorWidgets::drawToggle( { EditorToggleType::Checkbox, SW_LOCKEY( "EdLabel", "Active" ), &bActive } ) )
            _viewModel.setObjectActive( _state._objectID, bActive );
        EditorWidgets::drawTooltip( SW_LOCKEY( "EditorInspector", "ObjectActive" ) );

        if ( _state._bHasParent == SW_TRUE )
        {
            ImGui::TextUnformatted( SW_LOCKEYFORMAT( "EdFormat", "Parent", TextArgumentList().addText( "parent", _state._parentName.c_str() ) ).c_str() );
            const bool bUnparent = EditorWidgets::drawInlineButton( EditorWidgets::ButtonDesc::labeled( EditorButtonType::SmallText, SW_LOCKEY( "EdText", "Unparent" ), SW_LOCKEY( "EditorInspector", "Unparent" ) ) );
            EditorAutomationTags::record( "inspector.unparent" );
            if ( bUnparent )
                _viewModel.detachObjectFromParent( _state._objectID );
        }
        else
        {
            ImGui::TextDisabled( "%s", SW_LOCKEY( "EdText", "ParentRoot" ) );
        }

        if ( _state._listTag.empty() == false )
        {
            ImGui::TextUnformatted( SW_LOCKEY( "EdText", "Tags" ) );
            for ( const InspectorMultiSelection::TagRow& row : _state._listTag )
            {
                ImGui::SameLine();
                EditorWidgets::drawChip( row._tag.c_str(), SW_THEME_COLOR( "Signal", "Success" ) );
            }
        }
    }

    void InspectorPanel::drawComponentSection( const InspectorComponentCard& card, const InspectorCardPolicy& rules )
    {
        const bool bSingleObject = rules.isSingleObject();
        if ( bSingleObject )
            ImGui::TextDisabled( "%s", SW_LOCKEYFORMAT( "EdFormat", "ID", TextArgumentList().addInteger( "componentID", static_cast<int64>( card._componentID ) ) ).c_str() );

        if ( card._typeName.empty() )
        {
            EditorWidgets::drawEmptyHint( SW_LOCKEY( "EditorInspector", "NoTypeInfo" ) );
            return;
        }

        EditorPropertyGridTarget componentTarget = EditorPropertyGridTarget::makeSceneTarget( rules._scope, _state._objectID, card._componentID );
        if ( rules._bMultiEdit == SW_TRUE )
        {
            // 편집 요청이 나머지 선택의 같은 컴포넌트에도 간다. 섞인 값은 그리드가 혼합으로 그린다.
            componentTarget._isMixed            = SW_DELEGATE_METHOD( Delegate<bool( const PropertyInfo& )>, &InspectorViewModel::updateMultiEditMixed, &_viewModel );
            componentTarget._collectEditTargets = SW_DELEGATE_METHOD( Delegate<void( vector<Component*>& )>, &InspectorViewModel::collectMultiEditTargets, &_viewModel );
        }

        // 확장은 이 타입과 그 기반 타입들에 등록된 것 전부다(기반에서 파생 순서). 각자 자기 영역을 그리고 `Inspector = Custom` 으로 선언한 프로퍼티만 감춘다. 나머지 리플렉션
        // 프로퍼티는 상속한 것까지 아래에서 그린다(언리얼 Details 의 `IDetailCustomization` 과 `HideProperty`). 확장은 대상을 값(씬 · 오브젝트 · 컴포넌트 id)으로 받는다.
        // 확장의 쓰기는 대상 하나에만 가므로 다중 선택 카드에는 걸지 않는다 — 그 프로퍼티는 반사 칸으로 그려 선택 전부에 입힌다.
        static const ComponentInspectorSet s_noInspector{};
        const ComponentInspectorSet&       inspectorSet = bSingleObject ? InspectorViewModel::getInspectorsForType( card._typeName ) : s_noInspector;
        for ( IComponentInspector* pInspector : inspectorSet._listInspector )
        {
            // 확장 영역도 프로퍼티 위젯과 같은 규칙으로 되돌리기와 dirty 에 남긴다. 영역을 하나로 묶어 위젯 하나처럼 추적하므로
            // 영역이 위젯마다 추적하지 않아도 된다. 확장은 컴포넌트에 바로 쓰므로 처음 활성인 프레임에 그 컴포넌트의 값 글을 찍는다.
            {
                const ScopedEditorChrome groupScope = EditorChrome::beginGroup();
                pInspector->drawSection( componentTarget );
            }
            PropertyGridUndo::trackComponentRegion( _propertyGrid.editModel(), rules._scope, _state._objectID, card._componentID, card._typeDisplayName.c_str() );
        }

        _propertyGrid.drawProperties( componentTarget, "Properties", inspectorSet._listDrawnProperty );
        if ( bSingleObject )
        {
            ImGui::SeparatorText( SW_LOCKEY( "EdSection", "Methods" ) );
            _propertyGrid.drawMethodsAndEvents( componentTarget, PropertyGridMemberList::MethodsAndEvents );
        }
        else
        {
            // 부르면 선택한 오브젝트 전부의 그 컴포넌트에 한 거래로 간다(언리얼 Details 의 CallInEditor). 이벤트 방송은 대상 하나라 뺀다.
            _propertyGrid.drawListedMethods( componentTarget );
        }

        for ( IComponentInspector* pInspector : inspectorSet._listInspector )
        {
            pInspector->drawFooter( componentTarget );
        }
    }
} // namespace sw::editor
