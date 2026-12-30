/**
 * @file MatchRulePanel.cpp
 * @brief 매칭 규칙 편집 창입니다. 매칭 모드 카탈로그(`*.matchmodes.xml`)의 모드를 골라 고치고, 기다린 시간에 따라 넓어지는 실력 범위를 그래프로 봅니다.
 * @details AWS GameLift FlexMatch 의 규칙 집합 검증, PlayFab Matchmaking 의 대기열 규칙 화면 자리다. 문서 · 되돌리기 · 저장 · 검증과 칸 그리기는 틀(`CatalogDomainPanel`)이,
 *          원소 짝짓기 · 편집 명령 · 실력 범위 표본은 `MatchModeEditModel`(Model/, ImGui 없음)이 든다. 매칭 서버가 거절할 값은 문서에 들어가지 않고 까닭이 상태 줄에 뜬다.
 */
#include "pch.h"

#include "Core/Base/Constants.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Math/MathUtil.h"
#include "Core/String/StringBuilder.h"

#include "Dev/Engine/Diagnostics/Automation/AutomationWatchRegistration.h"

#include "Editor/Panels/Asset/Catalog/CatalogDomainPanel.h"
#include "Editor/Shell/GUI/EditorChrome.h"
#include "Editor/Shell/GUI/Panel/EditorPanelCollectionSubsystem.h"
#include "Editor/Shell/GUI/Panel/EditorPanelWatch.h"
#include "Editor/Shell/Input/EditorAutomationInput.h"
#include "Editor/Shell/Widget/EditorWidgets.h"

#include "Engine/Text/Localization/LocalizationSubsystem.h"
#include "Engine/Text/Localization/LocalizedText.h"

#include "Game/Framework/Kits/Feature/Online/Matchmaking/Editor/Model/MatchModeEditModel.h"

#include <imgui.h>

namespace sw
{
    // Matchmaking 키트의 에디터 확장 글(에디터 현지화 폴더의 `plugins/matchmaking/`) — 이 모듈이 올라온 동안만 조회 사슬에 든다. 에디터 모듈이라 배포 팩에 담지 않는다.
    SW_STATIC_REGISTRATION( LocalizationModuleProject, MatchmakingKitEditor, "editor/localization/plugins/matchmaking/matchmaking.locproject.xml" );
} // namespace sw

namespace sw::editor
{
    /**
     * @class MatchRulePanel
     * @brief 파일 머리말 참고.
     */
    class MatchRulePanel final : public CatalogDomainPanel
    {
    private:
        static constexpr EditorTextExtent kInitialSize = EditorTextExtent::ofText( 130.0f, 42.0f ); ///< 떠 있는 창으로 처음 열 때의 크기(글자 칸 · 줄)
        static constexpr float32          kListColumns = 32.0f;                                     ///< 모드 목록의 처음 폭(글자 칸 수)
        static constexpr float32          kGraphLines  = 6.0f;                                      ///< 실력 범위 그래프의 높이(글자 줄 수)

    public:
        /** @brief 패널 id 입니다. 등록(`SW_EDITOR_PANEL`)과 조회가 모두 이 상수에서 온다. */
        static constexpr const utf8* kPanelID = "match_rule_editor";

        MatchRulePanel();

        const utf8* getPanelTitle() const override { return "Match Rule Editor"; }

        /** @brief 연 카탈로그의 모드 수입니다(감시 값 `Editor.MatchRuleModeCount`). */
        uint32 getModeCount() const { return static_cast<uint32>( _model.getModeElements().size() ); }
        /** @brief 고른 모드의 경기 정원입니다(감시 값 `Editor.MatchRuleCapacity`). 고르지 않았으면 false 입니다. */
        [[nodiscard]] bool tryGetCapacity( float32& outValue ) const;
        /** @brief 고른 모드에서 끝까지 기다린 티켓의 실력 허용 범위입니다(감시 값 `Editor.MatchRuleFinalWindow`). 고르지 않았으면 false 입니다. */
        [[nodiscard]] bool tryGetFinalWindow( float32& outValue ) const;
        /** @brief 상태 줄에 까닭이 떠 있으면 1 입니다(감시 값 `Editor.MatchRuleRefused` — 매칭 규칙이 편집을 거절했다). */
        uint32 getRefusedCount() const { return getCatalogStatus().empty() ? 0 : 1; }

    protected:
        CatalogDomainEditModel&       editDomainModel() override { return _model; }
        const CatalogDomainEditModel& getDomainModel() const override { return _model; }
        void                          onDomainDocumentLoaded() override { _selectedMode = 0; }
        void                          drawCatalogList() override;
        void                          drawCatalogEditor() override;
        const utf8*                   getNoFileHint() const override { return SW_LOCKEY( "EdMatchRule", "NoFileHint" ); }

    private:
        /** @brief 고른 모드의 정의입니다. 고르지 않았거나 사라졌으면 nullptr 입니다. */
        const MatchModeDef* findSelectedMode() const { return _selectedMode < getModeCount() ? &_model.getCatalog().getModes()[_selectedMode] : nullptr; }
        /** @brief 정원 · 지역 완화 · 기다린 시간마다의 실력 범위입니다. */
        void drawSummary( const MatchModeDef& mode );

    private:
        MatchModeEditModel _model;
        vector<float32>    _listWindow;   ///< 그리는 실력 범위 표본(그릴 때마다 채운다 — 저장 공간을 다시 쓴다)
        uint32             _selectedMode; ///< 고른 모드의 번호
    };

    SW_EDITOR_PANEL( MatchRulePanel, MatchRulePanel::kPanelID, EditorPanelCategory::Custom, Extension );
    SW_AUTOMATION_ANY_PANEL_WATCH( editorMatchRuleModeCount, "Editor.MatchRuleModeCount", "Modes of the catalog open in the Match Rule Editor window", MatchRulePanel,
                                   &MatchRulePanel::getModeCount, Simulation );
    SW_AUTOMATION_ANY_PANEL_WATCH( editorMatchRuleCapacity, "Editor.MatchRuleCapacity", "Players of one match of the mode selected in the Match Rule Editor window", MatchRulePanel,
                                   &MatchRulePanel::tryGetCapacity, Simulation );
    SW_AUTOMATION_ANY_PANEL_WATCH( editorMatchRuleFinalWindow, "Editor.MatchRuleFinalWindow", "Rating window of a ticket that waited to the end in the mode selected in the Match Rule Editor window",
                                   MatchRulePanel, &MatchRulePanel::tryGetFinalWindow, Simulation );
    SW_AUTOMATION_ANY_PANEL_WATCH( editorMatchRuleRefused, "Editor.MatchRuleRefused", "1 while the Match Rule Editor window shows why the matchmaker rules refused the last edit", MatchRulePanel,
                                   &MatchRulePanel::getRefusedCount, Simulation );
    SW_AUTOMATION_ANY_PANEL_WATCH( editorMatchRuleValidation, "Editor.MatchRuleValidation", "CatalogValidationState name of the last game-loader check of the Match Rule Editor window", MatchRulePanel,
                                   &MatchRulePanel::getValidationState, Simulation );

    MatchRulePanel::MatchRulePanel()
        : CatalogDomainPanel( CatalogPanelDesc{ kInitialSize, "matchRule", EditorWidth::columns( kListColumns ) } )
        , _model{ getDocumentCommandStack() } // 기반이 먼저 섰다 — 편집이 이 창의 문서 스택에 오른다
        , _listWindow{}
        , _selectedMode{ 0 }
    {
    }

    bool MatchRulePanel::tryGetCapacity( float32& outValue ) const
    {
        const MatchModeDef* pMode = findSelectedMode();
        if ( pMode == nullptr )
            return false;
        outValue = static_cast<float32>( pMode->computeMatchCapacity() );
        return true;
    }

    bool MatchRulePanel::tryGetFinalWindow( float32& outValue ) const
    {
        const MatchModeDef* pMode = findSelectedMode();
        if ( pMode == nullptr )
            return false;
        outValue = static_cast<float32>( pMode->computeRatingWindow( pMode->_maxWait ) );
        return true;
    }

    void MatchRulePanel::drawCatalogList()
    {
        if ( const ScopedEditorChild listScope = EditorWidgets::beginChild( "##matchRuleList", EditorSize{ EditorWidth::inherit(), EditorHeight::fillLeaving( ImGui::GetFrameHeightWithSpacing() ) } ) )
        {
            for ( uint32 mode = 0; mode < getModeCount(); ++mode )
            {
                const ScopedEditorID modeID( static_cast<int32>( mode ) );
                const string&        id = _model.getCatalog().getModes()[mode]._modeID;
                if ( EditorWidgets::drawSelectable( { id.c_str(), _selectedMode == mode } ) )
                    _selectedMode = mode;
                EditorAutomationTags::recordFormat( "matchRule.item.%#", id ); // 시나리오가 모드를 고른다(editor/match_rule_edit)
            }
        }
        const ScopedEditorChrome disabledScope = EditorChrome::beginDisabled( hasFile() == false || _model.isRuntimeLoaded() == false );
        const bool               bAdd          = EditorWidgets::drawButton( { EditorButtonType::Text, SW_LOCKEY( "EdMatchRule", "AddMode" ) } );
        EditorAutomationTags::record( "matchRule.addMode" );
        if ( bAdd == false )
            return;
        const bool bAdded = _model.addMode();
        reportEdit( bAdded );
        if ( bAdded )
            _selectedMode = getModeCount() - 1;
    }

    void MatchRulePanel::drawCatalogEditor()
    {
        if ( drawLoadFailure() )
            return;
        const MatchModeDef* pMode = findSelectedMode();
        if ( pMode == nullptr )
        {
            EditorWidgets::drawEmptyHint( SW_LOCKEY( "EdMatchRule", "PickModeHint" ) );
            return;
        }
        ImGui::TextUnformatted( pMode->_modeID.c_str() );
        const bool bRemove = EditorWidgets::drawInlineButton( { EditorButtonType::Text, SW_LOCKEY( "EdPlugin", "Remove" ) } );
        EditorAutomationTags::record( "matchRule.removeMode" );
        drawFieldRows( "mode", _model.getModeElements()[_selectedMode], *MatchModeDef::StaticType(), pMode );
        drawSummary( *pMode );
        if ( bRemove == false )
            return;
        // 다 그린 뒤에 뺀다 — 명령이 런타임 사본을 다시 지어 pMode 가 낡는다
        const bool bRemoved = _model.removeMode( _selectedMode );
        reportEdit( bRemoved );
        if ( bRemoved )
            _selectedMode = 0;
    }

    void MatchRulePanel::drawSummary( const MatchModeDef& mode )
    {
        ImGui::SeparatorText( SW_LOCKEY( "EdMatchRule", "Summary" ) );
        ImGui::Text( "%s: %d (%d x %d)", SW_LOCKEY( "EdMatchRule", "Capacity" ), mode.computeMatchCapacity(), mode._teamCount, mode._teamSize );
        ImGui::Text( "%s: %.0f s", SW_LOCKEY( "EdMatchRule", "RegionRelax" ), mode._regionRelax.toSeconds() );
        if ( mode._ratingStat.empty() )
        {
            EditorWidgets::drawEmptyHint( SW_LOCKEY( "EdMatchRule", "NoRatingHint" ) ); // 모두 같은 실력이라 범위가 매칭을 가르지 않는다
            return;
        }
        _model.collectRatingWindows( _selectedMode, _listWindow );
        ImGui::TextUnformatted( SW_LOCKEY( "EdMatchRule", "RatingWindow" ) );
        StringBuilder<constant::buffer::kMax64> overlay;
        overlay.appendFormat( "%# ~ %# / %# s", mode._baseRatingWindow, mode.computeRatingWindow( mode._maxWait ), static_cast<int64>( mode._maxWait.toSeconds() ) );
        const float32 top = MathUtil::max( 1.0f, static_cast<float32>( mode._maxRatingWindow ) );
        EditorWidgets::plotLines( "##matchRuleWindow", _listWindow.data(), static_cast<int32>( _listWindow.size() ), 0, overlay.c_str(), 0.0f, top,
                                  EditorSize{ EditorWidth::fill(), EditorHeight::lines( kGraphLines ) } );
    }
} // namespace sw::editor
