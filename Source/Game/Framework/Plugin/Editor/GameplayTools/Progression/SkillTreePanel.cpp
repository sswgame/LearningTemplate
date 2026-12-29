/**
 * @file SkillTreePanel.cpp
 * @brief 스킬 트리 편집 창입니다. 스킬 트리 카탈로그(`*.skilltrees.xml`)의 선행 관계를 노드 그래프로 보이고 핀을 끌어 잇고, 고른 스킬의 비용 · 레벨 · 층 · 어빌리티를 고칩니다.
 * @details 카탈로그 편집기의 표로는 선행이 글(`basic:2,stance`)이라 갈래와 깊이가 보이지 않는다. 열은 선행 깊이다(게임 화면이 연결선 들여쓰기에 쓰는 `SkillTreeDef::computeDepth` 와 같은 값).
 *          목록 · 그래프 · 고르기는 틀(`CatalogGraphPanel`)이, 행과 편집 명령은 `SkillTreeEditModel`(Model/, ImGui 없음)이 든다. 이 파일은 스킬의 칸을 그리고 그래프의 요청을 명령으로 옮긴다.
 */
#include "pch.h"

#include "Core/Base/Constants.h"
#include "Core/Base/TypeAliases.h"
#include "Core/String/StringBuilder.h"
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

#include "Game/Framework/Plugin/Editor/GameplayTools/Progression/Model/SkillTreeEditModel.h"

#include <imgui.h>

namespace sw::editor
{
    /**
     * @class SkillTreePanel
     * @brief 파일 머리말 참고.
     */
    class SkillTreePanel final : public CatalogGraphPanel
    {
    private:
        static constexpr EditorPanelSize kInitialSize = EditorPanelSize::ofText( 140.0f, 44.0f ); ///< 떠 있는 창으로 처음 열 때의 크기(글자 칸 · 줄)
        static constexpr float32         kListColumns = 28.0f;                                    ///< 스킬 목록 폭(글자 칸 수)
        static constexpr float32         kTextColumns = 32.0f;                                    ///< 글 · 수 칸의 폭(글자 칸 수)

    public:
        /** @brief 패널 id 입니다. 등록(`SW_EDITOR_PANEL`)과 조회가 모두 이 상수에서 온다. */
        static constexpr const utf8* kPanelID = "skill_tree";

        SkillTreePanel();

        const utf8* getPanelTitle() const override { return "Skill Tree Editor"; }

        /** @brief 고른 트리의 스킬 수입니다(감시 값 `Editor.SkillTreeSkillCount`). */
        uint32 getSkillCount() const { return getSelectedEntry() < getEntryCount() ? getNodeCount( getSelectedEntry() ) : 0; }
        /** @brief 고른 스킬의 선행 수입니다(감시 값 `Editor.SkillTreeRequirementCount`). 고른 스킬이 없으면 false 입니다. */
        [[nodiscard]] bool tryGetRequirementCount( int32& outValue ) const;
        /** @brief 고른 스킬의 선행 깊이입니다(감시 값 `Editor.SkillTreeDepth`). 고른 스킬이 없으면 false 입니다. */
        [[nodiscard]] bool tryGetDepth( int32& outValue ) const;
        /** @brief 고른 스킬의 최대 랭크입니다(감시 값 `Editor.SkillTreeMaxRank`). 고른 스킬이 없으면 false 입니다. */
        [[nodiscard]] bool tryGetMaxRank( int32& outValue ) const;

    protected:
        CatalogDomainEditModel&       editDomainModel() override { return _model; }
        const CatalogDomainEditModel& getDomainModel() const override { return _model; }
        const utf8*                   getNoFileHint() const override { return SW_LOCKEY( "EdSkillTree", "NoFileHint" ); }

        uint32        getEntryCount() const override { return static_cast<uint32>( _model.getTreeRows().size() ); }
        const string& getEntryID( uint32 entry ) const override { return _model.getTreeRows()[entry]._id; }
        uint32        getNodeCount( uint32 entry ) const override { return static_cast<uint32>( _model.getTreeRows()[entry]._listSkill.size() ); }
        const string& getNodeID( uint32 entry, uint32 node ) const override { return _model.getTreeRows()[entry]._listSkill[node]._id; }
        void          collectGraph( uint32 entry, vector<CatalogGraphNode>& outListNode, vector<CatalogGraphLink>& outListLink ) const override;
        const utf8*   getAddNodeLabel() const override { return SW_LOCKEY( "EdSkillTree", "AddSkill" ); }
        const utf8*   getSelectHint() const override { return SW_LOCKEY( "EdSkillTree", "PickSkillHint" ); }
        const utf8*   getPickHint() const override { return SW_LOCKEY( "EdSkillTree", "AddRequirementHint" ); }

        [[nodiscard]] optional<uint32> addNode( uint32 entry ) override { return _model.addSkill( entry ); }
        [[nodiscard]] bool             removeNodes( uint32 entry, const vector<uint32>& listNode ) override { return _model.removeSkills( entry, listNode ); }
        // 연결은 선행에서 그것을 요구하는 스킬로 간다
        [[nodiscard]] bool addLink( uint32 entry, const CatalogGraphLink& link ) override { return _model.addRequirement( entry, link._toNode, link._fromNode ); }
        [[nodiscard]] bool removeLinks( uint32 entry, const vector<CatalogGraphLink>& listLink ) override;
        [[nodiscard]] bool addPickedLink( uint32 entry, uint32 node, uint32 /*output*/, uint32 picked ) override { return _model.addRequirement( entry, node, picked ); }
        void               drawNodeDetail( uint32 entry, uint32 node ) override;

    private:
        const SkillRow* findSelectedSkill() const { return _model.findSkill( getSelectedEntry(), getSelectedNode() ); }
        /** @brief 스킬의 글 · 수 칸입니다. 편집 명령을 불렀으면 false 입니다(남은 화면을 그리지 않는다). */
        [[nodiscard]] bool drawSkillValues( uint32 tree, uint32 skill );
        /** @brief 스킬의 선행과 랭크입니다. */
        void drawRequirements( uint32 tree, uint32 skill );

    private:
        SkillTreeEditModel _model;
    };

    SW_EDITOR_PANEL( SkillTreePanel, SkillTreePanel::kPanelID, EditorPanelCategory::Custom, Extension );
    SW_AUTOMATION_ANY_PANEL_WATCH( editorSkillTreeSkillCount, "Editor.SkillTreeSkillCount", "Skills of the tree selected in the Skill Tree Editor window", SkillTreePanel, &SkillTreePanel::getSkillCount, Simulation );
    SW_AUTOMATION_ANY_PANEL_WATCH( editorSkillTreeRequirementCount, "Editor.SkillTreeRequirementCount", "Prerequisites of the skill selected in the Skill Tree Editor window", SkillTreePanel, &SkillTreePanel::tryGetRequirementCount, Simulation );
    SW_AUTOMATION_ANY_PANEL_WATCH( editorSkillTreeDepth, "Editor.SkillTreeDepth", "Longest prerequisite chain of the skill selected in the Skill Tree Editor window", SkillTreePanel, &SkillTreePanel::tryGetDepth, Simulation );
    SW_AUTOMATION_ANY_PANEL_WATCH( editorSkillTreeMaxRank, "Editor.SkillTreeMaxRank", "Maximum rank of the skill selected in the Skill Tree Editor window", SkillTreePanel, &SkillTreePanel::tryGetMaxRank, Simulation );
    SW_AUTOMATION_ANY_PANEL_WATCH( editorSkillTreeValidation, "Editor.SkillTreeValidation", "CatalogValidationState name of the last game-loader check of the Skill Tree Editor window", SkillTreePanel, &SkillTreePanel::getValidationState, Simulation );

    SkillTreePanel::SkillTreePanel()
        : CatalogGraphPanel( CatalogPanelDesc{ kInitialSize, "skillTree", EditorWidth::columns( kListColumns ) }, "Skill" )
        , _model{ getDocumentCommandStack(), SW_DELEGATE_FUNCTION( CatalogDocument::InteractionDelegate, &EditorWidgets::getEditInteraction ) } // 기반이 먼저 섰다 — 편집이 이 창의 문서 스택에 오른다
    {
    }

    bool SkillTreePanel::tryGetRequirementCount( int32& outValue ) const
    {
        const SkillRow* pSkill = findSelectedSkill();
        if ( pSkill == nullptr )
            return false;
        outValue = static_cast<int32>( pSkill->_listRequirement.size() );
        return true;
    }

    bool SkillTreePanel::tryGetDepth( int32& outValue ) const
    {
        const SkillRow* pSkill = findSelectedSkill();
        if ( pSkill == nullptr )
            return false;
        outValue = pSkill->_depth;
        return true;
    }

    bool SkillTreePanel::tryGetMaxRank( int32& outValue ) const
    {
        const SkillRow* pSkill = findSelectedSkill();
        if ( pSkill == nullptr )
            return false;
        outValue = pSkill->_maxRank;
        return true;
    }

    void SkillTreePanel::collectGraph( uint32 entry, vector<CatalogGraphNode>& outListNode, vector<CatalogGraphLink>& outListLink ) const
    {
        const vector<SkillRow>& listSkill = _model.getTreeRows()[entry]._listSkill;
        for ( uint32 skill = 0; skill < static_cast<uint32>( listSkill.size() ); ++skill )
        {
            const SkillRow&  row = listSkill[skill];
            CatalogGraphNode node;
            node._title  = row._name.empty() ? row._id : row._name;
            node._column = row._depth;
            // 데이터 철자 그대로 보인다(칸 이름표와 같다). 배타 그룹은 하나만 배우는 갈림길이다.
            fixed_string<constant::buffer::kMax64> cost;
            formatstring( cost, "maxRank %#  cost %#", row._maxRank, row._cost );
            node._listNote.push_back( cost.c_str() );
            if ( row._group.empty() == false )
            {
                StringBuilder<constant::buffer::kMax128> group;
                group.appendFormat( "group %#", row._group );
                node._listNote.push_back( group.toString() );
            }
            node._listOutput.push_back( string{} );
            outListNode.push_back( std::move( node ) );
            for ( const SkillRequirementRow& requirement : row._listRequirement )
            {
                outListLink.push_back( CatalogGraphLink{ requirement._skill, 0, skill } );
            }
        }
    }

    bool SkillTreePanel::removeLinks( uint32 entry, const vector<CatalogGraphLink>& listLink )
    {
        vector<SkillRequirementLink> listRequirement;
        for ( const CatalogGraphLink& link : listLink )
        {
            listRequirement.push_back( SkillRequirementLink{ link._toNode, link._fromNode } );
        }
        return _model.removeRequirements( entry, listRequirement );
    }

    void SkillTreePanel::drawNodeDetail( uint32 entry, uint32 node )
    {
        if ( EditorWidgets::drawButton( { EditorButtonType::Text, SW_LOCKEY( "EdSkillTree", "AddRequirement" ) } ) )
            beginPick( 0 );
        EditorAutomationTags::record( "skillTree.addRequirement" );
        if ( drawSkillValues( entry, node ) )
            drawRequirements( entry, node );
    }

    bool SkillTreePanel::drawSkillValues( uint32 tree, uint32 skill )
    {
        // 이름표는 데이터 철자라 번역하지 않는다. Enter 로 확정한다 — 치는 동안의 값(빈 칸 · 0)을 로더에 넘기지 않는다.
        struct TextField
        {
            string        _attribute;
            const string& _value;
        };
        const SkillRow& row       = *_model.findSkill( tree, skill );
        const TextField arrText[] = {
            {   XMLFields::getFieldAttributeName( &SkillDef::_name ),    row._name},
            {  XMLFields::getFieldAttributeName( &SkillDef::_group ),   row._group},
            {XMLFields::getFieldAttributeName( &SkillDef::_ability ), row._ability},
        };
        for ( const TextField& field : arrText )
        {
            const ScopedEditorID idScope( field._attribute.c_str() );
            string               value = field._value;
            EditorWidgets::drawPropertyRowLabel( field._attribute.c_str() );
            EditorChrome::setNextItemWidthColumns( kTextColumns );
            if ( EditorWidgets::inputText( SW_WIDGET_ID( "##skillText" ), value, ImGuiInputTextFlags_EnterReturnsTrue ) && value != field._value )
            {
                reportEdit( _model.setSkillText( tree, skill, field._attribute, value ) );
                return false;
            }
        }
        struct IntegerField
        {
            string      _attribute;
            const utf8* _pMark; ///< 시나리오가 누를 표식. 없으면 nullptr
            int32       _value;
        };
        const IntegerField arrInteger[] = {
            {      XMLFields::getFieldAttributeName( &SkillDef::_maxRank ), "skillTree.maxRank",       row._maxRank},
            {         XMLFields::getFieldAttributeName( &SkillDef::_cost ),             nullptr,          row._cost},
            {XMLFields::getFieldAttributeName( &SkillDef::_requiredLevel ),             nullptr, row._requiredLevel},
            {XMLFields::getFieldAttributeName( &SkillDef::_requiredSpent ),             nullptr, row._requiredSpent},
        };
        for ( const IntegerField& field : arrInteger )
        {
            const ScopedEditorID idScope( field._attribute.c_str() );
            int32                value = field._value;
            EditorWidgets::drawPropertyRowLabel( field._attribute.c_str() );
            EditorChrome::setNextItemWidthColumns( kTextColumns );
            const bool bEntered = EditorWidgets::inputInt( SW_WIDGET_ID( "##skillInteger" ), &value, 1, EditorWidgets::kImGuiDefaultIntStepFast, ImGuiInputTextFlags_EnterReturnsTrue, field._pMark );
            if ( bEntered && value != field._value )
            {
                reportEdit( _model.setSkillInteger( tree, skill, field._attribute, value ) );
                return false;
            }
        }
        return true;
    }

    void SkillTreePanel::drawRequirements( uint32 tree, uint32 skill )
    {
        ImGui::SeparatorText( SW_LOCKEY( "EdSkillTree", "Requirements" ) );
        const SkillRow& row = *_model.findSkill( tree, skill );
        if ( row._listRequirement.empty() )
        {
            EditorWidgets::drawEmptyHint( SW_LOCKEY( "EdSkillTree", "NoRequirementHint" ) );
            return;
        }
        for ( const SkillRequirementRow& requirement : row._listRequirement )
        {
            const string&        requiredID = getNodeID( tree, requirement._skill );
            const ScopedEditorID idScope( requiredID.c_str() );
            int32                rank = requirement._rank;
            EditorWidgets::drawPropertyRowLabel( requiredID.c_str() );
            EditorChrome::setNextItemWidthColumns( kTextColumns );
            const bool bEntered = EditorWidgets::inputInt( SW_WIDGET_ID( "##requirementRank" ), &rank, 1, EditorWidgets::kImGuiDefaultIntStepFast, ImGuiInputTextFlags_EnterReturnsTrue );
            const bool bRemove  = EditorWidgets::drawInlineButton( { EditorButtonType::Text, SW_LOCKEY( "EdPlugin", "Remove" ) } );
            EditorAutomationTags::recordFormat( "skillTree.removeRequirement.%#", requiredID );
            if ( bRemove )
            {
                reportEdit( _model.removeRequirements( tree, {
                                                                 SkillRequirementLink{ skill, requirement._skill }
                } ) );
                return;
            }
            if ( bEntered && rank != requirement._rank )
            {
                reportEdit( _model.setRequirementRank( tree, skill, requirement._skill, rank ) );
                return;
            }
        }
    }
} // namespace sw::editor
