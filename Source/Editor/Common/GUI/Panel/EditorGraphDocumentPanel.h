/**
 * @file EditorGraphDocumentPanel.h
 * @brief 노드 그래프를 문서로 여닫는 패널의 공통 뼈대입니다.
 *
 * [왜 있는가]
 * `AnimationGraphPanel` 과 `DialogueGraphPanel` 은 같은 패널입니다. 둘 다 노드와 링크 목록을 보관하고, 캔버스를 하나
 * 소유하며, JSON 으로 읽고 쓰고, 노드를 옮기면 dirty 로 표시합니다. 이 뼈대를 패널마다 복사하면 복사본이 조용히
 * 달라집니다. "움직였는가" 판단의 `||` 와 `&&` 가 갈리면 수평 이동만 한 레이아웃이 저장되지 않는 식입니다.
 * 판단 자체는 `EditorSessionPolicy::hasNodeMoved` 로 올려 두고 테스트가 지킵니다. `EditorNodeGraphID.h` 가 id 변환을 모은 것과 같은
 * 이유로 뼈대도 여기에 모읍니다.
 *
 * [애셋에 요구하는 것]
 * `AssetType` 은 `_listNode` 와 `_listLink` 를 가지고 `toXML()` 과 `loadFromDetachedText()` 을 제공해야 합니다. 노드와 링크 타입은
 * 그 목록에서 추론하므로 애셋이 따로 별칭을 노출할 필요는 없습니다.
 * 패널은 애셋을 통째로 보관하고 있습니다(`_graph`). 노드와 링크만 따로 들면 캔버스에 없는 필드(애니메이션 그래프의 레이어와 본 마스크)가
 * 읽기 → 저장 · Undo 를 한 번 지날 때마다 조용히 사라집니다.
 *
 * [imgui-node-editor 사본]
 * 확장 모듈은 imgui-node-editor 를 정적으로 따로 링크하므로 모듈마다 사본이 있고, "현재 편집기" 도 사본마다 따로 있다. 이 헤더는 그 라이브러리를
 * include 하지 않는다. 노드 편집기를 부르는 일은 템플릿이 아닌 `EditorGraphDocumentPanelBase`(본문은 EditorModule 의 .cpp)가 맡고, 템플릿은
 * 애셋 형식의 접착만 더한다. EditorModule 의 사본은 `EditorNodeGraph::beginCanvas` 가 걸어 둔 편집기로 같은 문맥 객체를 다룬다.
 * 패널 .cpp 가 캔버스 안에서 `ax::NodeEditor` 를 직접 부르려면 그 모듈의 사본에도 편집기를 걸어야 해서, 패널은 자기 .cpp 에서 본
 * `&ax::NodeEditor::SetCurrentEditor` 를 생성자로 넘긴다(`NodeEditorBindFunction`). 그 주소가 곧 그 모듈의 사본이다.
 */
#pragma once
#include "Core/Algorithm/VectorUtil.h"
#include "Core/Base/StdHeaders.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/Log/Logger.h"
#include "Core/Math/VectorMath.h"

#include "Editor/Common/EditorExports.h"
#include "Editor/Common/GUI/Panel/EditorDocumentPanel.h"
#include "Editor/Common/Widgets/EditorNodeGraph.h"
#include "Editor/Common/Workspace/Asset/EditorDocumentModel.h"
#include "Editor/Common/Workspace/Play/EditorSessionPolicy.h"

namespace sw::editor
{
    /**
     * @class EditorGraphDocumentPanelBase
     * @brief 노드 그래프 문서 패널에서 애셋 형식과 무관한 부분입니다. 캔버스 여닫기, 노드 위치, 삭제 요청처럼 imgui-node-editor 를 부르는 일을 맡습니다.
     * @details 본문은 .cpp(EditorModule)에 있어 이 헤더가 imgui-node-editor 를 끌지 않는다. 애셋을 다루는 절차는 템플릿 `EditorGraphDocumentPanel` 이 더한다.
     */
    class SW_EDITOR_API EditorGraphDocumentPanelBase : public EditorDocumentPanel
    {
    protected:
        /** @brief 부르는 모듈의 imgui-node-editor 사본에 현재 편집기를 거는 함수입니다. 패널 .cpp 의 `&ax::NodeEditor::SetCurrentEditor` 입니다. */
        using NodeEditorBindFunction = void ( * )( ax::NodeEditor::EditorContext* pContext );

        /**
         * @param kind 이 패널이 다루는 애셋 종류입니다.
         * @param pNodeMoveEditLabel 노드를 옮겼을 때 Undo 에 남길 이름입니다("Move Dialogue Nodes" 등).
         * @param bindModuleCopy 패널 모듈의 사본에 편집기를 거는 함수입니다. nullptr 이면 안 된다.
         * @param loadPolicy · initialSize 는 `EditorDocumentPanel` 과 같습니다. 애셋 틀(`EditorGraphDocumentPanel`)을 쓰지 않고 ViewModel 이 그래프를 쥐는 패널(`AudioGraphPanel`)이 고른다.
         * @details 패널마다 다른 것은 이 이름과 사본뿐이고, 절차는 같다. 끌기 한 번은 상호작용 구간 하나라 되돌리기 한 단계다(`recordGraphEdit`).
         */
        EditorGraphDocumentPanelBase( const EditorAssetType& kind, const utf8* pNodeMoveEditLabel, NodeEditorBindFunction bindModuleCopy,
                                      EditorDocumentLoadPolicy loadPolicy = EditorDocumentLoadPolicy::OnOpen, EditorPanelSize initialSize = EditorPanelSize{} );

        /**
         * @brief 캔버스를 열고 패널 모듈의 imgui-node-editor 사본에도 현재 편집기를 바인딩합니다. false 이면 `endGraphCanvas` 를 호출하지 않습니다.
         * @details 바인딩하지 않으면 캔버스 안에서 패널이 직접 부르는 `ax::NodeEditor` 호출이 편집기 없음으로 멈춘다(머리말의 사본 설명).
         */
        bool beginGraphCanvas( const utf8* pCanvasID, const utf8* pStateFileName, const utf8* pMarkScope );
        /** @brief `beginGraphCanvas` 와 짝입니다. 그린 노드 수 @p drawnNodeCount 를 감시 값(`Editor.GraphNodeCount`)에 기록합니다. */
        void finishGraphCanvas( uint32 drawnNodeCount );

        /** @brief 노드를 그린 직후(`endNode` 뒤)에 호출합니다. 놓을 위치가 예약된 노드이면 그 위치에 두고 고른 노드로 삼습니다. */
        void applyNodePlacement( uint32 nodeID );
        /** @brief 캔버스에 노드 @p nodeID 를 지우라고 요청합니다. 지우기는 다음 `processCanvasDeletions` 가 목록에 반영합니다(잘라내기). */
        void requestNodeDeletion( uint32 nodeID ) { _nodeGraph.requestNodeDeletion( nodeID ); }
        /** @brief 이 패널 애셋 종류의 id 입니다(그래프 복사 버퍼의 열쇠 — 다른 종류의 그래프에는 붙지 않는다). */
        string getGraphClipboardKind() const { return string{ getDocumentKind().getID() }; }

    private:
        /**
         * @brief 그래프 틀이 문서를 고쳤음을 알립니다(문서 패널의 편집 알림 창구, `getDocumentEditRecorder`). 파생 패널(View)은 부를 수 없고 패널의 편집은 그 Model 이 알린다(감사 E-16).
         * @details 이 틀은 공용 GUI 층이라 View 가 아니다. 본문은 .cpp 에 있어 이 헤더가 작업 공간 헤더(창구)를 끌지 않는다 — 이 헤더를 include 하는 View 가 창구에 닿지 않는다.
         */
        void recordGraphEdit( string_view label ) const;

        /** @brief 새 노드 @p nodeID 를 다음에 그릴 때 캔버스 좌표 @p canvasPosition 에 둡니다. 데이터의 자리와 함께 정해야 하므로 파생 패널은 `placeNewNode` 로만 예약한다. */
        void placeNodeOnNextDraw( uint32 nodeID, const float2& canvasPosition );

    protected:
        /** @brief 다음 그리기에서 위치를 정할 노드 하나입니다. */
        struct PendingPlacement
        {
            uint32 _nodeID{ 0 };
            float2 _position{};
        };

        EditorNodeGraph          _nodeGraph;             /**< 캔버스 컨텍스트. 패널마다 하나씩 소유한다. */
        NodeEditorBindFunction   _bindModuleCopy;        /**< 패널 모듈의 imgui-node-editor 사본에 편집기를 거는 함수. */
        const utf8*              _pNodeMoveEditLabel;    /**< 노드 이동 Undo 이름. */
        vector<PendingPlacement> _listPendingPlacement;  /**< 다음 그리기에서 위치를 정할 새 노드들(검색으로 넣은 노드 · 붙여 넣은 노드). */
        uint8                    _bGraphLayoutReady : 1; /**< 캔버스가 위치를 한 번 정한 뒤에 켠다. */
        [[maybe_unused]] uint8   _reservedGraph     : 7;

    private:
        template <typename>
        friend class EditorGraphDocumentPanel; // 그래프 틀의 절차(주석 · 노드 옮기기 · 지우기 · 붙여 넣기)만 `recordGraphEdit` 로 알린다
    };
} // namespace sw::editor

namespace sw::editor
{
    /**
     * @class EditorGraphDocumentPanel
     * @brief 노드 그래프 문서 패널의 공통 상태와 절차를 담당합니다. 애셋 형식의 접착만 더하고 노드 편집기 호출은 기반이 합니다.
     * @tparam AssetType 이 패널이 읽고 쓰는 그래프 애셋입니다(`AnimationGraphAsset` 등).
     */
    template <typename AssetType>
    class EditorGraphDocumentPanel : public EditorGraphDocumentPanelBase
    {
    protected:
        using NodeList = decltype( AssetType::_listNode );
        using LinkList = decltype( AssetType::_listLink );
        using NodeType = typename NodeList::value_type;
        using LinkType = typename LinkList::value_type;
        /** @brief 링크 양 끝의 노드 id 를 꺼내는 함수입니다(복사 · 붙여 넣기 · 복제). */
        using LinkNodesFunction = void ( * )( const LinkType& link, uint32& outFromNode, uint32& outToNode );
        /** @brief 링크 양 끝을 새 노드 id 로 바꾸는 함수입니다(붙여 넣기 · 복제). */
        using RemapLinkFunction = void ( * )( LinkType& link, uint32 fromNode, uint32 toNode );

        /** @brief 인자는 `EditorGraphDocumentPanelBase` 와 같습니다. 패널 .cpp 가 `&ax::NodeEditor::SetCurrentEditor` 를 넘깁니다. */
        EditorGraphDocumentPanel( const EditorAssetType& kind, const utf8* pNodeMoveEditLabel, NodeEditorBindFunction bindModuleCopy )
            : EditorGraphDocumentPanelBase{ kind, pNodeMoveEditLabel, bindModuleCopy }
            , _graph{}
            , _documentLoader{ *this }
        {
            _nodeGraph.setCommentsEnabled( true ); // 이 문서 틀의 애셋은 주석 상자를 저장한다(`_listComment`)
        }

        /** @brief 노드가 하나도 없을 때 기본 노드를 채웁니다. 패널마다 다르므로 반드시 구현해야 합니다. */
        virtual void ensureDefaults() = 0;
        /**
         * @brief 노드를 더하거나 뺀 그래프 @p inoutGraph(편집 중인 그래프 또는 복사 조각)를 패널의 노드 규칙에 맞춥니다. 기본은 아무것도 하지 않습니다.
         * @details 되돌리기 글 · 복사 글이 다시 읽히도록 알림(`recordGraphEdit`)과 글 쓰기보다 먼저 부른다(애니메이션 그래프의 진입 노드).
         */
        virtual void fitNodeRules( AssetType& /*inoutGraph*/ ) const {}

        /** @brief 다음에 쓸 노드 ID 입니다. */
        uint32 nextNodeID() const { return nextItemID( _graph._listNode ); }
        /**
         * @brief 주석 상자를 그리고, 보기 막대의 주석 단추가 낸 요청이면 새 상자를 더합니다. 캔버스 안에서 노드보다 먼저 부릅니다.
         * @details 상자의 자리 · 크기는 `cacheNodeLayout` 이 노드와 같은 규칙으로 싣는다(끌어 옮기거나 늘이면 편집).
         */
        void drawGraphComments()
        {
            if ( _nodeGraph.drawComments( _graph._listComment, _nodeGraph.needsContentFit() ) )
                recordGraphEdit( "Rename Graph Comment" );
            if ( _nodeGraph.addRequestedComment( _graph._listComment ) )
                recordGraphEdit( "Add Graph Comment" );
        }

        /**
         * @brief 방금 더한 노드 @p nodeID 를 캔버스 좌표 @p canvasPosition(노드 검색 팝업을 연 자리 · 툴바가 정한 자리)에 둡니다. 캔버스에는 다음 그리기에, 데이터에는 지금 싣는다.
         * @details 데이터에 싣지 않으면 다음 프레임의 배치가 "노드 옮기기" 로 읽혀 더하기 하나가 되돌리기 두 단계가 되고, 캔버스에 알리지 않으면 노드가 원점에 놓인다.
         */
        void placeNewNode( uint32 nodeID, const float2& canvasPosition )
        {
            for ( NodeType& node : _graph._listNode )
            {
                if ( node._id == nodeID )
                    node._position = canvasPosition;
            }
            placeNodeOnNextDraw( nodeID, canvasPosition );
        }

        /** @brief 다음에 쓸 링크 ID 입니다. */
        uint32 nextLinkID() const { return nextItemID( _graph._listLink ); }

        /** @brief 편집 중인 애셋의 사본입니다. */
        AssetType captureGraphData() const { return _graph; }

        /** @brief `beginGraphCanvas` 와 짝입니다. 그린 노드 수를 감시 값(`Editor.GraphNodeCount`)에 기록합니다. */
        void endGraphCanvas() { finishGraphCanvas( static_cast<uint32>( _graph._listNode.size() ) ); }

        /** @brief 문서 텍스트는 애셋 XML 입니다. */
        string captureDocumentText() const override { return captureGraphData().toXML(); }

        /**
         * @brief 텍스트 스냅샷을 그래프로 되돌립니다. Undo 와 문서 전환에서 씁니다.
         * @details 빈 텍스트는 빈 그래프가 아니라 기본 노드로 시작한다는 뜻이다. 되돌린 결과가 비면
         *          `ensureDefaults()` 가 채운다. 레이아웃 동기화 플래그를 해제해 캔버스가 위치를 다시 맞추게 한다.
         *          읽지 못한 텍스트는 오류로 알리고 편집 중인 그래프를 그대로 둔다(기본 그래프로 갈면 편집이 사라지고 저장이 그것을 덮는다).
         */
        [[nodiscard]] bool applyDocumentText( string_view text ) override
        {
            AssetType restored;
            if ( text.empty() == false && restored.loadFromDetachedText( text ) == false )
            {
                SW_LOG_ERROR_ID( "EditorGraphDocumentPanel.GraphUndoSnapshotUnreadable", "Graph undo snapshot could not be read - the graph was left as it is" );
                return false;
            }

            _graph = std::move( restored );
            if ( _graph._listNode.empty() )
                ensureDefaults();

            _bGraphLayoutReady = SW_FALSE;
            _nodeGraph.requestContentFit();
            return true;
        }

        /**
         * @brief 캔버스의 노드 위치를 목록에 담고, 옮겨졌으면 dirty 로 표시합니다.
         * @details 원본은 캔버스이고 목록은 사본이다. 사용자가 노드를 끌면 캔버스만 알고 있다. 첫 프레임에 위치가 처음
         *          정해지는 것은 편집이 아니므로 `_bGraphLayoutReady` 가 켜지기 전에는 dirty 로 표시하지 않는다.
         */
        void cacheNodeLayout()
        {
            bool bMoved{ false };
            for ( NodeType& node : _graph._listNode )
            {
                float2 position{};
                if ( _nodeGraph.findDrawnNodePosition( node._id, position ) == false )
                    continue; // 이 프레임에 더한 노드(검색 · 붙여 넣기 · 되돌리기) — 캔버스가 아직 모른다
                const bool bChanged = EditorSessionPolicy::hasNodeMoved( node._position._x, node._position._y, position._x, position._y );
                if ( EditorSessionPolicy::shouldMarkDocumentDirtyOnNodeMove( _bGraphLayoutReady == SW_TRUE, bChanged ) )
                    bMoved = true;

                node._position._x = position._x;
                node._position._y = position._y;
            }

            // 주석 상자는 노드와 같은 규칙이다 — 첫 프레임에 자리가 정해지는 것은 편집이 아니다.
            const bool bCommentChanged = _nodeGraph.needsContentFit() == false && _nodeGraph.syncCommentLayout( _graph._listComment );
            if ( EditorSessionPolicy::shouldMarkDocumentDirtyOnNodeMove( _bGraphLayoutReady == SW_TRUE, bCommentChanged ) )
                bMoved = true;

            if ( bMoved )
                recordGraphEdit( _pNodeMoveEditLabel );
            _bGraphLayoutReady = SW_TRUE;
        }

        /**
         * @brief 캔버스 단축키 복사 · 잘라내기 · 붙여 넣기 · 복제(Ctrl+C · X · V · D)를 목록에 반영합니다. 캔버스 안에서 `processCanvasDeletions` 보다 먼저 부릅니다(잘라내기는 지우기 요청을 낸다).
         * @details 단축키 · 복사 버퍼 · 잘라내기는 `EditorNodeGraph::processEditCommands`, 붙일 자리는 `EditorNodeGraphRules` 의 공통 길이고, 이 문서 틀은 고른 노드와
         *          그 노드끼리의 링크를 애셋 XML 조각으로 쓰고 읽는 정책(`GraphClipboardPolicy`)만 준다. 붙일 때 노드 · 링크 id 를 새로 매긴다. 패널마다 다른 것은
         *          링크 양 끝이 어느 노드인지(@p linkNodes)와 양 끝을 새 노드 id 로 바꾸는 법(@p remapLink)뿐이다(대화는 핀 번호에 노드 id 가 들어 있다).
         * @param linkNodes `( const LinkType&, uint32& outFromNode, uint32& outToNode ) -> void` 시그니처의 함수입니다.
         * @param remapLink `( LinkType&, uint32 fromNode, uint32 toNode ) -> void` 시그니처의 함수입니다. 링크 양 끝을 새 노드 id 로 바꿉니다.
         */
        void processCanvasEditCommands( LinkNodesFunction linkNodes, RemapLinkFunction remapLink, const utf8* pPasteLabel )
        {
            GraphClipboardPolicy policy{ *this, linkNodes, remapLink, pPasteLabel };
            _nodeGraph.processEditCommands( getGraphClipboardKind(), policy );
        }

        /**
         * @brief 노드 @p listNodeID 를 원본에서 조금 비켜 복제합니다(노드 오른쪽 클릭 메뉴의 Duplicate). 그 노드끼리의 링크도 함께 복제합니다.
         * @param linkNodes · remapLink 는 `processCanvasEditCommands` 와 같습니다.
         */
        void duplicateGraphNodes( const vector<uint32>& listNodeID, LinkNodesFunction linkNodes, RemapLinkFunction remapLink, const utf8* pLabel )
        {
            GraphClipboardPolicy policy{ *this, linkNodes, remapLink, pLabel };
            EditorNodeGraphRules::duplicateNodes( policy, listNodeID );
        }

        /**
         * @brief 캔버스의 삭제 요청(링크, 노드)을 목록에 반영합니다. 요청은 `EditorNodeGraph::collectRemovals` 가 모읍니다.
         * @details 패널마다 다른 것은 "이 링크가 이 노드에 닿는가" 의 판단과 Undo 이름뿐이다.
         *          애니메이션은 노드 id 로, 대화는 핀 번호를 풀어서 판단한다. 노드를 지우면 그 노드에 닿은 링크도
         *          함께 지운다. 링크를 남기면 저장된 그래프에 없는 노드를 가리키게 된다.
         * @param linkTouchesNode `( const LinkType&, uint32 nodeID ) -> bool` 시그니처의 콜백입니다.
         * @param onNodeDeleted `( uint32 nodeID ) -> void` 시그니처의 콜백입니다. 선택 해제 같은 패널별 뒷정리를 합니다.
         */
        template <typename LinkTouchesNodeFn, typename OnNodeDeletedFn>
        void processCanvasDeletions( LinkTouchesNodeFn&& linkTouchesNode, OnNodeDeletedFn&& onNodeDeleted, const utf8* pDeleteLinkLabel,
                                     const utf8* pDeleteNodeLabel )
        {
            EditorGraphRemoval removal;
            _nodeGraph.collectRemovals( removal );
            for ( const uint32 id : removal._listLinkID )
            {
                VectorUtil::removeIf( _graph._listLink, [id]( const LinkType& link )
                { return link._id == id; } );
                recordGraphEdit( pDeleteLinkLabel );
            }
            if ( EditorNodeGraph::removeComments( _graph._listComment, removal._listCommentID ) )
                recordGraphEdit( "Delete Graph Comment" );
            for ( const uint32 id : removal._listNodeID )
            {
                VectorUtil::removeIf( _graph._listNode, [id]( const NodeType& node )
                { return node._id == id; } );
                VectorUtil::removeIf( _graph._listLink, [id, &linkTouchesNode]( const LinkType& link )
                { return linkTouchesNode( link, id ); } );
                onNodeDeleted( id );
                fitNodeRules( _graph );
                recordGraphEdit( pDeleteNodeLabel );
            }
        }

    private:
        /**
         * @brief 문서 읽기를 `EditorDocumentModel` 의 두 단계에 잇는 연결입니다. 읽기는 패널의 const `readGraph`, 넘겨받기는 noexcept `applyLoadedGraph` 다.
         * @details 패널이 그 기반까지 상속하면 다중 상속이라 멤버로 둔다. 읽지 못한 파일(`Malformed`)이면 넘겨받기를 부르지 않아 그래프 · 미리보기 · 고름이 그대로다.
         */
        class GraphDocumentLoader final : public EditorDocumentModel<AssetType>
        {
        public:
            explicit GraphDocumentLoader( EditorGraphDocumentPanel& owner )
                : _owner{ owner }
            {
            }

        private:
            ToolAssetLoadResult readDocument( string_view path, AssetType& outStaged, string& /*outStatus*/ ) const override
            {
                return static_cast<const EditorGraphDocumentPanel&>( _owner ).readGraph( path, outStaged );
            }
            void applyDocument( string_view path, AssetType&& staged, ToolAssetLoadResult /*result*/ ) noexcept override
            {
                _owner.applyLoadedGraph( path, std::move( staged ) );
            }

        private:
            EditorGraphDocumentPanel& _owner;
        };

        /** @brief 문서 입구입니다. 두 단계의 차례는 `GraphDocumentLoader` 가 쥔다. */
        ToolAssetLoadResult loadDocument( string_view path ) final { return _documentLoader.loadDocument( path ); }

        /**
         * @brief @p path 의 그래프를 @p outStaged 에 읽습니다. 열린 그래프는 볼 수만 있습니다.
         * @return `Loaded` · `Missing`(없는 파일, @p outStaged 는 빈 그래프로 두고 기본 노드는 넘겨받기가 채운다) · `Malformed` 중 하나입니다.
         */
        virtual ToolAssetLoadResult readGraph( string_view path, AssetType& outStaged ) const = 0;
        /** @brief 그래프를 넘겨받은 뒤 패널 상태(미리보기 · 고른 노드)를 새 문서에 맞춥니다. */
        virtual void onGraphApplied( string_view path ) noexcept = 0;

        /** @brief 읽은 그래프 @p staged 를 넘겨받습니다. 빈 그래프는 기본 노드로 시작하고, 캔버스는 레이아웃을 다시 맞춘다. */
        void applyLoadedGraph( string_view path, AssetType&& staged ) noexcept
        {
            _graph = std::move( staged );
            if ( _graph._listNode.empty() )
                ensureDefaults();

            _bGraphLayoutReady = SW_FALSE;
            _nodeGraph.requestContentFit();
            onGraphApplied( path );
        }

        /** @brief 이 문서 틀의 복사 · 붙여 넣기 정책입니다(계약은 `EditorNodeGraphRules` 머리말). 조각은 애셋 XML 이다. */
        struct GraphClipboardPolicy
        {
            using Fragment = AssetType;

            EditorGraphDocumentPanel& _panel;
            LinkNodesFunction         _linkNodes;
            RemapLinkFunction         _remapLink;
            const utf8*               _pLabel; ///< 붙여 넣기 · 복제의 되돌리기 이름

            bool copyFragment( vector<uint32>& inoutListNodeID, AssetType& outFragment ) const
            {
                outFragment = _panel.copyGraphNodes( inoutListNodeID, _linkNodes );
                return outFragment._listNode.empty() == false;
            }
            string writeFragment( const AssetType& fragment ) const { return fragment.toXML(); }
            bool   readFragment( string_view text, AssetType& outFragment ) const { return outFragment.loadFromDetachedText( text ); }
            void   collectFragmentPositions( const AssetType& fragment, vector<float2>& outListPosition ) const
            {
                for ( const NodeType& node : fragment._listNode )
                {
                    outListPosition.push_back( node._position );
                }
            }
            void insertFragment( AssetType&& fragment, EditorGraphEditCommand /*command*/, const float2& offset )
            {
                _panel.pasteGraphNodes( std::move( fragment ), offset, _linkNodes, _remapLink, _pLabel );
            }
        };

        /** @brief 노드 @p listNodeID 와 그 노드끼리의 링크만 담은 애셋 조각입니다. */
        AssetType copyGraphNodes( const vector<uint32>& listNodeID, LinkNodesFunction linkNodes ) const
        {
            AssetType copied;
            for ( const NodeType& node : _graph._listNode )
            {
                if ( VectorUtil::contains( listNodeID, node._id ) )
                    copied._listNode.push_back( node );
            }
            for ( const LinkType& link : _graph._listLink )
            {
                uint32 fromNode = 0;
                uint32 toNode   = 0;
                linkNodes( link, fromNode, toNode );
                if ( VectorUtil::contains( listNodeID, fromNode ) && VectorUtil::contains( listNodeID, toNode ) )
                    copied._listLink.push_back( link );
            }
            fitNodeRules( copied );
            return copied;
        }

        /**
         * @brief 조각 @p pieces 의 노드 · 링크에 새 id 를 매겨 그래프에 더합니다. 노드 자리에 @p offset 을 더합니다(붙일 자리는 `EditorNodeGraphRules` 가 정한다).
         * @details 붙인 노드는 다음 그리기에 그 자리에 놓이고 고른 노드가 된다(`applyNodePlacement`). 노드가 없으면 아무것도 하지 않는다.
         */
        void pasteGraphNodes( AssetType&& pieces, const float2& offset, LinkNodesFunction linkNodes, RemapLinkFunction remapLink, const utf8* pLabel )
        {
            if ( pieces._listNode.empty() )
                return;
            vector<std::pair<uint32, uint32>> listIDMap;
            uint32                            newNodeID = nextNodeID();
            for ( NodeType& node : pieces._listNode )
            {
                listIDMap.emplace_back( node._id, newNodeID );
                node._id       = newNodeID++;
                node._position = node._position + offset;
                placeNodeOnNextDraw( node._id, node._position );
                _graph._listNode.push_back( node );
            }
            const auto mapID = [&listIDMap]( uint32 oldID ) -> uint32
            {
                for ( const std::pair<uint32, uint32>& entry : listIDMap )
                {
                    if ( entry.first == oldID )
                        return entry.second;
                }
                return 0;
            };
            uint32 newLinkID = nextLinkID();
            for ( LinkType& link : pieces._listLink )
            {
                uint32 fromNode = 0;
                uint32 toNode   = 0;
                linkNodes( link, fromNode, toNode );
                link._id = newLinkID++;
                remapLink( link, mapID( fromNode ), mapID( toNode ) );
                _graph._listLink.push_back( link );
            }
            fitNodeRules( _graph );
            _nodeGraph.clearSelectionOnNextDraw();
            recordGraphEdit( pLabel );
        }

    protected:
        AssetType _graph; /**< 편집 중인 애셋. 노드의 캔버스 위치는 cacheNodeLayout 이 담는다. */

    private:
        GraphDocumentLoader _documentLoader; /**< `loadDocument` 의 두 단계 차례. 이 패널을 가리키므로 패널보다 오래 살지 않는다. */
    };
} // namespace sw::editor
