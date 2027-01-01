/**
 * @file EditorNodeGraphRules.h
 * @brief 노드 그래프 프레임워크의 판단 로직입니다. 노드 검색, 핀 연결 규칙, 도달하지 못하는 노드를 다룹니다. ImGui 에 의존하지 않으므로 EditorTest 가 테스트합니다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Base/expected.h"
#include "Core/Container/string.h"
#include "Core/Container/unordered_set.h"
#include "Core/Container/vector.h"
#include "Core/Math/VectorMath.h"

#include "Foundation/Reflection/ReflectionEnumMacros.h"

namespace sw
{
    struct GraphCommentBox;
} // namespace sw

namespace sw::editor
{
    /** @brief 노드 검색 목록의 노드 종류 하나입니다. */
    struct EditorGraphNodeType
    {
        const utf8* _pName{ nullptr };     ///< 보이는 이름
        const utf8* _pCategory{ nullptr }; ///< 그룹이다. 비어 있으면 "General" 이다
        uint32      _typeID{ 0 };          ///< 패널이 정한 값이다. 선택하면 그대로 반환한다
    };

    /**
     * @brief 에셋을 캔버스에 놓으면 만드는 노드 종류 한 줄입니다(에셋 종류 → 노드 종류 — 언리얼 머티리얼 그래프에 텍스처를 놓으면 Texture Sample 이 생기는 것).
     * @details 그래프 패널이 제 종류 표로 줄을 채워 `EditorNodeGraph::acceptAssetNodeDrop` 에 넘긴다. 확장자 하나가 한 줄이다(여러 확장자는 여러 줄).
     */
    struct EditorGraphAssetNodeRule
    {
        const utf8* _pExtension{ nullptr }; ///< 받는 에셋 확장자(`.png` — 대소문자 무시, `PathUtil::hasExtension`)
        uint32      _typeID{ 0 };           ///< 만들 노드 종류(노드 메뉴의 `EditorGraphNodeType::_typeID` 와 같은 번호)
    };

    /** @brief 핀 하나의 연결 정보입니다. 패널이 핀 번호로 알려 줍니다. */
    struct EditorGraphPinInfo
    {
        uint32 _type{ 0 };       ///< 핀 타입이다. 패널이 정한 번호이며 색 테이블의 인덱스다. `kWildcardPinType` 은 무엇과도 맞는다
        bool   _bInput{ false }; ///< 들어오는 핀이면 true
    };

    /** @brief 노드 하나의 문제입니다. 빨간 테두리와 툴팁으로 보여 줍니다. 패널이 검증한 결과를 프레임워크에 넘깁니다. */
    struct EditorGraphNodeIssue
    {
        uint32 _nodeID{ 0 };
        string _message;
    };

    /** @brief 고른 노드를 맞추는 방식입니다(언리얼 그래프의 Alignment 메뉴와 같은 여섯). */
    ENUM()
    enum class EditorGraphAlign : uint8
    {
        Left = 0,             ///< 왼쪽 끝을 가장 왼쪽 노드에 맞춘다
        Top,                  ///< 위쪽 끝을 가장 위 노드에 맞춘다
        CenterHorizontal,     ///< 가로 가운데를 고른 노드들 가운데에 맞춘다(세로 한 줄)
        CenterVertical,       ///< 세로 가운데를 고른 노드들 가운데에 맞춘다(가로 한 줄)
        DistributeHorizontal, ///< 양 끝 노드는 두고 사이 간격을 고르게(가로)
        DistributeVertical,   ///< 양 끝 노드는 두고 사이 간격을 고르게(세로)
        Count,
    };

    /** @brief 캔버스가 주석 상자에 한 일의 종류입니다 — 그래프 모델이 종류에 맞는 되돌리기 이름을 고른다(감사 E-16, `EditorGraphEditLabels::_arrComment`). */
    ENUM()
    enum class EditorGraphCommentEdit : uint8
    {
        Add,
        Rename,
        Move,
        Delete,
        Count,
    };

    /** @brief 캔버스 단축키가 낸 편집 명령입니다(`EditorNodeGraph::processEditCommands`). 조각 넣기(`insertFragment`)는 Paste · Duplicate 로 자리를 가른다. */
    ENUM()
    enum class EditorGraphEditCommand : uint8
    {
        None = 0,
        Copy,
        Cut,
        Paste,
        Duplicate,
    };

    /** @brief 캔버스 좌표의 노드 사각형 하나입니다(정렬 · 미니맵 입력). */
    struct EditorGraphNodeRect
    {
        uint32 _nodeID{ 0 };
        float2 _position{}; ///< 왼쪽 위
        float2 _size{};
    };

    /** @brief 노드 자리를 그래프가 정하는 모델(행동 트리 · 카탈로그 그래프)이 계산한 노드 하나의 캔버스 자리입니다(`EditorNodeGraph::placeLaidOutNodes`). */
    struct EditorGraphNodePlacement
    {
        uint32 _nodeID{ 0 };
        float2 _position{};
    };

    /**
     * @class EditorGraphNodeIDTable
     * @brief 노드 번호(데이터 순서)와 캔버스 노드 id 의 대응입니다. id 는 노드가 있는 동안 바뀌지 않고 지운 id 는 다시 쓰지 않습니다(언리얼 `UEdGraphNode::NodeGuid` 자리).
     * @details 배열 번호로 id 를 지으면 앞 노드를 지울 때 뒤 노드 id 가 밀려 캔버스 위치 · 고름 · 캔버스 저장이 다른 노드로 간다. 그래프 모델은 노드 목록을 바꿀 때마다
     *          `rebuild` 에 이름 목록을 넘기고, 같은 이름의 노드가 옛 id 를 이어 받는다. 머티리얼 · 소리 그래프 모델이 함께 쓴다.
     */
    class SW_EDITOR_API EditorGraphNodeIDTable
    {
    public:
        /** @brief 새 문서입니다. 비우고 다음 id 를 1 로 돌린다(캔버스 저장 파일의 노드 상태가 파일 순서의 같은 노드에 붙는다). */
        void reset();
        /** @brief 노드 번호 순의 이름 @p listName 에 id 를 다시 맞춥니다. 같은 이름은 옛 id 를 받고(둘이면 하나만), 나머지는 새 id 를 받는다. */
        void rebuild( const vector<string_view>& listName );
        /** @brief 이름이 @p oldName 에서 @p newName 으로 바뀐 노드가 id 를 지키게 합니다(속성 그리드의 이름 고치기). */
        void rename( string_view oldName, string_view newName );
        /** @brief 노드 @p nodeIndex 의 id 입니다. 0 은 쓰지 않는다. */
        [[nodiscard]] uint32 getID( uint32 nodeIndex ) const;
        /** @brief id @p nodeID 의 노드 번호입니다. 지금 표에 없으면 비어 있습니다. */
        [[nodiscard]] optional<uint32> findIndex( uint32 nodeID ) const;

    private:
        vector<string> _listName{}; ///< 노드 번호 순의 이름(다음 `rebuild` 가 옛 id 를 찾는 열쇠)
        vector<uint32> _listID{};   ///< 노드 번호 순의 id
        uint32         _nextID{ 1 };
    };

    /**
     * @struct EditorNodeGraphRules
     * @brief 언리얼 SGraphEditor 와 유니티 GraphView 의 공통 판단입니다. 노드 검색, 핀 연결 허용 여부(방향과 타입), 도달하지 못하는 노드, 복사 · 붙여 넣기 · 복제의 차례를 다룹니다.
     * @details 복사 · 붙여 넣기 · 복제는 모든 그래프 패널이 `copyNodes` · `pasteNodes` · `duplicateNodes` 한 벌을 쓴다(언리얼 `FEdGraphUtilities::ExportNodesToText` ·
     *          `ImportNodesFromText`, SGraphEditor 의 Duplicate 는 복사한 뒤 붙여 넣기). 그래프 모델은 조각을 만들고 넣는 법만 정책 `Policy` 로 준다(모델이 곧 정책이다).
     *          - `using Fragment` — 조각 형식(애셋 XML 조각, 노드 이름 목록, 하위 트리 글).
     *          - `optional<Fragment> copyFragment( vector<uint32>& inoutListNodeID ) const` — 고른 노드의 조각. 복사하지 않을 노드는 목록에서 뺀다(잘라내기는 남은 목록을 지운다). 담을 노드가 없으면 비어 있다.
     *          - `string writeFragment( const Fragment& ) const`, `optional<Fragment> readFragment( string_view ) const` — 복사 버퍼 글. 읽기는 지금 그래프에 남은 노드만 담고, 읽지 못한 글이면 비어 있다.
     *          - `vector<float2> collectFragmentPositions( const Fragment& ) const` — 조각 노드의 캔버스 자리. 자리를 그래프가 정하면(행동 트리) 빈 목록이다.
     *          - `void insertFragment( Fragment&&, EditorGraphEditCommand command, const float2& offset )` — 조각에 새 id 를 매겨 넣고 되돌리기 한 단계로 남긴다. 노드 자리에 offset 을 더한다.
     */
    struct SW_EDITOR_API EditorNodeGraphRules
    {
        /** @brief 그래프 링크 하나를 노드 사이의 연결로 본 것입니다. 도달하지 못하는 노드를 판정하는 데 씁니다. */
        struct GraphEdge
        {
            uint32 _fromNode{ 0 };
            uint32 _toNode{ 0 };
        };

        /** @brief 캔버스 점을 미니맵 점으로 옮기는 배율과 원점입니다(`미니맵 = ( 캔버스 - _canvasOrigin ) * _scale + _mapOffset`). */
        struct GraphMinimapTransform
        {
            float2  _canvasOrigin{};
            float2  _mapOffset{};
            float32 _scale{ 0.0f };
        };

        /** @brief 무엇과도 맞는 핀 타입입니다. */
        static constexpr uint32 kWildcardPinType = 0xFFFFFFFFu;
        /** @brief 복제가 원본에서 비켜 놓는 거리(캔버스 좌표)입니다. 노드 머리줄 하나쯤이라 원본과 사본이 함께 보인다(언리얼 Ctrl+W, 유니티 Ctrl+D 의 비켜 놓기). */
        static constexpr float32 kDuplicateOffset = 40.0f;

        /** @brief 고른 노드 @p inoutListNodeID 를 복사 버퍼 글로 씁니다. 담을 노드가 없으면 빈 글입니다(복사 버퍼를 그대로 둔다). */
        template <typename Policy>
        [[nodiscard]] static string copyNodes( const Policy& policy, vector<uint32>& inoutListNodeID )
        {
            const optional<typename Policy::Fragment> fragment = policy.copyFragment( inoutListNodeID );
            return fragment.has_value() ? policy.writeFragment( *fragment ) : string{};
        }
        /**
         * @brief 복사 버퍼 글 @p text 를 붙입니다. 조각의 왼쪽 위가 @p anchor(마우스의 캔버스 좌표)에 온다.
         * @return 글을 읽지 못했으면 false 입니다. 이 편집기가 쓴 같은 종류의 글이라 읽지 못하면 결함이고, 부르는 쪽이 알린다.
         */
        template <typename Policy>
        [[nodiscard]] static bool pasteNodes( Policy& policy, string_view text, const float2& anchor )
        {
            optional<typename Policy::Fragment> fragment = policy.readFragment( text );
            if ( fragment.has_value() == false )
                return false;
            const vector<float2> listPosition = policy.collectFragmentPositions( *fragment );
            const float2         offset       = listPosition.empty() ? float2{} : anchor - findTopLeft( listPosition );
            policy.insertFragment( std::move( *fragment ), EditorGraphEditCommand::Paste, offset );
            return true;
        }
        /** @brief 노드 @p listNodeID 를 원본에서 `kDuplicateOffset` 만큼 비켜 복제합니다(복제 단축키, 노드 메뉴의 Duplicate). 복사 버퍼는 건드리지 않습니다. */
        template <typename Policy>
        static void duplicateNodes( Policy& policy, const vector<uint32>& listNodeID )
        {
            if ( listNodeID.empty() )
                return;
            vector<uint32>                      listCopy = listNodeID;
            optional<typename Policy::Fragment> fragment = policy.copyFragment( listCopy );
            if ( fragment.has_value() )
                policy.insertFragment( std::move( *fragment ), EditorGraphEditCommand::Duplicate, float2{ kDuplicateOffset, kDuplicateOffset } );
        }

        /**
         * @brief 검색어 @p filter 에 맞는 종류를 그룹 순서(처음 나온 그룹 순서)로, 그룹 안에서는 목록 순서로 고릅니다. 먼저 출력 목록을 비웁니다.
         * @details 이름이나 그룹이 대소문자를 무시하고 부분 일치하면 맞는다. 빈 검색어는 전부 맞는다. 결과는 @p listType 에 담는다.
         */
        static void filterNodeTypes( const vector<EditorGraphNodeType>& listType, string_view filter, vector<uint32>& outListIndex );
        /**
         * @brief 두 핀을 연결해도 되는지 확인합니다. 되면 true 이고 @p outFromPin 과 @p outToPin 에 나가는 쪽과 들어오는 쪽을 순서대로 담습니다.
         * @param outReason 안 되면 그 이유입니다. 지금 언어의 한 줄이며(`SW_LOCKEY`) 캔버스 툴팁에 그대로 보입니다.
         */
        static bool canConnect( uint32 pinA, const EditorGraphPinInfo& infoA, uint32 pinB, const EditorGraphPinInfo& infoB, uint32& outFromPin, uint32& outToPin,
                                const utf8*& outReason );
        /**
         * @brief @p listNode 가운데 시작 노드에서 링크를 따라 닿지 못하는 노드를 문제로 모읍니다. 먼저 출력 목록을 비웁니다. 그런 노드는 실행 중에 돌지 않습니다.
         * @param listNode      검사할 노드 id 입니다.
         * @param listStartNode 실행이 시작하는 노드 id 입니다(상태 기계의 진입, 대화의 시작). 비어 있으면 모든 노드가 문제다.
         */
        static void collectUnreachableNodes( const vector<uint32>& listNode, const vector<uint32>& listStartNode, const vector<GraphEdge>& listEdge,
                                             vector<EditorGraphNodeIssue>& outListIssue );
        /**
         * @brief @p inoutListRect 의 위치를 @p align 대로 바꿉니다. 노드가 둘 미만이면(나누기는 셋 미만이면) 그대로 두고 false 입니다.
         * @details 나누기는 양 끝 노드를 두고 노드 사이 빈칸을 같게 한다(크기가 다른 노드도 간격이 같다). 결과의 순서는 입력 순서다.
         */
        static bool alignNodes( vector<EditorGraphNodeRect>& inoutListRect, EditorGraphAlign align );
        /**
         * @brief 노드 사각형들과 보이는 사각형(@p viewMin ~ @p viewMax)을 모두 담는 범위를 @p mapSize 안에 비율을 지켜 넣는 변환을 만듭니다.
         * @return 담을 것이 없거나 미니맵 크기가 0 이면 false 입니다.
         */
        static bool fitMinimap( const vector<EditorGraphNodeRect>& listRect, const float2& viewMin, const float2& viewMax, const float2& mapSize,
                                GraphMinimapTransform& outTransform );
        /** @brief 캔버스 점 @p canvasPoint 를 미니맵 점으로 옮깁니다. */
        static float2 canvasToMinimap( const GraphMinimapTransform& transform, const float2& canvasPoint );
        /** @brief 미니맵 점 @p mapPoint 를 캔버스 점으로 되돌립니다. */
        static float2 minimapToCanvas( const GraphMinimapTransform& transform, const float2& mapPoint );
        /** @brief 캔버스 점 @p canvasPoint 에 가운데가 가장 가까운 노드의 id 입니다. 노드가 없으면 비어 있습니다. */
        static optional<uint32> findNearestNode( const vector<EditorGraphNodeRect>& listRect, const float2& canvasPoint );
        /**
         * @brief 복사 · 잘라내기 · 복제의 대상 노드입니다. 고른 노드 @p uniqueSelected 와, 고른 주석 상자 안에 온전히 든 노드를 @p listRect 차례로 담습니다.
         * @details 주석 상자(id 가 @p commentNodeIDBase 보다 크다)는 조각에 담기지 않으므로 대상에서 뺀다 — 넣으면 잘라내기가 복사하지 않은 상자를 지운다.
         */
        [[nodiscard]] static vector<uint32> collectEditTargets( const vector<EditorGraphNodeRect>& listRect, const unordered_set<uint32>& uniqueSelected, uint32 commentNodeIDBase );
        /** @brief 에셋 @p assetPath 를 놓으면 만들 노드 종류이며 확장자가 맞는 첫 줄. 맞는 줄이 없으면 비어 있습니다(그 캔버스는 놓을 자리를 열지 않는다, EditorUI R11). */
        static optional<uint32> findAssetNodeType( const vector<EditorGraphAssetNodeRule>& listRule, string_view assetPath );
        /** @brief 캔버스가 낸 id 목록 @p listID 의 집합입니다. 전체 선택(노드 수천)에서 노드마다 목록을 훑지 않게 한다. */
        [[nodiscard]] static unordered_set<uint32> makeIDSet( const vector<uint32>& listID );
        /** @brief 상자 id 가 @p listCommentID 에 든 주석을 지웁니다(안의 노드는 남는다 — 언리얼 Comment 지우기와 같다). 지웠으면 true 입니다. */
        static bool removeComments( vector<GraphCommentBox>& inoutListComment, const vector<uint32>& listCommentID );

    private:
        /** @brief 점들의 왼쪽 위(가장 작은 x, y)입니다. @p listPosition 은 비어 있지 않아야 합니다. */
        static float2 findTopLeft( const vector<float2>& listPosition );
    };
} // namespace sw::editor
