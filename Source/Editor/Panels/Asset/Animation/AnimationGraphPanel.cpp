#include "pch.h"

#include "Editor/Panels/Asset/Animation/AnimationGraphPanel.h"

#include "Core/Algorithm/ContainerUtil.h"
#include "Core/Algorithm/VectorUtil.h"
#include "Core/Container/unordered_set.h"
#include "Core/Hash/Hash.h"
#include "Core/Math/MathUtil.h"
#include "Core/String/FormatString.h"
#include "Core/String/StringBuilder.h"
#include "Core/String/fixed_string.h"

#include "Editor/Base/Config/EditorPaths.h"
#include "Editor/Base/Workspace/Play/EditorSessionPolicy.h"
#include "Editor/Panels/Asset/Animation/Model/AnimationGraphEditModel.h"
#include "Editor/Shell/GUI/EditorChrome.h"
#include "Editor/Shell/GUI/Panel/EditorPanelCollectionSubsystem.h"
#include "Editor/Shell/GUI/Theme/EditorThemeUtil.h"
#include "Editor/Shell/Input/EditorAutomationInput.h"
#include "Editor/Shell/Input/EditorInputGUI.h"
#include "Editor/Shell/Widget/EditorNodeGraphID.h"
#include "Editor/Shell/Widget/EditorVirtualList.h"
#include "Editor/Shell/Widget/EditorWidgets.h"

#include "Engine/Animation/AnimationClip.h"
#include "Engine/Animation/Graph/AnimationGraphAsset.h"
#include "Engine/Animation/Skeletal/IAnimationPoseNode.h"
#include "Engine/Text/Localization/LocalizedText.h"
#include "Engine/Text/Localization/TextFormatter.h"

#include "Foundation/Reflection/EnumNameCache.h"

#include <imgui.h>
#include <imgui-node-editor/imgui_node_editor.h>

namespace ed = ax::NodeEditor;

namespace sw::editor
{
    namespace
    {
        /**
         * @brief 핀 번호 계약입니다. 만드는 것과 푸는 것이 한곳에 있습니다.
         * @details 핀 번호는 `노드 id * kPinScale + 오프셋` 입니다. 푸는 쪽을 따로 적으면 자릿수 기준을 바꿀 때 한쪽만 따라가서
         *          링크가 엉뚱한 노드에 붙습니다. `DialogueGraphAsset` 도 같은 이유로 한곳에 둡니다(그 파일의 "핀 번호 계약" 절).
         */
        struct AnimationGraphPanelInternal
        {
            static constexpr float32  kConditionDragSpeed       = 0.05f;
            static constexpr float32  kConditionedLinkThickness = 2.5f;
            static constexpr float32  kLinkThickness            = 1.5f;
            static constexpr float32  kNewNodeOrigin            = 40.0f; ///< 새 노드를 계단처럼 벌려 놓는다
            static constexpr float32  kNewNodeStepX             = 40.0f;
            static constexpr float32  kNewNodeStepY             = 30.0f;
            static constexpr Duration kMaxTransitionBlend       = Duration::fromSeconds( 10.0 );

            /** @brief 노드 더하기 메뉴에서 클립 상태의 번호입니다. 포즈 노드 종류는 이 뒤에 등록 순서로 붙는다. */
            static constexpr uint32 kClipStateTypeID = 0;
            /** @brief 몽타주 섹션 시작 칸의 끌기 속도(초 / 픽셀)와 상한(초)입니다. */
            static constexpr float32 kSectionStartDragSpeed = 0.01f;
            static constexpr float32 kSectionStartMax       = 600.0f;
            /** @brief 새 섹션이 마지막 섹션 뒤에서 시작하는 간격(초)입니다(시작 차례 계약). */
            static constexpr float32 kNewSectionGap = 0.1f;

            /** @brief 핀 번호의 자릿수 기준입니다. 한 노드가 가질 수 있는 핀 오프셋 개수이기도 합니다. */
            static constexpr uint32 kPinScale = 10;
            /** @brief 입력 핀의 오프셋입니다. */
            static constexpr uint32 kPinOffsetIn = 1;
            /** @brief 출력 핀의 오프셋입니다. */
            static constexpr uint32 kPinOffsetOut = 2;

            static uint32 pinIn( uint32 nodeID )
            {
                return nodeID * kPinScale + kPinOffsetIn;
            }
            static uint32 pinOut( uint32 nodeID )
            {
                return nodeID * kPinScale + kPinOffsetOut;
            }
            /** @brief 핀 번호에서 노드 id 를 꺼냅니다. */
            static uint32 getPinNodeID( uint32 pin )
            {
                return pin / kPinScale;
            }
            /** @brief 그 핀이 출력 핀인지 여부입니다. */
            static bool isOutputPin( uint32 pin )
            {
                return ( pin % kPinScale ) == kPinOffsetOut;
            }
            /** @brief 링크 양 끝의 노드 id 입니다. 복사 · 붙여 넣기 · 복제가 쓴다. */
            static void getLinkEndpoints( const AnimationStateTransition& link, uint32& outFromNode, uint32& outToNode )
            {
                outFromNode = link._fromNode;
                outToNode   = link._toNode;
            }
            /** @brief 링크 양 끝을 새 노드 id 로 바꿉니다(전이 조건은 그대로). */
            static void remapLink( AnimationStateTransition& link, uint32 fromNode, uint32 toNode )
            {
                link._fromNode = fromNode;
                link._toNode   = toNode;
            }
        };
    } // namespace

    SW_EDITOR_PANEL( AnimationGraphPanel, AnimationGraphPanel::kPanelID, EditorPanelCategory::Tool, AnimationGraph );

    AnimationGraphPanel::AnimationGraphPanel()
        : EditorGraphDocumentPanel{ EditorAssetType{ AnimationGraphAsset::kAssetType }, "Move Animation Graph Nodes", &ed::SetCurrentEditor }
        , _preview{}
        , _layerEditor{}
        , _parameterEditor{}
        , _nameDraft{}
        , _listPoseTypeName{}
        , _poseDraft{}
        , _poseDraftNodeID{ 0 }
        , _listSelectionOrder{}
        , _uniqueLinkedIn{}
        , _uniqueLinkedOut{}
        , _unreachableGraphKey{ 0 }
        , _selectedNodeID{ 0 }
        , _selectedLinkID{ 0 }
        , _canvasLinkID{ 0 }
    {
        _nodeGraph.setPinTypeColors( { SW_THEME_COLOR( "Graph", "TransitionPin" ) } ); // 상태 전환 핀 하나
    }

    void AnimationGraphPanel::drawDocumentContent()
    {
        updateFocusedDocument();
        ensureDocumentLoaded();

        _preview.update( ImGui::GetIO().DeltaTime, getLoadedAssetPath() );

        drawAnimationToolbar();

        // 캔버스 오른쪽에 상태 · 전이 편집(언리얼 AnimBP 상태 기계 · 유니티 Animator 의 전이 인스펙터).
        const float32                     availWidth         = ImGui::GetContentRegionAvail().x;
        constexpr float32                 kSidePanelColumns  = 43.0f; ///< 글자 칸 수
        constexpr float32                 kSidePanelMaxRatio = 0.4f;  ///< 옆 패널이 차지할 수 있는 폭의 비
        const float32                     sideWidth          = MathUtil::min( EditorChrome::measureColumns( kSidePanelColumns ), availWidth * kSidePanelMaxRatio );
        editor::EditorChrome::SectionDesc canvasDesc{};
        canvasDesc._pID       = "AnimationGraphCanvasRegion";
        canvasDesc._childSize = EditorSize{ EditorWidth::measured( availWidth - sideWidth - ImGui::GetStyle().ItemSpacing.x ), EditorHeight::inherit() };
        canvasDesc._flags     = editor::EditorSectionFlags::NoScrollbar | editor::EditorSectionFlags::NoScrollWithMouse;
        {
            const ScopedEditorChild canvas = EditorChrome::beginSection( canvasDesc );
            drawAnimationCanvas();
        }

        ImGui::SameLine();
        editor::EditorChrome::SectionDesc sideDesc{};
        sideDesc._pID                = "AnimationGraphInspector";
        sideDesc._flags              = editor::EditorSectionFlags::Border;
        const ScopedEditorChild side = EditorChrome::beginSection( sideDesc );
        drawInspector();
    }

    void AnimationGraphPanel::drawInspector()
    {
        // 유니티 Animator 의 Layers 탭처럼 상태 기계(캔버스)와 그 위에 적용하는 레이어를 탭으로 나눈다.
        const EditorWidgets::ScopedTab tabBar = EditorWidgets::beginTabBar( "##AnimationGraphInspectorTabs" );
        if ( tabBar.isOpen() == false )
            return;
        {
            const EditorWidgets::ScopedTab graphTab = EditorWidgets::beginTabItem( SW_LOCKEY( "EdSection", "Graph" ) );
            EditorAutomationTags::record( "animationGraph.tab.graph" );
            if ( graphTab )
                drawGraphInspector();
        }
        {
            const EditorWidgets::ScopedTab layersTab = EditorWidgets::beginTabItem( SW_LOCKEY( "EdSection", "Layers" ) );
            EditorAutomationTags::record( "animationGraph.tab.layers" );
            if ( layersTab )
            {
                const utf8* pEdit = _layerEditor.draw( _graph );
                if ( pEdit != nullptr )
                    AnimationGraphEditModel::commitLayerEdit( getDocumentEditRecorder(), pEdit );
            }
        }
        // 유니티 Animator 의 Parameters 탭 자리. 조건 · 가중치 · 분기 칸은 이 목록에서 고른다. 기존 탭 차례(그래프가 먼저 열림)를 지키려고 끝에 둔다.
        const EditorWidgets::ScopedTab parametersTab = EditorWidgets::beginTabItem( "Parameters" );
        EditorAutomationTags::record( "animationGraph.tab.parameters" );
        if ( parametersTab && _parameterEditor.draw( _graph, getDocumentEditRecorder() ) )
            _poseDraftNodeID = 0; // 초안이 바뀌기 전 이름을 들고 있을 수 있다
    }

    void AnimationGraphPanel::drawAnimationToolbar()
    {
        if ( const ScopedEditorChrome toolbar = EditorChrome::beginToolbar() )
        {
            // 상태 종류마다 단추 하나씩이던 줄을 메뉴 하나로(언리얼 AnimBP 상태 기계 · 유니티 Animator 의 "상태 만들기" 메뉴).
            if ( EditorWidgets::drawButton( { EditorButtonType::Text, EditorThemeUtil::makeStableLabel( SW_LOCKEY( "EdCommon", "GraphAddNode" ), "AddNode" ) } ) )
                EditorInputGUI::openPopup( "##animationAddNode" );
            EditorAutomationTags::record( "animationGraph.addMenu" );
            EditorWidgets::drawTooltip( SW_LOCKEY( "EdCommon", "GraphAddNodeTip" ) );
            if ( const ScopedEditorPopup popupScope = EditorInputGUI::beginPopup( "##animationAddNode" ) )
            {
                // 클립 상태 뒤에 등록된 포즈 노드 종류 — 캔버스의 더하기 메뉴와 같은 목록(`collectAddTypes`)이다.
                vector<EditorGraphNodeType> listType;
                collectAddTypes( listType );
                for ( const EditorGraphNodeType& type : listType )
                {
                    const bool bClipState = type._typeID == AnimationGraphPanelInternal::kClipStateTypeID;
                    if ( type._typeID == AnimationGraphPanelInternal::kClipStateTypeID + 1 )
                        ImGui::SeparatorText( SW_LOCKEY( "EditorAnimationGraph", "AddPoseNodeSection" ) );
                    if ( EditorWidgets::drawMenuItem( { type._pName } ) && addNodeOfType( type._typeID ) != 0 )
                        AnimationGraphEditModel::commitNodeAdded( getDocumentEditRecorder() );
                    EditorAutomationTags::recordFormat( "animationGraph.add.%#", type._pName );
                    EditorWidgets::drawTooltip( bClipState ? SW_LOCKEY( "EditorAnimationGraph", "AddStateTip" ) : SW_LOCKEY( "EditorAnimationGraph", "AddPoseNodeTip" ) );
                }
            }
            // 고른 노드 둘(고른 순서)을 잇는다 — 캔버스에서 노드를 누르고 Ctrl 로 둘째를 고른다.
            if ( EditorWidgets::drawInlineButton( EditorWidgets::ButtonDesc::labeled( EditorButtonType::Text, SW_LOCKEY( "EdText", "LinkSelected" ), SW_LOCKEY( "EditorAnimationGraph", "LinkSelectedTip" ) ) ) )
                linkSelectedNodes();
            EditorAutomationTags::record( "animationGraph.linkSelected" );
            if ( EditorWidgets::drawInlineButton( EditorWidgets::ButtonDesc::labeled( EditorButtonType::Text, SW_LOCKEY( "EdVerb", "Load" ), SW_LOCKEY( "EditorAnimationGraph", "LoadTip" ) ) ) )
                reloadDocument();
            EditorAutomationTags::record( "animationGraph.load" );
            (void)drawDocumentFileButton( EditorDocumentFileAction::Save, "animationGraph", SW_LOCKEY( "EditorAnimationGraph", "SaveTip" ) );
            if ( EditorWidgets::drawInlineButton( EditorWidgets::ButtonDesc::labeled( EditorButtonType::Text, SW_LOCKEY( "EdVerb", "Play" ), SW_LOCKEY( "EditorAnimationGraph", "PlayTip" ) ) ) )
                _preview.play( _graph, getLoadedAssetPath() );
            if ( EditorWidgets::drawInlineButton( EditorWidgets::ButtonDesc::labeled( EditorButtonType::Text, SW_LOCKEY( "EdText", "Advance" ), SW_LOCKEY( "EditorAnimationGraph", "AdvanceTip" ) ) ) )
                _preview.advance( _graph, getLoadedAssetPath() );
            if ( EditorWidgets::drawInlineButton( EditorWidgets::ButtonDesc::labeled( EditorButtonType::Text, SW_LOCKEY( "EdVerb", "Stop" ), SW_LOCKEY( "EditorAnimationGraph", "StopTip" ) ) ) )
                _preview.stop();

            ImGui::SameLine();
            if ( _preview.getCurrentStateName().empty() == false )
                ImGui::TextDisabled( "%s", SW_LOCKEYFORMAT( "EdFormat", "PreviewNodesLinks", TextArgumentList().addText( "currentStateName", _preview.getCurrentStateName().c_str() ).addInteger( "nodeCount", static_cast<int64>( _graph._listNode.size() ) ).addInteger( "linkCount", static_cast<int64>( _graph._listLink.size() ) ) ).c_str() );
            else
                ImGui::TextDisabled( "%s", SW_LOCKEYFORMAT( "EdFormat", "NodesLinks", TextArgumentList().addInteger( "nodeCount", static_cast<int64>( _graph._listNode.size() ) ).addInteger( "linkCount", static_cast<int64>( _graph._listLink.size() ) ).addText( "animationGraphDocumentFileName", EditorPaths::kAnimationGraphDocumentFileName ) ).c_str() );
        }
    }

    void AnimationGraphPanel::drawAnimationCanvas()
    {
        if ( _nodeGraph.beginCanvas( "AnimationGraphCanvas", EditorPaths::kAnimationGraphCanvasFileName, "animGraph" ) == false )
        {
            if ( _nodeGraph.hasContext() == false )
                ImGui::TextUnformatted( SW_LOCKEY( "EditorAnimationGraph", "ContextCreateFailed" ) );
            return;
        }

        drawGraphComments();
        drawStateNodes();
        drawTransitionLinks();
        drawNodeContextMenu();
        // 캔버스의 선택을 따라간다(고른 순서는 `_listSelectionOrder` — Link Selected 가 쓴다).
        trackCanvasSelection();

        updateUnreachableIssues();
        handleCanvasEdits();

        _nodeGraph.applyContentFitIfNeeded();
        cacheNodeLayout();
        endGraphCanvas();
    }

    void AnimationGraphPanel::drawStateNodes()
    {
        // 핀 그림이 연결을 보이는 노드 — 노드마다 링크를 모두 훑지 않는다.
        _uniqueLinkedIn.clear();
        _uniqueLinkedOut.clear();
        for ( const GraphLink& link : _graph._listLink )
        {
            _uniqueLinkedIn.insert( link._toNode );
            _uniqueLinkedOut.insert( link._fromNode );
        }
        for ( GraphNode& node : _graph._listNode )
        {
            const ed::NodeId nodeID = EditorNodeGraphID::toNodeID( node._id );
            _nodeGraph.beginNode( node._id );
            if ( _preview.isCurrentState( node._name ) )
                ImGui::TextColored( EditorColorUtil::toImVec4( SW_THEME_COLOR( "Signal", "Success" ) ), "%s", node._name.c_str() );
            else
                ImGui::TextUnformatted( node._name.c_str() );
            if ( EditorAutomationTags::isEnabled() )
            {
                // 캔버스 안의 위젯 좌표는 캔버스 좌표다 — 화면 좌표로 바꿔 적는다(시나리오가 노드를 누르고 Ctrl 로 둘째를 고른다).
                const ImVec2 nameMin = ed::CanvasToScreen( ImGui::GetItemRectMin() );
                const ImVec2 nameMax = ed::CanvasToScreen( ImGui::GetItemRectMax() );
                EditorAutomationTags::recordRectFormat( float2{ nameMin.x, nameMin.y }, float2{ nameMax.x, nameMax.y }, "animationGraph.node.%#", node._name );
            }
            _nodeGraph.beginPin( AnimationGraphPanelInternal::pinIn( node._id ), EditorPinType::Input );
            _nodeGraph.drawPinIcon( 0, ContainerUtil::contains( _uniqueLinkedIn, node._id ) );
            ImGui::SameLine();
            ImGui::TextUnformatted( "In" );
            _nodeGraph.endPin();
            ImGui::SameLine();
            _nodeGraph.beginPin( AnimationGraphPanelInternal::pinOut( node._id ), EditorPinType::Output );
            ImGui::TextUnformatted( "Out" );
            ImGui::SameLine();
            _nodeGraph.drawPinIcon( 0, ContainerUtil::contains( _uniqueLinkedOut, node._id ) );
            _nodeGraph.endPin();
            _nodeGraph.endNode();

            if ( _nodeGraph.needsContentFit() )
                ed::SetNodePosition( nodeID, ImVec2( node._position._x, node._position._y ) );
            applyNodePlacement( node._id );
        }
    }

    void AnimationGraphPanel::drawTransitionLinks()
    {
        for ( const GraphLink& link : _graph._listLink )
        {
            // 조건이 있는 전이는 굵게 · 다른 색으로(조건 없는 "끝나면 다음" 과 구별).
            const bool   bConditioned = link._condition != AnimationConditionType::None;
            const ImVec4 color        = EditorColorUtil::toImVec4( bConditioned ? SW_THEME_COLOR( "Signal", "Warning" ) : SW_THEME_COLOR( "Base", "Text" ) );
            ed::Link( EditorNodeGraphID::toLinkID( link._id ), EditorNodeGraphID::toPinID( AnimationGraphPanelInternal::pinOut( link._fromNode ) ), EditorNodeGraphID::toPinID( AnimationGraphPanelInternal::pinIn( link._toNode ) ), color,
                      bConditioned ? AnimationGraphPanelInternal::kConditionedLinkThickness : AnimationGraphPanelInternal::kLinkThickness );
        }
        // 미리보기가 전이를 탔으면 그 링크에 흐름을 보인다(플레이 중 현재 전이 강조).
        const uint32 flowLinkID = _preview.takeFlowLinkID();
        if ( flowLinkID != 0 )
            ed::Flow( EditorNodeGraphID::toLinkID( flowLinkID ) );
    }

    void AnimationGraphPanel::drawNodeContextMenu()
    {
        // 노드 오른쪽 클릭 메뉴(지우기 · 복제).
        ed::NodeId contextNode{};
        ed::Suspend();
        if ( ed::ShowNodeContextMenu( &contextNode ) )
        {
            _selectedNodeID = static_cast<uint32>( contextNode.Get() );
            EditorInputGUI::openPopup( "AnimationNodeContext" );
        }
        if ( const ScopedEditorPopup popupScope = EditorInputGUI::beginPopup( "AnimationNodeContext" ) )
        {
            if ( EditorWidgets::drawMenuItem( { SW_LOCKEY( "EdLabel", "Duplicate" ) } ) )
                duplicateGraphNodes( vector<uint32>{ _selectedNodeID }, &AnimationGraphPanelInternal::getLinkEndpoints, &AnimationGraphPanelInternal::remapLink, "Duplicate Animation Graph Node" );
            if ( EditorWidgets::drawMenuItem( { SW_LOCKEY( "EdVerb", "Delete" ) } ) )
                requestNodeDeletion( _selectedNodeID );
        }
        ed::Resume();
    }

    void AnimationGraphPanel::updateUnreachableIssues()
    {
        // 진입 노드(`entry`)에서 전환을 따라 닿지 못하는 상태는 재생되지 않는다.
        const GraphNode* pEntry = _graph.findEntryNode();
        // 노드 · 전환 · 진입이 그대로면 판정도 그대로다 — 프레임마다 목록 넷을 짓고 도달을 다시 셈하지 않는다.
        Hasher graphKey;
        graphKey.add( pEntry != nullptr ? pEntry->_id : 0u ).add( static_cast<uint32>( _graph._listNode.size() ) ).add( static_cast<uint32>( _graph._listLink.size() ) );
        for ( const GraphNode& node : _graph._listNode )
        {
            graphKey.add( node._id );
        }
        for ( const GraphLink& link : _graph._listLink )
        {
            graphKey.add( link._fromNode ).add( link._toNode );
        }
        // 캔버스가 지난 판정을 들고 있으니 같은 그래프면 목록을 다시 넘기지 않는다(넘기면 프레임마다 사본을 할당한다).
        if ( graphKey.finish() == _unreachableGraphKey )
        {
            _nodeGraph.drawNodeIssues();
            return;
        }
        _unreachableGraphKey = graphKey.finish();
        vector<uint32> listNode;
        vector<uint32> listStartNode;
        for ( const GraphNode& node : _graph._listNode )
        {
            listNode.push_back( node._id );
        }
        if ( pEntry != nullptr )
            listStartNode.push_back( pEntry->_id );
        vector<EditorNodeGraphRules::GraphEdge> listEdge;
        for ( const GraphLink& link : _graph._listLink )
        {
            listEdge.push_back( EditorNodeGraphRules::GraphEdge{ link._fromNode, link._toNode } );
        }
        vector<EditorGraphNodeIssue> listIssue;
        EditorNodeGraphRules::collectUnreachableNodes( listNode, listStartNode, listEdge, listIssue );
        _nodeGraph.setNodeIssues( std::move( listIssue ) );
        _nodeGraph.drawNodeIssues();
    }

    void AnimationGraphPanel::handleCanvasEdits()
    {
        uint32 fromPin{ 0 };
        uint32 toPin{ 0 };
        if ( _nodeGraph.queryNewLink( SW_DELEGATE_METHOD( Delegate<bool( uint32, EditorGraphPinInfo& )>, &AnimationGraphPanel::tryGetGraphPin, this ), fromPin, toPin ) )
        {
            GraphLink link{};
            link._id       = computeNextLinkID();
            link._fromNode = AnimationGraphPanelInternal::getPinNodeID( fromPin );
            link._toNode   = AnimationGraphPanelInternal::getPinNodeID( toPin );
            AnimationGraphEditModel::addLink( _graph, getDocumentEditRecorder(), link );
        }

        // 종류 표(포즈 노드 등록부)는 검색 팝업이 열린 프레임에만 읽는다.
        uint32 typeID{ 0 };
        float2 canvasPosition{};
        if ( _nodeGraph.drawAddNodePopup( SW_DELEGATE_METHOD( EditorNodeGraph::CollectNodeTypesDelegate, &AnimationGraphPanel::collectAddTypes, this ), typeID, canvasPosition ) )
        {
            const uint32 nodeID = addNodeOfType( typeID );
            if ( nodeID != 0 )
            {
                placeNewNode( nodeID, canvasPosition );
                AnimationGraphEditModel::commitNodeAdded( getDocumentEditRecorder() );
            }
        }

        // 복사 · 잘라내기 · 붙여 넣기 · 복제(Ctrl+C · X · V · D). 잘라내기는 지우기 요청을 내므로 지우기 처리보다 먼저다.
        processCanvasEditCommands( &AnimationGraphPanelInternal::getLinkEndpoints, &AnimationGraphPanelInternal::remapLink, "Paste Animation Graph Nodes" );

        processCanvasDeletions( []( const AnimationStateTransition& link, uint32 nodeID )
        { return link._fromNode == nodeID || link._toNode == nodeID; },
                                []( uint32 ) {}, "Delete Animation Graph Link", "Delete Animation Graph Node" );
    }
    void AnimationGraphPanel::ensureDefaults()
    {
        AnimationGraphEditModel::ensureDefaultState( _graph );
    }

    void AnimationGraphPanel::applyNodeRules( AnimationGraphAsset& inoutGraph ) const
    {
        AnimationGraphEditModel::fitStateNames( inoutGraph ); // 더하기 · 붙여 넣기 · 복제가 같은 이름을 들인다
        AnimationGraphEditModel::fitEntryNode( inoutGraph );
    }

    ReadResult AnimationGraphPanel::readGraph( string_view path, AnimationGraphAsset& outStaged ) const
    {
        return AnimationGraphEditModel::loadGraph( outStaged, path );
    }

    void AnimationGraphPanel::onGraphApplied( string_view /*path*/ ) noexcept
    {
        _preview.resetForDocument();
        _layerEditor.clearSelection();
        _poseDraftNodeID = 0;
    }

    bool AnimationGraphPanel::applyDocumentText( string_view text )
    {
        string baseID = _graph._baseID;
        if ( EditorGraphDocumentPanel<AnimationGraphAsset>::applyDocumentText( text ) == false )
            return false;
        _graph._baseID   = std::move( baseID );
        _poseDraftNodeID = 0; // 초안은 되돌리기 앞 문서의 것이다
        return true;
    }

    bool AnimationGraphPanel::saveDocument( AssetWriter& writer )
    {
        // 노드 자리는 그린 프레임마다 `cacheNodeLayout` 이 문서에 싣는다 — 저장이 캔버스에 다시 물으면 아직 그리지 않은 노드(되돌리기 직후)는 FLT_MAX 가 파일에 남는다.
        return AnimationGraphEditModel::saveGraph( writer, captureGraphData(), getLoadedAssetPath() );
    }

    uint32 AnimationGraphPanel::addNamedNode( const utf8* pName )
    {
        GraphNode n{};
        n._id                 = computeNextNodeID();
        n._name               = pName; // 겹치면 아래 `applyNodeRules` 가 번호를 붙인다
        n._position._x        = AnimationGraphPanelInternal::kNewNodeOrigin + static_cast<float32>( _graph._listNode.size() ) * AnimationGraphPanelInternal::kNewNodeStepX;
        n._position._y        = AnimationGraphPanelInternal::kNewNodeOrigin + static_cast<float32>( _graph._listNode.size() ) * AnimationGraphPanelInternal::kNewNodeStepY;
        const uint32 nodeID   = n._id;
        const float2 position = n._position;
        _graph._listNode.push_back( std::move( n ) );
        applyNodeRules( _graph ); // 빈 그래프에 더한 첫 노드가 진입이 된다
        placeNewNode( nodeID, position );
        return nodeID;
    }

    uint32 AnimationGraphPanel::addPoseNode( const hashed_string& typeName )
    {
        AnimationGraphPoseNodeDef def;
        if ( AnimationGraphEditModel::tryMakeDefaultPoseNode( typeName, def ) == false )
            return 0; // 오류는 표가 남겼다
        // 종류의 첫 값이 쓰는 파라미터를 선언에 더한다 — 저장 · 되돌리기 글이 로드의 선언 대조를 지난다.
        _graph.declareParameter( def._weightParameter, AnimationParameterType::Float );
        for ( const AnimationMontageSection& section : def._listSection )
        {
            _graph.declareParameter( section._branchParameter, AnimationParameterType::Bool );
        }
        const uint32 nodeID               = addNamedNode( typeName.c_str() );
        _graph._listNode.back()._poseNode = std::move( def );
        return nodeID;
    }

    void AnimationGraphPanel::collectAddTypes( vector<EditorGraphNodeType>& outListType )
    {
        // 표는 게임 · 플러그인이 종류를 더할 수 있어 메뉴를 열 때마다 다시 읽는다. 이름 포인터는 이 목록(`_listPoseTypeName`)이 다음 호출까지 든다.
        _listPoseTypeName = AnimationGraphEditModel::getPoseNodeTypeNames();
        outListType.clear();
        uint32 typeID = AnimationGraphPanelInternal::kClipStateTypeID;
        outListType.push_back( EditorGraphNodeType{ AnimationGraphEditModel::kNewStateName, "State", typeID++ } );
        for ( const hashed_string& typeName : _listPoseTypeName )
        {
            outListType.push_back( EditorGraphNodeType{ typeName.c_str(), "Pose", typeID++ } );
        }
    }

    uint32 AnimationGraphPanel::addNodeOfType( uint32 typeID )
    {
        if ( typeID == AnimationGraphPanelInternal::kClipStateTypeID )
            return addNamedNode( AnimationGraphEditModel::kNewStateName );
        const uint32 poseIndex = typeID - AnimationGraphPanelInternal::kClipStateTypeID - 1;
        return poseIndex < _listPoseTypeName.size() ? addPoseNode( _listPoseTypeName[poseIndex] ) : 0;
    }

    bool AnimationGraphPanel::tryGetGraphPin( uint32 pinID, EditorGraphPinInfo& outInfo ) const
    {
        const uint32 nodeID = AnimationGraphPanelInternal::getPinNodeID( pinID );
        bool         bKnown = false;
        for ( const GraphNode& node : _graph._listNode )
        {
            bKnown = bKnown || node._id == nodeID;
        }
        if ( bKnown == false )
            return false;
        outInfo._type   = 0;
        outInfo._bInput = AnimationGraphPanelInternal::isOutputPin( pinID ) == false;
        return true;
    }

    void AnimationGraphPanel::trackCanvasSelection()
    {
        // 선택 수만큼 받는다(노드 · 링크를 함께 세니 노드 수보다 크거나 같다). 고정 배열이면 넘친 선택이 말없이 빠진다.
        vector<ed::NodeId> listNode( static_cast<size_t>( ed::GetSelectedObjectCount() ) );
        const int32        nodeCount  = listNode.empty() ? 0 : ed::GetSelectedNodes( listNode.data(), static_cast<int32>( listNode.size() ) );
        const ed::NodeId*  pArrNodeID = listNode.data();
        // 고른 순서를 지킨다 — 새로 고른 것을 뒤에 붙이고, 풀린 것을 뺀다.
        // 프레임마다 도는 곳이라 전체 선택(노드가 수천)에서 N^2 가 되지 않게 집합으로 찾는다.
        vector<uint32>        listNow;
        unordered_set<uint32> uniqueNow;
        for ( int32 index = 0; index < nodeCount; ++index )
        {
            if ( EditorNodeGraph::isCommentNode( static_cast<uint32>( pArrNodeID[index].Get() ) ) == false ) // 주석 상자는 상태가 아니다
            {
                listNow.push_back( static_cast<uint32>( pArrNodeID[index].Get() ) );
                uniqueNow.insert( listNow.back() );
            }
        }
        vector<uint32> listOrdered;
        for ( const uint32 nodeID : _listSelectionOrder )
        {
            if ( ContainerUtil::contains( uniqueNow, nodeID ) )
                listOrdered.push_back( nodeID );
        }
        listOrdered.insert( listOrdered.end(), listNow.begin(), listNow.end() );
        VectorUtil::removeRepeated<unordered_set<uint32>>( listOrdered );
        // 편집 대상은 캔버스 선택이 바뀐 프레임에만 따라간다 — 인스펙터의 전이 목록으로 고른 것을 매 프레임 덮지 않는다.
        const bool bNodesChanged = listOrdered != _listSelectionOrder;
        _listSelectionOrder.swap( listOrdered );
        if ( bNodesChanged && _listSelectionOrder.empty() == false )
        {
            _selectedNodeID = _listSelectionOrder.back();
            _selectedLinkID = 0;
        }
        ed::LinkId   arrLink[1];
        const uint32 canvasLinkID = ed::GetSelectedLinks( arrLink, 1 ) > 0 ? static_cast<uint32>( arrLink[0].Get() ) : 0;
        if ( canvasLinkID != _canvasLinkID )
        {
            _canvasLinkID = canvasLinkID;
            if ( canvasLinkID != 0 )
            {
                _selectedLinkID = canvasLinkID;
                _selectedNodeID = 0;
            }
        }
    }

    void AnimationGraphPanel::linkSelectedNodes()
    {
        if ( _listSelectionOrder.size() < 2 )
        {
            SW_LOG_WARNING_ID( "AnimationGraph.LinkSelectedNeedsTwo", "Link Selected needs two selected nodes (click one, Ctrl+click the other)" );
            return;
        }
        GraphLink link{};
        link._id        = computeNextLinkID();
        link._fromNode  = _listSelectionOrder[_listSelectionOrder.size() - 2];
        link._toNode    = _listSelectionOrder.back();
        _selectedLinkID = link._id;
        AnimationGraphEditModel::addLink( _graph, getDocumentEditRecorder(), link );
    }

    uint32 AnimationGraphPanel::countConditionLinks() const
    {
        uint32 count{ 0 };
        for ( const GraphLink& link : _graph._listLink )
        {
            count += link._condition != AnimationConditionType::None ? 1u : 0u;
        }
        return count;
    }

    uint32 AnimationGraphPanel::countUndeclaredParameterUses() const
    {
        return AnimationGraphEditModel::countUndeclaredParameterUses( _graph );
    }

    uint32 AnimationGraphPanel::countBranchSections() const
    {
        uint32 count{ 0 };
        for ( const GraphNode& node : _graph._listNode )
        {
            for ( const AnimationMontageSection& section : node._poseNode._listSection )
            {
                count += section._branch.empty() ? 0u : 1u;
            }
        }
        return count;
    }

    uint32 AnimationGraphPanel::computeLastSectionStartMs() const
    {
        float32 lastStart{ 0.0f };
        for ( const GraphNode& node : _graph._listNode )
        {
            for ( const AnimationMontageSection& section : node._poseNode._listSection )
            {
                lastStart = MathUtil::max( lastStart, section._startSeconds );
            }
        }
        return static_cast<uint32>( lastStart * static_cast<float32>( constant::time::kMillisecondsPerSecond ) );
    }

    uint32 AnimationGraphPanel::countBoneMaskEntries() const
    {
        uint32 count{ 0 };
        for ( const AnimationBoneMaskDef& mask : _graph._listBoneMask )
        {
            count += static_cast<uint32>( mask._listEntry.size() );
        }
        return count;
    }

    void AnimationGraphPanel::drawGraphInspector()
    {
        drawStateInspector();
        drawTransitionList();
        drawTransitionCondition();
    }

    void AnimationGraphPanel::drawStateInspector()
    {
        // 상태(노드): 이름은 클립을 묶는 열쇠다 — 이름이 곧 클립 지정이다(AnimationGraphNode::_name).
        GraphNode* pNode = nullptr;
        for ( GraphNode& node : _graph._listNode )
        {
            if ( node._id == _selectedNodeID )
                pNode = &node;
        }
        if ( pNode == nullptr )
            return;

        ImGui::SeparatorText( SW_LOCKEY( "EdSection", "State" ) );
        ImGui::TextUnformatted( SW_LOCKEY( "EdText", "Clip" ) );
        ImGui::SameLine();
        string     stateName;
        const bool bStateNameCommitted = EditorWidgets::drawCommittedText( "##stateName", _nameDraft, string_view( pNode->_name ), stateName );
        EditorAutomationTags::record( "animationGraph.state.name" );
        EditorWidgets::drawTooltip( SW_LOCKEY( "EditorAnimationGraph", "StateClipTip" ) );
        // 빈 이름 · 다른 상태가 쓰는 이름은 넣지 않는다 — 칸은 다음 그리기에 지금 이름을 보인다.
        if ( bStateNameCommitted && stateName.empty() == false )
            (void)AnimationGraphEditModel::renameState( _graph, pNode->_name, getDocumentEditRecorder(), stateName );
        ImGui::TextUnformatted( "Loop" );
        ImGui::SameLine();
        EditorWidth::fill().applyToNextItem();
        {
            // 첫 칸 "Default" 는 값 없음(클립의 반복 방식을 따른다)이고, 나머지는 LoopMode 열거자를 리플렉션에서 읽어 열거자가 늘어도 따라온다.
            const EnumInfo*                 pLoopInfo = EnumNameCache::findEnumInfo<LoopMode>();
            const utf8*                     pPreview  = pNode->_loopMode.has_value() ? EditorWidgets::findEnumLabel( pLoopInfo, static_cast<int64>( *pNode->_loopMode ) ) : "Default";
            const EditorWidgets::ScopedMenu combo     = EditorWidgets::beginCombo( "##stateLoop", pPreview );
            if ( combo.isOpen() && pLoopInfo != nullptr )
            {
                if ( EditorWidgets::drawSelectable( { "Default", pNode->_loopMode.has_value() == false } ) )
                    AnimationGraphEditModel::setStateLoopMode( pNode->_loopMode, getDocumentEditRecorder(), optional<LoopMode>{} );
                for ( const EnumInfo::EnumeratorInfo& enumerator : pLoopInfo->_listEnumerator )
                {
                    const LoopMode mode = static_cast<LoopMode>( enumerator._value );
                    if ( EditorWidgets::drawSelectable( { EditorWidgets::findEnumLabel( pLoopInfo, enumerator._value ), pNode->_loopMode.has_value() && *pNode->_loopMode == mode } ) )
                        AnimationGraphEditModel::setStateLoopMode( pNode->_loopMode, getDocumentEditRecorder(), optional<LoopMode>( mode ) );
                }
            }
        }
        EditorWidgets::drawTooltip( SW_LOCKEY( "EditorAnimationGraph", "StateLoopTip" ) );
        {
            // 진입 노드는 플레이가 시작하는 상태다. 지금 진입이면 단추를 끈다(누를 일이 없다).
            const bool               bEntry        = pNode->_name == _graph._entryNode;
            const ScopedEditorChrome disabledScope = EditorChrome::beginDisabled( bEntry );
            if ( EditorWidgets::drawButton( { EditorButtonType::Text, bEntry ? SW_LOCKEY( "EditorAnimationGraph", "StateIsEntry" ) : SW_LOCKEY( "EditorAnimationGraph", "StateSetEntry" ) } ) )
                (void)AnimationGraphEditModel::setEntryNode( _graph, getDocumentEditRecorder(), pNode->_name );
            EditorAutomationTags::record( "animationGraph.state.setEntry" );
        }
        if ( pNode->hasPoseNode() )
            drawPoseNodeInspector( *pNode );
    }

    bool AnimationGraphPanel::drawNameField( const utf8* pID, hashed_string& inoutName )
    {
        string committed;
        if ( EditorWidgets::drawCommittedText( pID, _nameDraft, inoutName.view(), committed ) == false )
            return false;
        inoutName = hashed_string( committed.c_str() );
        return true;
    }

    void AnimationGraphPanel::drawPoseNodeInspector( GraphNode& node )
    {
        const AnimationPoseNodeType* pType = AnimationGraphEditModel::findPoseNodeType( node._poseNode._type );
        ImGui::SeparatorText( SW_LOCKEY( "EditorAnimationGraph", "PoseNodeSection" ) );
        ImGui::TextDisabled( "%s", node._poseNode._type.c_str() );
        if ( pType == nullptr )
            return; // 로드가 모르는 종류를 받지 않는다 — 코드가 지운 종류다
        if ( _poseDraftNodeID != node._id )
            _poseDraftNodeID = 0; // 다른 상태를 골랐다 — 들이지 않은 초안은 버린다
        // 위젯은 칸마다 지역 값에 그리고, 고친 때만 정의를 뜬다(입력 · 섹션 벡터를 프레임마다 복사하지 않는다).
        const AnimationGraphPoseNodeDef&    shown = _poseDraftNodeID != 0 ? _poseDraft : node._poseNode;
        optional<AnimationGraphPoseNodeDef> edited;
        const auto                          edit = [&edited, &shown]() -> AnimationGraphPoseNodeDef&
        {
            if ( edited.has_value() == false )
                edited = shown;
            return *edited;
        };
        bool bEdited       = false;
        bool bDraftChanged = false; // 끄는 중 — 놓을 때 들인다

        EditorWidgets::drawPropertyRowLabel( SW_LOCKEY( "EditorAnimationGraph", "PoseNodeInputs" ), SW_LOCKEY( "EditorAnimationGraph", "PoseNodeInputsTip" ) );
        for ( size_t inputIndex = 0; inputIndex < shown._listInput.size(); ++inputIndex )
        {
            const ScopedEditorID idScope( static_cast<int32>( inputIndex ) );
            hashed_string        input = shown._listInput[inputIndex];
            if ( drawNameField( "##poseInput", input ) )
            {
                edit()._listInput[inputIndex] = input;
                bEdited                       = true;
            }
        }
        EditorAutomationTags::record( "animationGraph.pose.input" );

        if ( shown._weightParameter.empty() == false )
        {
            EditorWidgets::drawPropertyRowLabel( SW_LOCKEY( "EditorAnimationGraph", "PoseNodeWeight" ), SW_LOCKEY( "EditorAnimationGraph", "PoseNodeWeightTip" ) );
            hashed_string weight = shown._weightParameter;
            if ( ParameterEditor::drawPicker( "##poseWeight", "animationGraph.pose.weight", _graph, weight, AnimationParameterType::Float, AnimationParameterType::Float, false ) )
            {
                edit()._weightParameter = weight;
                bEdited                 = true;
            }
        }

        if ( shown._mirrorAxis.has_value() )
        {
            EditorWidgets::drawPropertyRowLabel( SW_LOCKEY( "EditorAnimationGraph", "PoseNodeMirrorAxis" ), SW_LOCKEY( "EditorAnimationGraph", "PoseNodeMirrorAxisTip" ) );
            EditorWidth::fill().applyToNextItem();
            if ( const EditorWidgets::ScopedMenu combo = EditorWidgets::beginCombo( "##poseMirrorAxis", EnumNameCache::getEnumName( *shown._mirrorAxis ) ) )
            {
                for ( const CoordinateAxis axis : { CoordinateAxis::X, CoordinateAxis::Y, CoordinateAxis::Z } )
                {
                    if ( EditorWidgets::drawSelectable( { EnumNameCache::getEnumName( axis ), axis == shown._mirrorAxis } ) && axis != shown._mirrorAxis )
                    {
                        edit()._mirrorAxis = axis;
                        bEdited            = true;
                    }
                }
            }
            EditorAutomationTags::record( "animationGraph.pose.mirrorAxis" );
        }

        if ( shown._listSection.empty() == false )
        {
            // 몽타주 섹션 — 이름 · 시작 · 다음 · 분기 파라미터 · 분기(언리얼 AnimMontage 의 섹션 · 링크 자리). 끝은 다음 섹션의 시작이다.
            EditorWidgets::drawPropertyRowLabel( SW_LOCKEY( "EditorAnimationGraph", "PoseNodeSections" ), SW_LOCKEY( "EditorAnimationGraph", "PoseNodeSectionsTip" ) );
            size_t removeIndex = shown._listSection.size();
            for ( size_t sectionIndex = 0; sectionIndex < shown._listSection.size(); ++sectionIndex )
            {
                const AnimationMontageSection& section = shown._listSection[sectionIndex];
                const ScopedEditorID           idScope( static_cast<int32>( sectionIndex ) );
                ImGui::SeparatorText( section._name.view().empty() ? "?" : section._name.c_str() );
                EditorWidgets::drawPropertyRowLabel( SW_LOCKEY( "EditorAnimationGraph", "SectionName" ) );
                hashed_string name = section._name;
                if ( drawNameField( "##sectionName", name ) )
                {
                    edit()._listSection[sectionIndex]._name = name;
                    bEdited                                 = true;
                }
                EditorWidgets::drawPropertyRowLabel( SW_LOCKEY( "EditorAnimationGraph", "SectionStart" ), SW_LOCKEY( "EditorAnimationGraph", "SectionStartTip" ) );
                EditorWidth::fill().applyToNextItem();
                float32 startSeconds = section._startSeconds;
                if ( EditorWidgets::dragFloat( SW_WIDGET_ID( "##sectionStart" ), &startSeconds, AnimationGraphPanelInternal::kSectionStartDragSpeed, 0.0f, AnimationGraphPanelInternal::kSectionStartMax, "%.2f s" ) )
                {
                    edit()._listSection[sectionIndex]._startSeconds = startSeconds;
                    bDraftChanged                                   = true;
                }
                bEdited = ImGui::IsItemDeactivatedAfterEdit() || bEdited;
                EditorAutomationTags::recordFormat( "animationGraph.pose.sectionStart.%#", static_cast<uint64>( sectionIndex ) );
                EditorWidgets::drawPropertyRowLabel( SW_LOCKEY( "EditorAnimationGraph", "SectionNext" ), SW_LOCKEY( "EditorAnimationGraph", "SectionNextTip" ) );
                hashed_string next = section._next;
                if ( drawNameField( "##sectionNext", next ) )
                {
                    edit()._listSection[sectionIndex]._next = next;
                    bEdited                                 = true;
                }
                EditorWidgets::drawPropertyRowLabel( SW_LOCKEY( "EditorAnimationGraph", "SectionBranchParam" ), SW_LOCKEY( "EditorAnimationGraph", "SectionBranchParamTip" ) );
                fixed_string<constant::buffer::kMax64> branchParamMark;
                formatstring( branchParamMark, "animationGraph.pose.sectionBranchParam.%#", static_cast<uint64>( sectionIndex ) );
                hashed_string branchParameter = section._branchParameter;
                if ( ParameterEditor::drawPicker( "##sectionBranchParam", branchParamMark.c_str(), _graph, branchParameter, AnimationParameterType::Bool, AnimationParameterType::Bool, true ) )
                {
                    edit()._listSection[sectionIndex]._branchParameter = branchParameter;
                    bEdited                                            = true;
                }
                EditorWidgets::drawPropertyRowLabel( SW_LOCKEY( "EditorAnimationGraph", "SectionBranch" ) );
                hashed_string branch = section._branch;
                if ( drawNameField( "##sectionBranch", branch ) )
                {
                    edit()._listSection[sectionIndex]._branch = branch;
                    bEdited                                   = true;
                }
                EditorAutomationTags::recordFormat( "animationGraph.pose.sectionBranch.%#", static_cast<uint64>( sectionIndex ) );
                if ( shown._listSection.size() > 1u && EditorWidgets::drawButton( { EditorButtonType::SmallText, SW_LOCKEY( "EdVerb", "Delete" ) } ) )
                    removeIndex = sectionIndex;
            }
            if ( removeIndex < shown._listSection.size() )
            {
                VectorUtil::removeAt( edit()._listSection, removeIndex );
                bEdited = true;
            }
            if ( EditorWidgets::drawButton( { EditorButtonType::SmallText, SW_LOCKEY( "EditorAnimationGraph", "PoseNodeAddSection" ) } ) )
            {
                // 새 섹션은 마지막 섹션 뒤 시작이다(차례 계약). 이름은 번호로 유일하게.
                AnimationGraphPoseNodeDef& target = edit();
                AnimationMontageSection    added{};
                added._name         = AnimationGraphEditModel::makeNewSectionName( target._listSection );
                added._startSeconds = target._listSection.back()._startSeconds + AnimationGraphPanelInternal::kNewSectionGap;
                target._listSection.push_back( added );
                bEdited = true;
            }
            EditorAutomationTags::record( "animationGraph.pose.addSection" );
        }

        if ( bEdited == false && bDraftChanged == false )
            return;
        AnimationGraphPoseNodeDef& result            = edit(); // 끌기를 놓은 프레임은 고친 값 없이 초안을 들인다
        const bool                 bBranchIncomplete = ContainerUtil::containsIf( result._listSection, []( const AnimationMontageSection& section )
        { return section._branch.empty() != section._branchParameter.empty(); } );
        if ( bEdited == false || bBranchIncomplete )
        {
            _poseDraft       = std::move( result );
            _poseDraftNodeID = node._id;
            return;
        }
        // 계약을 어기는 편집(빈 입력 · 섹션 차례 · 없는 링크)은 들이지 않는다 — 까닭은 표가 오류로 남겼다.
        _poseDraftNodeID = 0;
        if ( AnimationPoseNodeRegistrySubsystem::isSatisfiedBy( *pType, result, node._name ) )
            AnimationGraphEditModel::setPoseNode( node._poseNode, getDocumentEditRecorder(), std::move( result ) );
    }

    void AnimationGraphPanel::drawTransitionList()
    {
        // 전이 목록 — 누르면 그 전이를 고른다(캔버스에서 링크를 눌러도 된다).
        ImGui::SeparatorText( SW_LOCKEY( "EdSection", "Transitions" ) );
        // 보이는 줄만 그린다 — 줄마다 끝 노드 둘을 찾으므로(노드 수에 비례) 모든 줄을 그리면 프레임마다 전이 수 × 노드 수다.
        EditorVirtualList virtualList( static_cast<int32>( _graph._listLink.size() ) );
        while ( virtualList.step() )
        {
            for ( int32 row = virtualList.getBegin(); row < virtualList.getEnd(); ++row )
            {
                const size_t                            index = static_cast<size_t>( row );
                const GraphLink&                        link  = _graph._listLink[index];
                const GraphNode* const                  pFrom = VectorUtil::findBy<&GraphNode::_id>( _graph._listNode, link._fromNode );
                const GraphNode* const                  pTo   = VectorUtil::findBy<&GraphNode::_id>( _graph._listNode, link._toNode );
                fixed_string<constant::buffer::kMax128> label;
                formatstring( label, "%# -> %#%#", pFrom != nullptr ? pFrom->_name.c_str() : "?", pTo != nullptr ? pTo->_name.c_str() : "?",
                              link._condition != AnimationConditionType::None ? "  [if]" : "" );
                const ScopedEditorID idScope( static_cast<int32>( link._id ) );
                if ( EditorWidgets::drawSelectable( { label.c_str(), link._id == _selectedLinkID } ) )
                {
                    _selectedLinkID = link._id;
                    _selectedNodeID = 0;
                }
                EditorAutomationTags::recordFormat( "animationGraph.link.%#", static_cast<uint64>( index ) );
            }
        }
    }

    void AnimationGraphPanel::drawTransitionCondition()
    {
        GraphLink* pLink = nullptr;
        for ( GraphLink& link : _graph._listLink )
        {
            if ( link._id == _selectedLinkID )
                pLink = &link;
        }
        if ( pLink == nullptr )
            return;
        ImGui::SeparatorText( SW_LOCKEY( "EdSection", "Condition" ) );
        bool bEdited = false;
        // 파라미터는 선언에서 고른다. 트리거 조건은 트리거만, 비교는 실수 · 불을 보인다. 조건 없는 전이에서 고르면 비교 조건이 된다(유니티 전이에 조건을 더하는 자리).
        const bool                   bTrigger  = pLink->_condition == AnimationConditionType::Trigger;
        const AnimationParameterType type      = bTrigger ? AnimationParameterType::Trigger : AnimationParameterType::Float;
        const AnimationParameterType otherType = bTrigger ? AnimationParameterType::Trigger : AnimationParameterType::Bool;
        ImGui::TextUnformatted( SW_LOCKEY( "EdText", "Param" ) );
        ImGui::SameLine();
        if ( ParameterEditor::drawPicker( "##conditionParam", "animationGraph.condition.param", _graph, pLink->_parameter, type, otherType, false ) )
        {
            if ( pLink->_condition == AnimationConditionType::None )
                pLink->_condition = AnimationConditionType::Compare;
            bEdited = true;
        }
        EditorWidgets::drawTooltip( SW_LOCKEY( "EditorAnimationGraph", "ConditionParamTip" ) );
        // 비교 — 항목 0 은 조건 없음(끝나면 다음), 1..Count 는 `CompareOp` 순서, 마지막은 트리거다.
        constexpr int32 kTriggerChoice = static_cast<int32>( CompareOp::Count ) + 1;
        const auto      getChoiceName  = []( int32 choice ) -> const utf8*
        {
            if ( choice == 0 )
                return "(on finish)";
            if ( choice == kTriggerChoice )
                return "Trigger";
            return EnumNameCache::getEnumName( static_cast<CompareOp>( choice - 1 ) );
        };
        const int32 choiceIndex = pLink->_condition == AnimationConditionType::None    ? 0
                                : pLink->_condition == AnimationConditionType::Trigger ? kTriggerChoice
                                                                                       : static_cast<int32>( pLink->_compare ) + 1;
        ImGui::TextUnformatted( "Op" );
        ImGui::SameLine();
        EditorWidth::fill().applyToNextItem();
        {
            const EditorWidgets::ScopedMenu combo = EditorWidgets::beginCombo( "##conditionOp", getChoiceName( choiceIndex ) );
            EditorAutomationTags::record( "animationGraph.condition.op" );
            EditorWidgets::drawTooltip( SW_LOCKEY( "EditorAnimationGraph", "ConditionOpTip" ) );
            if ( combo.isOpen() )
            {
                for ( int32 choice = 0; choice <= kTriggerChoice; ++choice )
                {
                    if ( EditorWidgets::drawSelectable( { getChoiceName( choice ), choice == choiceIndex } ) )
                    {
                        pLink->_condition = choice == 0 ? AnimationConditionType::None : choice == kTriggerChoice ? AnimationConditionType::Trigger
                                                                                                                  : AnimationConditionType::Compare;
                        if ( pLink->_condition == AnimationConditionType::Compare )
                        {
                            pLink->_compare = static_cast<CompareOp>( choice - 1 );
                            AnimationGraphEditModel::fitParameter( _graph, pLink->_parameter, AnimationParameterType::Float, AnimationParameterType::Bool );
                        }
                        else if ( pLink->_condition == AnimationConditionType::Trigger )
                        {
                            AnimationGraphEditModel::fitParameter( _graph, pLink->_parameter, AnimationParameterType::Trigger, AnimationParameterType::Trigger );
                        }
                        bEdited = true;
                    }
                    EditorAutomationTags::recordFormat( "animationGraph.condition.op.%#", static_cast<uint64>( choice ) );
                }
            }
        }
        ImGui::TextUnformatted( SW_LOCKEY( "EdText", "Value" ) );
        ImGui::SameLine();
        EditorWidth::fill().applyToNextItem();
        EditorWidgets::dragFloat( SW_WIDGET_ID( "##conditionValue" ), &pLink->_threshold, AnimationGraphPanelInternal::kConditionDragSpeed );
        EditorAutomationTags::record( "animationGraph.condition.value" );
        EditorWidgets::drawTooltip( SW_LOCKEY( "EditorAnimationGraph", "ConditionValueTip" ) );
        bEdited = ImGui::IsItemDeactivatedAfterEdit() || bEdited;
        ImGui::TextUnformatted( SW_LOCKEY( "EdText", "Blend" ) );
        ImGui::SameLine();
        // 체크를 끄면 링크가 길이를 적지 않는다(플레이어 기본값). 체크는 누르는 즉시, 끌기는 놓을 때 한 번 커밋한다.
        const bool bBlendSetBefore = pLink->_blend.has_value();
        (void)EditorWidgets::dragOptionalDuration( SW_WIDGET_ID( "##transitionBlend" ), pLink->_blend, Duration::zero(), AnimationGraphPanelInternal::kMaxTransitionBlend, "(player default)" );
        EditorAutomationTags::record( "animationGraph.condition.blend" );
        EditorWidgets::drawTooltip( SW_LOCKEY( "EditorAnimationGraph", "TransitionBlendTip" ) );
        bEdited = pLink->_blend.has_value() != bBlendSetBefore || ImGui::IsItemDeactivatedAfterEdit() || bEdited;
        if ( bEdited )
            AnimationGraphEditModel::commitTransitionEdit( getDocumentEditRecorder() );
    }
} // namespace sw::editor
