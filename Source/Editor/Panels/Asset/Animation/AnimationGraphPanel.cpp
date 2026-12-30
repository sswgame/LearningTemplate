#include "pch.h"

#include "Editor/Panels/Asset/Animation/AnimationGraphPanel.h"

#include "Core/Algorithm/ContainerUtil.h"
#include "Core/Algorithm/VectorUtil.h"
#include "Core/Base/Constants.h"
#include "Core/Container/unordered_set.h"
#include "Core/Hash/Hash.h"
#include "Core/Math/MathUtil.h"
#include "Core/String/FormatString.h"
#include "Core/String/StringUtil.h"
#include "Core/String/fixed_string.h"

#include "Editor/Base/Config/EditorPaths.h"
#include "Editor/Panels/Asset/Animation/Model/AnimationGraphLayerEditModel.h"
#include "Editor/Shell/GUI/EditorChrome.h"
#include "Editor/Shell/GUI/Panel/EditorPanelCollectionSubsystem.h"
#include "Editor/Shell/GUI/Theme/EditorThemeUtil.h"
#include "Editor/Shell/Input/EditorAutomationInput.h"
#include "Editor/Shell/Input/EditorInputGUI.h"
#include "Editor/Shell/Widget/EditorNodeGraphID.h"
#include "Editor/Shell/Widget/EditorVirtualList.h"
#include "Editor/Shell/Widget/EditorWidgets.h"

#include "Engine/Animation/AnimationClip.h"
#include "Engine/Animation/Skeletal/IAnimationPoseNode.h"
#include "Engine/Animation/Skeletal/Skeleton.h"
#include "Engine/Data/Asset/Cache/SharedAssetCache.h"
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
        /** @brief 칸 끌기 속도 · 선 굵기 · 열 너비처럼 이 창만 쓰는 값입니다. */
        struct AnimationGraphPanelInternal
        {
            static constexpr float32  kConditionDragSpeed       = 0.05f;
            static constexpr float32  kConditionedLinkThickness = 2.5f;
            static constexpr float32  kLinkThickness            = 1.5f;
            static constexpr Duration kMaxTransitionBlend       = Duration::fromSeconds( 10.0 );

            /** @brief 몽타주 섹션 시작 칸의 끌기 속도(초 / 픽셀)와 상한(초)입니다. */
            static constexpr float32 kSectionStartDragSpeed = 0.01f;
            static constexpr float32 kSectionStartMax       = 600.0f;
            /** @brief 새 섹션이 마지막 섹션 뒤에서 시작하는 간격(초)입니다(시작 차례 계약). */
            static constexpr float32 kNewSectionGap = 0.1f;

            // 레이어 · 본 마스크 탭
            static constexpr int32   kLayerMoveUp          = -1; ///< 레이어 목록에서 한 칸 위로
            static constexpr float32 kBoneColumnWeight     = 3.0f;
            static constexpr float32 kWeightBarTopRatio    = 0.2f;
            static constexpr float32 kWeightBarBottomRatio = 0.8f;
            /** @brief 계층 보기가 보이는 본 줄 수입니다(그 아래는 스크롤). */
            static constexpr float32 kBoneTreeLines = 12.0f;
            /** @brief 가중치 막대의 폭(글자 칸)입니다. */
            static constexpr float32 kWeightBarColumns = 4.0f;

            // 파라미터 탭
            static constexpr AnimationParameterType kArrAcceptedParameterType[] = { AnimationParameterType::Float, AnimationParameterType::Bool, AnimationParameterType::Trigger };
            /** @brief 기본값 칸의 끌기 속도(값 / 픽셀)입니다. 전이 비교값 칸과 같다. */
            static constexpr float32 kParameterDragSpeed = 0.05f;
            /** @brief 켜진 불 · 꺼진 불의 값입니다(불 파라미터는 0 · 1 이다). */
            static constexpr float32 kBoolOn  = 1.0f;
            static constexpr float32 kBoolOff = 0.0f;
            /** @brief 이름 · 기본값 열의 늘어남 가중치입니다(이름이 더 넓다). */
            static constexpr float32 kParameterNameColumnWeight = 3.0f;
            static constexpr float32 kDefaultColumnWeight       = 2.0f;

            static bool isAcceptedType( AnimationParameterType declared, AnimationParameterType type, AnimationParameterType otherType ) { return declared == type || declared == otherType; }
        };
    } // namespace

    SW_EDITOR_PANEL( AnimationGraphPanel, AnimationGraphPanel::kPanelID, EditorPanelCategory::Tool, AnimationGraph );

    AnimationGraphPanel::AnimationGraphPanel()
        : EditorModelDocumentPanel{ EditorAssetType{ AnimationGraphAsset::kAssetType }, &ed::SetCurrentEditor }
        , _preview{}
        , _layerEditor{}
        , _parameterEditor{}
        , _nameDraft{}
        , _poseDraft{}
        , _listSelectionOrder{}
        , _uniqueLinkedIn{}
        , _uniqueLinkedOut{}
        , _unreachableGraphKey{ 0 }
        , _poseDraftNodeID{ 0 }
        , _contextNodeID{ 0 }
        , _canvasLinkID{ 0 }
    {
        _nodeGraph.setPinTypeColors( { SW_THEME_COLOR( "Graph", "TransitionPin" ) } ); // 상태 전환 핀 하나
        _nodeGraph.setCommentsEnabled( true );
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
        _model.publishEdit(); // 이번 그리기에서 캔버스가 고친 일을 문서 기반에 넘긴다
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
                const utf8* pEdit = _layerEditor.draw( _model.editGraph() );
                if ( pEdit != nullptr )
                    AnimationGraphEditModel::commitLayerEdit( getDocumentEditRecorder(), pEdit );
            }
        }
        // 유니티 Animator 의 Parameters 탭 자리. 조건 · 가중치 · 분기 칸은 이 목록에서 고른다. 기존 탭 차례(그래프가 먼저 열림)를 지키려고 끝에 둔다.
        const EditorWidgets::ScopedTab parametersTab = EditorWidgets::beginTabItem( "Parameters" );
        EditorAutomationTags::record( "animationGraph.tab.parameters" );
        if ( parametersTab && _parameterEditor.draw( _model.editGraph(), getDocumentEditRecorder() ) )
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
                _model.collectNodeTypes( listType );
                for ( const EditorGraphNodeType& type : listType )
                {
                    const bool bClipState = type._typeID == AnimationGraphEditModel::kClipStateTypeID;
                    if ( type._typeID == AnimationGraphEditModel::kClipStateTypeID + 1 )
                        ImGui::SeparatorText( SW_LOCKEY( "EditorAnimationGraph", "AddPoseNodeSection" ) );
                    if ( EditorWidgets::drawMenuItem( { type._pName } ) )
                        (void)_model.addNode( type._typeID, optional<float2>{} ); // 모르는 종류면 모델이 오류를 남긴다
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
                _preview.play( _model.getGraph(), getLoadedAssetPath() );
            if ( EditorWidgets::drawInlineButton( EditorWidgets::ButtonDesc::labeled( EditorButtonType::Text, SW_LOCKEY( "EdText", "Advance" ), SW_LOCKEY( "EditorAnimationGraph", "AdvanceTip" ) ) ) )
                _preview.advance( _model.getGraph(), getLoadedAssetPath() );
            if ( EditorWidgets::drawInlineButton( EditorWidgets::ButtonDesc::labeled( EditorButtonType::Text, SW_LOCKEY( "EdVerb", "Stop" ), SW_LOCKEY( "EditorAnimationGraph", "StopTip" ) ) ) )
                _preview.stop();

            ImGui::SameLine();
            if ( _preview.getCurrentStateName().empty() == false )
                ImGui::TextDisabled( "%s", SW_LOCKEYFORMAT( "EdFormat", "PreviewNodesLinks", TextArgumentList().addText( "currentStateName", _preview.getCurrentStateName().c_str() ).addInteger( "nodeCount", static_cast<int64>( _model.getNodeCount() ) ).addInteger( "linkCount", static_cast<int64>( getLinkCount() ) ) ).c_str() );
            else
                ImGui::TextDisabled( "%s", SW_LOCKEYFORMAT( "EdFormat", "NodesLinks", TextArgumentList().addInteger( "nodeCount", static_cast<int64>( _model.getNodeCount() ) ).addInteger( "linkCount", static_cast<int64>( getLinkCount() ) ).addText( "animationGraphDocumentFileName", EditorPaths::kAnimationGraphDocumentFileName ) ).c_str() );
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

        _nodeGraph.beginModelGraph( _model );
        drawStateNodes();
        drawTransitionLinks();
        drawNodeContextMenu();
        // 캔버스의 선택을 따라간다(고른 순서는 `_listSelectionOrder` — Link Selected 가 쓴다).
        trackCanvasSelection();

        updateUnreachableIssues();
        handleCanvasEdits();

        _nodeGraph.syncModelLayout( _model );
        _nodeGraph.finishCanvas( _model.getNodeCount() );
    }

    void AnimationGraphPanel::drawStateNodes()
    {
        // 핀 그림이 연결을 보이는 노드 — 노드마다 링크를 모두 훑지 않는다.
        _uniqueLinkedIn.clear();
        _uniqueLinkedOut.clear();
        const AnimationGraphAsset& graph = _model.getGraph();
        for ( const GraphLink& link : graph._listLink )
        {
            _uniqueLinkedIn.insert( link._toNode );
            _uniqueLinkedOut.insert( link._fromNode );
        }
        for ( uint32 nodeIndex = 0; nodeIndex < _model.getNodeCount(); ++nodeIndex )
        {
            const GraphNode& node = graph._listNode[nodeIndex];
            _nodeGraph.placeModelNode( _model, nodeIndex );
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
            _nodeGraph.beginPin( AnimationGraphEditModel::makeInputPinID( node._id ), EditorPinType::Input );
            _nodeGraph.drawPinIcon( 0, ContainerUtil::contains( _uniqueLinkedIn, node._id ) );
            ImGui::SameLine();
            ImGui::TextUnformatted( "In" );
            _nodeGraph.endPin();
            ImGui::SameLine();
            _nodeGraph.beginPin( AnimationGraphEditModel::makeOutputPinID( node._id ), EditorPinType::Output );
            ImGui::TextUnformatted( "Out" );
            ImGui::SameLine();
            _nodeGraph.drawPinIcon( 0, ContainerUtil::contains( _uniqueLinkedOut, node._id ) );
            _nodeGraph.endPin();
            _nodeGraph.endNode();
        }
    }

    void AnimationGraphPanel::drawTransitionLinks()
    {
        for ( const GraphLink& link : _model.getGraph()._listLink )
        {
            // 조건이 있는 전이는 굵게 · 다른 색으로(조건 없는 "끝나면 다음" 과 구별).
            const bool   bConditioned = link._condition != AnimationConditionType::None;
            const ImVec4 color        = EditorColorUtil::toImVec4( bConditioned ? SW_THEME_COLOR( "Signal", "Warning" ) : SW_THEME_COLOR( "Base", "Text" ) );
            ed::Link( EditorNodeGraphID::toLinkID( link._id ), EditorNodeGraphID::toPinID( AnimationGraphEditModel::makeOutputPinID( link._fromNode ) ), EditorNodeGraphID::toPinID( AnimationGraphEditModel::makeInputPinID( link._toNode ) ), color,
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
            _contextNodeID = static_cast<uint32>( contextNode.Get() );
            _model.selectNodeByID( _contextNodeID );
            EditorInputGUI::openPopup( "AnimationNodeContext" );
        }
        if ( const ScopedEditorPopup popupScope = EditorInputGUI::beginPopup( "AnimationNodeContext" ) )
        {
            if ( EditorWidgets::drawMenuItem( { SW_LOCKEY( "EdLabel", "Duplicate" ) } ) )
                EditorNodeGraphRules::duplicateNodes( _model, vector<uint32>{ _contextNodeID } );
            if ( EditorWidgets::drawMenuItem( { SW_LOCKEY( "EdVerb", "Delete" ) } ) )
                _nodeGraph.requestNodeDeletion( _contextNodeID );
        }
        ed::Resume();
    }

    void AnimationGraphPanel::updateUnreachableIssues()
    {
        // 진입 노드(`entry`)에서 전환을 따라 닿지 못하는 상태는 재생되지 않는다.
        const AnimationGraphAsset& graph  = _model.getGraph();
        const GraphNode*           pEntry = graph.findEntryNode();
        // 노드 · 전환 · 진입이 그대로면 판정도 그대로다 — 프레임마다 목록 넷을 짓고 도달을 다시 셈하지 않는다.
        Hasher graphKey;
        graphKey.add( pEntry != nullptr ? pEntry->_id : 0u ).add( _model.getNodeCount() ).add( getLinkCount() );
        for ( const GraphNode& node : graph._listNode )
        {
            graphKey.add( node._id );
        }
        for ( const GraphLink& link : graph._listLink )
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
        for ( const GraphNode& node : graph._listNode )
        {
            listNode.push_back( node._id );
        }
        if ( pEntry != nullptr )
            listStartNode.push_back( pEntry->_id );
        vector<EditorNodeGraphRules::GraphEdge> listEdge;
        for ( const GraphLink& link : graph._listLink )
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
            _model.connectPins( fromPin, toPin );

        // 종류 표(포즈 노드 등록부)는 검색 팝업이 열린 프레임에만 읽는다.
        uint32 typeID{ 0 };
        float2 canvasPosition{};
        if ( _nodeGraph.drawAddNodePopup( SW_DELEGATE_METHOD( EditorNodeGraph::CollectNodeTypesDelegate, &AnimationGraphEditModel::collectNodeTypes, &_model ), typeID, canvasPosition ) )
            (void)_model.addNode( typeID, canvasPosition ); // 모르는 종류면 모델이 오류를 남긴다

        // 복사 · 잘라내기 · 붙여 넣기 · 복제(Ctrl+C · X · V · D). 잘라내기는 지우기 요청을 내므로 지우기 처리보다 먼저다.
        _nodeGraph.processEditCommands( getDocumentType().getID(), _model );
        _nodeGraph.applyModelRemovals( _model );
    }

    ReadResult AnimationGraphPanel::loadDocument( string_view path )
    {
        const ReadResult result = _model.loadDocument( path );
        if ( result == ReadResult::Invalid )
            return result;
        _preview.resetForDocument();
        _layerEditor.clearSelection();
        _poseDraftNodeID = 0;
        _nodeGraph.requestContentFit();
        return result;
    }

    bool AnimationGraphPanel::applyDocumentText( string_view text )
    {
        if ( EditorModelDocumentPanel::applyDocumentText( text ) == false )
            return false;
        _poseDraftNodeID = 0; // 초안은 되돌리기 앞 문서의 것이다
        _nodeGraph.requestContentFit();
        return true;
    }

    bool AnimationGraphPanel::saveDocument( AssetWriter& writer )
    {
        return _model.saveDocument( writer, getLoadedAssetPath() );
    }

    bool AnimationGraphPanel::tryGetGraphPin( uint32 pinID, EditorGraphPinInfo& outInfo ) const
    {
        bool bInput = false;
        if ( _model.tryDecodePin( pinID, bInput ) == false )
            return false;
        outInfo._type   = 0;
        outInfo._bInput = bInput;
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
            _model.selectNodeByID( _listSelectionOrder.back() );
        ed::LinkId   arrLink[1];
        const uint32 canvasLinkID = ed::GetSelectedLinks( arrLink, 1 ) > 0 ? static_cast<uint32>( arrLink[0].Get() ) : 0;
        if ( canvasLinkID != _canvasLinkID )
        {
            _canvasLinkID = canvasLinkID;
            _model.selectLinkByID( canvasLinkID );
        }
    }

    void AnimationGraphPanel::linkSelectedNodes()
    {
        if ( _listSelectionOrder.size() < 2 )
        {
            SW_LOG_WARNING_ID( "AnimationGraph.LinkSelectedNeedsTwo", "Link Selected needs two selected nodes (click one, Ctrl+click the other)" );
            return;
        }
        _model.connectNodes( _listSelectionOrder[_listSelectionOrder.size() - 2], _listSelectionOrder.back() );
    }

    uint32 AnimationGraphPanel::countConditionLinks() const
    {
        uint32 count{ 0 };
        for ( const GraphLink& link : _model.getGraph()._listLink )
        {
            count += link._condition != AnimationConditionType::None ? 1u : 0u;
        }
        return count;
    }

    uint32 AnimationGraphPanel::countUndeclaredParameterUses() const
    {
        return AnimationGraphEditModel::countUndeclaredParameterUses( _model.getGraph() );
    }

    uint32 AnimationGraphPanel::countBranchSections() const
    {
        uint32 count{ 0 };
        for ( const GraphNode& node : _model.getGraph()._listNode )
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
        for ( const GraphNode& node : _model.getGraph()._listNode )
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
        for ( const AnimationBoneMaskDef& mask : _model.getGraph()._listBoneMask )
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
        GraphNode* pNode = _model.editSelectedNode();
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
            (void)AnimationGraphEditModel::renameState( _model.editGraph(), pNode->_name, getDocumentEditRecorder(), stateName );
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
            const bool               bEntry        = pNode->_name == _model.getGraph()._entryNode;
            const ScopedEditorChrome disabledScope = EditorChrome::beginDisabled( bEntry );
            if ( EditorWidgets::drawButton( { EditorButtonType::Text, bEntry ? SW_LOCKEY( "EditorAnimationGraph", "StateIsEntry" ) : SW_LOCKEY( "EditorAnimationGraph", "StateSetEntry" ) } ) )
                (void)AnimationGraphEditModel::setEntryNode( _model.editGraph(), getDocumentEditRecorder(), pNode->_name );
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
            if ( ParameterEditor::drawPicker( "##poseWeight", "animationGraph.pose.weight", _model.getGraph(), weight, AnimationParameterType::Float, AnimationParameterType::Float, false ) )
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
                if ( ParameterEditor::drawPicker( "##sectionBranchParam", branchParamMark.c_str(), _model.getGraph(), branchParameter, AnimationParameterType::Bool, AnimationParameterType::Bool, true ) )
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
        if ( pType->isSatisfiedBy( result, node._name ) )
            AnimationGraphEditModel::setPoseNode( node._poseNode, getDocumentEditRecorder(), std::move( result ) );
    }

    void AnimationGraphPanel::drawTransitionList()
    {
        // 전이 목록 — 누르면 그 전이를 고른다(캔버스에서 링크를 눌러도 된다).
        ImGui::SeparatorText( SW_LOCKEY( "EdSection", "Transitions" ) );
        // 보이는 줄만 그린다 — 줄마다 끝 노드 둘을 찾으므로(노드 수에 비례) 모든 줄을 그리면 프레임마다 전이 수 × 노드 수다.
        const AnimationGraphAsset& graph = _model.getGraph();
        EditorVirtualList          virtualList( static_cast<int32>( graph._listLink.size() ) );
        while ( virtualList.step() )
        {
            for ( int32 row = virtualList.getBegin(); row < virtualList.getEnd(); ++row )
            {
                const size_t                            index = static_cast<size_t>( row );
                const GraphLink&                        link  = graph._listLink[index];
                const GraphNode* const                  pFrom = VectorUtil::findBy<&GraphNode::_id>( graph._listNode, link._fromNode );
                const GraphNode* const                  pTo   = VectorUtil::findBy<&GraphNode::_id>( graph._listNode, link._toNode );
                fixed_string<constant::buffer::kMax128> label;
                formatstring( label, "%# -> %#%#", pFrom != nullptr ? pFrom->_name.c_str() : "?", pTo != nullptr ? pTo->_name.c_str() : "?",
                              link._condition != AnimationConditionType::None ? "  [if]" : "" );
                const ScopedEditorID idScope( static_cast<int32>( link._id ) );
                if ( EditorWidgets::drawSelectable( { label.c_str(), link._id == _model.getSelectedLinkID() } ) )
                    _model.selectLinkByID( link._id );
                EditorAutomationTags::recordFormat( "animationGraph.link.%#", static_cast<uint64>( index ) );
            }
        }
    }

    void AnimationGraphPanel::drawTransitionCondition()
    {
        GraphLink* pLink = _model.editSelectedLink();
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
        if ( ParameterEditor::drawPicker( "##conditionParam", "animationGraph.condition.param", _model.getGraph(), pLink->_parameter, type, otherType, false ) )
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
                            AnimationGraphEditModel::fitParameter( _model.editGraph(), pLink->_parameter, AnimationParameterType::Float, AnimationParameterType::Bool );
                        }
                        else if ( pLink->_condition == AnimationConditionType::Trigger )
                        {
                            AnimationGraphEditModel::fitParameter( _model.editGraph(), pLink->_parameter, AnimationParameterType::Trigger, AnimationParameterType::Trigger );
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

    AnimationGraphPanel::LayerEditor::LayerEditor()
        : _textDraft{}
        , _selectedLayer{}
        , _selectedMask{}
        , _skeletonPath{}
        , _pSkeleton{}
        , _listBoneRow{}
        , _builtMaskKey{ 0 }
        , _listMissingBone{}
        , _selectedBone{}
        , _paintWeight{ 1.0f }
    {
    }

    void AnimationGraphPanel::LayerEditor::clearSelection()
    {
        _selectedLayer.clear();
        _selectedMask.clear();
        _selectedBone = hashed_string{};
        _textDraft.reset();
    }

    const utf8* AnimationGraphPanel::LayerEditor::draw( AnimationGraphAsset& inoutGraph )
    {
        // 다른 문서 · Undo 로 목록이 줄었으면 고른 순번을 놓는다.
        if ( _selectedLayer.isActiveInRange( inoutGraph._listLayer.size() ) == false )
            _selectedLayer.clear();
        if ( _selectedMask.isActiveInRange( inoutGraph._listBoneMask.size() ) == false )
            _selectedMask.clear();
        const utf8* pLayerEdit = drawLayers( inoutGraph );
        const utf8* pMaskEdit  = drawBoneMasks( inoutGraph );
        return pLayerEdit != nullptr ? pLayerEdit : pMaskEdit;
    }

    const utf8* AnimationGraphPanel::LayerEditor::drawLayers( AnimationGraphAsset& inoutGraph )
    {
        const utf8* pEdit = drawLayerList( inoutGraph );

        vector<AnimationGraphLayerDef>& listLayer = inoutGraph._listLayer;
        if ( _selectedLayer.isActiveInRange( listLayer.size() ) == false )
            return pEdit;
        AnimationGraphLayerDef& layer = listLayer[static_cast<size_t>( _selectedLayer.get() )];
        {
            const ScopedEditorID idScope( "layerDetail" );
            drawLayerIdentityRows( inoutGraph, layer, pEdit );
            drawLayerBlendRows( inoutGraph, layer, pEdit );
        }
        return pEdit;
    }

    const utf8* AnimationGraphPanel::LayerEditor::drawLayerList( AnimationGraphAsset& inoutGraph )
    {
        const utf8*                     pEdit     = nullptr;
        vector<AnimationGraphLayerDef>& listLayer = inoutGraph._listLayer;
        ImGui::SeparatorText( SW_LOCKEY( "EdSection", "Layers" ) );
        if ( listLayer.empty() )
            EditorWidgets::drawEmptyHint( SW_LOCKEY( "EditorAnimationGraph", "NoLayersHint" ) );
        for ( size_t index = 0; index < listLayer.size(); ++index )
        {
            const AnimationGraphLayerDef&           layer = listLayer[index];
            fixed_string<constant::buffer::kMax128> label;
            formatstring( label, "%#  (%#, %#)", layer._name.c_str(), layer._slotName.empty() ? layer._clipName.c_str() : layer._slotName.c_str(),
                          layer._maskName.empty() ? "all bones" : layer._maskName.c_str() );
            const ScopedEditorID idScope( static_cast<int32>( index ) );
            if ( EditorWidgets::drawSelectable( { label.c_str(), _selectedLayer.isSelected( static_cast<int32>( index ) ) } ) )
                _selectedLayer.select( static_cast<int32>( index ) );
            EditorAutomationTags::recordFormat( "animationGraph.layer.%#", static_cast<uint64>( index ) );
        }

        if ( EditorWidgets::drawButton( { EditorButtonType::Text, SW_LOCKEY( "EdText", "AddLayer" ) } ) )
        {
            _selectedLayer.select( AnimationGraphLayerEditModel::addLayer( inoutGraph ) );
            pEdit = "Add Animation Layer";
        }
        EditorAutomationTags::record( "animationGraph.layer.add" );
        EditorWidgets::drawTooltip( SW_LOCKEY( "EditorAnimationGraph", "AddLayerTip" ) );
        const int32 layerCount = static_cast<int32>( listLayer.size() );
        const bool  bSelected  = _selectedLayer.isActiveInRange( listLayer.size() );
        {
            const ScopedEditorChrome disabledScope = EditorChrome::beginDisabled( bSelected == false );
            if ( EditorWidgets::drawInlineButton( { EditorButtonType::Text, EditorThemeUtil::makeStableLabel( SW_LOCKEY( "EdVerb", "Remove" ), "Remove##layer" ) } ) &&
                 AnimationGraphLayerEditModel::removeLayer( inoutGraph, _selectedLayer.get() ) )
            {
                _selectedLayer.clear();
                pEdit = "Remove Animation Layer";
            }
            EditorAutomationTags::record( "animationGraph.layer.remove" );
            // 레이어는 적은 순서대로 얹으므로 순서가 결과를 바꾼다(뒤의 레이어가 위다).
            {
                const ScopedEditorChrome disabledInnerScope = EditorChrome::beginDisabled( bSelected == false || _selectedLayer.isSelected( 0 ) );
                if ( EditorWidgets::drawInlineButton( EditorWidgets::ButtonDesc::arrow( "##layerUp", ImGuiDir_Up ) ) )
                {
                    _selectedLayer.select( AnimationGraphLayerEditModel::moveLayer( inoutGraph, _selectedLayer.get(), AnimationGraphPanelInternal::kLayerMoveUp ) );
                    pEdit = "Reorder Animation Layers";
                }
            }
            {
                const ScopedEditorChrome disabledInnerScope = EditorChrome::beginDisabled( bSelected == false || _selectedLayer.get() + 1 >= layerCount );
                if ( EditorWidgets::drawInlineButton( EditorWidgets::ButtonDesc::arrow( "##layerDown", ImGuiDir_Down ) ) )
                {
                    _selectedLayer.select( AnimationGraphLayerEditModel::moveLayer( inoutGraph, _selectedLayer.get(), 1 ) );
                    pEdit = "Reorder Animation Layers";
                }
            }
        }
        EditorWidgets::drawTooltip( SW_LOCKEY( "EditorAnimationGraph", "LayerOrderTip" ) );
        return pEdit;
    }

    void AnimationGraphPanel::LayerEditor::drawLayerIdentityRows( AnimationGraphAsset& inoutGraph, AnimationGraphLayerDef& inoutLayer, const utf8*& pInoutEdit )
    {
        string committed;
        EditorWidgets::drawPropertyRowLabel( SW_LOCKEY( "EdWidget", "Name" ) );
        if ( EditorWidgets::drawCommittedText( "##layerName", _textDraft, inoutLayer._name.view(), committed ) )
        {
            const hashed_string name( committed.c_str() );
            const bool          bTaken = name != inoutLayer._name && inoutGraph.findLayer( name ) != nullptr;
            if ( committed.empty() || bTaken )
            {
                SW_LOG_WARNING_ID( "AnimationGraphLayers.LayerNameEmptyAlready", "Layer name '%#' is empty or already used - the name stays '%#'", committed.c_str(), inoutLayer._name.c_str() );
            }
            else if ( name != inoutLayer._name )
            {
                inoutLayer._name = name;
                pInoutEdit       = "Rename Animation Layer";
            }
        }
        EditorWidgets::drawPropertyRowLabel( SW_LOCKEY( "EdWidget", "Clip" ) );
        if ( EditorWidgets::drawCommittedText( "##layerClip", _textDraft, inoutLayer._clipName.view(), committed ) )
        {
            if ( committed.empty() )
            {
                SW_LOG_WARNING_ID( "AnimationGraphLayers.LayerNeedsClipClip", "A layer needs a clip or a slot - the clip stays '%#'", inoutLayer._clipName.c_str() );
            }
            else
            {
                inoutLayer._clipName = hashed_string( committed.c_str() );
                inoutLayer._slotName = hashed_string{}; // 레이어는 클립과 슬롯 중 하나만 든다
                pInoutEdit           = "Edit Animation Layer";
            }
        }
        EditorWidgets::drawTooltip( SW_LOCKEY( "EditorAnimationGraph", "LayerClipTip" ) );
        EditorWidgets::drawPropertyRowLabel( "Slot" );
        if ( EditorWidgets::drawCommittedText( "##layerSlot", _textDraft, inoutLayer._slotName.view(), committed ) && committed.empty() == false )
        {
            inoutLayer._slotName = hashed_string( committed.c_str() );
            inoutLayer._clipName = hashed_string{};
            pInoutEdit           = "Edit Animation Layer";
        }

        EditorWidgets::drawPropertyRowLabel( SW_LOCKEY( "EdWidget", "Mask" ) );
        if ( const EditorWidgets::ScopedMenu combo = EditorWidgets::beginCombo( "##layerMask", inoutLayer._maskName.empty() ? "(all bones)" : inoutLayer._maskName.c_str() ) )
        {
            if ( EditorWidgets::drawSelectable( { "(all bones)", inoutLayer._maskName.empty() } ) )
            {
                inoutLayer._maskName = hashed_string{};
                pInoutEdit           = "Edit Animation Layer";
            }
            for ( const AnimationBoneMaskDef& mask : inoutGraph._listBoneMask )
            {
                if ( EditorWidgets::drawSelectable( { mask._name.c_str(), inoutLayer._maskName == mask._name } ) )
                {
                    inoutLayer._maskName = mask._name;
                    pInoutEdit           = "Edit Animation Layer";
                }
            }
        }
        EditorWidgets::drawTooltip( SW_LOCKEY( "EditorAnimationGraph", "LayerMaskTip" ) );
    }

    void AnimationGraphPanel::LayerEditor::drawLayerBlendRows( const AnimationGraphAsset& graph, AnimationGraphLayerDef& inoutLayer, const utf8*& pInoutEdit )
    {
        EditorWidgets::drawPropertyRowLabel( SW_LOCKEY( "EdWidget", "Weight" ) );
        EditorWidgets::sliderFloat( SW_WIDGET_ID( "##layerWeight" ), &inoutLayer._weight, 0.0f, 1.0f, "%.2f", ImGuiSliderFlags_AlwaysClamp );
        if ( ImGui::IsItemDeactivatedAfterEdit() )
            pInoutEdit = "Edit Animation Layer";
        EditorWidgets::drawTooltip( SW_LOCKEY( "EditorAnimationGraph", "LayerWeightTip" ) );
        EditorWidgets::drawPropertyRowLabel( SW_LOCKEY( "EdWidget", "WeightParam" ) );
        if ( ParameterEditor::drawPicker( "##layerWeightParam", "animationGraph.layer.weightParam", graph, inoutLayer._weightParameter, AnimationParameterType::Float,
                                          AnimationParameterType::Float, true ) )
            pInoutEdit = "Edit Animation Layer";
        EditorWidgets::drawTooltip( SW_LOCKEY( "EditorAnimationGraph", "LayerWeightParamTip" ) );

        EditorWidgets::drawPropertyRowLabel( SW_LOCKEY( "EdWidget", "Blend" ) );
        if ( EditorWidgets::comboEnum( SW_WIDGET_ID( "##layerBlend" ), inoutLayer._blend ) )
            pInoutEdit = "Edit Animation Layer";
        EditorWidgets::drawTooltip( SW_LOCKEY( "EditorAnimationGraph", "LayerBlendTip" ) );
        EditorWidgets::drawPropertyRowLabel( SW_LOCKEY( "EdWidget", "Loop" ) );
        bool bLoop = inoutLayer._loopMode == LoopMode::Loop; // 체크 상자는 Once · Loop 둘만 고른다(레이어는 왕복을 못 한다)
        if ( EditorWidgets::drawToggle( { EditorToggleType::Checkbox, "##layerLoop", &bLoop } ) )
        {
            inoutLayer._loopMode = bLoop ? LoopMode::Loop : LoopMode::Once;
            pInoutEdit           = "Edit Animation Layer";
        }
        EditorWidgets::drawPropertyRowLabel( SW_LOCKEY( "EdWidget", "HalfLife" ) );
        (void)EditorWidgets::dragDuration( SW_WIDGET_ID( "##layerHalfLife" ), inoutLayer._halfLife, Duration::zero(), Duration::fromSeconds( 2 ), inoutLayer._halfLife > Duration::zero() ? "%.2f s" : "(immediate)" );
        if ( ImGui::IsItemDeactivatedAfterEdit() )
            pInoutEdit = "Edit Animation Layer";
        EditorWidgets::drawTooltip( SW_LOCKEY( "EditorAnimationGraph", "LayerHalfLifeTip" ) );
    }

    const utf8* AnimationGraphPanel::LayerEditor::drawBoneMasks( AnimationGraphAsset& inoutGraph )
    {
        const utf8* pEdit = drawMaskList( inoutGraph );

        vector<AnimationBoneMaskDef>& listMask = inoutGraph._listBoneMask;
        if ( _selectedMask.isActiveInRange( listMask.size() ) == false )
            return pEdit;
        AnimationBoneMaskDef& mask = listMask[static_cast<size_t>( _selectedMask.get() )];
        {
            const ScopedEditorID idScope( "maskDetail" );
            drawMaskSourceRows( inoutGraph, mask, pEdit );
            drawMaskEntries( mask, pEdit );
            drawMaskHierarchy( mask, pEdit );
        }
        return pEdit;
    }

    const utf8* AnimationGraphPanel::LayerEditor::drawMaskList( AnimationGraphAsset& inoutGraph )
    {
        const utf8*                   pEdit    = nullptr;
        vector<AnimationBoneMaskDef>& listMask = inoutGraph._listBoneMask;
        ImGui::SeparatorText( SW_LOCKEY( "EdSection", "BoneMasks" ) );
        if ( listMask.empty() )
            EditorWidgets::drawEmptyHint( SW_LOCKEY( "EditorAnimationGraph", "NoBoneMasksHint" ) );
        for ( size_t index = 0; index < listMask.size(); ++index )
        {
            const AnimationBoneMaskDef&             mask = listMask[index];
            fixed_string<constant::buffer::kMax128> label;
            formatstring( label, "%#  (bones %#%#)", mask._name.c_str(), static_cast<uint64>( mask._listEntry.size() ),
                          mask._filePath.empty() ? "" : ", preset" );
            const ScopedEditorID idScope( static_cast<int32>( index ) );
            if ( EditorWidgets::drawSelectable( { label.c_str(), _selectedMask.isSelected( static_cast<int32>( index ) ) } ) )
                _selectedMask.select( static_cast<int32>( index ) );
            EditorAutomationTags::recordFormat( "animationGraph.mask.%#", static_cast<uint64>( index ) );
        }

        if ( EditorWidgets::drawButton( { EditorButtonType::Text, SW_LOCKEY( "EdText", "AddMask" ) } ) )
        {
            _selectedMask.select( AnimationGraphLayerEditModel::addMask( inoutGraph, getRootBoneName() ) );
            pEdit = "Add Bone Mask";
        }
        EditorAutomationTags::record( "animationGraph.mask.add" );
        EditorWidgets::drawTooltip( SW_LOCKEY( "EditorAnimationGraph", "AddBoneMaskTip" ) );
        const bool                    bSelected = _selectedMask.isActiveInRange( listMask.size() );
        const AnimationGraphLayerDef* pUser =
            bSelected ? AnimationGraphLayerEditModel::findLayerUsingMask( inoutGraph, listMask[static_cast<size_t>( _selectedMask.get() )]._name ) : nullptr;
        // 레이어가 쓰는 마스크를 지우면 저장한 그래프가 로드 오류가 된다 — 그 레이어의 마스크를 먼저 바꾼다.
        {
            const ScopedEditorChrome disabledScope = EditorChrome::beginDisabled( bSelected == false || pUser != nullptr );
            if ( EditorWidgets::drawInlineButton( { EditorButtonType::Text, EditorThemeUtil::makeStableLabel( SW_LOCKEY( "EdVerb", "Remove" ), "Remove##mask" ) } ) && AnimationGraphLayerEditModel::removeMask( inoutGraph, _selectedMask.get() ) )
            {
                _selectedMask.clear();
                pEdit = "Remove Bone Mask";
            }
        }
        EditorAutomationTags::record( "animationGraph.mask.remove" );
        if ( pUser != nullptr && EditorWidgets::isTooltipHovered() )
            EditorWidgets::showTooltip( SW_LOCKEYFORMAT( "EdFormat", "UsedByLayer", TextArgumentList().addText( "layer", pUser->_name.c_str() ) ).c_str() );
        return pEdit;
    }

    void AnimationGraphPanel::LayerEditor::drawMaskSourceRows( AnimationGraphAsset& inoutGraph, AnimationBoneMaskDef& inoutMask, const utf8*& pInoutEdit )
    {
        string committed;
        EditorWidgets::drawPropertyRowLabel( SW_LOCKEY( "EdWidget", "Name" ) );
        if ( EditorWidgets::drawCommittedText( "##maskName", _textDraft, inoutMask._name.view(), committed ) && AnimationGraphLayerEditModel::renameMask( inoutGraph, inoutMask, hashed_string( committed.c_str() ) ) )
            pInoutEdit = "Rename Bone Mask";

        // 프리셋 파일을 고르면 그 파일을 읽어 항목을 채우고, 비우면 지금 항목을 그래프에 바로 적는다.
        string presetPath = inoutMask._filePath;
        if ( EditorWidgets::drawAssetSlot( SW_LOCKEY( "EdWidget", "Preset" ), presetPath, ".bonemask.xml" ) )
        {
            const BoneMaskPresetResult result = AnimationGraphLayerEditModel::applyMaskPreset( inoutMask, presetPath );
            if ( result == BoneMaskPresetResult::Embedded )
                pInoutEdit = "Embed Bone Mask";
            else if ( result == BoneMaskPresetResult::Loaded )
                pInoutEdit = "Use Bone Mask Preset";
        }
        EditorWidgets::drawTooltip( SW_LOCKEY( "EditorAnimationGraph", "BoneMaskPresetTip" ) );
    }

    void AnimationGraphPanel::LayerEditor::drawMaskEntries( AnimationBoneMaskDef& inoutMask, const utf8*& pInoutEdit )
    {
        // 프리셋의 항목은 그 파일이 원본이다 — 여기서 고치면 저장할 때 버려지므로 보이기만 한다.
        const bool bPreset = inoutMask._filePath.empty() == false;
        {
            const ScopedEditorChrome disabledScope = EditorChrome::beginDisabled( bPreset );
            string                   committed;
            size_t                   removeIndex = inoutMask._listEntry.size();
            if ( const ScopedEditorTable table = EditorWidgets::beginHeaderTable( "##maskEntries",
                                                                                  {
                                                                                      EditorWidgets::TableColumn::stretch( "Bone", AnimationGraphPanelInternal::kBoneColumnWeight ),
                                                                                      EditorWidgets::TableColumn::stretch( "Weight", 2.0f ),
                                                                                      {"Children", ImGuiTableColumnFlags_WidthFixed},
                                                                                      {"##remove", ImGuiTableColumnFlags_WidthFixed}
            },
                                                                                  ImGuiTableFlags_SizingStretchProp | ImGuiTableFlags_RowBg ) )
            {
                for ( size_t entryIndex = 0; entryIndex < inoutMask._listEntry.size(); ++entryIndex )
                {
                    AnimationBoneMaskDef::Entry& entry = inoutMask._listEntry[entryIndex];
                    const ScopedEditorID         idScope( static_cast<int32>( entryIndex ) );
                    ImGui::TableNextRow();
                    ImGui::TableNextColumn();
                    if ( EditorWidgets::drawCommittedText( "##bone", _textDraft, entry._bone.view(), committed ) )
                    {
                        if ( committed.empty() )
                        {
                            SW_LOG_WARNING_ID( "AnimationGraphLayers.BoneMaskEntryNeeds", "A bone mask entry needs a bone name - it stays '%#'", entry._bone.c_str() );
                        }
                        else
                        {
                            entry._bone = hashed_string( committed.c_str() );
                            pInoutEdit  = "Edit Bone Mask";
                        }
                    }
                    ImGui::TableNextColumn();
                    EditorWidth::fill().applyToNextItem();
                    EditorWidgets::sliderFloat( SW_WIDGET_ID( "##weight" ), &entry._weight, 0.0f, 1.0f, "%.2f", ImGuiSliderFlags_AlwaysClamp );
                    if ( ImGui::IsItemDeactivatedAfterEdit() )
                        pInoutEdit = "Edit Bone Mask";
                    ImGui::TableNextColumn();
                    bool bPropagate = entry._bPropagate == SW_TRUE;
                    if ( EditorWidgets::drawToggle( { EditorToggleType::Checkbox, "##children", &bPropagate } ) )
                    {
                        entry._bPropagate = bPropagate ? SW_TRUE : SW_FALSE;
                        pInoutEdit        = "Edit Bone Mask";
                    }
                    EditorWidgets::drawTooltip( SW_LOCKEY( "EditorAnimationGraph", "BoneMaskChildrenTip" ) );
                    ImGui::TableNextColumn();
                    // 항목이 없는 마스크는 로드 오류다 — 마지막 하나는 지우지 못한다.
                    {
                        const ScopedEditorChrome disabledInnerScope = EditorChrome::beginDisabled( inoutMask._listEntry.size() <= 1 );
                        if ( EditorWidgets::drawButton( { EditorButtonType::SmallText, "x" } ) )
                            removeIndex = entryIndex;
                    }
                }
            }
            if ( removeIndex < inoutMask._listEntry.size() )
            {
                VectorUtil::removeAt( inoutMask._listEntry, removeIndex );
                pInoutEdit = "Edit Bone Mask";
            }
            if ( EditorWidgets::drawButton( { EditorButtonType::Text, SW_LOCKEY( "EdText", "AddBone" ) } ) )
            {
                AnimationGraphLayerEditModel::addMaskEntry( inoutMask, getRootBoneName() );
                pInoutEdit = "Edit Bone Mask";
            }
            EditorAutomationTags::record( "animationGraph.mask.addBone" );
        }
    }

    hashed_string AnimationGraphPanel::LayerEditor::getRootBoneName() const
    {
        const bool bHasBone = _pSkeleton != nullptr && _pSkeleton->getBoneCount() > 0;
        return bHasBone ? _pSkeleton->getBone( 0 )._name : hashed_string{};
    }

    void AnimationGraphPanel::LayerEditor::applySkeletonPath()
    {
        const string_view path( _skeletonPath.c_str() );
        _selectedBone = hashed_string{};
        // 읽지 못하면 공유 캐시가 이유를 남긴다 — 계층 보기는 비우고 안내 글을 보인다(빈 스켈레톤으로 보이지 않는다).
        _pSkeleton = path.empty() ? nullptr : SharedAssetCache<Skeleton>::load( path );
    }

    void AnimationGraphPanel::LayerEditor::drawBoneRow( const BoneMaskBoneRow& row, uint32 rowIndex )
    {
        const ScopedEditorID idScope( static_cast<int32>( rowIndex ) );
        const float32        indent    = ImGui::GetStyle().IndentSpacing * static_cast<float32>( row._depth );
        const float32        barWidth  = EditorChrome::measureColumns( AnimationGraphPanelInternal::kWeightBarColumns );
        const ImVec2         start     = ImGui::GetCursorScreenPos();
        const float32        height    = ImGui::GetTextLineHeight();
        const float32        barTop    = start.y + height * AnimationGraphPanelInternal::kWeightBarTopRatio;
        const float32        barBottom = start.y + height * AnimationGraphPanelInternal::kWeightBarBottomRatio;
        // 가중치 막대는 데이터라 강조색이다(바탕 칸 위에 값만큼). 이름은 이 본의 항목이면 본문 색, 물려받았거나 닿지 않으면 흐린 색이다.
        ImDrawList* pDrawList = ImGui::GetWindowDrawList();
        pDrawList->AddRectFilled( ImVec2( start.x, barTop ), ImVec2( start.x + barWidth, barBottom ), EditorColorUtil::toImU32( SW_THEME_COLOR( "Base", "FrameBg" ) ) );
        if ( row._weight > 0.0f )
            pDrawList->AddRectFilled( ImVec2( start.x, barTop ), ImVec2( start.x + barWidth * row._weight, barBottom ), EditorColorUtil::toImU32( SW_THEME_COLOR( "Base", "Accent" ) ) );
        const bool                              bExplicit = row._source == BoneMaskWeightSource::Subtree || row._source == BoneMaskWeightSource::Bone;
        const int32                             percent   = MathUtil::roundToInt<int32>( row._weight * constant::ratio::kPercent<float32> );
        fixed_string<constant::buffer::kMax128> label;
        formatstring( label, "%#  %#%%", row._bone.c_str(), percent );
        ImGui::SetCursorScreenPos( ImVec2( start.x + barWidth + ImGui::GetStyle().ItemSpacing.x + indent, start.y ) );
        {
            ScopedEditorStyle textColor;
            if ( bExplicit == false )
                textColor.push( ScopedEditorStyle::ColorValue{ ImGuiCol_Text, SW_THEME_COLOR( "Base", "TextMuted" ) } );
            if ( EditorWidgets::drawSelectable( { label.c_str(), _selectedBone == row._bone } ) )
                _selectedBone = row._bone;
        }
        EditorWidgets::drawTooltip( LocalizedText::findEnum( row._source ) );
        EditorAutomationTags::recordFormat( "animationGraph.mask.bone.%#", static_cast<uint64>( rowIndex ) );
    }

    void AnimationGraphPanel::LayerEditor::drawMaskHierarchy( AnimationBoneMaskDef& inoutMask, const utf8*& pInoutEdit )
    {
        ImGui::SeparatorText( SW_LOCKEY( "EdSection", "SkeletonView" ) );
        EditorWidgets::drawPropertyRowLabel( SW_LOCKEY( "EdWidget", "Skeleton" ), SW_LOCKEY( "EditorAnimationGraph", "MaskSkeletonTip" ) );
        if ( EditorWidgets::drawAssetPathField( "##maskSkeleton", _skeletonPath, "*.skeleton.xml", ".skeleton.xml", "animationGraph.mask.skeleton" )._bDeactivatedAfterEdit )
            applySkeletonPath();
        if ( _pSkeleton == nullptr )
        {
            _listBoneRow.clear();
            _listMissingBone.clear();
            EditorWidgets::drawEmptyHint( SW_LOCKEY( "EditorAnimationGraph", "MaskNoSkeletonHint" ) );
            return;
        }
        // 스켈레톤 · 마스크 항목이 그대로면 펼친 줄도 그대로다 — 마스크를 고른 동안 프레임마다 본 수 × 항목 수를 다시 셈하지 않는다.
        Hasher          maskKey;
        const Skeleton& skeleton = *_pSkeleton;
        maskKey.add( static_cast<uint64>( reinterpret_cast<uintptr_t>( &skeleton ) ) ).add( skeleton.getBoneCount() ).add( inoutMask._name ).add( static_cast<uint32>( inoutMask._listEntry.size() ) );
        for ( const AnimationBoneMaskDef::Entry& entry : inoutMask._listEntry )
        {
            maskKey.add( entry._bone ).add( entry._weight ).add( entry._bPropagate );
        }
        if ( maskKey.finish() != _builtMaskKey || _listBoneRow.empty() )
        {
            BoneMaskHierarchy::rebuild( *_pSkeleton, inoutMask, _listBoneRow, _listMissingBone );
            _builtMaskKey = maskKey.finish();
        }
        // 스켈레톤에 없는 본은 런타임이 마스크를 버리는 오류다 — 색만이 아니라 이름과 함께 알린다.
        if ( _listMissingBone.empty() == false )
        {
            string names;
            StringUtil::appendJoined( names, _listMissingBone, ", ", []( const hashed_string& bone )
            { return bone.c_str(); } );
            const ScopedEditorStyle textColor{
                { ImGuiCol_Text, SW_THEME_COLOR( "Signal", "Error" ) }
            };
            ImGui::TextWrapped( "%s", SW_LOCKEYFORMAT( "EdFormat", "MaskMissingBones", TextArgumentList().addText( "bones", names.c_str() ) ).c_str() );
        }
        const float32 treeHeight = ImGui::GetTextLineHeightWithSpacing() * AnimationGraphPanelInternal::kBoneTreeLines;
        if ( const ScopedEditorChild childScope = EditorWidgets::beginChild( "##maskBones", EditorSize{ EditorWidth::inherit(), EditorHeight::measured( treeHeight ) }, ImGuiChildFlags_Borders ) )
        {
            EditorVirtualList virtualList( static_cast<int32>( _listBoneRow.size() ) ); // 보이는 줄만 그린다(본 수백 개 스켈레톤)
            while ( virtualList.step() )
            {
                for ( int32 rowIndex = virtualList.getBegin(); rowIndex < virtualList.getEnd(); ++rowIndex )
                {
                    drawBoneRow( _listBoneRow[static_cast<size_t>( rowIndex )], static_cast<uint32>( rowIndex ) );
                }
            }
        }

        const BoneMaskBoneRow* pSelected = nullptr;
        for ( const BoneMaskBoneRow& row : _listBoneRow )
        {
            if ( row._bone == _selectedBone )
                pSelected = &row;
        }
        if ( pSelected == nullptr )
        {
            EditorWidgets::drawEmptyHint( SW_LOCKEY( "EditorAnimationGraph", "MaskPickBoneHint" ) );
            return;
        }
        ImGui::TextUnformatted( pSelected->_bone.c_str() );
        ImGui::SameLine();
        ImGui::TextDisabled( "%s", LocalizedText::findEnum( pSelected->_source ) );
        // 프리셋의 항목은 그 파일이 원본이다 — 칠하면 저장할 때 버려지므로 보이기만 한다.
        {
            const ScopedEditorChrome disabledScope = EditorChrome::beginDisabled( inoutMask._filePath.empty() == false );
            EditorWidgets::drawPropertyRowLabel( SW_LOCKEY( "EdWidget", "Weight" ) );
            EditorWidgets::sliderFloat( SW_WIDGET_ID( "##paintWeight" ), &_paintWeight, 0.0f, 1.0f, "%.2f", ImGuiSliderFlags_AlwaysClamp );
            EditorAutomationTags::record( "animationGraph.mask.paintWeight" );
            if ( EditorWidgets::drawButton( { EditorButtonType::Text, SW_LOCKEY( "EditorAnimationGraph", "PaintSubtree" ) } ) && BoneMaskHierarchy::paintWeight( inoutMask, _selectedBone, _paintWeight, BoneMaskPaintScope::Subtree ) )
                pInoutEdit = "Paint Bone Mask";
            EditorAutomationTags::record( "animationGraph.mask.paintSubtree" );
            EditorWidgets::drawTooltip( SW_LOCKEY( "EditorAnimationGraph", "PaintSubtreeTip" ) );
            if ( EditorWidgets::drawInlineButton( { EditorButtonType::Text, SW_LOCKEY( "EditorAnimationGraph", "PaintBone" ) } ) && BoneMaskHierarchy::paintWeight( inoutMask, _selectedBone, _paintWeight, BoneMaskPaintScope::Bone ) )
                pInoutEdit = "Paint Bone Mask";
            EditorAutomationTags::record( "animationGraph.mask.paintBone" );
            EditorWidgets::drawTooltip( SW_LOCKEY( "EditorAnimationGraph", "PaintBoneTip" ) );
            const bool bHasEntry = pSelected->_source == BoneMaskWeightSource::Subtree || pSelected->_source == BoneMaskWeightSource::Bone;
            {
                const ScopedEditorChrome disabledInnerScope = EditorChrome::beginDisabled( bHasEntry == false );
                if ( EditorWidgets::drawInlineButton( { EditorButtonType::Text, EditorThemeUtil::makeStableLabel( SW_LOCKEY( "EdVerb", "Reset" ), "Reset##maskBone" ) } ) && BoneMaskHierarchy::resetBone( inoutMask, _selectedBone ) )
                    pInoutEdit = "Reset Bone Mask Bone";
            }
            EditorAutomationTags::record( "animationGraph.mask.resetBone" );
            EditorWidgets::drawTooltip( SW_LOCKEY( "EditorAnimationGraph", "ResetBoneTip" ) );
        }
    }

    // shortcut: 파라미터 탭의 글은 아직 현지화 키(SW_LOCKEY)가 아니다. 키를 더하면 원문 · ko 표를 --gather-text 로 다시 지어야 해서, 빌드한 App 으로 수집을 돌릴 때 함께 옮긴다.
    bool AnimationGraphPanel::ParameterEditor::draw( AnimationGraphAsset& inoutGraph, const DocumentEditRecorder& recorder )
    {
        bool bEdited = false;
        // 종류마다 더하기 단추 하나(유니티 Parameters 탭의 + 메뉴). 새 이름은 겹치지 않게 모델이 짓는다.
        for ( const AnimationParameterType type : AnimationGraphPanelInternal::kArrAcceptedParameterType )
        {
            fixed_string<constant::buffer::kMax32> label;
            formatstring( label, "Add %#", EnumNameCache::getEnumName( type ) );
            const EditorWidgets::ButtonDesc addDesc{ EditorButtonType::SmallText, label.c_str() };
            const bool                      bAdd = type != AnimationParameterType::Float ? EditorWidgets::drawInlineButton( addDesc ) : EditorWidgets::drawButton( addDesc ); // 첫 단추는 새 줄에서 시작한다
            if ( bAdd )
            {
                AnimationGraphEditModel::addParameter( inoutGraph, recorder, type );
                bEdited = true;
            }
            EditorAutomationTags::recordFormat( "animationGraph.parameter.add.%#", EnumNameCache::getEnumName( type ) );
        }
        if ( inoutGraph._listParameter.empty() )
        {
            EditorWidgets::drawEmptyHint( "No parameters yet. Transition conditions, layer weights and montage branches pick their parameter from this list." );
            return bEdited;
        }

        hashed_string removeName{};
        AnimationGraphEditModel::collectParameterUseCounts( inoutGraph, _useCount );
        if ( const ScopedEditorTable table = EditorWidgets::beginHeaderTable( "##parameters",
                                                                              {
                                                                                  EditorWidgets::TableColumn::stretch( "Name", AnimationGraphPanelInternal::kParameterNameColumnWeight ),
                                                                                  {    "Type", ImGuiTableColumnFlags_WidthFixed},
                                                                                  EditorWidgets::TableColumn::stretch( "Default", AnimationGraphPanelInternal::kDefaultColumnWeight ),
                                                                                  {    "Uses", ImGuiTableColumnFlags_WidthFixed},
                                                                                  {"##remove", ImGuiTableColumnFlags_WidthFixed},
        },
                                                                              ImGuiTableFlags_SizingStretchProp ) )
        {
            for ( size_t index = 0; index < inoutGraph._listParameter.size(); ++index )
            {
                // 사본으로 읽는다 — 이름 바꾸기 · 종류 바꾸기가 이 칸을 고친다.
                const AnimationParameterEntry entry = inoutGraph._listParameter[index];
                const ScopedEditorID          idScope( static_cast<int32>( index ) );
                ImGui::TableNextRow();

                // 이름: 치는 동안은 버퍼에 두고 칸을 떠날 때 한 번 바꾼다(쓰는 칸도 함께 따라간다).
                ImGui::TableNextColumn();
                string newName;
                if ( EditorWidgets::drawCommittedText( "##name", _nameDraft, entry._name.view(), newName ) )
                {
                    AnimationGraphEditModel::renameParameter( inoutGraph, recorder, entry._name, hashed_string( newName.c_str() ) );
                    bEdited = true;
                }
                EditorAutomationTags::recordFormat( "animationGraph.parameter.%#.name", static_cast<uint64>( index ) );

                ImGui::TableNextColumn();
                if ( const EditorWidgets::ScopedMenu combo = EditorWidgets::beginCombo( "##type", EnumNameCache::getEnumName( entry._type ) ) )
                {
                    for ( const AnimationParameterType type : AnimationGraphPanelInternal::kArrAcceptedParameterType )
                    {
                        if ( EditorWidgets::drawSelectable( { EnumNameCache::getEnumName( type ), type == entry._type } ) && type != entry._type )
                        {
                            AnimationGraphEditModel::setParameterType( inoutGraph, recorder, entry._name, type );
                            bEdited = true;
                        }
                        EditorAutomationTags::recordFormat( "animationGraph.parameter.%#.type.%#", static_cast<uint64>( index ), EnumNameCache::getEnumName( type ) );
                    }
                }
                EditorAutomationTags::recordFormat( "animationGraph.parameter.%#.type", static_cast<uint64>( index ) );

                // 기본값: 실수는 끄는 동안 칸에 바로 쓰고 놓을 때 한 번 알린다(전이 비교값 칸과 같은 꼴). 트리거는 늘 꺼진 채 시작한다.
                ImGui::TableNextColumn();
                if ( entry._type == AnimationParameterType::Float )
                {
                    EditorWidth::fill().applyToNextItem();
                    float32& value = inoutGraph._listParameter[index]._value;
                    (void)EditorWidgets::dragFloat( SW_WIDGET_ID( "##default" ), &value, AnimationGraphPanelInternal::kParameterDragSpeed );
                    if ( ImGui::IsItemDeactivatedAfterEdit() )
                    {
                        AnimationGraphEditModel::setParameterDefault( inoutGraph, recorder, entry._name, value );
                        bEdited = true;
                    }
                }
                else if ( entry._type == AnimationParameterType::Bool )
                {
                    bool bOn = entry._value != AnimationGraphPanelInternal::kBoolOff;
                    if ( EditorWidgets::drawToggle( { EditorToggleType::Checkbox, "##default", &bOn } ) )
                    {
                        AnimationGraphEditModel::setParameterDefault( inoutGraph, recorder, entry._name, bOn ? AnimationGraphPanelInternal::kBoolOn : AnimationGraphPanelInternal::kBoolOff );
                        bEdited = true;
                    }
                }
                else
                {
                    ImGui::AlignTextToFramePadding();
                    ImGui::TextDisabled( "off" );
                }
                EditorAutomationTags::recordFormat( "animationGraph.parameter.%#.default", static_cast<uint64>( index ) );

                // 쓰임 수는 오른쪽 정렬한 숫자다. 쓰는 칸이 있는 파라미터는 지우지 못한다.
                ImGui::TableNextColumn();
                const auto                             foundCount = _useCount.find( entry._name );
                const uint32                           useCount   = foundCount != _useCount.end() ? foundCount->second : 0u;
                fixed_string<constant::buffer::kMax32> useText;
                formatstring( useText, "%#", useCount );
                ImGui::AlignTextToFramePadding();
                EditorChrome::alignNextRight( ImGui::CalcTextSize( useText.c_str() ).x );
                if ( useCount == 0 )
                    ImGui::TextDisabled( "%s", useText.c_str() );
                else
                    ImGui::TextUnformatted( useText.c_str() );

                ImGui::TableNextColumn();
                fixed_string<constant::buffer::kMax128> disabledReason;
                if ( useCount > 0 ) // 쓰는 칸이 있을 때만 이유 글을 짓는다
                    formatstring( disabledReason, "Used by %# field(s). Pick another parameter there before removing this one.", useCount );
                EditorWidgets::ButtonDesc removeDesc{ EditorButtonType::SmallText, "x" };
                removeDesc._pTooltip        = "Remove this parameter";
                removeDesc._pDisabledReason = useCount > 0 ? disabledReason.c_str() : nullptr;
                if ( EditorWidgets::drawButton( removeDesc ) )
                    removeName = entry._name;
                EditorAutomationTags::recordFormat( "animationGraph.parameter.%#.remove", static_cast<uint64>( index ) );
            }
        }
        if ( removeName.empty() == false )
        {
            AnimationGraphEditModel::removeParameter( inoutGraph, recorder, removeName );
            bEdited = true;
        }
        return bEdited;
    }

    bool AnimationGraphPanel::ParameterEditor::drawPicker( const utf8* pID, const utf8* pMark, const AnimationGraphAsset& graph, hashed_string& inoutName, const AnimationParameterType type,
                                                           const AnimationParameterType otherType, const bool bAllowNone )
    {
        const AnimationParameterEntry*          pCurrent  = graph.findParameter( inoutName );
        const bool                              bDeclared = pCurrent != nullptr && AnimationGraphPanelInternal::isAcceptedType( pCurrent->_type, type, otherType );
        fixed_string<constant::buffer::kMax128> preview;
        if ( inoutName.empty() )
            formatstring( preview, "(none)" );
        else
            formatstring( preview, bDeclared ? "%#" : "%# (undeclared)", inoutName.c_str() );

        bool bChanged = false;
        EditorWidth::fill().applyToNextItem();
        const EditorWidgets::ScopedMenu combo = EditorWidgets::beginCombo( pID, preview.c_str() );
        EditorAutomationTags::record( pMark );
        if ( combo.isOpen() == false )
            return false;
        if ( bAllowNone )
        {
            if ( EditorWidgets::drawSelectable( { "(none)", inoutName.empty() } ) && inoutName.empty() == false )
            {
                inoutName = hashed_string{};
                bChanged  = true;
            }
            EditorAutomationTags::recordFormat( "%#.none", pMark );
        }
        bool bAnyListed = false;
        for ( const AnimationParameterEntry& entry : graph._listParameter )
        {
            if ( AnimationGraphPanelInternal::isAcceptedType( entry._type, type, otherType ) == false )
                continue;
            bAnyListed = true;
            if ( EditorWidgets::drawSelectable( { entry._name.c_str(), entry._name == inoutName } ) && entry._name != inoutName )
            {
                inoutName = entry._name;
                bChanged  = true;
            }
            EditorAutomationTags::recordFormat( "%#.%#", pMark, entry._name.c_str() );
        }
        if ( bAnyListed == false )
        {
            fixed_string<constant::buffer::kMax128> hint;
            formatstring( hint, "No %# parameter. Add one in the Parameters tab.", EnumNameCache::getEnumName( type ) );
            EditorWidgets::drawEmptyHint( hint.c_str() );
        }
        return bChanged;
    }
} // namespace sw::editor
