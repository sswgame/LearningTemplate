/**
 * @file SkillTreePanel.cpp
 * @brief 스킬 트리 편집 창입니다. 스킬 트리 카탈로그(`*.skilltrees.xml`)의 선행 관계를 노드 그래프로 보이고 핀을 끌어 잇고, 고른 스킬의 비용 · 레벨 · 층 · 어빌리티를 고칩니다.
 * @details 카탈로그 편집기의 표로는 선행이 글(`basic:2,stance`)이라 갈래와 깊이가 보이지 않는다. 노드 자리는 데이터에 없으므로 선행 깊이로 배치한다(게임 화면이 연결선 들여쓰기에 쓰는 `SkillTreeDef::computeDepth` 와 같은 값).
 *          문서 · 되돌리기 · 저장 · 검증은 틀(`CatalogDomainPanel`)이, 캔버스는 `EditorNodeGraph` 가, 행과 편집 명령은 `SkillTreeEditModel`(Model/, ImGui 없음)이 든다.
 *          캔버스 안에서 받은 요청(잇기 · 지우기 · 더하기)은 모아 두고 캔버스를 닫은 뒤 명령으로 넘긴다 — 명령이 행을 다시 짓는다.
 */
#include "pch.h"

#include "Core/Algorithm/ContainerUtil.h"
#include "Core/Algorithm/VectorUtil.h"
#include "Core/Base/Constants.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/unordered_set.h"

#include "Dev/Engine/Diagnostics/Automation/AutomationWatchRegistration.h"

#include "Editor/Common/GUI/EditorChrome.h"
#include "Editor/Common/GUI/Panel/EditorPanelCollectionSubsystem.h"
#include "Editor/Common/GUI/Panel/EditorPanelWatch.h"
#include "Editor/Common/GUI/Theme/EditorThemeUtil.h"
#include "Editor/Common/Input/EditorAutomationInput.h"
#include "Editor/Common/Widgets/EditorNodeGraph.h"
#include "Editor/Common/Widgets/EditorNodeGraphID.h"
#include "Editor/Common/Widgets/EditorWidgets.h"
#include "Editor/Panels/Catalog/CatalogDomainPanel.h"

#include "Engine/Text/Localization/LocalizedText.h"

#include "Game/Framework/Plugin/Editor/GameplayTools/Progression/Model/SkillTreeEditModel.h"

#include <imgui.h>
#include <imgui-node-editor/imgui_node_editor.h>

namespace ed = ax::NodeEditor;

namespace sw::editor
{
    /**
     * @class SkillTreePanel
     * @brief 파일 머리말 참고.
     */
    class SkillTreePanel final : public CatalogDomainPanel
    {
    private:
        static constexpr EditorPanelSize kInitialSize   = EditorPanelSize::ofText( 140.0f, 44.0f ); ///< 떠 있는 창으로 처음 열 때의 크기(글자 칸 · 줄)
        static constexpr float32         kListColumns   = 28.0f;                                    ///< 스킬 목록 폭(글자 칸 수)
        static constexpr float32         kCanvasLines   = 18.0f;                                    ///< 그래프 높이(줄 수)
        static constexpr float32         kTextColumns   = 32.0f;                                    ///< 글 · 수 칸의 폭(글자 칸 수)
        static constexpr float32         kColumnSpacing = 240.0f;                                   ///< 깊이마다 오른쪽으로 벌리는 간격(캔버스 좌표)
        static constexpr float32         kRowSpacing    = 90.0f;                                    ///< 같은 깊이의 스킬마다 아래로 벌리는 간격(캔버스 좌표)

        /** @brief 이번 프레임에 그린 선행 연결선 하나입니다(링크 id = 목록 번호 + 1). */
        struct DrawnLink
        {
            uint32 _skill{ 0 };
            uint32 _requirement{ 0 }; ///< 그 스킬의 선행 번호
        };

    public:
        /** @brief 패널 id 입니다. 등록(`SW_EDITOR_PANEL`)과 조회가 모두 이 상수에서 온다. */
        static constexpr const utf8* kPanelID = "skill_tree";

        SkillTreePanel();

        const utf8* getPanelTitle() const override { return "Skill Tree Editor"; }
        void        shutdown() override;

        /** @brief 고른 트리의 스킬 수입니다(감시 값 `Editor.SkillTreeSkillCount`). */
        uint32 getSkillCount() const;
        /** @brief 고른 스킬의 선행 수입니다(감시 값 `Editor.SkillTreeRequirementCount`). 고른 스킬이 없으면 false 입니다. */
        [[nodiscard]] bool tryGetRequirementCount( int32& outValue ) const;
        /** @brief 고른 스킬의 선행 깊이입니다(감시 값 `Editor.SkillTreeDepth`). 고른 스킬이 없으면 false 입니다. */
        [[nodiscard]] bool tryGetDepth( int32& outValue ) const;
        /** @brief 고른 스킬의 최대 랭크입니다(감시 값 `Editor.SkillTreeMaxRank`). 고른 스킬이 없으면 false 입니다. */
        [[nodiscard]] bool tryGetMaxRank( int32& outValue ) const;

    protected:
        CatalogDomainEditModel&       editDomainModel() override { return _model; }
        const CatalogDomainEditModel& getDomainModel() const override { return _model; }
        void                          onDomainDocumentLoaded() override;
        void                          drawCatalogList() override;
        void                          drawCatalogEditor() override;
        const utf8*                   getNoFileHint() const override { return SW_LOCKEY( "EdSkillTree", "NoFileHint" ); }

    private:
        static uint32 toNodeID( uint32 skill ) { return skill + 1; }
        static uint32 toInputPin( uint32 skill ) { return toNodeID( skill ) * 2; }
        static uint32 toOutputPin( uint32 skill ) { return toNodeID( skill ) * 2 + 1; }
        static uint32 toSkill( uint32 pinID ) { return pinID / 2 - 1; }

        const SkillRow* findSelectedSkill() const { return _model.findSkill( _selectedTree, _selectedSkill ); }
        /** @brief 트리 @p tree 의 첫 스킬을 고르고 그래프를 그 트리에 맞춥니다. */
        void selectTree( uint32 tree );
        /** @brief 스킬을 고릅니다. 선행을 고르는 중이면 고른 스킬의 선행으로 더하고 고르기는 그대로 둡니다. */
        void pressSkill( uint32 skill );
        void addSkill();
        void removeSkill( uint32 skill );

        void drawGraph();
        /** @brief 노드와 연결선을 그립니다. 자리는 프레임마다 선행 깊이로 다시 놓는다(되돌리기 · 편집 어느 길로 바뀌어도 따라간다). */
        void        drawNodes( const SkillTreeRow& tree );
        bool        tryGetGraphPin( uint32 pinID, EditorGraphPinInfo& outInfo ) const;
        static void collectAddKinds( vector<EditorGraphNodeKind>& outListKind );
        /** @brief 고른 스킬의 칸과 잇기 · 빼기 단추입니다. 편집 명령을 불렀으면 false 입니다(남은 화면을 그리지 않는다). */
        [[nodiscard]] bool drawSkillDetail();
        /** @brief 고른 스킬의 선행과 랭크입니다. */
        void drawRequirements();

    private:
        SkillTreeEditModel _model;
        EditorNodeGraph    _nodeGraph;
        vector<DrawnLink>  _listDrawnLink;
        uint32             _selectedTree;
        uint32             _selectedSkill;      ///< 고른 스킬 번호. 스킬 수 이상이면 고른 스킬이 없다
        uint8              _bSelectPending : 1; ///< 다음 캔버스에서 고른 스킬의 노드를 고른다
        uint8              _bPicking       : 1; ///< 선행을 고르는 중 — 다음에 누른 스킬이 선행이다
    };

    SW_EDITOR_PANEL( SkillTreePanel, SkillTreePanel::kPanelID, EditorPanelCategory::Custom, Extension );
    SW_AUTOMATION_ANY_PANEL_WATCH( editorSkillTreeSkillCount, "Editor.SkillTreeSkillCount", "Skills of the tree selected in the Skill Tree Editor window", SkillTreePanel, &SkillTreePanel::getSkillCount, Simulation );
    SW_AUTOMATION_ANY_PANEL_WATCH( editorSkillTreeRequirementCount, "Editor.SkillTreeRequirementCount", "Prerequisites of the skill selected in the Skill Tree Editor window", SkillTreePanel, &SkillTreePanel::tryGetRequirementCount, Simulation );
    SW_AUTOMATION_ANY_PANEL_WATCH( editorSkillTreeDepth, "Editor.SkillTreeDepth", "Longest prerequisite chain of the skill selected in the Skill Tree Editor window", SkillTreePanel, &SkillTreePanel::tryGetDepth, Simulation );
    SW_AUTOMATION_ANY_PANEL_WATCH( editorSkillTreeMaxRank, "Editor.SkillTreeMaxRank", "Maximum rank of the skill selected in the Skill Tree Editor window", SkillTreePanel, &SkillTreePanel::tryGetMaxRank, Simulation );
    SW_AUTOMATION_ANY_PANEL_WATCH( editorSkillTreeValidation, "Editor.SkillTreeValidation", "CatalogValidationState name of the last game-loader check of the Skill Tree Editor window", SkillTreePanel, &SkillTreePanel::getValidationState, Simulation );

    SkillTreePanel::SkillTreePanel()
        : CatalogDomainPanel( CatalogPanelDesc{ kInitialSize, "skillTree", EditorWidth::columns( kListColumns ) } )
        , _model{ getDocumentCommandStack(), SW_DELEGATE_FUNCTION( CatalogDocument::InteractionDelegate, &EditorWidgets::getEditInteraction ) } // 기반이 먼저 섰다 — 편집이 이 창의 문서 스택에 오른다
        , _nodeGraph{ &ed::SetCurrentEditor }
        , _listDrawnLink{}
        , _selectedTree{ 0 }
        , _selectedSkill{ 0 }
        , _bSelectPending{ SW_TRUE }
        , _bPicking{ SW_FALSE }
    {
        _nodeGraph.setPinTypeColors( { SW_THEME_COLOR( "Base", "Text" ) } ); // 선행 → 스킬 핀 하나
        _nodeGraph.setAutoLayout( true );
    }

    void SkillTreePanel::shutdown()
    {
        _nodeGraph.shutdown();
        CatalogDomainPanel::shutdown();
    }

    uint32 SkillTreePanel::getSkillCount() const
    {
        const vector<SkillTreeRow>& listTree = _model.getTreeRows();
        return _selectedTree < listTree.size() ? static_cast<uint32>( listTree[_selectedTree]._listSkill.size() ) : 0;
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

    void SkillTreePanel::onDomainDocumentLoaded()
    {
        selectTree( 0 );
    }

    void SkillTreePanel::selectTree( uint32 tree )
    {
        _selectedTree   = tree;
        _selectedSkill  = 0;
        _bSelectPending = SW_TRUE;
        _bPicking       = SW_FALSE;
        _nodeGraph.requestContentFit();
    }

    void SkillTreePanel::pressSkill( uint32 skill )
    {
        _bSelectPending = SW_TRUE; // 목록에서 눌렀든 캔버스에서 눌렀든 캔버스의 고름을 아래 결과에 맞춘다
        if ( _bPicking == SW_FALSE )
        {
            _selectedSkill = skill; // 보기만 바꾼다 — 기록하지 않는다
            return;
        }
        _bPicking = SW_FALSE;
        if ( skill != _selectedSkill ) // 자기를 누르면 고르기를 그만둔다
            reportEdit( _model.addRequirement( _selectedTree, _selectedSkill, skill ) );
    }

    void SkillTreePanel::addSkill()
    {
        const optional<uint32> added = _model.addSkill( _selectedTree );
        reportEdit( added.has_value() );
        if ( added.has_value() == false )
            return;
        _selectedSkill  = *added;
        _bSelectPending = SW_TRUE;
        _bPicking       = SW_FALSE;
        _nodeGraph.requestContentFit();
    }

    void SkillTreePanel::removeSkill( uint32 skill )
    {
        const bool bRemoved = _model.removeSkill( _selectedTree, skill );
        reportEdit( bRemoved );
        if ( bRemoved == false )
            return;
        _selectedSkill  = 0; // 번호가 밀렸다 — 첫 스킬을 고른다
        _bSelectPending = SW_TRUE;
        _bPicking       = SW_FALSE;
    }

    void SkillTreePanel::drawCatalogList()
    {
        const vector<SkillTreeRow>& listTree = _model.getTreeRows();
        const bool                  bHasTree = _selectedTree < listTree.size();
        optional<uint32>            pickedTree;
        EditorChrome::setNextItemWidthColumns( kListColumns );
        if ( const ScopedEditorMenu combo = EditorWidgets::beginCombo( "##skillTree.tree", bHasTree ? listTree[_selectedTree]._id.c_str() : "" ) )
        {
            for ( uint32 tree = 0; tree < static_cast<uint32>( listTree.size() ); ++tree )
            {
                if ( EditorWidgets::drawSelectable( { listTree[tree]._id.c_str(), tree == _selectedTree } ) )
                    pickedTree = tree;
                EditorAutomationTags::recordFormat( "skillTree.tree.%#", listTree[tree]._id );
            }
        }
        EditorAutomationTags::record( "skillTree.tree" );

        optional<uint32> pressed;
        if ( const ScopedEditorChild listScope = EditorWidgets::beginChild( "##skillList", EditorSize{ EditorWidth::inherit(), EditorHeight::fillLeaving( ImGui::GetFrameHeightWithSpacing() ) } ) )
        {
            for ( uint32 skill = 0; skill < getSkillCount(); ++skill )
            {
                const ScopedEditorID idScope( static_cast<int32>( skill ) );
                const string&        id = listTree[_selectedTree]._listSkill[skill]._id;
                if ( EditorWidgets::drawSelectable( { id.c_str(), skill == _selectedSkill } ) )
                    pressed = skill;
                EditorAutomationTags::recordFormat( "skillTree.skill.%#", id ); // 시나리오가 스킬을 고른다(editor/skill_tree_edit)
            }
        }
        if ( pickedTree.has_value() )
            selectTree( *pickedTree );
        else if ( pressed.has_value() )
            pressSkill( *pressed );
        const ScopedEditorChrome disabledScope = EditorChrome::beginDisabled( bHasTree == false );
        if ( EditorWidgets::drawButton( { EditorButtonKind::Text, SW_LOCKEY( "EdSkillTree", "AddSkill" ) } ) )
            addSkill();
        EditorAutomationTags::record( "skillTree.addSkill" );
    }

    void SkillTreePanel::drawCatalogEditor()
    {
        if ( drawLoadFailure() )
            return;
        // 편집 명령은 행을 다시 지어 주소를 바꾼다 — 구역마다 스킬을 번호로 다시 찾고, 명령을 부른 구역은 그 뒤에 행을 읽지 않는다.
        drawGraph();
        if ( findSelectedSkill() == nullptr )
        {
            EditorWidgets::drawEmptyHint( SW_LOCKEY( "EdSkillTree", "PickSkillHint" ) );
            return;
        }
        if ( drawSkillDetail() )
            drawRequirements();
    }

    void SkillTreePanel::drawGraph()
    {
        const vector<SkillTreeRow>& listTree = _model.getTreeRows();
        if ( _selectedTree >= listTree.size() )
            return;
        optional<uint32>   pressed;
        optional<uint32>   linkFrom;
        uint32             linkTo{ 0 };
        bool               bAdd{ false };
        EditorGraphRemoval removal;
        {
            EditorSectionDesc canvasDesc{};
            canvasDesc._pID                = "SkillTreeCanvasRegion";
            canvasDesc._childSize          = EditorSize{ EditorWidth::fill(), EditorHeight::lines( kCanvasLines ) };
            canvasDesc._flags              = EditorSectionFlags::NoScrollbar | EditorSectionFlags::NoScrollWithMouse;
            const ScopedEditorChild canvas = EditorChrome::beginSection( canvasDesc );
            // 노드 자리를 저장할 것이 없으므로 캔버스 상태 파일을 두지 않는다
            if ( _nodeGraph.beginCanvas( "SkillTreeCanvas", nullptr, "skillTree" ) == false )
                return;
            drawNodes( listTree[_selectedTree] );
            if ( _bSelectPending == SW_TRUE )
            {
                if ( findSelectedSkill() != nullptr )
                    ed::SelectNode( EditorNodeGraphID::toNodeID( toNodeID( _selectedSkill ) ), false );
                _bSelectPending = SW_FALSE;
            }

            uint32 fromPin{ 0 };
            uint32 toPin{ 0 };
            if ( _nodeGraph.queryNewLink( SW_DELEGATE_METHOD( Delegate<bool( uint32, EditorGraphPinInfo& )>, &SkillTreePanel::tryGetGraphPin, this ), fromPin, toPin ) )
            {
                linkFrom = toSkill( fromPin );
                linkTo   = toSkill( toPin );
            }
            // 핀을 빈 곳에 놓거나 빈 곳을 오른쪽 클릭하면 스킬을 더한다. 핀에서 끌었으면 새 스킬이 다음 프레임에 그 핀과 이어진다(`queryNewLink`).
            uint32 kindID{ 0 };
            float2 canvasPosition{};
            bAdd = _nodeGraph.drawAddNodePopup( SW_DELEGATE_FUNCTION( EditorNodeGraph::CollectNodeKindsDelegate, &SkillTreePanel::collectAddKinds ), kindID, canvasPosition );
            _nodeGraph.collectRemovals( removal );

            uint32     nodeID{ 0 };
            const bool bSelected = _nodeGraph.findSelectedNode( nodeID ) && nodeID <= getSkillCount();
            if ( bSelected && nodeID != toNodeID( _selectedSkill ) )
                pressed = nodeID - 1;
            _nodeGraph.finishCanvas( getSkillCount() );
        }

        if ( removal._listNodeID.empty() == false )
        {
            // 뒤 번호부터 뺀다 — 앞을 먼저 빼면 남은 번호가 밀린다. 노드에 딸린 연결선 지우기는 스킬 빼기가 함께 한다.
            VectorUtil::sort( removal._listNodeID, []( uint32 left, uint32 right )
            { return left > right; } );
            for ( const uint32 nodeID : removal._listNodeID )
            {
                removeSkill( nodeID - 1 );
            }
        }
        else if ( removal._listLinkID.empty() == false )
        {
            VectorUtil::sort( removal._listLinkID, []( uint32 left, uint32 right )
            { return left > right; } );
            for ( const uint32 linkID : removal._listLinkID )
            {
                const DrawnLink link = _listDrawnLink[linkID - 1];
                reportEdit( _model.removeRequirement( _selectedTree, link._skill, link._requirement ) );
            }
        }
        else if ( linkFrom.has_value() )
        {
            reportEdit( _model.addRequirement( _selectedTree, linkTo, *linkFrom ) );
        }
        else if ( bAdd )
        {
            addSkill();
        }
        else if ( pressed.has_value() )
        {
            pressSkill( *pressed );
        }
    }

    void SkillTreePanel::drawNodes( const SkillTreeRow& tree )
    {
        const uint32          skillCount = static_cast<uint32>( tree._listSkill.size() );
        unordered_set<uint32> uniqueRequired; // 나가는 핀에 연결이 있는 스킬
        for ( const SkillRow& row : tree._listSkill )
        {
            for ( const SkillRequirementRow& requirement : row._listRequirement )
            {
                uniqueRequired.insert( requirement._skill );
            }
        }
        _listDrawnLink.clear();
        for ( uint32 skill = 0; skill < skillCount; ++skill )
        {
            const SkillRow& row = tree._listSkill[skill];
            ed::SetNodePosition( EditorNodeGraphID::toNodeID( toNodeID( skill ) ), ImVec2{ static_cast<float32>( row._depth ) * kColumnSpacing, static_cast<float32>( row._slot ) * kRowSpacing } );
            _nodeGraph.beginNode( toNodeID( skill ) );
            _nodeGraph.beginPin( toInputPin( skill ), EditorPinKind::Input );
            _nodeGraph.drawPinIcon( 0, row._listRequirement.empty() == false );
            _nodeGraph.endPin();
            ImGui::SameLine();
            ImGui::TextUnformatted( row._name.empty() ? row._id.c_str() : row._name.c_str() );
            ImGui::SameLine();
            _nodeGraph.beginPin( toOutputPin( skill ), EditorPinKind::Output );
            _nodeGraph.drawPinIcon( 0, ContainerUtil::contains( uniqueRequired, skill ) );
            _nodeGraph.endPin();
            // 데이터 철자 그대로 보인다(칸 이름표와 같다). 배타 그룹은 하나만 배우는 갈림길이다.
            ImGui::TextDisabled( "maxRank %d  cost %d", row._maxRank, row._cost );
            if ( row._group.empty() == false )
                ImGui::TextDisabled( "group %s", row._group.c_str() );
            _nodeGraph.endNode();
        }
        for ( uint32 skill = 0; skill < skillCount; ++skill )
        {
            const vector<SkillRequirementRow>& listRequirement = tree._listSkill[skill]._listRequirement;
            for ( uint32 requirement = 0; requirement < static_cast<uint32>( listRequirement.size() ); ++requirement )
            {
                _listDrawnLink.push_back( DrawnLink{ skill, requirement } );
                ed::Link( EditorNodeGraphID::toLinkID( static_cast<uint32>( _listDrawnLink.size() ) ), EditorNodeGraphID::toPinID( toOutputPin( listRequirement[requirement]._skill ) ), EditorNodeGraphID::toPinID( toInputPin( skill ) ) );
            }
        }
    }

    bool SkillTreePanel::tryGetGraphPin( uint32 pinID, EditorGraphPinInfo& outInfo ) const
    {
        if ( pinID < toInputPin( 0 ) || toSkill( pinID ) >= getSkillCount() )
            return false;
        outInfo._type   = 0;
        outInfo._bInput = pinID % 2 == 0;
        return true;
    }

    void SkillTreePanel::collectAddKinds( vector<EditorGraphNodeKind>& outListKind )
    {
        outListKind.clear();
        outListKind.push_back( EditorGraphNodeKind{ "Skill", nullptr, 0 } );
    }

    bool SkillTreePanel::drawSkillDetail()
    {
        const SkillRow& skill = *findSelectedSkill();
        ImGui::TextUnformatted( skill._id.c_str() );
        if ( EditorWidgets::drawInlineButton( { EditorButtonKind::Text, SW_LOCKEY( "EdSkillTree", "AddRequirement" ) } ) )
            _bPicking = SW_TRUE;
        EditorAutomationTags::record( "skillTree.addRequirement" );
        const bool bRemove = EditorWidgets::drawInlineButton( { EditorButtonKind::Text, SW_LOCKEY( "EdPlugin", "Remove" ) } );
        EditorAutomationTags::record( "skillTree.removeSkill" );
        if ( bRemove )
        {
            removeSkill( _selectedSkill );
            return false;
        }
        if ( _bPicking == SW_TRUE )
            EditorWidgets::drawEmptyHint( SW_LOCKEY( "EdSkillTree", "AddRequirementHint" ) );

        // 이름표는 데이터 철자라 번역하지 않는다. Enter 로 확정한다 — 치는 동안의 값(빈 칸 · 0)을 로더에 넘기지 않는다.
        struct TextField
        {
            const utf8*   _pAttribute;
            const string& _value;
        };
        const TextField arrText[] = {
            {   SkillTreeEditModel::kNameAttribute,    skill._name},
            {  SkillTreeEditModel::kGroupAttribute,   skill._group},
            {SkillTreeEditModel::kAbilityAttribute, skill._ability},
        };
        for ( const TextField& field : arrText )
        {
            const ScopedEditorID idScope( field._pAttribute );
            string               value = field._value;
            EditorWidgets::drawPropertyRowLabel( field._pAttribute );
            EditorChrome::setNextItemWidthColumns( kTextColumns );
            if ( EditorWidgets::inputText( SW_WIDGET_ID( "##skillText" ), value, ImGuiInputTextFlags_EnterReturnsTrue ) && value != field._value )
            {
                reportEdit( _model.setSkillText( _selectedTree, _selectedSkill, field._pAttribute, value ) );
                return false;
            }
        }
        struct IntegerField
        {
            const utf8* _pAttribute;
            const utf8* _pMark; ///< 시나리오가 누를 표식. 없으면 nullptr
            int32       _value;
        };
        const IntegerField arrInteger[] = {
            {SkillTreeEditModel::kMaxRankAttribute, "skillTree.maxRank",       skill._maxRank},
            {   SkillTreeEditModel::kCostAttribute,             nullptr,          skill._cost},
            {  SkillTreeEditModel::kLevelAttribute,             nullptr, skill._requiredLevel},
            {  SkillTreeEditModel::kSpentAttribute,             nullptr, skill._requiredSpent},
        };
        for ( const IntegerField& field : arrInteger )
        {
            const ScopedEditorID idScope( field._pAttribute );
            int32                value = field._value;
            EditorWidgets::drawPropertyRowLabel( field._pAttribute );
            EditorChrome::setNextItemWidthColumns( kTextColumns );
            const bool bEntered = EditorWidgets::inputInt( SW_WIDGET_ID( "##skillInteger" ), &value, 1, EditorWidgets::kImGuiDefaultIntStepFast, ImGuiInputTextFlags_EnterReturnsTrue, field._pMark );
            if ( bEntered && value != field._value )
            {
                reportEdit( _model.setSkillInteger( _selectedTree, _selectedSkill, field._pAttribute, value ) );
                return false;
            }
        }
        return true;
    }

    void SkillTreePanel::drawRequirements()
    {
        ImGui::SeparatorText( SW_LOCKEY( "EdSkillTree", "Requirements" ) );
        const vector<SkillRow>& listSkill = _model.getTreeRows()[_selectedTree]._listSkill;
        const SkillRow&         skill     = *findSelectedSkill();
        if ( skill._listRequirement.empty() )
        {
            EditorWidgets::drawEmptyHint( SW_LOCKEY( "EdSkillTree", "NoRequirementHint" ) );
            return;
        }
        for ( uint32 index = 0; index < static_cast<uint32>( skill._listRequirement.size() ); ++index )
        {
            const SkillRequirementRow& requirement = skill._listRequirement[index];
            const ScopedEditorID       idScope( static_cast<int32>( index ) );
            int32                      rank = requirement._rank;
            EditorWidgets::drawPropertyRowLabel( listSkill[requirement._skill]._id.c_str() );
            EditorChrome::setNextItemWidthColumns( kTextColumns );
            const bool bEntered = EditorWidgets::inputInt( SW_WIDGET_ID( "##requirementRank" ), &rank, 1, EditorWidgets::kImGuiDefaultIntStepFast, ImGuiInputTextFlags_EnterReturnsTrue );
            const bool bRemove  = EditorWidgets::drawInlineButton( { EditorButtonKind::Text, SW_LOCKEY( "EdPlugin", "Remove" ) } );
            EditorAutomationTags::recordFormat( "skillTree.removeRequirement.%#", index );
            if ( bRemove )
            {
                reportEdit( _model.removeRequirement( _selectedTree, _selectedSkill, index ) );
                return;
            }
            if ( bEntered && rank != requirement._rank )
            {
                reportEdit( _model.setRequirementRank( _selectedTree, _selectedSkill, index, rank ) );
                return;
            }
        }
    }
} // namespace sw::editor
