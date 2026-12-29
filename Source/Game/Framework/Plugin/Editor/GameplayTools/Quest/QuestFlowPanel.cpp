/**
 * @file QuestFlowPanel.cpp
 * @brief 퀘스트 흐름 편집 창입니다. 퀘스트 카탈로그(`*.quests.xml`)의 단계를 노드로, 다음 단계와 선택지를 연결로 보이고 핀을 끌어 잇습니다.
 * @details 카탈로그 편집기의 표로는 `next` 가 글이라 갈래 · 되돌아가는 흐름 · 닿지 못하는 단계가 보이지 않는다. 대화 그래프 창이 대사에 하는 일을 퀘스트에 한다(언리얼 · 유니티의 퀘스트 도구도 단계 그래프다).
 *          목록 · 그래프 · 고르기는 틀(`CatalogGraphPanel`)이, 행과 편집 명령은 `QuestFlowEditModel`(Model/, ImGui 없음)이 든다. 이 파일은 단계의 칸을 그리고 그래프의 요청을 명령으로 옮긴다.
 *          노드의 나가는 핀은 차례로 다음 단계 · 선택지들 · 새 선택지다. 끝 단계(완료 · 실패)에는 새로 잇는 핀을 두지 않는다.
 */
#include "pch.h"

#include "Core/Base/Constants.h"
#include "Core/Base/TypeAliases.h"
#include "Core/String/fixed_string.h"

#include "Dev/Engine/Diagnostics/Automation/AutomationWatchRegistration.h"

#include "Editor/Panels/Asset/Catalog/CatalogGraphPanel.h"
#include "Editor/Shell/GUI/EditorChrome.h"
#include "Editor/Shell/GUI/Panel/EditorPanelCollectionSubsystem.h"
#include "Editor/Shell/GUI/Panel/EditorPanelWatch.h"
#include "Editor/Shell/Input/EditorAutomationInput.h"
#include "Editor/Shell/Widget/EditorWidgets.h"

#include "Engine/Data/Serialization/XML/XMLFields.h"
#include "Engine/Text/Localization/LocalizedText.h"

#include "Game/Framework/Plugin/Editor/GameplayTools/Quest/Model/QuestFlowEditModel.h"

#include <imgui.h>

namespace sw::editor
{
    /**
     * @class QuestFlowPanel
     * @brief 파일 머리말 참고.
     */
    class QuestFlowPanel final : public CatalogGraphPanel
    {
    private:
        static constexpr EditorTextExtent kInitialSize      = EditorTextExtent::ofText( 140.0f, 44.0f ); ///< 떠 있는 창으로 처음 열 때의 크기(글자 칸 · 줄)
        static constexpr float32          kListColumns      = 28.0f;                                     ///< 단계 목록 폭(글자 칸 수)
        static constexpr float32          kTextColumns      = 48.0f;                                     ///< 글 · 수 칸의 폭(글자 칸 수)
        static constexpr int32            kTimeDecimalCount = 1;                                         ///< 제한 시간 칸이 보이는 소수 자리(`%.1f`)
        static constexpr uint32           kNextOutput       = 0;                                         ///< 나가는 핀 0 번은 다음 단계, 그 뒤가 선택지, 마지막이 새 선택지다

    public:
        /** @brief 패널 id 입니다. 등록(`SW_EDITOR_PANEL`)과 조회가 모두 이 상수에서 온다. */
        static constexpr const utf8* kPanelID = "quest_flow";

        QuestFlowPanel();

        const utf8* getPanelTitle() const override { return "Quest Flow Editor"; }

        /** @brief 고른 퀘스트의 단계 수입니다(감시 값 `Editor.QuestFlowStageCount`). */
        uint32 getStageCount() const { return getSelectedEntry() < getEntryCount() ? getNodeCount( getSelectedEntry() ) : 0; }
        /** @brief 고른 단계의 선택지 수입니다(감시 값 `Editor.QuestFlowBranchCount`). 고른 단계가 없으면 false 입니다. */
        [[nodiscard]] bool tryGetBranchCount( int32& outValue ) const;
        /** @brief 첫 단계에서 고른 단계까지의 걸음 수입니다(감시 값 `Editor.QuestFlowDepth`). 고른 단계가 없으면 false 입니다. */
        [[nodiscard]] bool tryGetDepth( int32& outValue ) const;
        /** @brief 고른 단계에 첫 단계에서 닿는가입니다(감시 값 `Editor.QuestFlowReachable`). 고른 단계가 없으면 false 를 돌려줍니다. */
        [[nodiscard]] bool tryGetReachable( bool& outbValue ) const;

    protected:
        CatalogDomainEditModel&       editDomainModel() override { return _model; }
        const CatalogDomainEditModel& getDomainModel() const override { return _model; }
        const utf8*                   getNoFileHint() const override { return SW_LOCKEY( "EdQuestFlow", "NoFileHint" ); }

        uint32        getEntryCount() const override { return static_cast<uint32>( _model.getQuestRows().size() ); }
        const string& getEntryID( uint32 entry ) const override { return _model.getQuestRows()[entry]._id; }
        uint32        getNodeCount( uint32 entry ) const override { return static_cast<uint32>( _model.getQuestRows()[entry]._listStage.size() ); }
        const string& getNodeID( uint32 entry, uint32 node ) const override { return _model.getQuestRows()[entry]._listStage[node]._id; }
        void          collectGraph( uint32 entry, vector<CatalogGraphNode>& outListNode, vector<CatalogGraphLink>& outListLink ) const override;
        const utf8*   getAddNodeLabel() const override { return SW_LOCKEY( "EdQuestFlow", "AddStage" ); }
        const utf8*   getSelectHint() const override { return SW_LOCKEY( "EdQuestFlow", "PickStageHint" ); }
        const utf8*   getPickHint() const override { return SW_LOCKEY( "EdQuestFlow", "PickNextHint" ); }

        [[nodiscard]] optional<uint32> addNode( uint32 entry ) override { return _model.addStage( entry ); }
        [[nodiscard]] bool             removeNodes( uint32 entry, const vector<uint32>& listNode ) override { return _model.removeStages( entry, listNode ); }
        [[nodiscard]] bool             addLink( uint32 entry, const CatalogGraphLink& link ) override;
        [[nodiscard]] bool             removeLinks( uint32 entry, const vector<CatalogGraphLink>& listLink ) override;
        [[nodiscard]] bool             addPickedLink( uint32 entry, uint32 node, uint32 output, uint32 picked ) override { return addLink( entry, CatalogGraphLink{ node, output, picked } ); }
        void                           drawNodeDetail( uint32 entry, uint32 node ) override;

    private:
        const QuestFlowEditModel::StageRow* findSelectedStage() const { return _model.findStage( getSelectedEntry(), getSelectedNode() ); }
        /** @brief 단계의 글 · 제한 시간 · 끝 표시입니다. 편집 명령을 불렀으면 false 입니다(남은 화면을 그리지 않는다). */
        [[nodiscard]] bool drawStageValues( uint32 quest, uint32 stage );
        /** @brief 단계의 선택지와 그 다음 단계입니다. */
        void drawBranchList( uint32 quest, uint32 stage );

    private:
        QuestFlowEditModel _model;
    };

    SW_EDITOR_PANEL( QuestFlowPanel, QuestFlowPanel::kPanelID, EditorPanelCategory::Custom, Extension );
    SW_AUTOMATION_ANY_PANEL_WATCH( editorQuestFlowStageCount, "Editor.QuestFlowStageCount", "Stages of the quest selected in the Quest Flow Editor window", QuestFlowPanel, &QuestFlowPanel::getStageCount, Simulation );
    SW_AUTOMATION_ANY_PANEL_WATCH( editorQuestFlowBranchCount, "Editor.QuestFlowBranchCount", "Choices of the stage selected in the Quest Flow Editor window", QuestFlowPanel, &QuestFlowPanel::tryGetBranchCount, Simulation );
    SW_AUTOMATION_ANY_PANEL_WATCH( editorQuestFlowDepth, "Editor.QuestFlowDepth", "Steps from the first stage to the stage selected in the Quest Flow Editor window", QuestFlowPanel, &QuestFlowPanel::tryGetDepth, Simulation );
    SW_AUTOMATION_ANY_PANEL_WATCH( editorQuestFlowReachable, "Editor.QuestFlowReachable", "1 when the first stage leads to the stage selected in the Quest Flow Editor window", QuestFlowPanel, &QuestFlowPanel::tryGetReachable, Simulation );
    SW_AUTOMATION_ANY_PANEL_WATCH( editorQuestFlowValidation, "Editor.QuestFlowValidation", "CatalogValidationState name of the last game-loader check of the Quest Flow Editor window", QuestFlowPanel, &QuestFlowPanel::getValidationState, Simulation );

    QuestFlowPanel::QuestFlowPanel()
        : CatalogGraphPanel( CatalogPanelDesc{ kInitialSize, "questFlow", EditorWidth::columns( kListColumns ) }, "Stage" )
        , _model{ getDocumentCommandStack(), SW_DELEGATE_FUNCTION( CatalogDocument::InteractionDelegate, &EditorWidgets::getEditInteraction ) } // 기반이 먼저 섰다 — 편집이 이 창의 문서 스택에 오른다
    {
    }

    bool QuestFlowPanel::tryGetBranchCount( int32& outValue ) const
    {
        const QuestFlowEditModel::StageRow* pStage = findSelectedStage();
        if ( pStage == nullptr )
            return false;
        outValue = static_cast<int32>( pStage->_listBranch.size() );
        return true;
    }

    bool QuestFlowPanel::tryGetDepth( int32& outValue ) const
    {
        const QuestFlowEditModel::StageRow* pStage = findSelectedStage();
        if ( pStage == nullptr )
            return false;
        outValue = pStage->_depth;
        return true;
    }

    bool QuestFlowPanel::tryGetReachable( bool& outbValue ) const
    {
        const QuestFlowEditModel::StageRow* pStage = findSelectedStage();
        if ( pStage == nullptr )
            return false;
        outbValue = pStage->_bReachable;
        return true;
    }

    void QuestFlowPanel::collectGraph( uint32 entry, vector<CatalogGraphNode>& outListNode, vector<CatalogGraphLink>& outListLink ) const
    {
        const vector<QuestFlowEditModel::StageRow>& listStage = _model.getQuestRows()[entry]._listStage;
        for ( uint32 stage = 0; stage < static_cast<uint32>( listStage.size() ); ++stage )
        {
            const QuestFlowEditModel::StageRow& row = listStage[stage];
            CatalogGraphNode                    node;
            node._title    = row._id;
            node._column   = row._depth;
            node._listNote = row._listObjective;
            // 표시는 데이터 철자 그대로 보인다(칸 이름표와 같다)
            if ( row._bComplete )
                node._listNote.push_back( "complete" );
            if ( row._bFail )
                node._listNote.push_back( "fail" );
            if ( row._bCheckpoint )
                node._listNote.push_back( "checkpoint" );
            if ( row._timeLimit > 0.0f )
            {
                fixed_string<constant::buffer::kMax32> timeText;
                formatstring( timeText, "time %#", row._timeLimit );
                node._listNote.push_back( timeText.c_str() );
            }
            if ( row._bReachable == false )
                node._listNote.push_back( SW_LOCKEY( "EdQuestFlow", "Unreachable" ) );
            const bool bEnd = row._bComplete || row._bFail;
            node._listOutput.push_back( "next" );
            for ( const QuestFlowEditModel::StageRow::BranchRow& branch : row._listBranch )
            {
                node._listOutput.push_back( branch._choice );
            }
            if ( bEnd == false )
                node._listOutput.push_back( SW_LOCKEY( "EdQuestFlow", "NewChoice" ) );
            else if ( row._next.has_value() == false && row._listBranch.empty() )
                node._listOutput.clear();
            outListNode.push_back( std::move( node ) );

            if ( row._next.has_value() )
                outListLink.push_back( CatalogGraphLink{ stage, kNextOutput, *row._next } );
            for ( uint32 branch = 0; branch < static_cast<uint32>( row._listBranch.size() ); ++branch )
            {
                if ( row._listBranch[branch]._next.has_value() )
                    outListLink.push_back( CatalogGraphLink{ stage, kNextOutput + 1 + branch, *row._listBranch[branch]._next } );
            }
        }
    }

    bool QuestFlowPanel::addLink( uint32 entry, const CatalogGraphLink& link )
    {
        const QuestFlowEditModel::StageRow* pStage = _model.findStage( entry, link._fromNode );
        if ( pStage == nullptr )
            return false;
        if ( link._fromOutput == kNextOutput )
            return _model.setNext( entry, link._fromNode, link._toNode );
        const uint32 branch = link._fromOutput - kNextOutput - 1;
        if ( branch < pStage->_listBranch.size() )
            return _model.setBranchNext( entry, link._fromNode, branch, link._toNode );
        return _model.addBranch( entry, link._fromNode, link._toNode );
    }

    bool QuestFlowPanel::removeLinks( uint32 entry, const vector<CatalogGraphLink>& listLink )
    {
        vector<QuestFlowEditModel::Link> listStageLink;
        for ( const CatalogGraphLink& link : listLink )
        {
            QuestFlowEditModel::Link stageLink;
            stageLink._stage = link._fromNode;
            if ( link._fromOutput != kNextOutput )
                stageLink._branch = link._fromOutput - kNextOutput - 1;
            listStageLink.push_back( stageLink );
        }
        return _model.removeLinks( entry, listStageLink );
    }

    void QuestFlowPanel::drawNodeDetail( uint32 entry, uint32 node )
    {
        if ( EditorWidgets::drawButton( { EditorButtonType::Text, SW_LOCKEY( "EdQuestFlow", "SetNext" ) } ) )
            beginPick( kNextOutput );
        EditorAutomationTags::record( "questFlow.setNext" );
        if ( EditorWidgets::drawInlineButton( { EditorButtonType::Text, SW_LOCKEY( "EdQuestFlow", "AddChoice" ) } ) )
            beginPick( kNextOutput + 1 + static_cast<uint32>( _model.findStage( entry, node )->_listBranch.size() ) );
        EditorAutomationTags::record( "questFlow.addChoice" );
        if ( drawStageValues( entry, node ) )
            drawBranchList( entry, node );
    }

    bool QuestFlowPanel::drawStageValues( uint32 quest, uint32 stage )
    {
        // 이름표는 데이터의 속성 이름이라 번역하지 않는다. 글 · 수는 Enter 로 확정한다.
        const QuestFlowEditModel::StageRow& row  = *_model.findStage( quest, stage );
        string                              text = row._text;
        EditorWidgets::drawPropertyRowLabel( XMLFields::getFieldAttributeName( &QuestStep::_text ).c_str() );
        EditorChrome::setNextItemWidthColumns( kTextColumns );
        if ( EditorWidgets::inputText( SW_WIDGET_ID( "##stageText" ), text, ImGuiInputTextFlags_EnterReturnsTrue ) && text != row._text )
        {
            reportEdit( _model.setStageText( quest, stage, text ) );
            return false;
        }
        float32 timeLimit = row._timeLimit;
        EditorWidgets::drawPropertyRowLabel( XMLFields::getFieldAttributeName( &QuestStep::_timeLimit ).c_str() );
        EditorChrome::setNextItemWidthColumns( kTextColumns );
        const bool bTimeEntered = EditorWidgets::inputFloat( SW_WIDGET_ID( "##stageTime" ), &timeLimit, 0.0f, 0.0f, "%.1f", ImGuiInputTextFlags_EnterReturnsTrue );
        if ( bTimeEntered && QuestFlowEditModel::isNewEntry( timeLimit, row._timeLimit, kTimeDecimalCount ) )
        {
            reportEdit( _model.setStageTimeLimit( quest, stage, timeLimit ) );
            return false;
        }
        bool bComplete = row._bComplete;
        EditorWidgets::drawPropertyRowLabel( XMLFields::getFieldAttributeName( &QuestStep::_bComplete ).c_str() );
        if ( EditorWidgets::drawToggle( { EditorToggleType::Checkbox, "##stageComplete", &bComplete } ) )
        {
            reportEdit( _model.setStageComplete( quest, stage, bComplete ) );
            return false;
        }
        bool bFail = row._bFail;
        EditorWidgets::drawPropertyRowLabel( XMLFields::getFieldAttributeName( &QuestStep::_bFail ).c_str() );
        if ( EditorWidgets::drawToggle( { EditorToggleType::Checkbox, "##stageFail", &bFail } ) )
        {
            reportEdit( _model.setStageFail( quest, stage, bFail ) );
            return false;
        }
        bool bCheckpoint = row._bCheckpoint;
        EditorWidgets::drawPropertyRowLabel( XMLFields::getFieldAttributeName( &QuestStep::_bCheckpoint ).c_str() );
        if ( EditorWidgets::drawToggle( { EditorToggleType::Checkbox, "##stageCheckpoint", &bCheckpoint } ) )
        {
            reportEdit( _model.setStageCheckpoint( quest, stage, bCheckpoint ) );
            return false;
        }
        return true;
    }

    void QuestFlowPanel::drawBranchList( uint32 quest, uint32 stage )
    {
        const QuestFlowEditModel::StageRow& row = *_model.findStage( quest, stage );
        if ( row._listBranch.empty() )
            return;
        ImGui::SeparatorText( SW_LOCKEY( "EdQuestFlow", "Choices" ) );
        for ( uint32 index = 0; index < static_cast<uint32>( row._listBranch.size() ); ++index )
        {
            const QuestFlowEditModel::StageRow::BranchRow& branch = row._listBranch[index];
            const ScopedEditorID                           idScope( static_cast<int32>( index ) );
            string                                         choice = branch._choice;
            EditorWidgets::drawPropertyRowLabel( branch._next.has_value() ? getNodeID( quest, *branch._next ).c_str() : "?" );
            EditorChrome::setNextItemWidthColumns( kTextColumns );
            const bool bEntered = EditorWidgets::inputText( SW_WIDGET_ID( "##branchChoice" ), choice, ImGuiInputTextFlags_EnterReturnsTrue );
            const bool bRemove  = EditorWidgets::drawInlineButton( { EditorButtonType::Text, SW_LOCKEY( "EdPlugin", "Remove" ) } );
            EditorAutomationTags::recordFormat( "questFlow.removeChoice.%#", index );
            if ( bRemove )
            {
                reportEdit( _model.removeLinks( quest, {
                                                           QuestFlowEditModel::Link{ stage, index }
                } ) );
                return;
            }
            if ( bEntered && choice != branch._choice )
            {
                reportEdit( _model.setBranchChoice( quest, stage, index, choice ) );
                return;
            }
        }
    }
} // namespace sw::editor
