// 노드 캔버스 지우기 구간을 직접 여는 유일한 자리다 — collectRemovals 가 그 구간의 입구다(린트 `code-patterns`(imgui_calls)).
#include "pch.h"

#include "Editor/Shell/Widget/EditorNodeGraph.h"

#include "Core/Algorithm/ContainerUtil.h"
#include "Core/Algorithm/VectorUtil.h"
#include "Core/Base/EnumUtil.h"
#include "Core/Log/Logger.h"
#include "Core/Math/MathUtil.h"
#include "Core/String/FormatString.h"
#include "Core/String/StringBuilder.h"

#include "Editor/Base/Workspace/Play/EditorSessionPolicy.h"
#include "Editor/Base/Workspace/Selection/EditorDragPayload.h"
#include "Editor/Shell/GUI/EditorChrome.h"
#include "Editor/Shell/GUI/Theme/EditorThemeUtil.h"
#include "Editor/Shell/Input/EditorAutomationInput.h"
#include "Editor/Shell/Input/EditorInputGUI.h"
#include "Editor/Shell/Input/Model/EditorInputAction.h"
#include "Editor/Shell/Widget/EditorNodeGraphID.h"
#include "Editor/Shell/Widget/EditorWidgets.h"
#include "Editor/Shell/Widget/Model/EditorGraphEditModel.h"
#include "Editor/Shell/Widget/Model/EditorWidgetStateSubsystem.h"

#include "Engine/Text/Localization/LocalizedText.h"

#include <imgui.h>
#include <imgui-node-editor/imgui_node_editor.h>

namespace ed = ax::NodeEditor;

namespace sw::editor
{
    namespace
    {
        struct EditorNodeGraphInternal
        {
            static constexpr Duration kContentFitDuration       = Duration::fromMilliseconds( 100 ); ///< 내용 맞추기의 전환 시간(imgui-node-editor 는 초 실수로 받는다)
            static constexpr float32  kAccentWashAlpha          = 0.16f;
            static constexpr float32  kSearchFieldColumns       = 29.0f;
            static constexpr float32  kMinimapNodeAlpha         = 0.55f;
            static constexpr float32  kPinDotRatio              = 0.3f;
            static constexpr float32  kPinRingThickness         = 1.5f;
            static constexpr float32  kSelectionBorderThickness = 3.0f;

            /** @brief 노드를 놓을 캔버스 위치입니다 — 노드 편집기는 노드 위치를 정수로 내려 든다. 내리지 않은 위치를 데이터에 실으면 다음 프레임에 편집기 위치와 달라 "옮기기" 편집이 하나 더 쌓였다(되돌리기가 추가 대신 그것을 되돌렸다). */
            static float2 toNodePosition( const float2& canvasPoint ) { return float2{ MathUtil::floor( canvasPoint._x ), MathUtil::floor( canvasPoint._y ) }; }
            static float2 toNodePosition( const ImVec2& canvasPoint ) { return toNodePosition( float2{ canvasPoint.x, canvasPoint.y } ); }

            /// @brief 맞춤 · 미니맵 이동의 보기 움직임 시간(초) — 라이브러리 기본 스크롤 시간과 같은 결로 짧게 둔다.
            static constexpr Duration kNavigateSeconds = Duration::fromMilliseconds( 200 );
            /// @brief 핀에서 고른 노드가 나타나기를 기다리는 프레임 — 패널은 고른 프레임에 노드를 넣고 다음 프레임에 그린다. 넣지 못했으면(한도) 요청을 버린다.
            static constexpr uint32 kAutoLinkWaitFrames = 3;
            /// @brief 미니맵의 기본 크기(글자 줄 높이 배) — 언리얼 · Godot 미니맵처럼 캔버스 구석의 작은 판이다.
            static constexpr float32 kMinimapWidthLines  = 11.0f;
            static constexpr float32 kMinimapHeightLines = 7.0f;
            /// @brief 미니맵이 캔버스에서 차지할 수 있는 몫 — 좁은 캔버스에서 노드를 가리지 않는다.
            static constexpr float32 kMinimapMaxFraction = 0.3f;
            /// @brief 이보다 작으면 미니맵을 그리지 않는다(글자 줄 높이 배).
            static constexpr float32 kMinimapMinLines = 3.0f;
            /// @brief 고른 노드를 감싸는 새 주석 상자의 여백(캔버스 좌표) — 언리얼 Comment 의 감싸기 여백과 같은 결.
            static constexpr float32 kCommentPadding = 24.0f;
            /// @brief 고른 노드가 없을 때 새 주석 상자의 크기(캔버스 좌표).
            static constexpr float32 kCommentDefaultWidth  = 320.0f;
            static constexpr float32 kCommentDefaultHeight = 200.0f;
            /// @brief 주석 상자 바탕의 불투명도 — 안의 노드와 격자가 비쳐 보이게.
            static constexpr float32 kCommentFillAlpha = 0.35f;

            /** @brief 노드 편집기가 저장하려는 상태를 받아 버립니다(`ed::ConfigSaveSettings`). true 라 "바뀜" 표시가 지워진다. */
            static bool discardCanvasState( const char* /*pData*/, size_t /*size*/, ed::SaveReasonFlags /*reason*/, void* /*pUserPointer*/ ) { return true; }

            /** @brief 캔버스를 열어도 되는 크기인지 확인합니다. 한 변이라도 `kMinCanvasExtent` 보다 작으면 false 입니다. */
            static bool isCanvasRegionUsable( const float2& available ) { return available._x >= EditorNodeGraph::kMinCanvasExtent && available._y >= EditorNodeGraph::kMinCanvasExtent; }

            /** @brief 뷰 맞추기를 해도 되는 크기인지 확인합니다. 0 이 아니고 앞 프레임과 같아야 합니다. */
            static bool isCanvasSizeStable( const float2& previousSize, const float2& currentSize )
            {
                return currentSize._x > 0.0f && currentSize._y > 0.0f && previousSize._x == currentSize._x && previousSize._y == currentSize._y;
            }
        };
    } // namespace

    struct EditorNodeGraph::MinimapScratch
    {
        vector<ed::NodeId> _listNode;
    };

    EditorNodeGraph::EditorNodeGraph( ModuleBindFunction bindModuleCopy )
        : _pEditor{ nullptr }
        , _bindModuleCopy{ bindModuleCopy }
        , _previousCanvasSize{}
        , _canvasSize{}
        , _listPinTypeColor{}
        , _listNodeIssue{}
        , _addNodeFilter{}
        , _currentNodeID{ 0 }
        , _listAddType{}
        , _listAddTypeIndex{}
        , _addNodePosition{}
        , _canvasOrigin{}
        , _uniqueFrameNode{}
        , _listFramePin{}
        , _listMinimapRect{}
        , _uniqueSelectedNode{}
        , _pMinimapScratch{}
        , _uniqueAutoLinkBefore{}
        , _viewMin{}
        , _viewMax{}
        , _viewBarSize{}
        , _pendingAlign{}
        , _pendingFocusNodeID{}
        , _pinDragSource{ 0 }
        , _autoLinkPin{ 0 }
        , _autoLinkFramesLeft{ 0 }
        , _bNeedsContentFit{ SW_TRUE }
        , _bPendingNavigate{ SW_FALSE }
        , _bOpenAddFromPin{ SW_FALSE }
        , _bMinimapVisible{ SW_TRUE }
        , _bAutoLayout{ SW_FALSE }
        , _bCommentsEnabled{ SW_FALSE }
        , _bCommentRequested{ SW_FALSE }
        , _bCommentReady{ SW_FALSE }
        , _commentPosition{}
        , _commentSize{}
        , _renameCommentID{ 0 }
        , _renameText{}
        , _uniqueSeededComment{}
    {
        SW_ASSERT( _bindModuleCopy != nullptr );
    }

    EditorNodeGraph::~EditorNodeGraph()
    {
        shutdown();
    }

    void EditorNodeGraph::shutdown()
    {
        if ( _pEditor != nullptr )
        {
            ed::DestroyEditor( _pEditor );
            _pEditor = nullptr;
        }
    }

    void EditorNodeGraph::ensureContext()
    {
        if ( _pEditor != nullptr )
            return;

        // 상태 파일을 두지 않는다. 라이브러리는 첫 `Begin` 에서 그 파일을 읽고, 노드 크기 · 자리 · 선택이 바뀐 프레임의 `End` 마다 게임 스레드에서 다시 쓴다(그래프 창의 첫 프레임이 디스크를 기다렸다).
        // 담는 값도 쓰지 않는다 — 노드 자리는 그래프 데이터가 원본이고, 보기는 첫 프레임의 내용 맞춤이 덮으며, 선택 번호는 다른 문서의 노드를 가리킨다.
        // 저장 콜백은 비워 두지 않는다. 저장이 false 면 "바뀜" 표시가 남아 프레임마다 전체 상태를 JSON 으로 짓는다.
        // 출처: https://github.com/thedmd/imgui-node-editor/blob/master/imgui_node_editor.cpp (`EditorContext::End` · `SaveSettings`, `Config::Load` · `Save`)
        ed::Config config{};
        config.SettingsFile = nullptr;
        config.SaveSettings = &EditorNodeGraphInternal::discardCanvasState;
        _pEditor            = ed::CreateEditor( &config );
        _bNeedsContentFit   = SW_TRUE; // 새 컨텍스트에는 노드 자리도 보기도 없다
    }

    bool EditorNodeGraph::beginCanvas( const utf8* pCanvasID, const utf8* pMarkScope )
    {
        _markScope = pMarkScope;
        ensureContext();
        if ( _pEditor == nullptr )
            return false;

        // ed::Begin 이 캔버스 크기로 쓰는 값과 같다(남은 영역 전부).
        const ImVec2 available = ImGui::GetContentRegionAvail();
        _previousCanvasSize    = _canvasSize;
        _canvasSize            = float2{ available.x, available.y };
        if ( EditorNodeGraphInternal::isCanvasRegionUsable( _canvasSize ) == false )
            return false;

        ed::SetCurrentEditor( _pEditor );
        _bindModuleCopy( _pEditor ); // 패널 모듈의 사본에도 같은 편집기를 건다(클래스 머리말)
        applyThemeStyle();
        // 라이브러리의 고정 키(Ctrl+X · C · V · D, Delete, F, Space)를 끈다 — 사용자가 바꾼 키와 단축키 창을 모른다. 그 일은 `EditorInputAction` 의 Graph* · ViewFrameHovered 가 한다.
        // 링크를 Alt+클릭해 끊는 몸짓도 같은 스위치를 보므로 Alt 를 누른 동안만 켠다(그때 Ctrl 조합 키는 라이브러리가 받지 않는다).
        // 출처: https://github.com/thedmd/imgui-node-editor/blob/v0.9.4/imgui_node_editor.cpp (`ShortcutAction::Accept` · `DeleteItemsAction::Accept` · `NavigateAction::HandleZoom`)
        ed::EnableShortcuts( EnumUtil::hasAnyFlag( EditorInputGUI::getModifierMask(), ModifierKey::Alt ) );

        // 캔버스가 창의 첫 그리기면 노드 편집기가 자기 클립 사각형을 창의 빈 첫 그리기 명령에 덮어쓰고, 그 명령은 화면 좌표로 되돌리지 않는다
        // (imgui_canvas 의 EnterLocalSpace 는 마지막 명령이 비어 있지 않을 때만 따로 명령을 연다). 확대 · 축소가 1 이 아니면 배경과 노드가
        // 패널 일부에서 잘린다. 같은 색의 배경을 먼저 그려 마지막 명령을 채운다 — 노드 편집기가 그 위를 다시 칠하므로 보이는 차이는 없다.
        const ImVec2 origin = ImGui::GetCursorScreenPos();
        _canvasOrigin       = float2{ origin.x, origin.y };
        _uniqueFrameNode.clear();
        _listFramePin.clear();
        ImGui::GetWindowDrawList()->AddRectFilled( origin, ImVec2{ origin.x + available.x, origin.y + available.y },
                                                   ImGui::ColorConvertFloat4ToU32( ed::GetStyle().Colors[ed::StyleColor_Bg] ) );

        ed::Begin( pCanvasID );
        return true;
    }

    EditorGraphEditCommand EditorNodeGraph::queryEditCommand( vector<uint32>& outListNodeID, float2& outPastePosition )
    {
        outListNodeID.clear();
        outPastePosition = EditorNodeGraphInternal::toNodePosition( ImGui::GetMousePos() ); // 캔버스 안이라 캔버스 좌표다
        if ( ed::IsActive() == false )
            return EditorGraphEditCommand::None; // 포커스를 가진 캔버스만 듣는다

        EditorInputGUI::recordRecentScope( EditorKeyScope::nodeGraph() );
        EditorGraphEditCommand command = EditorGraphEditCommand::None;
        if ( EditorInputGUI::wasActionTriggered( EditorInputAction::GraphPaste ) )
            return EditorGraphEditCommand::Paste;
        if ( EditorInputGUI::wasActionTriggered( EditorInputAction::GraphCut ) )
            command = EditorGraphEditCommand::Cut;
        else if ( EditorInputGUI::wasActionTriggered( EditorInputAction::GraphCopy ) )
            command = EditorGraphEditCommand::Copy;
        else if ( EditorInputGUI::wasActionTriggered( EditorInputAction::GraphDuplicate ) )
            command = EditorGraphEditCommand::Duplicate;
        if ( command == EditorGraphEditCommand::None )
            return command;

        collectMinimap(); // 앞 프레임의 고름 · 자리는 그 뒤의 클릭을 모른다
        outListNodeID = EditorNodeGraphRules::collectEditTargets( _listMinimapRect, _uniqueSelectedNode, kCommentNodeIDBase );
        if ( outListNodeID.empty() && _uniqueSelectedNode.empty() )
        {
            const uint32 hoveredNodeID = static_cast<uint32>( ed::GetHoveredNode().Get() ); // 고른 것이 없으면 마우스 아래 노드다
            if ( hoveredNodeID != 0 && isCommentNode( hoveredNodeID ) == false )
                outListNodeID.push_back( hoveredNodeID );
        }
        return outListNodeID.empty() ? EditorGraphEditCommand::None : command;
    }

    void EditorNodeGraph::requestSelectionDeletion()
    {
        collectMinimap(); // 앞 프레임의 고름은 그 뒤의 클릭을 모른다
        for ( const uint32 nodeID : _uniqueSelectedNode )
        {
            requestNodeDeletion( nodeID ); // 주석 상자는 상자만 지운다(안의 노드는 남는다)
        }
        vector<ed::LinkId> listLink( static_cast<size_t>( MathUtil::max( ed::GetSelectedObjectCount(), 0 ) ) );
        const int32        linkCount = listLink.empty() ? 0 : ed::GetSelectedLinks( listLink.data(), static_cast<int32>( listLink.size() ) );
        for ( int32 index = 0; index < linkCount; ++index )
        {
            ed::DeleteLink( listLink[static_cast<size_t>( index )] );
        }
    }

    void EditorNodeGraph::reportUnreadableClipboard( string_view type )
    {
        SW_LOG_WARNING_ID( "EditorNodeGraph.ClipboardUnreadable", "Copied '%#' graph nodes could not be read - nothing pasted", type );
    }

    void EditorNodeGraph::applyThemeStyle()
    {
        // 라이브러리 기본 색(남색 기운의 반투명 바탕 · 흰 테두리 · 주황 선택)은 테마를 따르지 않았다. 바꾼 테마가 다음 프레임에 따르도록 그릴 때마다 칠한다(값 복사뿐이다).
        // 언리얼 그래프 편집기처럼 캔버스는 창 바탕 한 단계, 노드는 패널 면, 격자는 테두리 색, 강조색은 선택 · 호버에만 쓴다.
        ed::Style&   style                               = ed::GetStyle();
        const ImVec4 windowBg                            = EditorColorUtil::toImVec4( SW_THEME_COLOR( "Base", "WindowBg" ) );
        const ImVec4 panelBg                             = EditorColorUtil::toImVec4( SW_THEME_COLOR( "Base", "PanelBg" ) );
        const ImVec4 border                              = EditorColorUtil::toImVec4( SW_THEME_COLOR( "Base", "Border" ) );
        const ImVec4 mutedText                           = EditorColorUtil::toImVec4( SW_THEME_COLOR( "Base", "TextMuted" ) );
        const ImVec4 accent                              = EditorColorUtil::toImVec4( SW_THEME_COLOR( "Base", "Accent" ) );
        const ImVec4 accentWash                          = ImVec4{ accent.x, accent.y, accent.z, EditorNodeGraphInternal::kAccentWashAlpha };
        const ImVec4 accentEdge                          = ImVec4{ accent.x, accent.y, accent.z, 0.5f };
        style.Colors[ed::StyleColor_Bg]                  = windowBg;
        style.Colors[ed::StyleColor_Grid]                = border;
        style.Colors[ed::StyleColor_NodeBg]              = panelBg;
        style.Colors[ed::StyleColor_NodeBorder]          = mutedText;
        style.Colors[ed::StyleColor_HovNodeBorder]       = accentEdge;
        style.Colors[ed::StyleColor_SelNodeBorder]       = accent;
        style.Colors[ed::StyleColor_NodeSelRect]         = accentWash;
        style.Colors[ed::StyleColor_NodeSelRectBorder]   = accentEdge;
        style.Colors[ed::StyleColor_HovLinkBorder]       = accentEdge;
        style.Colors[ed::StyleColor_SelLinkBorder]       = accent;
        style.Colors[ed::StyleColor_HighlightLinkBorder] = accent;
        style.Colors[ed::StyleColor_LinkSelRect]         = accentWash;
        style.Colors[ed::StyleColor_LinkSelRectBorder]   = accentEdge;
        style.Colors[ed::StyleColor_PinRect]             = accentWash;
        style.Colors[ed::StyleColor_PinRectBorder]       = accentEdge;
        style.Colors[ed::StyleColor_GroupBg]             = panelBg;
        style.Colors[ed::StyleColor_GroupBorder]         = border;
    }

    void EditorNodeGraph::endCanvas()
    {
        applyViewRequests();
        collectMinimap();
        measureCommentRequest();
        ed::End();
        EditorAutomationTags::recordFormat( "%#.canvas", _markScope ); // 마지막 항목은 캔버스 자식 창이다
        // 막대 · 미니맵은 캔버스 다음에 연 자식 창이라 캔버스 위에 놓이고 마우스도 먼저 받는다(노드 편집기는 그 아래를 누른 것으로 보지 않는다).
        drawViewBar();
        if ( _bMinimapVisible )
            drawMinimap();
        EditorSubsystem::getInEditorScope<EditorWidgetStateSubsystem>().getGraphDrawnRecord().recordMinimapShown( _bMinimapVisible != SW_FALSE );
        ed::SetCurrentEditor( nullptr );
        _bindModuleCopy( nullptr );
    }

    void EditorNodeGraph::beginNode( uint32 nodeID )
    {
        _currentNodeID = nodeID;
        _uniqueFrameNode.insert( nodeID );
        ed::BeginNode( EditorNodeGraphID::toNodeID( nodeID ) );
    }

    void EditorNodeGraph::endNode()
    {
        ed::EndNode();
        _currentNodeID = 0;
    }

    void EditorNodeGraph::beginPin( uint32 pinID, EditorPinType type )
    {
        _listFramePin.push_back( FramePin{ pinID, _currentNodeID } );
        ed::BeginPin( EditorNodeGraphID::toPinID( pinID ), type == EditorPinType::Input ? ed::PinKind::Input : ed::PinKind::Output );
    }

    void EditorNodeGraph::endPin()
    {
        ed::EndPin();
        if ( EditorAutomationTags::isEnabled() == false || _listFramePin.empty() )
            return;
        // 캔버스 안의 항목 좌표는 캔버스 좌표다 — 화면 좌표로 바꿔 적는다(시나리오가 핀을 빈 곳으로 끈다).
        const ImVec2                            pinMin = ed::CanvasToScreen( ImGui::GetItemRectMin() );
        const ImVec2                            pinMax = ed::CanvasToScreen( ImGui::GetItemRectMax() );
        StringBuilder<constant::buffer::kMax64> markName;
        markName.appendFormat( "%#.pin.%#", _markScope.c_str(), _listFramePin.back()._pinID );
        EditorAutomationTags::recordRect( markName.c_str(), float2{ pinMin.x, pinMin.y }, float2{ pinMax.x, pinMax.y } );
    }

    void EditorNodeGraph::applyViewRequests()
    {
        if ( ImGui::IsWindowHovered() && EditorInputGUI::wasActionTriggered( EditorInputAction::ViewFrameHovered ) )
            _bPendingNavigate = SW_TRUE; // Fit 단추와 같은 일
        if ( _bPendingNavigate )
        {
            // 언리얼 그래프의 Zoom to Fit(Home) 과 고른 노드로 가기(F)를 한 단추로 둔다 — 고른 노드가 있으면 그 노드로.
            if ( ed::GetSelectedObjectCount() > 0 )
                ed::NavigateToSelection( false, EditorNodeGraphInternal::kNavigateSeconds.toSecondsFloat32() );
            else
                ed::NavigateToContent( EditorNodeGraphInternal::kNavigateSeconds.toSecondsFloat32(), 1.0f );
            _bPendingNavigate = SW_FALSE;
        }
        if ( _pendingFocusNodeID.has_value() )
        {
            const ImVec2 position = ed::GetNodePosition( EditorNodeGraphID::toNodeID( *_pendingFocusNodeID ) );
            const ImVec2 size     = ed::GetNodeSize( EditorNodeGraphID::toNodeID( *_pendingFocusNodeID ) );
            ed::NavigateToRect( position, ImVec2{ position.x + size.x, position.y + size.y }, false, EditorNodeGraphInternal::kNavigateSeconds.toSecondsFloat32() );
            _pendingFocusNodeID.reset();
        }
        if ( _pendingAlign.has_value() == false )
            return;
        vector<EditorGraphNodeRect> listRect;
        for ( const EditorGraphNodeRect& rect : _listMinimapRect ) // 앞 프레임에 모은 노드 중 고른 것 — 정렬 메뉴도 그 목록으로 켜고 껐다
        {
            if ( ContainerUtil::contains( _uniqueSelectedNode, rect._nodeID ) == false )
                continue;
            const ImVec2        position = ed::GetNodePosition( EditorNodeGraphID::toNodeID( rect._nodeID ) );
            const ImVec2        size     = ed::GetNodeSize( EditorNodeGraphID::toNodeID( rect._nodeID ) );
            EditorGraphNodeRect current{};
            current._nodeID   = rect._nodeID;
            current._position = float2{ position.x, position.y };
            current._size     = float2{ size.x, size.y };
            listRect.push_back( current );
        }
        uint32 alignedCount = 0;
        if ( EditorNodeGraphRules::alignNodes( listRect, *_pendingAlign ) )
        {
            // 패널은 다음 프레임에 캔버스 위치를 읽어 자기 데이터에 싣고 편집으로 남긴다(끌어 옮긴 것과 같은 길).
            for ( const EditorGraphNodeRect& rect : listRect )
            {
                ed::SetNodePosition( EditorNodeGraphID::toNodeID( rect._nodeID ), ImVec2{ rect._position._x, rect._position._y } );
            }
            alignedCount = static_cast<uint32>( listRect.size() );
        }
        EditorSubsystem::getInEditorScope<EditorWidgetStateSubsystem>().getGraphDrawnRecord().recordAlignedNodeCount( alignedCount );
        _pendingAlign.reset();
    }

    bool EditorNodeGraph::drawComments( vector<GraphCommentBox>& listComment, bool bSeed )
    {
        if ( bSeed )
            _uniqueSeededComment.clear();
        else
            pruneSeededComments( _uniqueSeededComment, listComment );
        const ImVec4 panel = EditorColorUtil::toImVec4( SW_THEME_COLOR( "Base", "PanelBg" ) );
        ed::PushStyleColor( ed::StyleColor_NodeBg, ImVec4{ panel.x, panel.y, panel.z, EditorNodeGraphInternal::kCommentFillAlpha } );
        ed::PushStyleColor( ed::StyleColor_NodeBorder, EditorColorUtil::toImVec4( SW_THEME_COLOR( "Base", "Border" ) ) );
        for ( const GraphCommentBox& comment : listComment )
        {
            const ed::NodeId nodeID = EditorNodeGraphID::toNodeID( kCommentNodeIDBase + comment._id );
            if ( ContainerUtil::contains( _uniqueSeededComment, comment._id ) == false )
            {
                ed::SetNodePosition( nodeID, ImVec2{ comment._position._x, comment._position._y } );
                ed::SetGroupSize( nodeID, ImVec2{ comment._size._x, comment._size._y } );
                _uniqueSeededComment.insert( comment._id );
            }
            ed::BeginNode( nodeID );
            ImGui::TextUnformatted( comment._text.empty() ? SW_LOCKEY( "EdCommon", "GraphCommentUntitled" ) : comment._text.c_str() );
            ed::Group( ImVec2{ comment._size._x, comment._size._y } );
            ed::EndNode();
        }
        ed::PopStyleColor( 2 );
        EditorSubsystem::getInEditorScope<EditorWidgetStateSubsystem>().getGraphDrawnRecord().recordCommentCount( static_cast<uint32>( listComment.size() ) );

        // 머리줄을 두 번 누르면 이름 바꾸기(언리얼 Comment 의 제목 고치기).
        const uint32 doubleClicked = static_cast<uint32>( ed::GetDoubleClickedNode().Get() );
        bool         bRenamed      = false;
        ed::Suspend();
        if ( isCommentNode( doubleClicked ) )
        {
            const GraphCommentBox* pComment = VectorUtil::findBy<&GraphCommentBox::_id>( listComment, doubleClicked - kCommentNodeIDBase );
            _renameCommentID                = pComment != nullptr ? pComment->_id : 0;
            _renameText                     = pComment != nullptr ? pComment->_text : string{};
            if ( pComment != nullptr )
                EditorInputGUI::openPopup( "##graphCommentRename" );
        }
        if ( const ScopedEditorPopup popupScope = EditorInputGUI::beginPopup( "##graphCommentRename" ) )
        {
            if ( ImGui::IsWindowAppearing() )
                ImGui::SetKeyboardFocusHere();
            EditorChrome::setNextItemWidthColumns( EditorNodeGraphInternal::kSearchFieldColumns );
            StringBuilder<constant::buffer::kMax256> titleMark;
            titleMark.appendFormat( "%#.comment.title", _markScope );
            const bool bSubmitted = EditorWidgets::drawHintField( "##commentTitle", _renameText, SW_LOCKEY( "EdCommon", "GraphCommentHint" ), titleMark.c_str(), true )._bSubmitted;
            if ( bSubmitted || ImGui::IsItemDeactivatedAfterEdit() )
            {
                for ( GraphCommentBox& comment : listComment )
                {
                    if ( comment._id != _renameCommentID || comment._text == _renameText )
                        continue;
                    comment._text = _renameText;
                    bRenamed      = true;
                }
                ImGui::CloseCurrentPopup();
            }
        }
        ed::Resume();
        return bRenamed;
    }

    bool EditorNodeGraph::syncCommentLayout( vector<GraphCommentBox>& listComment ) const
    {
        bool bChanged = false;
        for ( GraphCommentBox& comment : listComment )
        {
            if ( ContainerUtil::contains( _uniqueSeededComment, comment._id ) == false )
                continue; // 아직 캔버스에 넣지 않았다 — 데이터가 원본이다
            const ed::NodeId nodeID   = EditorNodeGraphID::toNodeID( kCommentNodeIDBase + comment._id );
            const ImVec2     position = ed::GetNodePosition( nodeID );
            const ImVec2     size     = ed::GetGroupSize( nodeID );
            if ( size.x <= 0.0f || size.y <= 0.0f )
                continue; // 그룹 영역이 아직 없다(처음 그린 프레임)
            const bool bMoved   = EditorSessionPolicy::hasNodeMoved( comment._position._x, comment._position._y, position.x, position.y );
            const bool bResized = EditorSessionPolicy::hasNodeMoved( comment._size._x, comment._size._y, size.x, size.y );
            if ( bMoved == false && bResized == false )
                continue; // 캔버스는 정수로 내려 든다 — 옮기지 않은 상자의 데이터에 내린 값을 덮지 않는다
            bChanged          = true;
            comment._position = float2{ position.x, position.y };
            comment._size     = float2{ size.x, size.y };
        }
        return bChanged;
    }

    bool EditorNodeGraph::takeCommentRequest( float2& outPosition, float2& outSize )
    {
        if ( _bCommentReady == false )
            return false;
        outPosition    = _commentPosition;
        outSize        = _commentSize;
        _bCommentReady = SW_FALSE;
        return true;
    }

    bool EditorNodeGraph::addRequestedComment( vector<GraphCommentBox>& listComment )
    {
        GraphCommentBox comment{};
        if ( takeCommentRequest( comment._position, comment._size ) == false )
            return false;
        uint32 maxID{ 0 };
        for ( const GraphCommentBox& existing : listComment )
        {
            maxID = MathUtil::max( maxID, existing._id );
        }
        comment._id = maxID + 1;
        _uniqueSeededComment.erase( comment._id ); // 같은 프레임에 지운 상자의 id 일 수 있다 — 새 상자는 요청한 자리로 넣는다
        listComment.push_back( std::move( comment ) );
        return true;
    }

    void EditorNodeGraph::pruneSeededComments( unordered_set<uint32>& inoutUniqueSeeded, const vector<GraphCommentBox>& listComment )
    {
        if ( inoutUniqueSeeded.size() == listComment.size() )
        {
            const bool bAllPresent = ContainerUtil::containsIf( listComment, [&inoutUniqueSeeded]( const GraphCommentBox& comment )
            { return ContainerUtil::contains( inoutUniqueSeeded, comment._id ) == false; } ) == false;
            if ( bAllPresent )
                return; // 거의 모든 프레임 — 지운 상자가 없다
        }
        unordered_set<uint32> uniqueKept;
        for ( const GraphCommentBox& comment : listComment )
        {
            if ( ContainerUtil::contains( inoutUniqueSeeded, comment._id ) )
                uniqueKept.insert( comment._id );
        }
        inoutUniqueSeeded = std::move( uniqueKept );
    }

    void EditorNodeGraph::collectRemovals( EditorGraphRemoval& outDeletion, const EditorGraphLinkRemoval linkRemoval )
    {
        outDeletion._listLinkID.clear();
        outDeletion._listNodeID.clear();
        outDeletion._listCommentID.clear();
        outDeletion._rejectedLinkCount = 0;
        if ( ed::IsActive() && EditorInputGUI::wasActionTriggered( EditorInputAction::GraphDelete ) )
            requestSelectionDeletion(); // 다음 프레임의 BeginDelete 가 받는다
        if ( ed::BeginDelete() )
        {
            ed::LinkId linkID;
            while ( ed::QueryDeletedLink( &linkID ) )
            {
                if ( linkRemoval == EditorGraphLinkRemoval::Reject )
                {
                    ed::RejectDeletedItem();
                    ++outDeletion._rejectedLinkCount;
                }
                else if ( ed::AcceptDeletedItem() )
                {
                    outDeletion._listLinkID.push_back( static_cast<uint32>( linkID.Get() ) );
                }
            }
            ed::NodeId nodeID;
            while ( ed::QueryDeletedNode( &nodeID ) )
            {
                if ( ed::AcceptDeletedItem() == false )
                    continue;
                const uint32 id = static_cast<uint32>( nodeID.Get() );
                if ( isCommentNode( id ) )
                    outDeletion._listCommentID.push_back( id - kCommentNodeIDBase );
                else
                    outDeletion._listNodeID.push_back( id );
            }
        }
        ed::EndDelete();
    }

    void EditorNodeGraph::requestNodeDeletion( const uint32 nodeID )
    {
        ed::DeleteNode( EditorNodeGraphID::toNodeID( nodeID ) );
    }

    void EditorNodeGraph::placeNode( const uint32 nodeID, const float2& position, const bool bSelect )
    {
        ed::SetNodePosition( EditorNodeGraphID::toNodeID( nodeID ), ImVec2{ position._x, position._y } );
        if ( bSelect )
            ed::SelectNode( EditorNodeGraphID::toNodeID( nodeID ), true );
    }

    void EditorNodeGraph::placeLaidOutNodes( const EditorGraphEditState& state, const vector<EditorGraphNodePlacement>& listPlacement )
    {
        if ( state.isPlacingAny() )
            clearSelection();
        for ( const EditorGraphNodePlacement& placement : listPlacement )
        {
            placeNode( placement._nodeID, placement._position, state.isPlacing( placement._nodeID ) );
        }
    }

    void EditorNodeGraph::clearSelection()
    {
        ed::ClearSelection();
    }

    bool EditorNodeGraph::tryGetDrawnNodePosition( const uint32 nodeID, float2& outPosition ) const
    {
        if ( ContainerUtil::contains( _uniqueFrameNode, nodeID ) == false )
            return false;
        const ImVec2 position = ed::GetNodePosition( EditorNodeGraphID::toNodeID( nodeID ) );
        outPosition           = float2{ position.x, position.y };
        return true;
    }

    bool EditorNodeGraph::tryGetSelectedNode( uint32& outNodeID ) const
    {
        ed::NodeId arrSelected[1];
        if ( ed::GetSelectedNodes( arrSelected, 1 ) <= 0 )
            return false;
        outNodeID = static_cast<uint32>( arrSelected[0].Get() );
        return true;
    }

    void EditorNodeGraph::finishCanvas( const uint32 drawnNodeCount )
    {
        applyContentFitIfNeeded();
        EditorSubsystem::getInEditorScope<EditorWidgetStateSubsystem>().getGraphDrawnRecord().recordNodeCount( drawnNodeCount );
        endCanvas();
    }

    void EditorNodeGraph::measureCommentRequest()
    {
        if ( _bCommentRequested == false )
            return;
        _bCommentRequested = SW_FALSE;
        // 고른 노드(주석 상자 제외)를 여백을 두고 감싼다. 없으면 보이는 가운데에 기본 크기로 둔다(언리얼 C 키 · Godot 프레임 만들기).
        bool   bAny      = false;
        float2 boundsMin = _viewMin;
        float2 boundsMax = _viewMax;
        for ( const EditorGraphNodeRect& rect : _listMinimapRect )
        {
            if ( isCommentNode( rect._nodeID ) || ContainerUtil::contains( _uniqueSelectedNode, rect._nodeID ) == false )
                continue;
            boundsMin = bAny ? float2{ MathUtil::min( boundsMin._x, rect._position._x ), MathUtil::min( boundsMin._y, rect._position._y ) } : rect._position;
            boundsMax = bAny ? float2{ MathUtil::max( boundsMax._x, rect._position._x + rect._size._x ), MathUtil::max( boundsMax._y, rect._position._y + rect._size._y ) }
                             : rect._position + rect._size;
            bAny      = true;
        }
        const float32 padding = EditorNodeGraphInternal::kCommentPadding;
        const float32 header  = ImGui::GetTextLineHeightWithSpacing() + ed::GetStyle().NodePadding.y * 2.0f; // 머리줄(제목 한 줄) 높이만큼 위로 비켜 노드가 영역 안에 든다
        if ( bAny )
        {
            _commentPosition = float2{ boundsMin._x - padding, boundsMin._y - padding - header };
            _commentSize     = float2{ boundsMax._x - boundsMin._x + padding * 2.0f, boundsMax._y - boundsMin._y + padding * 2.0f };
        }
        else
        {
            const float2 center = ( _viewMin + _viewMax ) * 0.5f;
            _commentSize        = float2{ EditorNodeGraphInternal::kCommentDefaultWidth, EditorNodeGraphInternal::kCommentDefaultHeight };
            _commentPosition    = center - _commentSize * 0.5f;
        }
        _commentPosition = EditorNodeGraphInternal::toNodePosition( _commentPosition );
        _commentSize     = EditorNodeGraphInternal::toNodePosition( _commentSize ); // 크기도 캔버스가 정수로 내려 든다
        _bCommentReady   = SW_TRUE;
    }

    void EditorNodeGraph::collectMinimap()
    {
        _listMinimapRect.clear();
        _uniqueSelectedNode.clear();
        if ( _pMinimapScratch == nullptr )
            _pMinimapScratch = make_unique<MinimapScratch>();
        vector<ed::NodeId>& listNode  = _pMinimapScratch->_listNode;
        const int32         nodeCount = ed::GetNodeCount();
        listNode.resize( static_cast<size_t>( nodeCount > 0 ? nodeCount : 0 ) );
        const int32 filled = listNode.empty() ? 0 : ed::GetOrderedNodeIds( listNode.data(), nodeCount );
        for ( int32 index = 0; index < filled; ++index )
        {
            const ed::NodeId    nodeID   = listNode[static_cast<size_t>( index )];
            const ImVec2        position = ed::GetNodePosition( nodeID );
            const ImVec2        size     = ed::GetNodeSize( nodeID );
            EditorGraphNodeRect rect{};
            rect._nodeID   = static_cast<uint32>( nodeID.Get() );
            rect._position = float2{ position.x, position.y };
            rect._size     = float2{ size.x, size.y };
            _listMinimapRect.push_back( rect );
            if ( ed::IsNodeSelected( nodeID ) )
                _uniqueSelectedNode.insert( static_cast<uint32>( nodeID.Get() ) );
        }
        const ImVec2 viewMin = ed::ScreenToCanvas( ImVec2{ _canvasOrigin._x, _canvasOrigin._y } );
        const ImVec2 viewMax = ed::ScreenToCanvas( ImVec2{ _canvasOrigin._x + _canvasSize._x, _canvasOrigin._y + _canvasSize._y } );
        _viewMin             = float2{ viewMin.x, viewMin.y };
        _viewMax             = float2{ viewMax.x, viewMax.y };
    }

    void EditorNodeGraph::drawViewBar()
    {
        const float32 margin = ImGui::GetStyle().ItemSpacing.x;
        ImGui::SetCursorScreenPos( ImVec2{ _canvasOrigin._x + _canvasSize._x - _viewBarSize._x - margin, _canvasOrigin._y + margin } );
        const ScopedEditorStyle colors{
            { ImGuiCol_ChildBg, SW_THEME_COLOR( "Base", "PanelBg" ) }
        };
        const ImGuiChildFlags childFlags = ImGuiChildFlags_Borders | ImGuiChildFlags_AutoResizeX | ImGuiChildFlags_AutoResizeY | ImGuiChildFlags_AlwaysUseWindowPadding;
        if ( const ScopedEditorChild childScope = EditorWidgets::beginChild( "##graphViewBar", EditorSize::inherit(), childFlags, ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse | ImGuiWindowFlags_NoSavedSettings ) )
        {
            EditorWidgets::ButtonDesc fitButton = EditorWidgets::ButtonDesc::labeled( EditorButtonType::SmallText, EditorThemeUtil::makeStableLabel( SW_LOCKEY( "EdCommon", "GraphFit" ), "Fit" ), SW_LOCKEY( "EdCommon", "GraphFitTip" ) );
            fitButton._shortcut                 = EditorButtonShortcut::ofAction( EditorInputAction::ViewFrameHovered );
            if ( EditorWidgets::drawButton( fitButton ) )
                _bPendingNavigate = SW_TRUE;
            EditorAutomationTags::recordFormat( "%#.view.fit", _markScope );
            if ( _bAutoLayout == false )
            {
                ImGui::SameLine();
                if ( EditorWidgets::drawButton( { EditorButtonType::SmallText, EditorThemeUtil::makeStableLabel( SW_LOCKEY( "EdCommon", "GraphAlign" ), "Align" ) } ) )
                    EditorInputGUI::openPopup( "##graphAlignMenu" );
                EditorAutomationTags::recordFormat( "%#.view.align", _markScope );
                EditorWidgets::drawTooltip( SW_LOCKEY( "EdCommon", "GraphAlignTip" ) );
                drawAlignMenu();
            }
            if ( _bCommentsEnabled )
            {
                ImGui::SameLine();
                if ( EditorWidgets::drawButton( { EditorButtonType::SmallText, EditorThemeUtil::makeStableLabel( SW_LOCKEY( "EdCommon", "GraphComment" ), "Comment" ) } ) )
                    _bCommentRequested = SW_TRUE;
                EditorAutomationTags::recordFormat( "%#.view.comment", _markScope );
                EditorWidgets::drawTooltip( SW_LOCKEY( "EdCommon", "GraphCommentTip" ) );
            }
            ImGui::SameLine();
            if ( EditorWidgets::drawButton( { EditorButtonType::Chip, EditorThemeUtil::makeStableLabel( SW_LOCKEY( "EdCommon", "GraphMinimap" ), "Minimap" ), _bMinimapVisible != SW_FALSE } ) )
                _bMinimapVisible = _bMinimapVisible == false;
            EditorAutomationTags::recordFormat( "%#.view.minimap", _markScope );
            EditorWidgets::drawTooltip( SW_LOCKEY( "EdCommon", "GraphMinimapTip" ) );
            const ImVec2 barSize = ImGui::GetWindowSize();
            _viewBarSize         = float2{ barSize.x, barSize.y };
        }
    }

    void EditorNodeGraph::drawAlignMenu()
    {
        const ScopedEditorPopup popupScope = EditorInputGUI::beginPopup( "##graphAlignMenu" );
        if ( popupScope.isOpen() == false )
            return;
        // 언리얼 그래프 Alignment 메뉴의 순서 — 맞추기 넷, 나누기 둘. 고른 노드가 모자라면 끄고 까닭은 툴팁으로.
        struct AlignItem
        {
            const utf8*      _pLabel;
            const utf8*      _pMark;
            EditorGraphAlign _align;
            uint32           _minCount;
        };
        const AlignItem arrItem[] = {
            {SW_LOCKEY( "EdCommon",    "GraphAlignLeft" ),        ".view.align.left",                 EditorGraphAlign::Left, 2},
            {SW_LOCKEY( "EdCommon",     "GraphAlignTop" ),         ".view.align.top",                  EditorGraphAlign::Top, 2},
            {SW_LOCKEY( "EdCommon", "GraphAlignCenterX" ),     ".view.align.centerX",     EditorGraphAlign::CenterHorizontal, 2},
            {SW_LOCKEY( "EdCommon", "GraphAlignCenterY" ),     ".view.align.centerY",       EditorGraphAlign::CenterVertical, 2},
            {SW_LOCKEY( "EdCommon",  "GraphDistributeX" ), ".view.align.distributeX", EditorGraphAlign::DistributeHorizontal, 3},
            {SW_LOCKEY( "EdCommon",  "GraphDistributeY" ), ".view.align.distributeY",   EditorGraphAlign::DistributeVertical, 3},
        };
        const uint32 selectedCount = static_cast<uint32>( _uniqueSelectedNode.size() );
        for ( const AlignItem& item : arrItem )
        {
            if ( EditorWidgets::drawMenuItem( { EditorThemeUtil::makeStableLabel( item._pLabel, item._pMark ), false, ( selectedCount >= item._minCount ) ? nullptr : "" } ) )
                _pendingAlign = item._align;
            EditorAutomationTags::recordFormat( "%#%#", _markScope, item._pMark );
            if ( selectedCount < item._minCount )
                EditorWidgets::drawTooltip( item._minCount > 2 ? SW_LOCKEY( "EdCommon", "GraphNeedThreeNodes" ) : SW_LOCKEY( "EdCommon", "GraphNeedTwoNodes" ) );
        }
    }

    void EditorNodeGraph::drawMinimap()
    {
        const float32 line   = ImGui::GetTextLineHeightWithSpacing();
        const float32 width  = MathUtil::min( line * EditorNodeGraphInternal::kMinimapWidthLines, _canvasSize._x * EditorNodeGraphInternal::kMinimapMaxFraction );
        const float32 height = MathUtil::min( line * EditorNodeGraphInternal::kMinimapHeightLines, _canvasSize._y * EditorNodeGraphInternal::kMinimapMaxFraction );
        if ( width < line * EditorNodeGraphInternal::kMinimapMinLines || height < line * EditorNodeGraphInternal::kMinimapMinLines )
            return; // 캔버스가 좁아 판이 노드를 가린다
        const float32 margin = ImGui::GetStyle().ItemSpacing.x;
        const ImVec2  mapMin{ _canvasOrigin._x + _canvasSize._x - width - margin, _canvasOrigin._y + _canvasSize._y - height - margin };
        ImGui::SetCursorScreenPos( mapMin );
        const ScopedEditorStyle colors{
            { ImGuiCol_ChildBg, SW_THEME_COLOR( "Base", "PanelBg" ) }
        };
        if ( const ScopedEditorChild childScope = EditorWidgets::beginChild( "##graphMinimap", EditorSize{ EditorWidth::measured( width ), EditorHeight::measured( height ) }, ImGuiChildFlags_Borders, ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse | ImGuiWindowFlags_NoSavedSettings ) )
        {
            const float2                                inset{ ImGui::GetStyle().WindowPadding.x, ImGui::GetStyle().WindowPadding.y };
            const float2                                inner{ width - inset._x * 2.0f, height - inset._y * 2.0f };
            const float2                                innerMin{ mapMin.x + inset._x, mapMin.y + inset._y };
            EditorNodeGraphRules::GraphMinimapTransform transform{};
            if ( EditorNodeGraphRules::fitMinimap( _listMinimapRect, _viewMin, _viewMax, inner, transform ) )
            {
                ImDrawList*           pDrawList = ImGui::GetWindowDrawList();
                const ImVec4          muted     = EditorColorUtil::toImVec4( SW_THEME_COLOR( "Base", "TextMuted" ) );
                const ImU32           nodeColor = ImGui::ColorConvertFloat4ToU32( ImVec4{ muted.x, muted.y, muted.z, EditorNodeGraphInternal::kMinimapNodeAlpha } );
                const ImU32           pickColor = EditorColorUtil::toImU32( SW_THEME_COLOR( "Base", "Accent" ) );
                const ImU32           failColor = EditorColorUtil::toImU32( SW_THEME_COLOR( "Signal", "Error" ) );
                unordered_set<uint32> uniqueIssueNode;
                for ( const EditorGraphNodeIssue& issue : _listNodeIssue )
                {
                    uniqueIssueNode.insert( issue._nodeID );
                }
                for ( const EditorGraphNodeRect& rect : _listMinimapRect )
                {
                    const float2 cornerA = EditorNodeGraphRules::canvasToMinimap( transform, rect._position ) + innerMin;
                    const float2 cornerB = EditorNodeGraphRules::canvasToMinimap( transform, rect._position + rect._size ) + innerMin;
                    const bool   bIssue  = ContainerUtil::contains( uniqueIssueNode, rect._nodeID );
                    // 강조색은 고른 노드에만, 검증 오류는 캔버스의 노드 테두리와 같은 빨강이다.
                    const bool  bSelected = ContainerUtil::contains( _uniqueSelectedNode, rect._nodeID );
                    const ImU32 color     = bIssue ? failColor : ( bSelected ? pickColor : nodeColor );
                    pDrawList->AddRectFilled( ImVec2{ cornerA._x, cornerA._y }, ImVec2{ cornerB._x, cornerB._y }, color );
                }
                const float2 viewA = EditorNodeGraphRules::canvasToMinimap( transform, _viewMin ) + innerMin;
                const float2 viewB = EditorNodeGraphRules::canvasToMinimap( transform, _viewMax ) + innerMin;
                pDrawList->AddRect( ImVec2{ viewA._x, viewA._y }, ImVec2{ viewB._x, viewB._y }, EditorColorUtil::toImU32( SW_THEME_COLOR( "Base", "Text" ) ) );
            }
            ImGui::SetCursorScreenPos( mapMin );
            ImGui::InvisibleButton( "##graphMinimapArea", ImVec2{ width, height } );
            EditorAutomationTags::recordFormat( "%#.minimap", _markScope );
            // 누르거나 끄는 곳에 가장 가까운 노드로 보기를 옮긴다(Godot GraphEdit · 언리얼 머티리얼 그래프 미니맵의 끌어 옮기기).
            if ( ImGui::IsItemActive() && transform._scale > 0.0f )
            {
                const ImVec2 mouse       = ImGui::GetMousePos();
                const float2 canvasPoint = EditorNodeGraphRules::minimapToCanvas( transform, float2{ mouse.x - innerMin._x, mouse.y - innerMin._y } );
                _pendingFocusNodeID      = EditorNodeGraphRules::findNearestNode( _listMinimapRect, canvasPoint );
            }
            EditorWidgets::drawTooltip( SW_LOCKEY( "EdCommon", "GraphMinimapAreaTip" ) );
        }
    }

    bool EditorNodeGraph::drawAddNodePopup( const CollectNodeTypesDelegate& collectTypes, uint32& outTypeID, float2& outCanvasPosition )
    {
        // 캔버스 안의 마우스 위치는 캔버스 좌표다 — 팝업을 그리려고 멈추기(Suspend) 전에 잡는다.
        const ImVec2 canvasMouse = ImGui::GetMousePos();
        ed::Suspend();
        if ( ed::ShowBackgroundContextMenu() )
        {
            _addNodePosition = EditorNodeGraphInternal::toNodePosition( canvasMouse );
            _pinDragSource   = 0; // 빈 곳에서 연 검색은 이을 핀이 없다
            _addNodeFilter.clear();
            EditorInputGUI::openPopup( "AddGraphNode" );
        }
        if ( _bOpenAddFromPin )
        {
            // 핀을 빈 곳에 놓았다(언리얼 · 유니티 그래프의 "핀에서 끌어 노드 만들기") — 위치는 놓은 곳(queryNewLink 가 잡았다).
            _bOpenAddFromPin = SW_FALSE;
            _addNodeFilter.clear();
            EditorInputGUI::openPopup( "AddGraphNode" );
        }
        bool bPicked = false;
        if ( const ScopedEditorPopup popupScope = EditorInputGUI::beginPopup( "AddGraphNode" ) )
        {
            collectTypes( _listAddType );
            const vector<EditorGraphNodeType>& listType = _listAddType;
            if ( ImGui::IsWindowAppearing() )
                ImGui::SetKeyboardFocusHere();
            EditorChrome::setNextItemWidthColumns( EditorNodeGraphInternal::kSearchFieldColumns );
            StringBuilder<constant::buffer::kMax256> searchMark;
            searchMark.appendFormat( "%#.addNode.search", _markScope );
            const bool      bEnter    = EditorWidgets::drawHintField( "##addNodeSearch", _addNodeFilter, SW_LOCKEY( "EdCommon", "SearchNodesHint" ), searchMark.c_str(), true )._bSubmitted;
            vector<uint32>& listIndex = _listAddTypeIndex;
            EditorNodeGraphRules::filterNodeTypes( listType, _addNodeFilter.c_str(), listIndex );
            const utf8* pLastCategory = nullptr;
            for ( const uint32 index : listIndex )
            {
                const EditorGraphNodeType& type      = listType[index];
                const utf8*                pCategory = type._pCategory != nullptr ? type._pCategory : "General";
                if ( pLastCategory == nullptr || string_view{ pLastCategory } != string_view{ pCategory } )
                {
                    ImGui::SeparatorText( pCategory );
                    pLastCategory = pCategory;
                }
                if ( EditorWidgets::drawSelectable( { type._pName } ) && bPicked == false )
                {
                    outTypeID = type._typeID;
                    bPicked   = true;
                }
            }
            if ( listIndex.empty() )
                ImGui::TextDisabled( "%s", SW_LOCKEY( "EdCommon", "NoNodeMatches" ) );
            // Enter 는 맨 위 줄을 고른다(언리얼 · 유니티 검색 팝업과 같다).
            const bool bPickFirstNode = bEnter && bPicked == false && listIndex.empty() == false;
            if ( bPickFirstNode )
            {
                outTypeID = listType[listIndex[0]]._typeID;
                bPicked   = true;
            }
            if ( bPicked )
                ImGui::CloseCurrentPopup();
        }
        else
        {
            _pinDragSource = 0; // 고르지 않고 닫았다
        }
        if ( bPicked && _pinDragSource != 0 )
        {
            // 패널이 이 프레임에 노드를 넣고 다음 프레임에 그린다 — 그때 새로 나타난 노드의 맞는 핀에 잇는다(takeAutoLink).
            _autoLinkPin          = _pinDragSource;
            _uniqueAutoLinkBefore = _uniqueFrameNode;
            _autoLinkFramesLeft   = EditorNodeGraphInternal::kAutoLinkWaitFrames;
            _pinDragSource        = 0;
        }
        ed::Resume();
        outCanvasPosition = _addNodePosition;
        return bPicked;
    }

    bool EditorNodeGraph::acceptAssetNodeDrop( const vector<EditorGraphAssetNodeRule>& listRule, uint32& outTypeID, string& outAssetPath, float2& outCanvasPosition )
    {
        // 놓기 전에 거른다 — 표에 없는 에셋은 놓을 자리를 열지 않는다(R11).
        string draggedPath;
        if ( EditorWidgets::peekAssetDrag( draggedPath ) == false || EditorNodeGraphRules::findAssetNodeType( listRule, draggedPath ).has_value() == false )
            return false;
        // 캔버스 안의 마우스 위치는 캔버스 좌표다 — 화면 좌표로 놓을 자리를 열려고 멈추기(Suspend) 전에 잡는다(`drawAddNodePopup` 과 같다).
        const ImVec2 canvasMouse = ImGui::GetMousePos();
        ed::Suspend();
        const ImVec2                   windowMin = ImGui::GetWindowPos();
        EditorInputGUI::DropTargetDesc desc{ EditorPayloadTypeSet{ EditorPayloadType::Asset } };
        desc._phase   = EditorDropPhase::Hover;
        desc._pRectID = "##graphAssetDrop";
        desc._rectMin = float2{ windowMin.x, windowMin.y };
        desc._rectMax = float2{ windowMin.x + ImGui::GetWindowSize().x, windowMin.y + ImGui::GetWindowSize().y };
        EditorInputGUI::DropResult drop{};
        const bool                 bOver = EditorInputGUI::acceptDrop( desc, drop );
        ed::Resume();
        if ( bOver == false || drop._bDelivered == false )
            return false;
        outAssetPath                  = drop._name;
        const optional<uint32> typeID = EditorNodeGraphRules::findAssetNodeType( listRule, outAssetPath );
        if ( typeID.has_value() == false )
            return false;
        outTypeID         = *typeID;
        outCanvasPosition = EditorNodeGraphInternal::toNodePosition( canvasMouse );
        return true;
    }

    bool EditorNodeGraph::queryNewLink( const Delegate<bool( uint32, EditorGraphPinInfo& )>& findPin, uint32& outFromPin, uint32& outToPin )
    {
        bool bAccepted = false;
        if ( ed::BeginCreate() )
        {
            ed::PinId  pinA;
            ed::PinId  pinB;
            const bool bNewLinkProposed = ed::QueryNewLink( &pinA, &pinB ) && pinA.Get() != 0 && pinB.Get() != 0;
            if ( bNewLinkProposed )
            {
                const uint32       idA = static_cast<uint32>( pinA.Get() );
                const uint32       idB = static_cast<uint32>( pinB.Get() );
                EditorGraphPinInfo infoA{};
                EditorGraphPinInfo infoB{};
                const utf8*        pReason = SW_LOCKEY( "EdCommon", "UnknownPin" );
                const bool         bKnown  = findPin.isBound() && findPin( idA, infoA ) && findPin( idB, infoB );
                if ( bKnown && EditorNodeGraphRules::canConnect( idA, infoA, idB, infoB, outFromPin, outToPin, pReason ) )
                {
                    if ( ed::AcceptNewItem( EditorColorUtil::toImVec4( getPinTypeColor( infoA._type ) ), 2.0f ) )
                        bAccepted = true;
                }
                else
                {
                    ed::RejectNewItem( EditorColorUtil::toImVec4( SW_THEME_COLOR( "Signal", "Error" ) ), 2.0f );
                    ed::Suspend();
                    EditorWidgets::showTooltip( pReason );
                    ed::Resume();
                }
            }
            // 핀을 빈 곳에 놓으면 노드 검색을 연다. 고른 노드는 놓은 곳에 생기고 이 핀과 이어진다(drawAddNodePopup · takeAutoLink).
            ed::PinId  pinDropped;
            const bool bDroppedOnEmpty = bNewLinkProposed == false && ed::QueryNewNode( &pinDropped ) && pinDropped.Get() != 0;
            if ( bDroppedOnEmpty && ed::AcceptNewItem() )
            {
                const ImVec2 canvasMouse = ImGui::GetMousePos();
                _addNodePosition         = EditorNodeGraphInternal::toNodePosition( canvasMouse );
                _pinDragSource           = static_cast<uint32>( pinDropped.Get() );
                _bOpenAddFromPin         = SW_TRUE;
            }
        }
        ed::EndCreate();
        if ( bAccepted == false && _autoLinkPin != 0 )
            bAccepted = takeAutoLink( findPin, outFromPin, outToPin );
        return bAccepted;
    }

    bool EditorNodeGraph::takeAutoLink( const Delegate<bool( uint32, EditorGraphPinInfo& )>& findPin, uint32& outFromPin, uint32& outToPin )
    {
        EditorGraphPinInfo sourceInfo{};
        const bool         bSourceKnown = findPin.isBound() && findPin( _autoLinkPin, sourceInfo );
        for ( const FramePin& pin : _listFramePin )
        {
            const bool bNewNode = ContainerUtil::contains( _uniqueAutoLinkBefore, pin._nodeID ) == false;
            if ( bSourceKnown == false || bNewNode == false )
                continue;
            EditorGraphPinInfo candidate{};
            const utf8*        pReason = nullptr;
            if ( findPin( pin._pinID, candidate ) == false || EditorNodeGraphRules::canConnect( _autoLinkPin, sourceInfo, pin._pinID, candidate, outFromPin, outToPin, pReason ) == false )
                continue;
            _autoLinkPin = 0;
            EditorSubsystem::getInEditorScope<EditorWidgetStateSubsystem>().getGraphDrawnRecord().recordAutoLink();
            return true;
        }
        // 새 노드가 아직 없거나(다음 프레임에 그린다) 맞는 핀이 없다 — 기다릴 프레임이 다하면 요청을 버린다.
        _autoLinkFramesLeft = _autoLinkFramesLeft > 0 ? _autoLinkFramesLeft - 1 : 0;
        if ( _autoLinkFramesLeft == 0 )
            _autoLinkPin = 0;
        return false;
    }

    Color EditorNodeGraph::getPinTypeColor( uint32 pinType ) const
    {
        if ( pinType < _listPinTypeColor.size() )
            return _listPinTypeColor[pinType];
        return EditorColorUtil::fromImVec4( ImGui::GetStyleColorVec4( ImGuiCol_Text ) );
    }

    void EditorNodeGraph::drawPinIcon( uint32 pinType, bool bConnected ) const
    {
        const float32 size   = ImGui::GetTextLineHeight();
        const ImVec2  corner = ImGui::GetCursorScreenPos();
        ImGui::Dummy( ImVec2{ size, size } );
        const ImVec2 center{ corner.x + size * 0.5f, corner.y + size * 0.5f };
        const ImU32  color     = EditorColorUtil::toImU32( getPinTypeColor( pinType ) );
        ImDrawList*  pDrawList = ImGui::GetWindowDrawList();
        if ( bConnected )
            pDrawList->AddCircleFilled( center, size * EditorNodeGraphInternal::kPinDotRatio, color );
        else
            pDrawList->AddCircle( center, size * EditorNodeGraphInternal::kPinDotRatio, color, 0, EditorNodeGraphInternal::kPinRingThickness );
    }

    void EditorNodeGraph::drawNodeIssues() const
    {
        const ImU32      color   = EditorColorUtil::toImU32( SW_THEME_COLOR( "Signal", "Error" ) );
        const ed::NodeId hovered = ed::GetHoveredNode();
        for ( const EditorGraphNodeIssue& issue : _listNodeIssue )
        {
            const ed::NodeId nodeID    = EditorNodeGraphID::toNodeID( issue._nodeID );
            ImDrawList*      pDrawList = ed::GetNodeBackgroundDrawList( nodeID );
            if ( pDrawList == nullptr )
                continue;
            const ImVec2 position = ed::GetNodePosition( nodeID );
            const ImVec2 size     = ed::GetNodeSize( nodeID );
            pDrawList->AddRect( ImVec2{ position.x - 2.0f, position.y - 2.0f }, ImVec2{ position.x + size.x + 2.0f, position.y + size.y + 2.0f }, color,
                                ed::GetStyle().NodeRounding, 0, EditorNodeGraphInternal::kSelectionBorderThickness );
            if ( hovered == nodeID )
            {
                ed::Suspend();
                EditorWidgets::showTooltip( issue._message );
                ed::Resume();
            }
        }
    }

    void EditorNodeGraph::applyContentFitIfNeeded()
    {
        if ( _bNeedsContentFit == false )
            return;
        if ( EditorNodeGraphInternal::isCanvasSizeStable( _previousCanvasSize, _canvasSize ) == false )
            return; // 크기가 정해진 다음 프레임에 맞춘다(노드 위치 시드도 그때까지 매 프레임 같은 값으로 걸린다)

        ed::NavigateToContent( EditorNodeGraphInternal::kContentFitDuration.toSecondsFloat32(), 1.0f ); // 작은 그래프는 1:1 에서 가운데로 — 맞추기가 노드를 화면 가득 키우지 않는다(오버레이 포트 패치)
        _bNeedsContentFit = SW_FALSE;
    }

    // 복사 버퍼 — `EditorWidgetStateSubsystem` 이 든다
    void EditorNodeGraph::storeClipboard( string_view type, string text )
    {
        EditorWidgetStateSubsystem::GraphClipboard& clipboard = EditorSubsystem::getInEditorScope<EditorWidgetStateSubsystem>().getGraphClipboard();
        clipboard._type                                       = string{ type };
        clipboard._text                                       = std::move( text );
    }

    bool EditorNodeGraph::tryGetClipboard( string_view type, string& outText )
    {
        const EditorWidgetStateSubsystem::GraphClipboard& clipboard = EditorSubsystem::getInEditorScope<EditorWidgetStateSubsystem>().getGraphClipboard();
        if ( clipboard._text.empty() || string_view{ clipboard._type } != type )
            return false;
        outText = clipboard._text;
        return true;
    }
} // namespace sw::editor
