/**
 * @file BehaviorTreePanel.cpp
 * @brief 행동 트리 편집 창입니다. 데이터 파일(`*.bt.xml`)을 노드 그래프로 열어 노드 더하기 · 지우기 · 순서 · 부모 바꾸기 · 속성 고치기를 하고 저장합니다.
 * @details 언리얼 Behavior Tree 에디터의 자리입니다. 노드 그래프 캔버스(`EditorNodeGraph`)와 판단(`EditorNodeGraphRules`)은 에디터의 것을 쓰고, 트리 · 고름 · 배치 · 저장은 화면 없는 모델
 *          (`BehaviorTreeEditModel`)이 가진다. 문서는 `EditorDocumentPanel` 의 Data 종류 가운데 접미 `.bt.xml` 만 받는다(같은 Data 종류의 VFX 미리보기가 `.vfx.xml` 만 받는 것과 같다).
 *          노드 위치는 파일에 없다 - 편집할 때마다 트리 모양대로 자동 배치한다(루트가 왼쪽, 자식이 오른쪽, 형제 순서가 위에서 아래 = 우선순위).
 *          플레이 중에는 선택한 오브젝트의 `AIControllerComponent` 가 쥔 실행기(`BehaviorTreeRunner`)의 활성 노드를 같은 깊이 우선 번호로 맞춰 "running" 으로 표시한다(언리얼 BT 디버거에서 깜빡이는 노드).
 *          이 종류는 경로 규칙(`AssetTypeDesc::PathRule`)을 두지 않아 카탈로그 편집기(표)의 파일 목록에 없다 - 같은 파일을 두 편집기가 쥐지 않게 한다(`BehaviorTreeAsset::kDataType`).
 */
#include "pch.h"

#include "Core/Base/TypeAliases.h"
#include "Core/Container/EnumArray.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/Math/VectorMath.h"

#include "Editor/Base/Workspace/Asset/EditorAssetTypeRegistry.h"
#include "Editor/Shell/GUI/EditorChrome.h"
#include "Editor/Shell/GUI/Panel/EditorGraphDocumentPanel.h"
#include "Editor/Shell/GUI/Panel/EditorPanelCollectionSubsystem.h"
#include "Editor/Shell/GUI/Theme/EditorThemeUtil.h"
#include "Editor/Shell/Input/EditorAutomationInput.h"
#include "Editor/Shell/Input/EditorInputGUI.h"
#include "Editor/Shell/Widget/EditorNodeGraph.h"
#include "Editor/Shell/Widget/EditorNodeGraphID.h"
#include "Editor/Shell/Widget/EditorWidgets.h"
#include "Editor/Shell/Widget/Model/EditorNodeGraphRules.h"
#include "Editor/Shell/Widget/PropertyGrid/EditorPropertyGrid.h"

#include "Engine/Data/Content/AssetPaths.h"
#include "Engine/Data/Serialization/Reference/AssetRefBase.h"
#include "Engine/Gameplay/Behavior/ActionRegistry.h"
#include "Engine/Text/Localization/LocalizedText.h"
#include "Engine/Text/Localization/TextFormatter.h"

#include "Game/Framework/Plugin/Editor/GameplayTools/AI/Model/BehaviorTreeDebugUtil.h"
#include "Game/Framework/Plugin/Editor/GameplayTools/AI/Model/BehaviorTreeEditModel.h"
#include "Game/Framework/Runtime/Character/AI/BehaviorTreeAsset.h"

#include "Foundation/Reflection/EnumNameCache.h"
#include "Foundation/Reflection/TypeInfo.h"

#include <imgui.h>
#include <imgui-node-editor/imgui_node_editor.h>

namespace ed = ax::NodeEditor;

namespace sw::editor
{
    namespace
    {
        /**
         * @class BehaviorTreePanel
         * @brief 행동 트리 데이터 파일 하나를 노드 그래프로 편집하는 창입니다.
         */
        class BehaviorTreePanel final : public EditorModelDocumentPanel<BehaviorTreeEditModel, EditorGraphDocumentPanel>
        {
        public:
            /** @brief 패널 id 입니다. 등록(`SW_EDITOR_PANEL`)과 열기(`EditorPanelCollectionSubsystem::setPanelOpen<…>`)가 모두 이 상수에서 온다. */
            static constexpr const utf8* kPanelID = "behavior_tree";
            /** @brief 창 제목입니다(ImGui 창 이름 - 자체 테스트가 창을 찾을 때 이 상수를 쓴다). */
            static constexpr const utf8* kPanelTitle = "Behavior Tree";

            BehaviorTreePanel();

            const utf8* getPanelTitle() const override { return kPanelTitle; }

        protected:
            bool               canAcceptDocumentPath( string_view assetPath ) const override;
            void               drawDocumentContent() override;
            [[nodiscard]] bool saveDocument( AssetWriter& writer ) override;

        private:
            // 그리기
            void drawToolbar();
            void drawCanvasArea();
            void drawNode( const BehaviorTreeEditModel::Node& node, bool bActive );
            void drawSidePanel();
            void drawInspector( BehaviorTreeEditModel::Node& node );
            /** @brief 노드 매개변수 구조체 하나를 칸 그리드로 그립니다. 편집은 `onGridEdited` 로 모인다. */
            void drawParamsGrid( InstancedStruct& params );
            void drawIssueList();
            /** @brief 칸 그리드가 값을 고쳤습니다. 인스펙터가 한 번의 편집으로 알립니다. */
            void onGridEdited( const PropertyInfo& prop );
            void handleCanvasInteractions();
            /** @brief 노드 추가 팝업이 열릴 때 묻는 노드 종류 목록입니다. */
            static void collectAddTypes( vector<EditorGraphNodeType>& outListType );
            /**
             * @brief 캔버스 단축키 Ctrl+C · X · V · D 와 노드 오른쪽 클릭 메뉴(복제 · 지우기)를 받습니다. 단위는 하위 트리다(언리얼 BT 와 같다).
             * @details 복사 버퍼는 고른 첫 노드를 루트로 한 트리 글이고(`BehaviorTreeEditModel::writeSubtree`), 붙여 넣기는 고른 노드의 맨 뒤 자식(빈 트리면 루트)이다.
             */
            void               handleEditCommands();
            [[nodiscard]] bool tryGetGraphPin( uint32 pinID, EditorGraphPinInfo& outInfo ) const;

        private:
            vector<EditorGraphNodeIssue> _listIssue;
            vector<uint32>               _listPreorder;
            vector<string>               _listTaskName;
            EditorPropertyGrid           _grid;
            uint64                       _listGeneration;   ///< `_listIssue` · `_listPreorder` 와 캔버스의 문제 노드를 모은 모델 세대(`BehaviorTreeEditModel::getGeneration`)
            uint64                       _layoutGeneration; ///< 캔버스에 놓은 배치의 구조 세대(`BehaviorTreeEditModel::getStructureGeneration`)
            uint32                       _contextNodeID;    ///< 오른쪽 클릭 메뉴를 연 노드. 메뉴가 열린 동안 남는다
            uint8                        _bGridEdited : 1;
        };

        struct BehaviorTreePanelInternal
        {
            static constexpr int32            kMoveUp             = -1;                                        ///< 자식 목록에서 한 칸 위로
            static constexpr EditorTextExtent kInitialSize        = EditorTextExtent::ofText( 147.0f, 37.0f ); ///< 떠 있는 창으로 처음 열 때의 크기(글자 칸 · 줄)
            static constexpr const utf8*      kCanvasID           = "BehaviorTreeCanvas";
            static constexpr string_view      kClipboardType      = "BehaviorTree"; ///< 그래프 복사 버퍼의 종류 열쇠 — 다른 그래프에는 붙지 않는다
            static constexpr const utf8*      kCanvasSettingsFile = "BehaviorTreeCanvas.json";
            static constexpr float32          kSidePanelColumns   = 49.0f; ///< 글자 칸 수

            static ImVec4 getTypeColor( BehaviorNodeType type ) { return EditorColorUtil::toImVec4( EditorThemeUtil::findEnumColor( BehaviorTree::getCategory( type ) ) ); }

            /** @brief 캔버스 노드의 한 줄 요약을 그립니다. 칸은 종류의 스키마 값에 있고, 요약할 칸이 없는 종류는 그리지 않는다. */
            static void drawSummary( const BehaviorTreeEditModel::Node& node )
            {
                if ( const BehaviorConditionDecoratorParams* pDecorator = node._params.find<BehaviorConditionDecoratorParams>() )
                    ImGui::TextDisabled( "%s", pDecorator->_test.c_str() );
                else if ( const BehaviorConditionParams* pCondition = node._params.find<BehaviorConditionParams>() )
                    ImGui::TextDisabled( "%s", pCondition->_test.c_str() );
                else if ( const BehaviorTimedParams* pTimed = node._params.find<BehaviorTimedParams>() )
                    ImGui::TextDisabled( "%.2f s", pTimed->_duration.toSeconds() );
                else if ( const BehaviorRepeatParams* pRepeat = node._params.find<BehaviorRepeatParams>() )
                    ImGui::TextDisabled( "x%d", pRepeat->_count );
                else if ( const BehaviorMoveToParams* pMove = node._params.find<BehaviorMoveToParams>() )
                    ImGui::TextDisabled( "-> %s", pMove->_key.c_str() );
                else if ( const BehaviorSubTreeParams* pSubTree = node._params.find<BehaviorSubTreeParams>() )
                    ImGui::TextDisabled( "%s", pSubTree->_tree.empty() ? pSubTree->_slot.c_str() : pSubTree->_tree.c_str() );
            }
        };
    } // namespace

    SW_EDITOR_PANEL( BehaviorTreePanel, BehaviorTreePanel::kPanelID, EditorPanelCategory::Custom, Extension );

    BehaviorTreePanel::BehaviorTreePanel()
        : EditorModelDocumentPanel{ EditorAssetType{ EditorAssetTypeIDs::kData }, &ed::SetCurrentEditor, EditorDocumentLoadPolicy::OnFocus, BehaviorTreePanelInternal::kInitialSize }
        , _listIssue{}
        , _listPreorder{}
        , _listTaskName{}
        , _grid{}
        , _listGeneration{ 0 } // 모델의 세대는 1 부터라 첫 그리기에 모으고 놓는다
        , _layoutGeneration{ 0 }
        , _contextNodeID{ BehaviorTreeEditModel::kNoNode }
        , _bGridEdited{ SW_FALSE }
    {
        _nodeGraph.setPinTypeColors( { SW_THEME_COLOR( "Base", "Text" ) } ); // 부모 → 자식 흐름 핀 하나
        _nodeGraph.setAutoLayout( true );                                    // 노드 자리는 트리 배치(`computeLayout`)가 정한다 — 정렬 메뉴를 감춘다(언리얼 BT 에디터도 자동 배치)
    }

    bool BehaviorTreePanel::canAcceptDocumentPath( string_view assetPath ) const
    {
        return AssetRefBase::isPathOfTarget( assetPath, BehaviorTreeAsset::kAssetType );
    }

    bool BehaviorTreePanel::saveDocument( AssetWriter& writer )
    {
        const optional<DiskPath> diskPath = getDocumentDiskPath(); // 읽은 그 자리. 못 구한 이유는 toDiskPath 가 남겼다
        return diskPath.has_value() && _model.saveDocument( writer, getLoadedAssetPath(), *diskPath );
    }

    void BehaviorTreePanel::drawDocumentContent()
    {
        updateFocusedDocument();
        ensureDocumentLoaded();
        drawToolbar();

        if ( getLoadedAssetPath().empty() )
        {
            ImGui::TextDisabled( "%s", SW_LOCKEY( "EdPlugin", "OpenABehaviorTreeFileBtXmlWith" ) );
            return;
        }
        if ( isDocumentLoadFailed() )
        {
            ImGui::TextColored( EditorColorUtil::toImVec4( SW_THEME_COLOR( "Signal", "Error" ) ), "%s", SW_LOCKEYFORMAT( "EdPluginFormat", "ThisFileCouldNot", TextArgumentList().addText( "statusText", _model.getStatus().c_str() ) ).c_str() );
            return;
        }

        // 모델 세대가 같으면 세 목록이 그대로다 — 깊이 우선 번호는 노드마다 선형 탐색을 하고 문제 목록은 글을 복사하므로 프레임마다 모으지 않는다.
        if ( _model.getGeneration() != _listGeneration )
        {
            _model.collectNodeIssues( _listIssue );
            _model.collectPreorder( _listPreorder );
            vector<EditorGraphNodeIssue> listNodeIssue;
            for ( const EditorGraphNodeIssue& issue : _listIssue )
            {
                if ( issue._nodeID != 0 ) // 0 은 트리 전체의 문제라 노드 위에 그리지 않는다
                    listNodeIssue.push_back( issue );
            }
            _nodeGraph.setNodeIssues( std::move( listNodeIssue ) );
            _listGeneration = _model.getGeneration();
        }
        drawCanvasArea();
        ImGui::SameLine();
        drawSidePanel();
    }

    void BehaviorTreePanel::drawToolbar()
    {
        if ( const ScopedEditorChrome toolbar = EditorChrome::beginToolbar() )
        {
            drawDocumentOpenBar( "behaviorTree" );
            (void)drawDocumentFileButton( EditorDocumentFileAction::Save, "behaviorTree", nullptr );
            (void)drawDocumentFileButton( EditorDocumentFileAction::Reload, "behaviorTree", nullptr );
            ImGui::SameLine();
            const bool bEditable = getLoadedAssetPath().empty() == false && isDocumentLoadFailed() == false;
            if ( bEditable )
            {
                if ( const EditorWidgets::ScopedMenu combo = EditorWidgets::beginCombo( "##behaviorTree.add", "Add node..." ) )
                {
                    for ( const BehaviorNodeType type : EnumRange<BehaviorNodeType>{} )
                    {
                        if ( EditorWidgets::drawSelectable( { EnumNameCache::getEnumName( type ) } ) )
                            _model.addNodeToSelection( type ); // 거절하면 상태 줄이 이유를 알린다
                    }
                }
                EditorAutomationTags::record( "behaviorTree.add" );
                ImGui::SameLine();
                const uint32 selectedID = _model.getSelectedID(); // 없는 번호면 아래 연산이 모두 거절한다
                const bool   bMoveUp    = EditorWidgets::drawButton( { EditorButtonType::Text, SW_LOCKEY( "EdPlugin", "Up" ) } );
                const bool   bMoveDown  = EditorWidgets::drawInlineButton( { EditorButtonType::Text, SW_LOCKEY( "EdPlugin", "Down" ) } );
                const bool   bDelete    = EditorWidgets::drawInlineButton( { EditorButtonType::Text, SW_LOCKEY( "EdPlugin", "Delete" ) } );
                if ( bMoveUp )
                    (void)_model.moveChild( selectedID, BehaviorTreePanelInternal::kMoveUp ); // 끝이라 못 움직인 것은 알릴 일이 아니다
                if ( bMoveDown )
                    (void)_model.moveChild( selectedID, 1 );
                if ( bDelete )
                    (void)_model.removeNodes( { selectedID } );
                ImGui::SameLine();
                ImGui::TextDisabled( "%s", SW_LOCKEYFORMAT( "EdPluginFormat", "NodesProblems", TextArgumentList().addInteger( "nodeCount", static_cast<int64>( _model.getNodeCount() ) ).addInteger( "issueCount", static_cast<int64>( _listIssue.size() ) ) ).c_str() );
            }
            if ( _model.getStatus().empty() == false )
            {
                ImGui::SameLine();
                ImGui::TextDisabled( "| %s", _model.getStatus().c_str() );
            }
        }
    }

    void BehaviorTreePanel::drawCanvasArea()
    {
        const float32             sideWidth = EditorChrome::measureColumns( BehaviorTreePanelInternal::kSidePanelColumns );
        EditorChrome::SectionDesc canvasDesc{};
        canvasDesc._pID                = "BehaviorTreeCanvasRegion";
        canvasDesc._childSize          = EditorSize{ EditorWidth::measured( ImGui::GetContentRegionAvail().x - sideWidth - ImGui::GetStyle().ItemSpacing.x ), EditorHeight::inherit() };
        canvasDesc._flags              = EditorSectionFlags::NoScrollbar | EditorSectionFlags::NoScrollWithMouse;
        const ScopedEditorChild canvas = EditorChrome::beginSection( canvasDesc );

        string                    liveRunnerName;
        const BehaviorTreeRunner* pRunner = BehaviorTreeDebugUtil::findForFocusedSelection( getLoadedAssetPath(), liveRunnerName );
        if ( liveRunnerName.empty() == false )
            ImGui::TextDisabled( "%s", SW_LOCKEYFORMAT( "EdPluginFormat", "Live", TextArgumentList().addText( "liveRunnerName", liveRunnerName.c_str() ) ).c_str() );

        if ( _nodeGraph.beginCanvas( BehaviorTreePanelInternal::kCanvasID, BehaviorTreePanelInternal::kCanvasSettingsFile, "behaviorTree" ) == false )
        {
            if ( _nodeGraph.hasContext() == false )
                ImGui::TextUnformatted( SW_LOCKEY( "EdPlugin", "TheNodeEditorCouldNotBeCreated" ) );
            return;
        }

        _model.beginCanvasFrame();
        if ( _model.getStructureGeneration() != _layoutGeneration )
        {
            _nodeGraph.placeLaidOutNodes( _model.getEditState(), _model.computeLayout() );
            _layoutGeneration = _model.getStructureGeneration();
            _nodeGraph.requestContentFit();
        }
        for ( size_t index = 0; index < _listPreorder.size(); ++index )
        {
            const BehaviorTreeEditModel::Node* pNode = _model.find( _listPreorder[index] );
            if ( pNode == nullptr )
                continue;
            const bool bActive = pRunner != nullptr && pRunner->isNodeActive( static_cast<int32>( index ) );
            drawNode( *pNode, bActive );
        }
        for ( const uint32 id : _listPreorder )
        {
            const BehaviorTreeEditModel::Node* pNode = _model.find( id );
            if ( pNode == nullptr || pNode->_parent == BehaviorTreeEditModel::kNoNode )
                continue;
            ed::Link( EditorNodeGraphID::toLinkID( id ), EditorNodeGraphID::toPinID( BehaviorTreeEditModel::makeOutputPinID( pNode->_parent ) ), EditorNodeGraphID::toPinID( BehaviorTreeEditModel::makeInputPinID( id ) ) );
        }

        _nodeGraph.drawNodeIssues();

        handleCanvasInteractions();

        uint32 canvasSelectedID{ BehaviorTreeEditModel::kNoNode };
        (void)_nodeGraph.tryGetSelectedNode( canvasSelectedID ); // 고른 것이 없으면(배경을 눌렀다) 없음 그대로 넘긴다
        _model.followCanvasSelection( canvasSelectedID );

        _nodeGraph.finishCanvas( _model.getNodeCount() );
    }

    void BehaviorTreePanel::drawNode( const BehaviorTreeEditModel::Node& node, bool bActive )
    {
        using Internal = BehaviorTreePanelInternal;
        _nodeGraph.beginNode( node._id );
        if ( node._parent != BehaviorTreeEditModel::kNoNode )
        {
            _nodeGraph.beginPin( BehaviorTreeEditModel::makeInputPinID( node._id ), EditorPinType::Input );
            _nodeGraph.drawPinIcon( 0, true );
            _nodeGraph.endPin();
            ImGui::SameLine();
        }
        ImGui::TextColored( Internal::getTypeColor( node._type ), "%s", EnumNameCache::getEnumName( node._type ) );
        const string_view display = BehaviorTreeEditModel::getDisplayName( node );
        if ( display != EnumNameCache::getEnumName( node._type ) )
            ImGui::TextUnformatted( display.data(), display.data() + display.size() );
        Internal::drawSummary( node );
        if ( bActive )
            ImGui::TextColored( EditorColorUtil::toImVec4( SW_THEME_COLOR( "Signal", "Success" ) ), "running" );
        if ( BehaviorTree::canHaveChild( node._type ) )
        {
            _nodeGraph.beginPin( BehaviorTreeEditModel::makeOutputPinID( node._id ), EditorPinType::Output );
            ImGui::TextUnformatted( "children" );
            ImGui::SameLine();
            _nodeGraph.drawPinIcon( 0, node._listChild.empty() == false );
            _nodeGraph.endPin();
        }
        _nodeGraph.endNode();
    }

    bool BehaviorTreePanel::tryGetGraphPin( uint32 pinID, EditorGraphPinInfo& outInfo ) const
    {
        const optional<EditorGraphPinInfo> pin = _model.findPin( pinID );
        if ( pin.has_value() )
            outInfo = *pin;
        return pin.has_value();
    }

    void BehaviorTreePanel::collectAddTypes( vector<EditorGraphNodeType>& outListType )
    {
        outListType.clear();
        for ( const BehaviorNodeType type : EnumRange<BehaviorNodeType>{} )
        {
            outListType.push_back( EditorGraphNodeType{ EnumNameCache::getEnumName( type ), EnumNameCache::getEnumName( BehaviorTree::getCategory( type ) ), static_cast<uint32>( type ) } );
        }
    }

    void BehaviorTreePanel::handleCanvasInteractions()
    {
        // 새 링크 = 부모 바꾸기. 방향(나가는 핀에서 들어오는 핀)과 타입 판정, 거절 표시는 프레임워크(`EditorNodeGraph::queryNewLink`)가 한다.
        uint32 fromPin{ 0 };
        uint32 toPin{ 0 };
        if ( _nodeGraph.queryNewLink( SW_DELEGATE_METHOD( Delegate<bool( uint32, EditorGraphPinInfo& )>, &BehaviorTreePanel::tryGetGraphPin, this ), fromPin, toPin ) )
            _model.connectPins( fromPin, toPin );

        // 빈 곳을 오른쪽 클릭하면 노드 검색 팝업이 열린다. 고른 노드는 선택한 노드의 맨 뒤 자식(트리가 비었으면 루트)이다.
        // 종류 목록은 팝업이 열린 프레임에만 모은다(닫힌 프레임마다 짓지 않는다).
        uint32 typeID{ 0 };
        float2 canvasPosition{};
        if ( _nodeGraph.drawAddNodePopup( SW_DELEGATE_FUNCTION( EditorNodeGraph::CollectNodeTypesDelegate, &BehaviorTreePanel::collectAddTypes ), typeID, canvasPosition ) )
            _model.addNodeToSelection( static_cast<BehaviorNodeType>( typeID ) ); // 거절하면 상태 줄이 이유를 알린다

        handleEditCommands(); // 잘라내기가 지우므로 아래 지우기 처리보다 먼저

        // 삭제: 노드는 그 아래까지 지우고, 링크만 지우는 것은 거절한다(링크를 끊으면 루트가 둘이 된다 - 노드를 지우거나 다른 부모로 이어 옮긴다).
        EditorGraphRemoval removal;
        _nodeGraph.collectRemovals( removal, EditorGraphLinkRemoval::Reject );
        if ( removal._rejectedLinkCount > 0 )
            _model.rejectLinkRemoval();
        (void)_model.removeNodes( removal._listNodeID ); // 지운 것이 없으면 알리지 않는다
    }

    void BehaviorTreePanel::handleEditCommands()
    {
        // 노드 오른쪽 클릭 메뉴(복제 · 지우기) — 애니메이션 그래프 창과 같은 항목이다.
        ed::NodeId contextNode{};
        ed::Suspend();
        if ( ed::ShowNodeContextMenu( &contextNode ) )
        {
            _contextNodeID = static_cast<uint32>( contextNode.Get() );
            EditorInputGUI::openPopup( "BehaviorNodeContext" );
        }
        if ( const ScopedEditorPopup popupScope = EditorInputGUI::beginPopup( "BehaviorNodeContext" ) )
        {
            if ( EditorWidgets::drawMenuItem( { SW_LOCKEY( "EdPlugin", "Duplicate" ) } ) )
                EditorNodeGraphRules::duplicateNodes( _model, vector<uint32>{ _contextNodeID } );
            if ( EditorWidgets::drawMenuItem( { SW_LOCKEY( "EdPlugin", "Delete" ) } ) )
                _nodeGraph.requestNodeDeletion( _contextNodeID );
        }
        ed::Resume();

        // 잘라내기의 지우기는 뒤의 지우기 처리가 같은 프레임에 받는다.
        _nodeGraph.processEditCommands( BehaviorTreePanelInternal::kClipboardType, _model );
    }

    void BehaviorTreePanel::drawSidePanel()
    {
        EditorChrome::SectionDesc sideDesc{};
        sideDesc._pID                      = "BehaviorTreeSide";
        sideDesc._flags                    = EditorSectionFlags::Border;
        const ScopedEditorChild      side  = EditorChrome::beginSection( sideDesc );
        BehaviorTreeEditModel::Node* pNode = _model.findForEdit( _model.getSelectedID() ); // 그리드가 칸을 고치면 drawInspector 가 commitNodeParams 로 알린다
        if ( pNode != nullptr )
            drawInspector( *pNode );
        else
            ImGui::TextDisabled( "%s", SW_LOCKEY( "EdPlugin", "SelectANodeToEditItRightClick" ) );
        ImGui::Separator();
        drawIssueList();
    }

    void BehaviorTreePanel::drawInspector( BehaviorTreeEditModel::Node& node )
    {
        using Internal = BehaviorTreePanelInternal;
        ImGui::TextColored( Internal::getTypeColor( node._type ), "%s", EnumNameCache::getEnumName( node._type ) );
        // 칸은 사본을 고치고 바뀌면 모델 연산이 쓴다 — 되돌리기 이름 · 알림은 모델이 정한다(감사 E-16)
        string name = node._name;
        ImGui::TextUnformatted( SW_LOCKEY( "EdPlugin", "Name" ) );
        if ( EditorWidgets::drawTextField( "##behaviorTree.name", name, EditorWidth::fill() ) )
            (void)_model.setNodeName( node._id, name );
        string inheritID = node._inheritID;
        ImGui::TextUnformatted( "Id" );
        if ( EditorWidgets::drawTextField( "##behaviorTree.id", inheritID, EditorWidth::fill() ) ) // 자식 트리가 이 노드를 짚는 열쇠
            (void)_model.setNodeInheritID( node._id, inheritID );

        // 칸은 스키마와 등록에서 온다 — 칸이나 동작을 더해도 이 패널을 고치지 않는다.
        _bGridEdited                      = SW_FALSE;
        const BehaviorActionParams* pTask = node._params.find<BehaviorActionParams>();
        if ( pTask != nullptr )
        {
            ImGui::TextUnformatted( SW_LOCKEY( "EdPlugin", "Task" ) );
            if ( const EditorWidgets::ScopedMenu combo = EditorWidgets::beginCombo( "##behaviorTree.task", pTask->_task.empty() ? "(pick a task)" : pTask->_task.c_str() ) )
            {
                _listTaskName.clear();
                ActionRegistry::collectNames( _listTaskName );
                for ( const string& name : _listTaskName )
                {
                    if ( EditorWidgets::drawSelectable( { name.c_str(), name == pTask->_task } ) )
                        (void)_model.selectNodeTask( node._id, name );
                }
            }
        }
        else
        {
            drawParamsGrid( node._params );
        }
        if ( node._actionParams.isValid() )
            drawParamsGrid( node._actionParams );
        if ( _bGridEdited != SW_FALSE )
            _model.commitNodeParams( node._id ); // 연속 편집은 상호작용 구간 하나라 한 번의 되돌리기다
    }

    void BehaviorTreePanel::drawParamsGrid( InstancedStruct& params )
    {
        EditorPropertyGridTarget target{};
        target._pInstance = params.getInstance();
        target._pType     = params.getType();
        target._onEdited  = SW_DELEGATE_METHOD( Delegate<void( const PropertyInfo& )>, &BehaviorTreePanel::onGridEdited, this );
        _grid.drawProperties( target, nullptr, {} );
    }

    void BehaviorTreePanel::onGridEdited( const PropertyInfo& /*prop*/ )
    {
        _bGridEdited = SW_TRUE;
    }

    void BehaviorTreePanel::drawIssueList()
    {
        if ( _listIssue.empty() )
        {
            ImGui::TextColored( EditorColorUtil::toImVec4( SW_THEME_COLOR( "Signal", "Success" ) ), "No problems" );
            return;
        }
        ImGui::TextColored( EditorColorUtil::toImVec4( SW_THEME_COLOR( "Signal", "Error" ) ), "%s", SW_LOCKEYFORMAT( "EdPluginFormat", "Problems", TextArgumentList().addInteger( "issueCount", static_cast<int64>( _listIssue.size() ) ) ).c_str() );
        for ( const EditorGraphNodeIssue& issue : _listIssue )
        {
            const BehaviorTreeEditModel::Node* pNode = _model.find( issue._nodeID ); // 0 은 트리 전체의 문제라 찾지 못한다
            const string_view                  where = pNode != nullptr ? BehaviorTreeEditModel::getDisplayName( *pNode ) : string_view{ "Tree" };
            ImGui::BulletText( "%.*s: %s", static_cast<int>( where.size() ), where.data(), issue._message.c_str() );
        }
    }
} // namespace sw::editor
