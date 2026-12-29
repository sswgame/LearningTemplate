#include "pch.h"

#include "Core/Base/TypeAliases.h"
#include "Core/File/FileUtil.h"

#include "Editor/Panels/Asset/Prefab/PrefabEditorPanel.h"
#include "Editor/Panels/Level/Scene/Model/PrefabOverridesViewModel.h"
#include "Editor/Shell/GUI/EditorChrome.h"
#include "Editor/Shell/GUI/Panel/EditorPanel.h"
#include "Editor/Shell/GUI/Panel/EditorPanelCollectionSubsystem.h"
#include "Editor/Shell/GUI/Theme/EditorThemeUtil.h"
#include "Editor/Shell/Widget/EditorVirtualList.h"
#include "Editor/Shell/Widget/EditorWidgets.h"

#include "Engine/Text/Localization/LocalizedText.h"
#include "Engine/Text/Localization/TextFormatter.h"

#include <imgui.h>

namespace sw::editor
{
    namespace
    {
        struct PrefabOverridesPanelInternal
        {
            static constexpr float32 kComponentColumnWidth = 140.0f; ///< 논리 px
            static constexpr float32 kPropertyColumnWidth  = 120.0f;
            static constexpr float32 kActionColumnWidth    = 80.0f;
        };
    } // namespace

    /**
     * @brief 프리팹 인스턴스의 오버라이드를 살펴보고 되돌리거나 적용하며, 중첩 프리팹을 보여 주는 도구입니다.
     * @details 상태와 명령은 `PrefabOverridesViewModel`(Model/, ImGui 없음)이 들고, 이 패널은 그리기와 프리팹 창 열기만 한다.
     */
    class PrefabOverridesPanel : public EditorPanel
    {
    private:
        static constexpr EditorTextExtent kInitialSize = EditorTextExtent::ofText( 87.0f, 25.0f ); ///< 떠 있는 창으로 처음 열 때의 크기(글자 칸 · 줄)

    public:
        /** @brief 패널 id 입니다. 등록(`SW_EDITOR_PANEL`)과 조회(`EditorPanelCollectionSubsystem::findPanel<…>` · `setPanelOpen<…>`)가 모두 이 상수에서 온다. */
        static constexpr const utf8* kPanelID = "prefab_editor";

        PrefabOverridesPanel();
        ~PrefabOverridesPanel() override = default;

        /** @brief 종류 등록의 프리팹 패널 제목은 프리팹 창(`PrefabEditorPanel`)이 쓴다. 이 도구는 다른 제목을 둔다. */
        const utf8*    getPanelTitle() const override { return "Prefab Overrides"; }
        EditorDockSlot getDefaultDockSlot() const override { return EditorDockSlot::Center; }

    protected:
        void drawContent() override;

    private:
        /** @brief 중첩 프리팹·서브 애셋 섹션을 그립니다. @p pIsolatingWindow 는 문서를 격리 중인 프리팹 창이고 없으면 nullptr 입니다. */
        void drawNestedPrefabSection( PrefabEditorPanel* pIsolatingWindow );
        /** @brief 프리팹 오버라이드 테이블을 그립니다. */
        void drawOverrideTable();

    private:
        PrefabOverridesViewModel _model;
        vector<size_t>           _listVisibleOverride; ///< 이번 프레임에 보이는 오버라이드의 `_model` 자리(버퍼를 다시 쓴다)
    };

    SW_EDITOR_PANEL( PrefabOverridesPanel, PrefabOverridesPanel::kPanelID, EditorPanelCategory::Tool, PrefabOverrides );

    // 도구 패널이지만 열린 채 시작한다 — 기본 도킹이 가운데 탭(Scene · Game 옆)에 붙여 떠 있는 창으로 화면을 덮지 않는다(`EditorDockLayout::applyDefaultDockLayout`).
    PrefabOverridesPanel::PrefabOverridesPanel()
        : EditorPanel{ EditorPanelOpenState::Open, kInitialSize }
        , _model{}
        , _listVisibleOverride{}
    {
    }

    void PrefabOverridesPanel::drawContent()
    {
        _model.refreshIfChanged();
        const string& prefabPath   = _model.getPrefabPath();
        const string& instanceName = _model.getInstanceName();

        PrefabEditorPanel* const pPrefabPanel = EditorSubsystem::getInEditorScope<EditorPanelCollectionSubsystem>().findPanel<PrefabEditorPanel>();
        PrefabEditorPanel* const pWindow      = pPrefabPanel != nullptr && pPrefabPanel->isOpen() && pPrefabPanel->isIsolating() ? pPrefabPanel : nullptr; // 프리팹 창이 열려 문서를 격리 중이면 그 창
        // 대상이 없으면 빈 덮어쓰기 표와 "모두 적용 · 되돌리기" 대신 무엇을 하면 되는지 한 줄 — 앱 화면 규칙의 빈 상태(ui_audit 15).
        const bool bHasInstance = prefabPath.empty() == false || instanceName.empty() == false;
        if ( bHasInstance == false && pWindow == nullptr )
        {
            drawEmptyState( SW_LOCKEY( "EditorScene", "PrefabNoInstance" ) );
            return;
        }
        // 이름표는 회색 이름표 열(인스펙터와 같다) — 강조색은 데이터 · 선택에만 쓴다.
        EditorWidgets::drawPropertyRowLabel( SW_LOCKEY( "EditorScene", "PrefabAssetLabel" ) );
        ImGui::TextUnformatted( prefabPath.empty() ? "-" : prefabPath.c_str() );
        EditorWidgets::drawPropertyRowLabel( SW_LOCKEY( "EditorScene", "PrefabInstanceLabel" ) );
        ImGui::TextUnformatted( instanceName.empty() ? "-" : instanceName.c_str() );

        if ( pWindow != nullptr )
        {
            ImGui::TextColored( EditorColorUtil::toImVec4( SW_THEME_COLOR( "Signal", "Warning" ) ), "%s", SW_LOCKEYFORMAT( "EdFormat", "PrefabWindow", TextArgumentList().addText( "prefabPath", string{ pWindow->getIsolatedPrefabPath() }.c_str() ) ).c_str() );
            if ( EditorWidgets::drawButton( { EditorButtonType::Text, SW_LOCKEY( "EdText", "SavePrefabExitIsolation" ) } ) )
                (void)pWindow->exitIsolation( true ); // 실패는 창이 로그와 상태 줄로 알린다
            EditorWidgets::drawTooltip( SW_LOCKEY( "EditorScene", "SavePrefabExitIsolation" ) );
            if ( EditorWidgets::drawInlineButton( EditorWidgets::ButtonDesc::labeled( EditorButtonType::Text, SW_LOCKEY( "EdText", "ExitIsolation" ), SW_LOCKEY( "EditorScene", "ExitIsolation" ) ) ) )
                (void)pWindow->exitIsolation( false );
        }
        else if ( prefabPath.empty() == false )
        {
            if ( EditorWidgets::drawButton( { EditorButtonType::Text, SW_LOCKEY( "EdText", "OpenPrefabWindow" ) } ) )
                (void)PrefabEditorPanel::openWindow( prefabPath ); // 창이 없거나 플레이 중이면 열리지 않는다 — 버튼이 아무 일도 하지 않을 뿐이다
            EditorWidgets::drawTooltip( SW_LOCKEY( "EditorScene", "OpenPrefabIsolation" ) );
        }

        ImGui::Separator();

        drawNestedPrefabSection( pWindow );

        drawOverrideTable();

        ImGui::Separator();

        const bool bEditsAllowed = EditorPanel::allowsSceneEdits();
        if ( bEditsAllowed == false )
            ImGui::TextDisabled( "%s", SW_LOCKEY( "EditorScene", "SceneEditsLocked" ) );
        {
            const ScopedEditorChrome disabledScope = EditorChrome::beginDisabled( bEditsAllowed == false || _model.hasInstance() == false );

            if ( EditorWidgets::drawButton( { EditorButtonType::Text, SW_LOCKEY( "EdText", "ApplyAllOverridesToTemplate" ) } ) )
                _model.applyAllToTemplate();
            EditorWidgets::drawTooltip( SW_LOCKEY( "EditorScene", "ApplyAllOverrides" ) );

            if ( EditorWidgets::drawInlineButton( EditorWidgets::ButtonDesc::labeled( EditorButtonType::Text, SW_LOCKEY( "EdText", "RevertAllOverrides" ), SW_LOCKEY( "EditorScene", "RevertAllOverrides" ) ) ) )
                _model.revertAll();
        }
    }

    void PrefabOverridesPanel::drawNestedPrefabSection( PrefabEditorPanel* pIsolatingWindow )
    {
        const vector<string>& listNestedPrefab = _model.getNestedPrefabs();
        if ( const ScopedEditorTreeNode section = EditorWidgets::drawTreeNode( { EditorTreeNodeType::Header, SW_LOCKEY( "EdSection", "NestedPrefabsSubAssets" ), EditorTreeNodeFlags::DefaultOpen } ) )
        {
            for ( size_t prefabIndex = 0; prefabIndex < listNestedPrefab.size(); ++prefabIndex )
            {
                const ScopedEditorID idScope( static_cast<int32>( prefabIndex ) );
                ImGui::BulletText( "%s", SW_LOCKEYFORMAT( "EdFormat", "Nested", TextArgumentList().addText( "prefabIndex", listNestedPrefab[prefabIndex].c_str() ) ).c_str() );
                if ( EditorWidgets::drawInlineButton( { EditorButtonType::SmallText, SW_LOCKEY( "EdText", "Edit" ) } ) )
                {
                    // 창이 이 프리팹을 열고 있으면 그 안에서 중첩 부분만 보이게 하고, 아니면 중첩 프리팹을 창의 문서로 연다.
                    const bool bWindowShowsThisPrefab = pIsolatingWindow != nullptr && PathUtil::isSameAssetID( pIsolatingWindow->getIsolatedPrefabPath(), _model.getPrefabPath() ); // 프리팹 경로는 에셋 id 다
                    if ( bWindowShowsThisPrefab )
                        pIsolatingWindow->requestNestedIsolation( listNestedPrefab[prefabIndex] );
                    else
                        (void)PrefabEditorPanel::openWindow( listNestedPrefab[prefabIndex] ); // 창이 없거나 플레이 중이면 열리지 않는다 — 버튼이 아무 일도 하지 않을 뿐이다
                }
                EditorWidgets::drawTooltip( SW_LOCKEY( "EditorScene", "EditNestedPrefab" ) );
            }
        }

        ImGui::Separator();

        EditorWidgets::drawToggle( { EditorToggleType::Checkbox, SW_LOCKEY( "EdLabel", "ShowModifiedPropertiesOnly" ) }, _model.getMutableShowOnlyModified() );
        EditorWidgets::drawTooltip( SW_LOCKEY( "EditorScene", "ShowModifiedOnly" ) );
        if ( EditorWidgets::drawInlineButton( EditorWidgets::ButtonDesc::labeled( EditorButtonType::SmallText, SW_LOCKEY( "EdText", "RefreshOverrides" ), SW_LOCKEY( "EditorScene", "RefreshOverrides" ) ) ) )
            _model.rescan();
    }

    void PrefabOverridesPanel::drawOverrideTable()
    {
        if ( const ScopedEditorTable table = EditorWidgets::beginHeaderTable( "PrefabOverridesTable",
                                                                              {
                                                                                  EditorWidgets::TableColumn::fixed( "Component", EditorWidth::px( EditorPx{ PrefabOverridesPanelInternal::kComponentColumnWidth }
                                                                                     ) ),
                                                                                  EditorWidgets::TableColumn::fixed( "Property", EditorWidth::px( EditorPx{ PrefabOverridesPanelInternal::kPropertyColumnWidth }
                                                                                     ) ),
                                                                                  { "Template Default", ImGuiTableColumnFlags_WidthStretch },
                                                                                  { "Instance Value", ImGuiTableColumnFlags_WidthStretch },
                                                                                  EditorWidgets::TableColumn::fixed( "Action", EditorWidth::px( EditorPx{ PrefabOverridesPanelInternal::kActionColumnWidth }
                                                                                     ) )
        },
                                                                              ImGuiTableFlags_Borders | ImGuiTableFlags_RowBg | ImGuiTableFlags_Resizable ) )
        {

            const vector<PrefabOverrideItem>& listOverride = _model.getOverrides();
            // 거르기를 끄면 컴포넌트 전체의 프로퍼티가 수백 줄이다 — 보이는 줄만 그린다(거른 자리 목록은 버퍼를 다시 쓴다).
            _listVisibleOverride.clear();
            for ( size_t overrideIndex = 0; overrideIndex < listOverride.size(); ++overrideIndex )
            {
                if ( _model.isVisible( listOverride[overrideIndex] ) )
                    _listVisibleOverride.push_back( overrideIndex );
            }
            EditorVirtualList virtualList( static_cast<int32>( _listVisibleOverride.size() ) );
            while ( virtualList.step() )
            {
                for ( int32 rowPosition = virtualList.getBegin(); rowPosition < virtualList.getEnd(); ++rowPosition )
                {
                    const size_t              overrideIndex = _listVisibleOverride[static_cast<size_t>( rowPosition )];
                    const PrefabOverrideItem& item          = listOverride[overrideIndex];

                    ImGui::TableNextRow();

                    ImGui::TableNextColumn();
                    ImGui::Text( "%s", item._componentName.c_str() );

                    ImGui::TableNextColumn();
                    if ( item._bModified )
                    {
                        const ScopedEditorStyle textColor{
                            { ImGuiCol_Text, SW_THEME_COLOR( "Signal", "Warning" ) }
                        };
                        ImGui::Text( "* %s", item._propertyLabel.c_str() );
                    }
                    else
                    {
                        ImGui::Text( "%s", item._propertyLabel.c_str() );
                    }

                    ImGui::TableNextColumn();
                    ImGui::TextDisabled( "%s", item._defaultValue.c_str() );

                    ImGui::TableNextColumn();
                    if ( item._bModified )
                        EditorThemeUtil::textSuccess( item._overriddenValue.c_str() );
                    else
                        ImGui::Text( "%s", item._overriddenValue.c_str() );

                    ImGui::TableNextColumn();
                    if ( item._bModified )
                    {
                        bool bRevert{};
                        {
                            const ScopedEditorID idScope( static_cast<int32>( overrideIndex ) );
                            bRevert = EditorWidgets::drawButton( { EditorButtonType::SmallText, SW_LOCKEY( "EdVerb", "Revert" ) } );
                            EditorWidgets::drawTooltip( SW_LOCKEY( "EditorScene", "RevertOverride" ) );
                        }
                        if ( bRevert )
                        {
                            // 실패는 모델이 오류 로그로 알린다. 목록을 다시 훑어 item 이 무효가 되므로 이 프레임의 표는 여기서 끝낸다.
                            _model.revertOverride( overrideIndex );
                            return;
                        }
                    }
                }
            }
        }
    }
} // namespace sw::editor
