/**
 * @file CatalogGraphPanel.h
 * @brief 카탈로그 항목 하나를 자동 배치 노드 그래프로 고치는 창(스킬 트리의 선행 · 퀘스트의 단계 흐름)의 틀입니다.
 * @details 문서 · 되돌리기 · 저장 · 검증은 `CatalogDomainPanel` 이 든다. 이 틀은 그 위에 왼쪽의 항목 콤보 · 노드 목록 · 더하기 단추, 오른쪽의 그래프 캔버스와 고른 노드의 칸 자리를 더한다.
 *          노드 자리는 데이터에 없다 — 파생이 열(깊이)만 답하고, 같은 열은 문서 순서로 아래로 놓는다. 자리는 프레임마다 다시 놓아 되돌리기 · 편집 어느 길로 바뀌어도 따라간다(행동 트리 창과 같은 자동 배치).
 *          캔버스 안에서 받은 요청(잇기 · 지우기 · 더하기)은 모아 두고 캔버스를 닫은 뒤 명령으로 넘긴다 — 명령이 행을 다시 짓는다.
 *          `ax::NodeEditor` 호출은 모두 이 틀(EditorModule)에 있어 파생은 imgui-node-editor 를 모른다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Base/expected.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"

#include "Editor/Common/Widgets/EditorNodeGraph.h"
#include "Editor/Panels/Asset/Catalog/CatalogDomainPanel.h"

namespace sw::editor
{
    /** @brief 그래프에 그릴 노드 하나입니다(번호는 목록의 차례). */
    struct CatalogGraphNode
    {
        string         _title{};
        vector<string> _listNote{};   ///< 제목 아래의 흐린 줄
        vector<string> _listOutput{}; ///< 나가는 핀의 이름표. 빈 글이면 핀만 그린다
        int32          _column{ 0 };  ///< 왼쪽에서 몇 번째 열인가(깊이)
    };

    /** @brief 그래프의 연결 하나입니다. */
    struct CatalogGraphLink
    {
        uint32 _fromNode{ 0 };
        uint32 _fromOutput{ 0 }; ///< 나가는 핀 번호(`CatalogGraphNode::_listOutput`)
        uint32 _toNode{ 0 };
    };

    /**
     * @class CatalogGraphPanel
     * @brief 파일 머리말 참고.
     */
    class SW_EDITOR_API CatalogGraphPanel : public CatalogDomainPanel
    {
    public:
        void shutdown() override;

    protected:
        /**
         * @param desc 틀 설정입니다. 표식 앞말이 `<앞말>.entry`(항목 콤보) · `.entry.<id>` · `.node.<id>`(목록의 노드) · `.addNode` · `.removeNode` 에도 붙는다.
         * @param pNodeKind 더하기 검색 팝업에 보일 노드 이름(데이터의 원소 이름)입니다. 프로그램이 끝날 때까지 사는 글입니다.
         */
        CatalogGraphPanel( const CatalogPanelDesc& desc, const utf8* pNodeKind );

        // 파생이 답한다 — 항목(트리 · 퀘스트)과 그 안의 노드(스킬 · 단계). 번호는 문서 순서다.
        virtual uint32        getEntryCount() const                        = 0;
        virtual const string& getEntryID( uint32 entry ) const             = 0;
        virtual uint32        getNodeCount( uint32 entry ) const           = 0;
        virtual const string& getNodeID( uint32 entry, uint32 node ) const = 0;
        /** @brief 항목 @p entry 의 노드와 연결을 모읍니다(빈 목록에 더한다). 노드 수 · 순서는 `getNodeCount` 와 같다. */
        virtual void        collectGraph( uint32 entry, vector<CatalogGraphNode>& outListNode, vector<CatalogGraphLink>& outListLink ) const = 0;
        virtual const utf8* getAddNodeLabel() const                                                                                          = 0;
        /** @brief 고른 노드가 없을 때와 이을 노드를 고르는 동안의 안내입니다. */
        virtual const utf8* getSelectHint() const = 0;
        virtual const utf8* getPickHint() const   = 0;

        // 편집 명령 — 파생이 모델의 명령을 부른다. 결과를 상태 줄에 옮기는 일은 틀이 한다.
        [[nodiscard]] virtual optional<uint32> addNode( uint32 entry )                               = 0;
        [[nodiscard]] virtual bool             addLink( uint32 entry, const CatalogGraphLink& link ) = 0;
        // 여럿을 골라 지워도 되돌리기 한 단계다 — 하나씩 빼면 중간 글을 로더가 거절할 수도 있다. 목록은 비어 있지 않고 겹치지 않는다.
        [[nodiscard]] virtual bool removeNodes( uint32 entry, const vector<uint32>& listNode )           = 0;
        [[nodiscard]] virtual bool removeLinks( uint32 entry, const vector<CatalogGraphLink>& listLink ) = 0;
        /** @brief `beginPick` 으로 고르기를 시작한 뒤 노드 @p picked 를 눌렀을 때의 잇기입니다. @p output 은 `beginPick` 이 받은 번호입니다. */
        [[nodiscard]] virtual bool addPickedLink( uint32 entry, uint32 node, uint32 output, uint32 picked ) = 0;
        /** @brief 고른 노드의 칸입니다. 편집 명령을 부른 뒤에는 행을 읽지 않고 돌아온다(행이 다시 지어진다). */
        virtual void drawNodeDetail( uint32 entry, uint32 node ) = 0;

        uint32 getSelectedEntry() const { return _selectedEntry; }
        uint32 getSelectedNode() const { return _selectedNode; }
        /** @brief 지금 고른 노드가 있으면 true 입니다. */
        bool hasSelectedNode() const { return _selectedEntry < getEntryCount() && _selectedNode < getNodeCount( _selectedEntry ); }
        /** @brief 다음에 누르는 노드(목록 · 그래프)로 잇기 시작합니다. 목록에서 고른 노드를 다시 누르면 그만둔다(그래프는 고름이 바뀔 때만 누름으로 본다). */
        void beginPick( uint32 output ) { _pickOutput = output; }

        void onDomainDocumentLoaded() final;
        void drawCatalogList() final;
        void drawCatalogEditor() final;

    private:
        /** @brief 항목 @p entry 의 첫 노드를 고르고 그래프를 그 항목에 맞춥니다. */
        void selectEntry( uint32 entry );
        void selectNode( uint32 node );
        /** @brief 목록이나 그래프에서 노드를 눌렀습니다. 잇는 중이면 잇고 고르기는 그대로 둔다. */
        void pressNode( uint32 node );
        void applyAddNode();
        void applyRemoveNodes( const vector<uint32>& listNode );
        void drawGraph();
        void drawNodes();
        bool tryGetPin( uint32 pinID, EditorGraphPinInfo& outInfo ) const;
        void collectAddKinds( vector<EditorGraphNodeKind>& outListKind );

    private:
        EditorNodeGraph          _nodeGraph;
        vector<CatalogGraphNode> _listNode; ///< 이번 프레임에 그리는 노드
        vector<CatalogGraphLink> _listLink; ///< 이번 프레임에 그리는 연결(링크 id = 번호 + 1)
        const utf8*              _pNodeKind;
        optional<uint32>         _pickOutput; ///< 이을 노드를 고르는 중이면 그 나가는 핀 번호
        uint32                   _selectedEntry;
        uint32                   _selectedNode;       ///< 고른 노드 번호. 노드 수 이상이면 고른 노드가 없다
        uint8                    _bSelectPending : 1; ///< 다음 캔버스에서 고른 노드를 고른다
    };
} // namespace sw::editor
