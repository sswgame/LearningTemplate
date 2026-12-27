/**
 * @file GimmickGraphEditModel.h
 * @brief 기믹을 노드 그래프로 편집하는 모델입니다 — 노드 · 배선 · 매개변수 · 대상 오브젝트와 검증 문제. ImGui 와 컴포넌트를 모릅니다.
 * @details 회로는 `GimmickComponent` 가 노드 목록(`GimmickNodeDesc`), 대상 목록(`GameObjectHandle`), 배선 목록(`GimmickWireDesc`)으로 저장한다. 배선은 "node.Port" 글이라
 *          노드 이름을 바꾸면 끊긴다 — 이 모델은 노드에 안정된 그래프 번호를 주고 배선이 그 번호를 가리키게 해 두었다가 내보낼 때 글로 되돌린다(노드 이름 바꾸기가 배선을 따라간다).
 *          불러올 때 가리키는 노드가 없는 배선은 지우지 않고 따로 보관해 그대로 내보내며 문제로 보인다(데이터를 조용히 잃지 않는다). 검증은 컴포넌트가 로드할 때 쓰는 것과 같은
 *          `Gimmick::validate` 입니다.
 */
#pragma once
#include "Core/Base/TypeAliases.h"
#include "Core/Base/expected.h"
#include "Core/Container/string.h"
#include "Core/Container/unordered_set.h"
#include "Core/Container/vector.h"
#include "Core/Math/VectorMath.h"
#include "Core/String/Name/hashed_string.h"

#include "Engine/Data/Asset/GraphCommentBox.h"

#include "Game/Framework/Runtime/Gameplay/Gimmick/GimmickNodeDesc.h"

#include "Foundation/Object/GameObjectHandle.h"

namespace sw
{
    class GimmickDef;
    struct GimmickNodeKind;
    struct GimmickParamInfo;
    class GimmickNodeRegistry;
    class ValidationContext;
} // namespace sw

namespace sw::editor
{
    struct EditorGraphNodeIssue;
    /** @brief 그래프의 노드 하나입니다. */
    struct GimmickGraphNode
    {
        hashed_string    _id{};
        hashed_string    _kind{};
        string           _params{}; ///< "name=value; name=value" (컴포넌트 저장 형식 그대로)
        GameObjectHandle _target{}; ///< 비면 회로를 가진 오브젝트
        float2           _position{};
        uint32           _graphID{ 0 }; ///< 안정된 번호입니다. 캔버스 노드 id 로 씁니다
        bool             _bPlaced{ false };
    };

    /** @brief 그래프의 배선 하나입니다. 양 끝은 노드의 그래프 번호입니다. */
    struct GimmickGraphWire
    {
        string _fromPort{};
        string _toPort{};
        uint32 _fromNode{ 0 };
        uint32 _toNode{ 0 };
        uint32 _graphID{ 0 }; ///< 캔버스 링크 id 로 씁니다
        bool   _bInvert{ false };
    };

    /**
     * @class GimmickGraphEditModel
     * @brief 편집 중인 회로 한 개의 그래프 상태입니다.
     */
    class GimmickGraphEditModel
    {
    public:
        /** @brief 그래프 번호 0 은 "없음" 입니다. */
        static constexpr uint32 kNoGraphID = 0;
        /** @brief 입력 · 출력 포트는 노드 종류마다 최대 32 개입니다(`GimmickNodeKind`). 핀 번호 계산이 이 값에 기댑니다. */
        static constexpr int32 kMaxPortCount = 32;

        explicit GimmickGraphEditModel( const GimmickNodeRegistry& registry );

        void clear();
        /**
         * @brief 컴포넌트가 저장한 목록으로 모델을 채웁니다. 대상 목록이 노드보다 짧으면 빈 대상으로 채웁니다.
         * @details 노드 자리는 저장된 `_editorPosition` 이다. 모두 (0, 0) 이면(자리를 싣기 전의 씬) `autoLayout` 이 처음 배치를 한다 — 소리 그래프(`AudioGraphViewModel::layoutIfUnplaced`)와 같은 규칙.
         */
        void populate( const vector<GimmickNodeDesc>& listNode, const vector<GameObjectHandle>& listTarget, const vector<GimmickWireDesc>& listWire, const vector<GraphCommentBox>& listComment );
        /** @brief 컴포넌트가 저장하는 목록으로 내보냅니다(가리키는 노드가 없던 배선도 그대로 냅니다). */
        void exportTo( vector<GimmickNodeDesc>& outListNode, vector<GameObjectHandle>& outListTarget, vector<GimmickWireDesc>& outListWire, vector<GraphCommentBox>& outListComment ) const;
        /** @brief 내보낼 내용의 해시입니다(노드 자리 · 주석 포함 — 옮기기도 되돌리기 단계다). 컴포넌트가 바깥에서 바뀌었는지(되돌리기) 알아볼 때 씁니다. */
        uint64 computeSignature() const;

        // ------------------------------------------------------------------------------
        // 편집 — 실패하면 아무것도 바꾸지 않고 false(이유를 말하는 편집은 `Error`)입니다.
        // ------------------------------------------------------------------------------
        /** @brief 종류 @p kind 의 새 노드를 더하고 그래프 번호를 반환합니다. 모르는 종류이면 이유를 돌려줍니다. 이름은 `<종류>_<n>` 입니다. */
        [[nodiscard]] expected<uint32> addNode( const hashed_string& kind );
        /**
         * @brief 노드 @p listGraphID 를 @p offset 만큼 비켜 복제하고, 그 노드끼리의 배선도 복제합니다(언리얼 그래프 Duplicate · 붙여 넣기).
         * @details 이름은 종류의 새 이름(`<종류>_<n>`)이고 매개변수 · 대상 · 반전은 원본과 같다. 없는 노드 번호는 건너뛴다.
         * @return 새 노드의 그래프 번호입니다(원본 순서).
         */
        vector<uint32> duplicateNodes( const vector<uint32>& listGraphID, const float2& offset );
        /** @brief 노드와 그 노드에 닿은 배선을 지웁니다. */
        [[nodiscard]] bool removeNode( uint32 graphID );
        /** @brief 노드 이름을 바꿉니다. 비었거나 다른 노드가 이미 쓰면 거절합니다. 배선은 따라갑니다. */
        [[nodiscard]] expected<void> renameNode( uint32 graphID, const hashed_string& newID );
        /** @brief 매개변수 하나를 바꿉니다. @p value 가 비면 그 매개변수를 지웁니다(종류의 기본값을 씁니다). 에셋 매개변수는 경로를 받아 정체성 참조(`guid:<32자>`)로 적습니다. */
        [[nodiscard]] bool setNodeParam( uint32 graphID, string_view name, string_view value );
        [[nodiscard]] bool setNodeTarget( uint32 graphID, GameObjectHandle target );
        /**
         * @brief 출력 포트에서 입력 포트로 배선을 더합니다. 포트가 종류에 없거나 같은 배선이 이미 있으면 거절합니다.
         * @details 같은 입력 포트로 여러 배선이 들어오는 것은 허용한다(OR). 순환은 여기서 막지 않는다 — 지연(Delay)을 지나는 고리는 정상이라 `validate` 가 봅니다.
         * @return 새 배선의 그래프 번호입니다.
         */
        [[nodiscard]] expected<uint32> addWire( uint32 fromNode, string_view fromPort, uint32 toNode, string_view toPort );
        [[nodiscard]] bool             removeWire( uint32 wireGraphID );
        [[nodiscard]] bool             setWireInvert( uint32 wireGraphID, bool bInvert );
        /** @brief 가리키는 노드가 없는 배선을 지웁니다. 지운 수를 반환합니다. */
        int32 removeOrphanWires();
        /** @brief 입력 방향(왼쪽 → 오른쪽) 층으로 노드를 배치합니다. 순환은 층 계산을 노드 수에서 끊습니다. 모든 노드의 `_bPlaced` 를 false 로 둡니다. */
        void autoLayout();

        // ------------------------------------------------------------------------------
        // 조회
        // ------------------------------------------------------------------------------
        /** @brief 새 노드를 놓을 자리입니다. 가장 아래 노드의 한 줄 아래이고, 노드가 없으면 원점입니다. */
        float2                          computeNewNodePosition() const;
        const vector<GimmickGraphNode>& getNodes() const { return _listNode; }
        vector<GimmickGraphNode>&       getMutableNodes() { return _listNode; } ///< 위치와 `_bPlaced` 만 고칩니다(캔버스가 끌린 위치를 되돌려 줍니다)
        const vector<GimmickGraphWire>& getWires() const { return _listWire; }
        const vector<GimmickWireDesc>&  getOrphanWires() const { return _listOrphanWire; }
        vector<GraphCommentBox>&        getMutableComments() { return _listComment; }       ///< 캔버스가 주석 상자를 더하고 옮기고 지운다(고치면 패널이 편집으로 남긴다)
        [[nodiscard]] optional<uint32>  findNodeIndex( uint32 graphID ) const;              ///< 없으면 비어 있습니다
        [[nodiscard]] optional<uint32>  findNodeIndexByID( const hashed_string& id ) const; ///< 없으면 비어 있습니다
        [[nodiscard]] optional<uint32>  findWireIndex( uint32 wireGraphID ) const;          ///< 없으면 비어 있습니다
        /** @brief 배선 @p wire 양 끝 노드의 목록 자리를 채웁니다. 노드를 지울 때 배선도 지우므로 두 끝은 늘 있다. */
        void                   findWireEnds( const GimmickGraphWire& wire, uint32& outFromIndex, uint32& outToIndex ) const;
        const GimmickNodeKind* findKind( const GimmickGraphNode& node ) const;
        const GimmickNodeKind* findKindByGraphID( uint32 graphID ) const; ///< 노드가 없거나 종류를 모르면 nullptr 입니다
        /** @brief 매개변수 @p paramInfo 의 보일 값입니다. 적혀 있지 않으면 빈 문자열입니다. 에셋 매개변수는 `guid:` 를 지금 경로로 풀어 보이고, 풀 수 없으면 적힌 글 그대로입니다(문제는 `validate` 가 알린다). */
        static string readParam( string_view params, const GimmickParamInfo& paramInfo );
        /** @brief "a=1; b=2" 를 이름과 값 쌍으로 나눕니다. 이름 없는 조각은 건너뜁니다. */
        static void parseParams( string_view params, vector<string>& outListName, vector<string>& outListValue );
        /** @brief 이름과 값 쌍을 "a=1; b=2" 로 잇습니다. */
        static string formatParams( const vector<string>& listName, const vector<string>& listValue );

        // 회로 검증 문제: 컴포넌트가 로드할 때 쓰는 검증(`Gimmick::validate`)과 가리키는 노드가 없는 배선. 노드 번호는 그래프 번호(`_graphID`)다.
        /**
         * @brief 문제를 @p context 에 적습니다. 결과의 출처 id(`_sourceID`)는 문제가 난 노드 번호이고, 회로 전체의 문제면 0 입니다(노드 번호는 1 부터).
         */
        void validate( ValidationContext& context ) const;
        /** @brief `validate` 의 결과를 그래프 위젯 꼴로 옮깁니다(노드 번호 0 은 회로 전체의). 패널 뷰는 리플렉션 헤더를 보지 않으므로 이 꼴만 받는다. */
        void collectNodeIssues( vector<EditorGraphNodeIssue>& outListIssue ) const;

    private:
        /** @brief 정의로 옮깁니다. 매개변수 글이 깨진 노드는 @p context 에 그 노드 번호로 적는다. */
        void exportDef( GimmickDef& outDef, ValidationContext& context ) const;
        /** @brief 지금 노드들의 이름입니다. */
        unordered_set<hashed_string> collectNodeIDs() const;
        /** @brief @p uniqueUsed 에 없는 `<종류>_<n>` 이름입니다. */
        hashed_string makeUniqueID( const hashed_string& kind, const unordered_set<hashed_string>& uniqueUsed ) const;
        string        makePortReference( const GimmickGraphNode& node, string_view port ) const;

    private:
        const GimmickNodeRegistry* _pRegistry;
        // 두 목록은 늘 `_graphID` 오름차순이다(번호는 늘기만 하고, 끝에 더하고, 지울 때 순서를 지킨다) — 번호 찾기가 이분 탐색한다.
        vector<GimmickGraphNode> _listNode;
        vector<GimmickGraphWire> _listWire;
        vector<GimmickWireDesc>  _listOrphanWire;
        vector<GraphCommentBox>  _listComment;
        uint32                   _nextNodeGraphID;
        uint32                   _nextWireGraphID;
    };
} // namespace sw::editor
