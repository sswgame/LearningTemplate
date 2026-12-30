/**
 * @file CatalogGraphViewModel.h
 * @brief 카탈로그 그래프 창(스킬 트리 · 퀘스트 흐름)의 화면 상태입니다. 고른 항목과 노드, 이을 노드 고르기, 이번 프레임의 노드 · 연결과 그 캔버스 id · 자리를 듭니다. ImGui 를 모릅니다.
 * @details 노드는 문서 순서의 번호로 말하고, 캔버스 id · 핀 id 로 옮기는 산식은 이 모델만 안다. 데이터와 편집 명령은 창마다의 모델(`CatalogDomainEditModel` 파생)이 든다.
 *          노드 자리는 데이터에 없다. 열(깊이)은 창이 답하고, 같은 열은 문서 순서로 아래로 놓는다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Base/expected.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"

#include "Editor/Shell/Widget/Model/EditorGraphEditModel.h"
#include "Editor/Shell/Widget/Model/EditorNodeGraphRules.h"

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

    /** @brief 항목 하나의 노드와 연결입니다. */
    struct CatalogGraph
    {
        vector<CatalogGraphNode> _listNode{};
        vector<CatalogGraphLink> _listLink{};
    };

    /**
     * @class CatalogGraphViewModel
     * @brief 파일 머리말 참고.
     */
    class SW_EDITOR_API CatalogGraphViewModel
    {
    public:
        CatalogGraphViewModel();

        // 고름
        /** @brief 항목 @p entry 의 첫 노드를 고릅니다. */
        void   selectEntry( uint32 entry );
        void   selectNode( uint32 node );
        uint32 getSelectedEntry() const { return _selectedEntry; }
        /** @brief 고른 노드 번호입니다. 노드 수 이상이면 고른 노드가 없다. */
        uint32 getSelectedNode() const { return toNode( _editState.getSelectedNodeID() ); }
        /** @brief 다음에 누르는 노드를 나가는 핀 @p output 에 잇기로 합니다. 노드를 고르면 그만둔다. */
        void beginPick( uint32 output ) { _pickOutput = output; }
        bool isPicking() const { return _pickOutput.has_value(); }
        /** @brief 목록이나 그래프에서 노드 @p node 를 눌렀습니다. 잇는 중이면 고름을 그대로 두고 이을 연결을, 아니면 그 노드를 고르고 빈 값을 돌려줍니다. 잇는 중에 고른 노드를 다시 누르면 그만둔다. */
        [[nodiscard]] optional<CatalogGraphLink> pressNode( uint32 node );

        // 캔버스 한 프레임
        /** @brief 이번 프레임에 그릴 그래프를 받고 캔버스 그리기를 시작합니다. */
        void                        beginCanvasFrame( CatalogGraph&& graph );
        const EditorGraphEditState& getEditState() const { return _editState; }
        const CatalogGraph&         getGraph() const { return _graph; }
        /** @brief 노드 자리입니다. 열은 노드가 답한 깊이, 줄은 같은 열에서 앞에 놓인 노드 수다. */
        [[nodiscard]] vector<EditorGraphNodePlacement> computeLayout() const;
        [[nodiscard]] static uint32                    makeNodeID( uint32 node ) { return node + 1; } // 캔버스는 0 을 "없음" 으로 쓴다
        [[nodiscard]] static uint32                    makeLinkID( uint32 link ) { return link + 1; }
        [[nodiscard]] static uint32                    makeInputPinID( uint32 node ) { return kPinCode.encode( makeNodeID( node ), 0 ); }
        [[nodiscard]] static uint32                    makeOutputPinID( uint32 node, uint32 output ) { return kPinCode.encode( makeNodeID( node ), 1 + output ); }
        /** @brief 핀 @p pinID 의 정보입니다. 이번 프레임에 그린 핀이 아니면 비어 있습니다. */
        [[nodiscard]] optional<EditorGraphPinInfo> findPin( uint32 pinID ) const;
        /** @brief 캔버스에서 이은 두 핀(나가는 핀 · 들어오는 핀)의 연결입니다. */
        [[nodiscard]] static CatalogGraphLink makeLink( uint32 fromPin, uint32 toPin );
        /** @brief 캔버스에서 새로 고른 노드의 번호입니다. 고름이 그대로거나 노드가 아니면 비어 있습니다. */
        [[nodiscard]] optional<uint32> findPressedNode( uint32 canvasNodeID ) const;
        /** @brief 캔버스가 지우라고 한 id 의 노드 번호 · 연결입니다. */
        [[nodiscard]] static vector<uint32>    collectNodes( const vector<uint32>& listNodeID );
        [[nodiscard]] vector<CatalogGraphLink> collectLinks( const vector<uint32>& listLinkID ) const;

    private:
        static constexpr EditorGraphPinCode kPinCode{ 1024 }; ///< 자리 0 이 들어오는 핀, 나머지가 나가는 핀이다

        [[nodiscard]] static uint32 toNode( uint32 nodeID ) { return nodeID - 1; } // "없음"(0)은 가장 큰 번호가 되어 어느 노드도 아니다

    private:
        CatalogGraph         _graph;      ///< 이번 프레임에 그리는 노드 · 연결
        EditorGraphEditState _editState;  ///< 고른 노드 · 다음 캔버스에서 고를 노드
        optional<uint32>     _pickOutput; ///< 이을 노드를 고르는 중이면 그 나가는 핀 번호
        uint32               _selectedEntry;
    };
} // namespace sw::editor
