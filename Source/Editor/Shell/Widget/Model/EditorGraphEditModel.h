/**
 * @file EditorGraphEditModel.h
 * @brief 노드 그래프 편집 모델의 기반입니다. 그래프 사본 · 캔버스 노드 id · 고름 · 새 노드 놓기 · 주석 상자 · 복사와 붙여 넣기 · 미룬 편집 알림을 한 벌로 듭니다. ImGui 를 모릅니다.
 * @details 그래프 창(View)은 모델을 그리고 캔버스가 낸 id 를 넘기기만 한다. 캔버스(`EditorNodeGraph` 의 `beginModelGraph` · `placeModelNode` · `applyModelRemovals` · `syncModelLayout` ·
 *          `followModelSelection`)는 이 기반의 형식을 받으므로 모델이 빠뜨린 것은 컴파일에서 걸린다. 언리얼 `UEdGraph`(노드 · 편집)와 `SGraphEditor`(그리기 · 입력)가 나뉜 것과 같다.
 *          형식은 셋이다.
 *          - `EditorGraphEditState` : 그래프 형식과 무관한 화면 상태. 문서가 노드 목록이 아닌 모델(행동 트리 · 카탈로그 그래프)은 이것만 멤버로 든다.
 *          - `EditorGraphEditModel` : 노드 목록(`_listNode`)과 주석 상자(`_listComment`)를 가진 그래프의 기반.
 *          - `EditorNamedGraphEditModel`(노드 이름이 열쇠 — 소리 · 머티리얼) · `EditorGraphAssetEditModel`(노드와 링크가 `_id` 를 가진 애셋 — 애니메이션 · 대화)이 id 를 정하는 법을 더한다.
 */
#pragma once
#include "Core/Algorithm/ContainerUtil.h"
#include "Core/Algorithm/VectorUtil.h"
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Base/expected.h"
#include "Core/Container/EnumArray.h"
#include "Core/Container/string.h"
#include "Core/Container/unordered_map.h"
#include "Core/Container/unordered_set.h"
#include "Core/Container/vector.h"
#include "Core/Log/Logger.h"
#include "Core/Math/MathUtil.h"
#include "Core/Math/VectorMath.h"

#include "Editor/Base/Workspace/Asset/EditorDocumentModel.h"
#include "Editor/Shell/Widget/Model/EditorNodeGraphRules.h"

namespace sw::editor
{
    /**
     * @struct EditorGraphPinCode
     * @brief 핀 id 산식입니다. 핀 id = 노드 id × `_scale` + 자리(slot)입니다. 만드는 것과 푸는 것을 한 값이 해서 기준을 바꿔도 한쪽만 따라가지 않습니다.
     * @details 대화 그래프는 핀 번호가 파일에 실리는 계약이라 `DialogueGraphAsset::encodePin` 을 쓴다.
     */
    struct EditorGraphPinCode
    {
        uint32 _scale{ 1 }; ///< 노드 하나가 쓰는 핀 id 칸의 수

        [[nodiscard]] constexpr uint32 encode( uint32 nodeID, uint32 slot ) const { return nodeID * _scale + slot; }
        [[nodiscard]] constexpr uint32 decodeNodeID( uint32 pinID ) const { return pinID / _scale; }
        [[nodiscard]] constexpr uint32 decodeSlot( uint32 pinID ) const { return pinID % _scale; }
    };

    /** @brief 캔버스 편집의 되돌리기 이름입니다. 그래프마다 제 이름 한 벌을 `getEditLabels` 로 답합니다(감사 E-16 — 이름은 모델이 정한다). */
    struct EditorGraphEditLabels
    {
        const utf8*                                    _pMoveNode{ nullptr };
        const utf8*                                    _pPasteNode{ nullptr };
        const utf8*                                    _pDuplicateNode{ nullptr };
        const utf8*                                    _pDeleteNode{ nullptr };
        const utf8*                                    _pDeleteLink{ nullptr };
        EnumArray<EditorGraphCommentEdit, const utf8*> _arrComment{};
    };

    /**
     * @class EditorGraphEditState
     * @brief 그래프 창 하나의 캔버스 상태입니다. 노드 id 표, 고른 노드, 다음 프레임에 놓을 노드, 아직 알리지 않은 편집 이름을 듭니다.
     * @details 노드는 모두 캔버스 id 로 든다. 번호로 들면 앞 노드를 지울 때 고름과 놓을 자리가 다른 노드로 옮겨 간다.
     */
    class SW_EDITOR_API EditorGraphEditState
    {
    public:
        /** @brief "노드 없음" id 입니다. 캔버스도 0 을 없음으로 쓴다. */
        static constexpr uint32 kNoNode = 0;

        EditorGraphEditState();

        /** @brief 새 문서입니다. 고름 · 놓을 노드 · 알리지 않은 편집 · id 표를 모두 비웁니다. */
        void reset();
        // 놓기 — 새 노드는 캔버스가 자리를 모르므로 처음 그리는 프레임에 데이터 자리로 놓는다.
        /** @brief 노드 @p nodeID 를 다음 캔버스 프레임에 데이터 자리로 놓고 고릅니다. 한 번에 여럿이면(붙여 넣기) 처음 넣은 노드가 고른 노드입니다. */
        void placeOnNextFrame( uint32 nodeID );
        /** @brief 노드 @p nodeID 하나를 고르고, 다음 캔버스 프레임에 캔버스에서도 그 노드만 고르게 합니다. 앞서 놓기로 한 노드는 잊는다(자리를 그래프가 정하는 모델이 쓴다). */
        void selectOnNextFrame( uint32 nodeID );
        /** @brief 놓을 노드를 모두 잊습니다. 그래프를 통째로 바꾸면 캔버스를 다시 맞추므로 따로 놓을 노드가 없다. */
        void clearPlacement();
        /** @brief 캔버스 프레임을 시작합니다. 놓을 노드를 이번 프레임의 "놓는 중" 으로 옮깁니다(다음 프레임에는 없다). */
        void               beginCanvasFrame();
        [[nodiscard]] bool isPlacing( uint32 nodeID ) const;
        [[nodiscard]] bool isPlacingAny() const { return _uniquePlacingNode.empty() == false; }
        /** @brief 이번 프레임에 더했고 다음 프레임에 놓을 노드가 있으면 true 입니다. 캔버스의 고름은 아직 옛 노드라 따라가지 않는다. */
        [[nodiscard]] bool hasPendingPlacement() const { return _uniquePendingNode.empty() == false; }

        // 고름 — 노드와 링크 가운데 하나만 고른다(인스펙터는 하나를 보인다).
        void                 selectNode( uint32 nodeID );
        void                 selectLink( uint32 linkID );
        void                 clearSelection() { selectNode( kNoNode ); }
        [[nodiscard]] uint32 getSelectedNodeID() const { return _selectedNodeID; }
        /** @brief 고른 링크 id 입니다. 0 이면 없습니다. 링크를 인스펙터에서 고치는 그래프(애니메이션 전이)만 쓴다. */
        [[nodiscard]] uint32 getSelectedLinkID() const { return _selectedLinkID; }

        // 편집 알림 — 한 그리기 안의 여러 편집은 마지막 이름 하나로 넘긴다(되돌리기 한 단계).
        void queueEdit( const utf8* pLabel ) { _pPendingEditLabel = pLabel; }
        /** @brief 미룬 편집의 이름을 꺼내고 비웁니다. 없으면 nullptr 입니다. */
        [[nodiscard]] const utf8* takePendingEdit();
        /** @brief 창구 @p recorder 에 편집 @p pLabel 을 알립니다. 본문이 .cpp 에 있어 이 헤더를 include 하는 View 가 창구에 닿지 않는다. */
        static void notifyEdited( const DocumentEditRecorder& recorder, const utf8* pLabel );

        // 이름이 열쇠인 그래프의 노드 id 표
        [[nodiscard]] const EditorGraphNodeIDTable& getNodeIDs() const { return _nodeIDs; }
        [[nodiscard]] EditorGraphNodeIDTable&       editNodeIDs() { return _nodeIDs; }

        /** @brief 캔버스 자리 @p canvasPosition 이 데이터 자리 @p stored 에서 옮겨졌으면 true 입니다(`EditorSessionPolicy::hasNodeMoved`). */
        [[nodiscard]] static bool hasMoved( const float2& stored, const float2& canvasPosition );

    private:
        EditorGraphNodeIDTable _nodeIDs;           ///< 노드 번호 → 캔버스 id. 노드가 `_id` 를 가진 그래프는 비워 둔다
        unordered_set<uint32>  _uniquePendingNode; ///< 다음 캔버스 프레임에 놓을 노드 id
        unordered_set<uint32>  _uniquePlacingNode; ///< 이번 캔버스 프레임에 놓는 노드 id. `beginCanvasFrame` 만 바꾼다
        const utf8*            _pPendingEditLabel; ///< 아직 알리지 않은 편집의 되돌리기 이름(nullptr = 없음)
        uint32                 _selectedNodeID;    ///< 고른 노드 id(`kNoNode` = 없음)
        uint32                 _selectedLinkID;    ///< 고른 링크 id(0 = 없음)
    };

    /**
     * @class EditorGraphEditModel
     * @brief 노드 목록과 주석 상자를 가진 그래프의 편집 모델 기반입니다. 파일 머리말 참고.
     * @tparam TGraph `_listNode` · `_listComment` 를 가진 그래프입니다.
     * @tparam TDocument 읽기 단계가 채우는 값입니다. 그래프 밖의 값(머티리얼 그래프의 부모 경로)도 읽는 모델만 따로 준다.
     */
    template <typename TGraph, typename TDocument = TGraph>
    class EditorGraphEditModel : public EditorDocumentModel<TDocument>
    {
    public:
        [[nodiscard]] const TGraph& getGraph() const { return _graph; }
        /** @brief 속성 칸이 바로 고치는 사본입니다. 고치면 모델의 편집 명령으로 알립니다. */
        [[nodiscard]] TGraph& editGraph() { return _graph; }
        [[nodiscard]] uint32  getNodeCount() const { return static_cast<uint32>( _graph._listNode.size() ); }

        /** @brief 노드 @p nodeIndex 의 캔버스 id 입니다. 노드가 있는 동안 바뀌지 않는다. */
        [[nodiscard]] virtual uint32 makeNodeID( uint32 nodeIndex ) const = 0;
        /** @brief 캔버스 노드 id 의 노드 번호입니다. 지금 사본에 없는 id(지운 노드 · 주석 상자)면 비어 있습니다. */
        [[nodiscard]] virtual optional<uint32>             findNodeIndexByID( uint32 nodeID ) const  = 0;
        [[nodiscard]] virtual const float2&                getNodePosition( uint32 nodeIndex ) const = 0;
        [[nodiscard]] virtual const EditorGraphEditLabels& getEditLabels() const                     = 0;

        /** @brief 캔버스 그리기를 시작합니다. 앞 프레임에 더한 노드를 이번 프레임의 "놓는 중" 으로 옮깁니다. */
        virtual void beginCanvasFrame() { _editState.beginCanvasFrame(); }
        /** @brief 이번 프레임에 데이터 자리를 캔버스에 넣을 노드면 true 입니다(새로 넣은 노드). */
        [[nodiscard]] bool isPlacingNode( uint32 nodeIndex ) const { return _editState.isPlacing( makeNodeID( nodeIndex ) ); }
        [[nodiscard]] bool isPlacingAnyNode() const { return _editState.isPlacingAny(); }
        [[nodiscard]] bool hasPendingPlacement() const { return _editState.hasPendingPlacement(); }
        /** @brief 끌어 옮긴 노드의 캔버스 자리 @p position 을 데이터에 싣습니다. 놓는 중인 노드는 데이터가 원본이라 건너뛴다. */
        void recordNodePosition( uint32 nodeIndex, const float2& position )
        {
            const bool bUnknownOrPlacing = nodeIndex >= getNodeCount() || isPlacingNode( nodeIndex );
            if ( bUnknownOrPlacing || EditorGraphEditState::hasMoved( getNodePosition( nodeIndex ), position ) == false )
                return;
            setNodePosition( nodeIndex, position );
            queueEdit( getEditLabels()._pMoveNode );
        }

        /** @brief 캔버스에서 고른 노드 id 를 고른 노드로 둡니다. 노드가 아닌 id(주석 상자)면 고름이 그대로입니다. */
        void selectNodeByID( uint32 nodeID )
        {
            if ( findNodeIndexByID( nodeID ).has_value() )
                _editState.selectNode( nodeID );
        }
        void clearSelection() { _editState.clearSelection(); }
        /** @brief 고른 노드의 번호입니다. 고른 노드가 없거나 지워졌으면 비어 있습니다. */
        [[nodiscard]] optional<uint32> findSelectedNodeIndex() const { return findNodeIndexByID( _editState.getSelectedNodeID() ); }

        /** @brief 캔버스가 주석 상자를 고쳤습니다. 종류에 맞는 되돌리기 이름으로 쌓는다. */
        void markCommentsEdited( EditorGraphCommentEdit edit ) { queueEdit( getEditLabels()._arrComment[edit] ); }
        /** @brief 캔버스에서 지운 링크 · 노드를 지웁니다. 노드에 닿은 연결도 함께 지운다(남기면 저장한 그래프가 없는 노드를 가리킨다). 지우기 한 번은 되돌리기 한 단계다. */
        virtual void applyRemovals( const vector<uint32>& listLinkID, const vector<uint32>& listNodeID ) = 0;
        /** @brief 캔버스에서 지운 주석 상자를 지웁니다. */
        void removeComments( const vector<uint32>& listCommentID )
        {
            if ( EditorNodeGraphRules::removeComments( _graph._listComment, listCommentID ) )
                markCommentsEdited( EditorGraphCommentEdit::Delete );
        }

        /** @brief 이번 그리기에서 쌓인 편집이 있으면 그 이름으로 알리고 비웁니다. 패널이 그리기 끝에 한 번 부른다. */
        void publishEdit()
        {
            const utf8* const pLabel = _editState.takePendingEdit();
            if ( pLabel != nullptr )
                EditorGraphEditState::notifyEdited( this->getEditRecorder(), pLabel );
        }

    protected:
        EditorGraphEditModel()  = default;
        ~EditorGraphEditModel() = default;

        void queueEdit( const utf8* pLabel ) { _editState.queueEdit( pLabel ); }
        /** @brief 그래프를 바꾸거나 노드를 지운 뒤, 고른 노드가 사라졌으면 고름을 풉니다. 두면 같은 id 를 다시 받은 새 노드가 고른 노드가 된다. */
        void dropRemovedSelection()
        {
            const bool bNodeSelected = _editState.getSelectedNodeID() != EditorGraphEditState::kNoNode;
            if ( bNodeSelected && findSelectedNodeIndex().has_value() == false )
                _editState.clearSelection();
        }

    private:
        virtual void setNodePosition( uint32 nodeIndex, const float2& position ) = 0;

    protected:
        TGraph               _graph{};     ///< 고치는 중인 그래프 사본
        EditorGraphEditState _editState{}; ///< 고름 · 놓기 · id 표 · 미룬 편집 이름
    };

    /**
     * @class EditorNamedGraphEditModel
     * @brief 노드가 이름으로 이어지는 그래프(소리 · 머티리얼)의 기반입니다. 캔버스 id 는 이름을 따르는 표(`EditorGraphNodeIDTable`)가 발급합니다.
     * @details 노드를 넣거나 지우거나 사본을 바꾼 뒤마다 파생이 `rebuildNodeIDs` 를 부른다.
     */
    template <typename TGraph, typename TDocument = TGraph>
    class EditorNamedGraphEditModel : public EditorGraphEditModel<TGraph, TDocument>
    {
    public:
        [[nodiscard]] uint32           makeNodeID( uint32 nodeIndex ) const final { return this->_editState.getNodeIDs().getID( nodeIndex ); }
        [[nodiscard]] optional<uint32> findNodeIndexByID( uint32 nodeID ) const final { return this->_editState.getNodeIDs().findIndex( nodeID ); }

    protected:
        EditorNamedGraphEditModel()  = default;
        ~EditorNamedGraphEditModel() = default;

        /** @brief 노드 목록이 바뀐 사본에 캔버스 id 를 다시 맞춥니다. 같은 이름의 노드는 옛 id 를 이어 받는다. */
        void rebuildNodeIDs()
        {
            vector<string_view> listName;
            listName.reserve( this->getNodeCount() );
            for ( uint32 nodeIndex = 0; nodeIndex < this->getNodeCount(); ++nodeIndex )
            {
                listName.push_back( getNodeName( nodeIndex ) );
            }
            this->_editState.editNodeIDs().rebuild( listName );
        }

    private:
        [[nodiscard]] virtual string_view getNodeName( uint32 nodeIndex ) const = 0;
    };

    /**
     * @class EditorGraphAssetEditModel
     * @brief 노드와 링크가 `_id` 를 가진 그래프 애셋(애니메이션 · 대화)의 기반입니다. 문서 글은 애셋 XML 이고, 복사 조각도 애셋 하나다.
     * @details 모델이 곧 복사 · 붙여 넣기 정책이다(계약은 `EditorNodeGraphRules` 머리말). 파생이 답하는 것은 링크 양 끝과 기본 노드 · 노드 규칙 · 되돌리기 이름이다.
     * @tparam TAsset `_listNode` · `_listLink` · `_listComment` 와 `toXML` 을 가진 애셋입니다. 노드 · 링크 형식은 목록에서 추론한다.
     */
    template <typename TAsset>
    class EditorGraphAssetEditModel : public EditorGraphEditModel<TAsset>
    {
    public:
        using NodeType = typename decltype( TAsset::_listNode )::value_type;
        using LinkType = typename decltype( TAsset::_listLink )::value_type;
        using Fragment = TAsset;

        [[nodiscard]] uint32           makeNodeID( uint32 nodeIndex ) const final { return this->_graph._listNode[nodeIndex]._id; }
        [[nodiscard]] optional<uint32> findNodeIndexByID( uint32 nodeID ) const final { return VectorUtil::findIndexBy<&NodeType::_id, uint32>( this->_graph._listNode, nodeID ); }
        [[nodiscard]] const float2&    getNodePosition( uint32 nodeIndex ) const final { return this->_graph._listNode[nodeIndex]._position; }

        /** @brief 링크 @p linkID 를 고릅니다. 없는 id 면 고름이 그대로입니다. */
        void selectLinkByID( uint32 linkID )
        {
            if ( VectorUtil::findBy<&LinkType::_id>( this->_graph._listLink, linkID ) != nullptr )
                this->_editState.selectLink( linkID );
        }
        [[nodiscard]] uint32 getSelectedLinkID() const { return this->_editState.getSelectedLinkID(); }
        /** @brief 고른 노드 · 링크입니다. 없으면 nullptr 입니다. 인스펙터가 바로 고치고 모델의 편집 명령으로 알린다. */
        [[nodiscard]] NodeType* editSelectedNode() { return VectorUtil::findBy<&NodeType::_id>( this->_graph._listNode, this->_editState.getSelectedNodeID() ); }
        [[nodiscard]] LinkType* editSelectedLink() { return VectorUtil::findBy<&LinkType::_id>( this->_graph._listLink, this->_editState.getSelectedLinkID() ); }

        /** @brief 다음에 쓸 노드 · 링크 id 입니다(지금 가장 큰 id + 1). */
        [[nodiscard]] uint32 computeNextNodeID() const { return computeNextID( this->_graph._listNode ); }
        [[nodiscard]] uint32 computeNextLinkID() const { return computeNextID( this->_graph._listLink ); }

        /** @brief 되돌리기 글입니다. 편집 알림마다 부르므로 그래프 사본을 만들지 않는다. */
        [[nodiscard]] string captureText() const { return this->_graph.toXML(); }
        /**
         * @brief 되돌리기 글 @p text 로 그래프를 바꿉니다. 빈 글은 빈 그래프가 아니라 기본 노드로 시작한다는 뜻입니다.
         * @return 읽지 못한 글이면 오류로 알리고 편집 중인 그래프를 그대로 둔 채 false 입니다(기본 그래프로 갈면 편집이 사라지고 저장이 그것을 덮는다).
         */
        [[nodiscard]] bool applyText( string_view text )
        {
            TAsset restored;
            if ( text.empty() == false && readSnapshot( text, restored ) == false )
            {
                SW_LOG_ERROR_ID( "EditorGraphEditModel.UndoSnapshotUnreadable", "Graph undo snapshot could not be read - the graph was left as it is" );
                return false;
            }
            keepBaseID( restored );
            acceptGraph( std::move( restored ) );
            return true;
        }

        // ------------------------------------------------------------------------------
        // 복사 · 붙여 넣기 · 복제 정책
        // ------------------------------------------------------------------------------
        /** @brief 노드 @p inoutListNodeID 와 그 노드끼리의 링크만 담은 조각입니다. 담을 노드가 없으면 비어 있습니다. */
        [[nodiscard]] optional<TAsset> copyFragment( vector<uint32>& inoutListNodeID ) const
        {
            optional<TAsset> copied{ TAsset{} };
            // 전체 선택 복사는 노드 · 링크마다 선택 목록을 훑으면 N^2 이다(노드가 수천인 그래프) — 집합으로 한 번씩만 찾는다.
            const unordered_set<uint32> uniqueNodeID = EditorNodeGraphRules::makeIDSet( inoutListNodeID );
            for ( const NodeType& node : this->_graph._listNode )
            {
                if ( ContainerUtil::contains( uniqueNodeID, node._id ) )
                    copied->_listNode.push_back( node );
            }
            if ( copied->_listNode.empty() )
            {
                copied.reset();
                return copied;
            }
            for ( const LinkType& link : this->_graph._listLink )
            {
                const LinkEnds ends = getLinkEnds( link );
                if ( ContainerUtil::contains( uniqueNodeID, ends._fromNode ) && ContainerUtil::contains( uniqueNodeID, ends._toNode ) )
                    copied->_listLink.push_back( link );
            }
            applyNodeRules( *copied );
            return copied;
        }
        [[nodiscard]] string           writeFragment( const TAsset& fragment ) const { return fragment.toXML(); }
        [[nodiscard]] optional<TAsset> readFragment( string_view text ) const
        {
            optional<TAsset> fragment{ TAsset{} };
            if ( readSnapshot( text, *fragment ) == false )
                fragment.reset();
            return fragment;
        }
        [[nodiscard]] vector<float2> collectFragmentPositions( const TAsset& fragment ) const
        {
            vector<float2> listPosition;
            listPosition.reserve( fragment._listNode.size() );
            for ( const NodeType& node : fragment._listNode )
            {
                listPosition.push_back( node._position );
            }
            return listPosition;
        }
        /** @brief 조각의 노드 · 링크에 새 id 를 매겨 그래프에 더합니다. 노드 자리에 @p offset 을 더하고, 넣은 노드는 다음 프레임에 놓여 고른 노드가 됩니다. */
        void insertFragment( TAsset&& fragment, EditorGraphEditCommand command, const float2& offset )
        {
            if ( fragment._listNode.empty() )
                return;
            unordered_map<uint32, uint32> mapNewID; // 링크마다 옛 id 를 선형으로 찾으면 붙여 넣기가 N^2 이다
            uint32                        newNodeID = computeNextNodeID();
            for ( NodeType& node : fragment._listNode )
            {
                mapNewID.emplace( node._id, newNodeID );
                node._id       = newNodeID++;
                node._position = node._position + offset;
                this->_editState.placeOnNextFrame( node._id );
                this->_graph._listNode.push_back( std::move( node ) );
            }
            uint32 newLinkID = computeNextLinkID();
            for ( LinkType& link : fragment._listLink )
            {
                const LinkEnds ends = getLinkEnds( link );
                const auto     from = mapNewID.find( ends._fromNode );
                const auto     to   = mapNewID.find( ends._toNode );
                if ( from == mapNewID.end() || to == mapNewID.end() )
                    continue; // 조각에 없는 노드를 가리킨다 — 그대로 넣으면 저장한 그래프가 끊긴 링크로 읽기에 진다
                link._id = newLinkID++;
                setLinkEnds( link, LinkEnds{ from->second, to->second } );
                this->_graph._listLink.push_back( std::move( link ) );
            }
            applyNodeRules( this->_graph );
            this->queueEdit( command == EditorGraphEditCommand::Duplicate ? this->getEditLabels()._pDuplicateNode : this->getEditLabels()._pPasteNode );
        }

        void applyRemovals( const vector<uint32>& listLinkID, const vector<uint32>& listNodeID ) override
        {
            const unordered_set<uint32> uniqueLinkID = EditorNodeGraphRules::makeIDSet( listLinkID );
            const unordered_set<uint32> uniqueNodeID = EditorNodeGraphRules::makeIDSet( listNodeID );
            if ( VectorUtil::removeIf( this->_graph._listLink, [&uniqueLinkID]( const LinkType& link )
            { return ContainerUtil::contains( uniqueLinkID, link._id ); } ) > 0 )
            {
                dropRemovedLinkSelection();
                this->queueEdit( this->getEditLabels()._pDeleteLink );
            }
            if ( VectorUtil::removeIf( this->_graph._listNode, [&uniqueNodeID]( const NodeType& node )
            { return ContainerUtil::contains( uniqueNodeID, node._id ); } ) == 0 )
                return;
            VectorUtil::removeIf( this->_graph._listLink, [this, &uniqueNodeID]( const LinkType& link )
            {
                const LinkEnds ends = getLinkEnds( link );
                return ContainerUtil::contains( uniqueNodeID, ends._fromNode ) || ContainerUtil::contains( uniqueNodeID, ends._toNode );
            } );
            this->dropRemovedSelection();
            dropRemovedLinkSelection();
            applyNodeRules( this->_graph );
            this->queueEdit( this->getEditLabels()._pDeleteNode );
        }

    protected:
        /** @brief 링크 양 끝의 노드 id 입니다. */
        struct LinkEnds
        {
            uint32 _fromNode{ 0 };
            uint32 _toNode{ 0 };
        };

        EditorGraphAssetEditModel()  = default;
        ~EditorGraphAssetEditModel() = default;

        /** @brief 노드 @p node 를 새 id 로 더하고 다음 프레임에 놓아 고릅니다. 알림은 부른 편집 명령이 한다. 새 노드의 id 입니다. */
        uint32 appendNode( NodeType&& node )
        {
            node._id            = computeNextNodeID();
            const uint32 nodeID = node._id;
            this->_graph._listNode.push_back( std::move( node ) );
            applyNodeRules( this->_graph );
            this->_editState.placeOnNextFrame( nodeID );
            return nodeID;
        }
        /** @brief 그래프를 @p graph 로 바꿉니다. 노드가 없으면 기본 노드를 채웁니다. 고른 노드는 바꾼 그래프에 남아 있을 때만 이어 고른다. */
        void acceptGraph( TAsset&& graph )
        {
            this->_graph = std::move( graph );
            if ( this->_graph._listNode.empty() )
                fillDefaultNodes( this->_graph );
            this->_editState.clearPlacement();
            this->dropRemovedSelection();
            dropRemovedLinkSelection();
        }

    private:
        /**
         * @brief 이 모델이 쓴 되돌리기 · 복사 글을 읽습니다. 편집 중인 그래프와 노드 몇 개의 조각은 저장 검사(시작 노드가 하나 등)를 지나지 못할 수 있어 그 검사로 거절하지 않는다.
         * @return 글을 읽지 못하면 false 입니다. 저장은 따로 검사한다(`EditorToolAssetCommands::saveToolDocument`).
         */
        [[nodiscard]] virtual bool readSnapshot( string_view text, TAsset& outGraph ) const = 0;
        /** @brief 노드가 하나도 없는 그래프에 기본 노드를 채웁니다. */
        virtual void fillDefaultNodes( TAsset& inoutGraph ) const = 0;
        /** @brief 노드를 더하거나 뺀 그래프(편집 중인 그래프 또는 복사 조각)를 노드 규칙에 맞춥니다. 글로 쓰기 전에 불러 되돌리기 · 복사 글이 다시 읽히게 한다(애니메이션 그래프의 진입 노드). */
        virtual void                   applyNodeRules( TAsset& /*inoutGraph*/ ) const {}
        [[nodiscard]] virtual LinkEnds getLinkEnds( const LinkType& link ) const                      = 0;
        virtual void                   setLinkEnds( LinkType& inoutLink, const LinkEnds& ends ) const = 0;
        /** @brief 되돌리기 글에 없는 부모 그래프 id(`_base`)를 되돌린 그래프 @p inoutRestored 에 옮겨 둡니다. */
        virtual void keepBaseID( TAsset& /*inoutRestored*/ ) const {}

        void applyDocument( string_view /*path*/, TAsset&& staged, ReadResult /*result*/ ) noexcept override
        {
            this->_editState.reset();
            acceptGraph( std::move( staged ) );
        }
        void setNodePosition( uint32 nodeIndex, const float2& position ) final { this->_graph._listNode[nodeIndex]._position = position; }
        /** @brief 고른 링크가 사라졌으면 고름을 풉니다. 두면 같은 id 를 다시 받은 새 링크가 고른 링크가 된다. */
        void dropRemovedLinkSelection()
        {
            const bool bLinkSelected = this->_editState.getSelectedLinkID() != 0;
            if ( bLinkSelected && editSelectedLink() == nullptr )
                this->_editState.clearSelection();
        }

        template <typename TItem>
        [[nodiscard]] static uint32 computeNextID( const vector<TItem>& list )
        {
            uint32 maxID{ 0 };
            for ( const TItem& item : list )
            {
                maxID = MathUtil::max( maxID, item._id );
            }
            return maxID + 1;
        }
    };
} // namespace sw::editor
