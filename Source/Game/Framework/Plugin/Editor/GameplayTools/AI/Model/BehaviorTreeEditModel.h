/**
 * @file BehaviorTreeEditModel.h
 * @brief 행동 트리 편집 창의 화면 없는 편집 모델입니다. 데이터 파일(`*.bt.xml`)을 고칠 수 있는 트리로 읽고, 노드 더하기 · 지우기 · 순서 바꾸기 · 속성 고치기를 받고, 파일 글로 되씁니다.
 * @details ImGui 를 모른다. 로더(`BehaviorTreeAsset`)는 틀린 파일을 읽지 않지만 편집기는 틀린 중간 상태(자식 없는 컴포짓, 아직 안 고른 작업 이름)를
 *          들고 있어야 하므로 트리 짓기는 따로 두고, 구조 문제는 `validate` 가 알린다. 노드 원소의 칸 읽기 · 쓰기는 로더와 같은 `BehaviorTreeXML` 이다(스키마는 `BehaviorTreeNodeParams.h`).
 *          저장하면 주석이 사라진다(트리를 글로 새로 쓴다) - 설명은 노드 `name` 에 적는다. 노드 번호(`_id`)는 편집 중에만 안정이고, 파일에는 쓰지 않는다.
 *          깊이 우선(앞 자식부터) 순서가 런타임 `BehaviorTree` 의 노드 번호와 같다(`collectPreorder`) - 플레이 중 활성 노드 표시가 이 대응을 쓴다.
 */
#pragma once
#include "Core/Base/TypeAliases.h"
#include "Core/Base/expected.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"

#include "Editor/Common/Widgets/Model/EditorNodeGraphRules.h"
#include "Editor/Common/Workspace/Asset/EditorDocumentModel.h"

#include "Game/Framework/Runtime/Character/AI/BehaviorTree.h"
#include "Game/Framework/Runtime/Character/AI/BehaviorTreeNodeData.h"

namespace sw
{
    class XMLNode;
} // namespace sw

namespace sw
{
    class ValidationContext;
} // namespace sw

namespace sw::editor
{
    class DocumentEditRecorder;
    /** @brief 편집 중인 노드 하나입니다. 칸은 런타임과 같은 `BehaviorTreeNodeData` 이고(종류에 맞는 칸만 뜻이 있다), 편집기는 번호 · 부모 · 자식 목록만 더한다. */
    struct BehaviorTreeEditNode : BehaviorTreeNodeData
    {
        uint32         _id{ 0 };     ///< 편집 중에만 안정인 번호입니다.
        uint32         _parent{ 0 }; ///< 부모 번호입니다(루트는 `BehaviorTreeEditModel::kNoNode`).
        vector<uint32> _listChild{}; ///< 자식 번호를 앞(우선순위 높음)에서 뒤로 늘어놓았습니다.
    };
} // namespace sw::editor

namespace sw::editor
{
    /**
     * @class BehaviorTreeEditModel
     * @brief 노드 트리 하나의 편집 상태입니다. 루트는 하나다.
     * @details 파일 읽기는 기반의 `loadDocument( path )` 다. 읽는 새 값이 이 형식 한 벌이고(`parse` 가 사본에 읽는 것과 같다), 다 읽었을 때만 트리를 넘겨받는다.
     */
    class BehaviorTreeEditModel : public EditorDocumentModel<BehaviorTreeEditModel>
    {
    public:
        /** @brief "노드 없음" 번호입니다(루트의 부모, 빈 트리의 루트). 번호는 1 부터라 0 이 비어 있다. */
        static constexpr uint32 kNoNode = 0;

        /** @brief 노드가 없는 빈 문서로 되돌립니다. */
        void clear();
        /**
         * @brief 파일 글을 읽어 모델을 바꿉니다. 모르는 노드 · 속성 이름, 루트가 둘이거나 없는 글은 읽지 않고 이유(`Error`)를 돌려줍니다(모델은 그대로).
         * @details 동작 이름이 레지스트리에 있는지는 보지 않는다 - 그것은 `validate` 의 문제 표시다(편집기는 아직 안 만든 작업의 트리도 열 수 있어야 한다).
         */
        [[nodiscard]] expected<void> parse( string_view xmlText );
        /** @brief 파일 글로 씁니다(`<BehaviorTree>` 루트, 노드마다 한 줄, 탭 들여쓰기). 루트가 없으면 빈 `<BehaviorTree/>` 입니다. */
        string write() const;
        /**
         * @brief 파일에 쓸 글을 만듭니다. 부모(`_base`)를 가리키던 글에서 읽었으면 부모와의 차이(`DataInheritance::makeDelta`, 노드 `id` 가 열쇠)이고, 아니면 `write` 와 같습니다.
         * @details 차이를 다시 읽어 같은 트리가 나올 때만 차이를 돌려줍니다 — 열쇠(`id`) 없는 노드를 고친 편집처럼 차이로 적을 수 없으면 이유(`Error`)를 돌려준다(부모를 끊지 않는다).
         */
        [[nodiscard]] expected<string> makeSaveText() const;
        /** @brief 읽은 글이 가리킨 부모의 에셋 id 입니다. 부모 없이 읽었거나 비웠으면 비어 있습니다. */
        const string& getBaseID() const { return _baseID; }
        /** @brief 부모를 정합니다. 되돌리기가 펼친 글로 복원한 모델에 문서의 부모를 다시 단다. */
        void setBaseID( string_view baseID ) { _baseID = string{ baseID }; }

        uint32                      getRootID() const { return _rootID; }
        uint32                      getNodeCount() const { return static_cast<uint32>( _listNode.size() ); }
        const BehaviorTreeEditNode* find( uint32 id ) const;
        /** @brief 칸 그리드가 노드의 칸을 제자리에서 고치도록 내줍니다. 고쳤으면 `commitNodeParams` 를 부른다 — 그때 세대가 올라 `collectNodeIssues` 의 캐시가 버려진다. */
        BehaviorTreeEditNode* findForEdit( uint32 id );
        /** @brief 노드 내용이 바뀔 때마다 오르는 번호입니다. 같으면 `validate` 결과도 같다. */
        uint64 getGeneration() const { return _generation; }

        /**
         * @brief @p parentID 아래 맨 뒤에 @p type 노드를 더합니다. @p parentID 가 `kNoNode` 이면 루트이고 이미 루트가 있으면 거절합니다.
         * @return 새 노드 번호입니다. 거절하면(잎 아래, 자식이 이미 있는 데코레이터 아래, 루트 중복, 없는 부모, 깊이 상한) 이유를 돌려줍니다.
         */
        [[nodiscard]] expected<uint32> addNode( uint32 parentID, BehaviorNodeKind type );
        /** @brief 노드와 그 아래를 모두 지웁니다. 없는 번호면 false 입니다. 루트를 지우면 빈 문서가 됩니다. 아래 편집 연산은 성공하면 모델이 정한 되돌리기 이름으로 알린다(감사 E-16). */
        [[nodiscard]] bool removeNode( uint32 id );
        /** @brief 형제 사이에서 @p delta 칸(음수는 앞으로 = 우선순위 높게) 옮깁니다. 끝에 닿으면 거기서 멈추고, 움직였으면 true 입니다. */
        [[nodiscard]] bool moveChild( uint32 id, int32 delta );
        /**
         * @brief 노드와 그 아래를 @p newParentID 의 맨 뒤 자식으로 옮깁니다(캔버스에서 링크를 새로 이을 때). 루트, 제 자손 아래, 잎이나 이미 찬 데코레이터 아래,
         *        깊이 한도(`BehaviorTreeNames::kDepthLimits`)를 넘는 자리, 지금과 같은 부모는 거절하고 false 입니다.
         */
        [[nodiscard]] bool reparent( uint32 id, uint32 newParentID );
        /** @brief 노드 @p id 를 루트로 한 하위 트리를 파일 글로 씁니다(`write` 와 같은 모양 — 복사 버퍼가 이 글을 둔다). 없는 번호면 빈 트리 글입니다. */
        string writeSubtree( uint32 id ) const;
        /**
         * @brief 트리 글 @p xmlText(`writeSubtree` · 파일)의 루트를 @p parentID 의 자식 @p insertIndex 자리(-1 이면 맨 뒤)에 새 번호로 붙입니다(언리얼 BT 의 붙여 넣기).
         * @details 글은 `parse` 와 같은 검사를 따로 거친 뒤에 붙인다 — 틀린 글이나 놓을 수 없는 자리(잎 · 찬 데코레이터 아래, 깊이 한도)면 모델을 그대로 두고 이유(`Error`)를 돌려준다.
         *          @p parentID 가 `kNoNode` 이면 빈 트리의 루트로 붙인다(루트가 있으면 거절).
         * @return 붙인 하위 트리 루트의 새 번호입니다.
         */
        [[nodiscard]] expected<uint32> pasteSubtree( uint32 parentID, string_view xmlText, int32 insertIndex );
        /** @brief 노드 @p id 와 그 아래를 바로 뒤 형제로 복제합니다(언리얼 BT 의 Duplicate — `writeSubtree` + `pasteSubtree`). 루트이거나 부모가 더 받지 못하면 이유(`Error`)입니다. */
        [[nodiscard]] expected<uint32> duplicateSubtree( uint32 id );
        /** @brief 노드 이름을 바꿉니다. 바뀌었으면 "Edit Behavior Node" 로 알리고 true 입니다. */
        bool setNodeName( uint32 id, string_view name );
        /** @brief 자식 트리가 이 노드를 짚는 열쇠(`_inheritID`)를 바꿉니다. 바뀌었으면 "Edit Behavior Node" 로 알리고 true 입니다. */
        bool setNodeInheritID( uint32 id, string_view inheritID );
        /** @brief 동작 노드의 작업을 @p task 로 고르고(칸 묶음이 바뀐다) "Edit Behavior Node" 로 알립니다. 없는 번호면 false 입니다. */
        bool selectNodeTask( uint32 id, string_view task );
        /** @brief 칸 그리드가 노드 @p id 의 칸 인스턴스(`_params` · `_actionParams`)를 고쳤습니다 — "Edit Behavior Node" 로 알립니다(리플렉션 그리드는 인스턴스를 바로 고친다). */
        void commitNodeParams( uint32 id );
        /** @brief 루트가 0 인 깊이입니다. 없는 번호면 0 입니다. */
        uint32 getDepth( uint32 id ) const;

        // 저장 전에 고쳐야 할 문제: 루트 없음, 자식이 모자란 컴포짓, 자식 수가 하나가 아닌 데코레이터, 빈 작업 · 키, 틀린 조건식, 등록되지 않은 동작 이름, 음수 시간.
        /**
         * @brief 문제를 @p context 에 적습니다. 결과의 출처 id(`_sourceID`)는 문제가 난 노드 번호이고, 트리 전체의 문제면 0 입니다(노드 번호는 1 부터).
         */
        void validate( ValidationContext& context ) const;
        /**
         * @brief `validate` 의 결과를 그래프 위젯 꼴로 옮깁니다(노드 번호 0 은 트리 전체의). 패널 뷰는 리플렉션 헤더를 보지 않으므로 이 꼴만 받는다.
         * @details 세대가 그대로면 지난 결과를 돌려준다(조건식 컴파일을 프레임마다 되풀이하지 않는다).
         *          shortcut: 동작 · 플래그 등록이 바뀐 것(모듈 다시 읽기)은 키에 없다, 다음 편집이나 문서 읽기 때 갱신된다. 등록 변경 번호가 생기면 키에 넣는다.
         */
        void collectNodeIssues( vector<EditorGraphNodeIssue>& outListIssue ) const;
        /** @brief 앞 자식부터 깊이 우선 순서의 노드 번호입니다 - 읽은 `BehaviorTree` 의 노드 번호(`getNode( i )`)와 i 번째가 같은 노드다. */
        void collectPreorder( vector<uint32>& outListID ) const;
        /** @brief 노드의 표시 이름입니다(이름이 있으면 그것, 없으면 동작 이름, 없으면 종류 이름). 노드가 살아 있는 동안만 쓴다(복사하지 않는다). */
        static string_view getDisplayName( const BehaviorTreeEditNode& node );

    private:
        /** @brief @p path 의 파일을 @p outStaged 에 읽습니다. 파일을 읽지 못하거나 `parse` 가 거절하면 `Malformed` 이고 까닭은 @p outStatus 와 로그에 남는다. */
        ToolAssetLoadResult readDocument( string_view path, BehaviorTreeEditModel& outStaged, string& outStatus ) const override;
        void                applyDocument( string_view /*path*/, BehaviorTreeEditModel&& staged, ToolAssetLoadResult /*result*/ ) noexcept override { applyLoadedTree( std::move( staged ) ); }
        /** @brief @p next 의 트리(노드 · 번호 · 부모 id)를 넘겨받습니다. 편집 알림 창구 · 상태 줄은 그대로다(바꾸면 다음 편집이 창구 없이 멈춘다). */
        void applyLoadedTree( BehaviorTreeEditModel&& next ) noexcept;
        /** @brief 편집 연산의 본문입니다 — 알리지 않는다(읽기 · 붙여 넣기의 사본 모델도 쓴다). */
        [[nodiscard]] expected<uint32> addNodeWithoutNotify( uint32 parentID, BehaviorNodeKind type );
        [[nodiscard]] bool             removeNodeWithoutNotify( uint32 id );
        [[nodiscard]] bool             shiftChild( uint32 id, int32 delta );
        [[nodiscard]] bool             moveUnderParent( uint32 id, uint32 newParentID );
        [[nodiscard]] expected<uint32> graftText( uint32 parentID, string_view xmlText, int32 insertIndex );
        [[nodiscard]] expected<uint32> graftCopy( uint32 id );
        [[nodiscard]] bool             canHoldChild( const BehaviorTreeEditNode& parent ) const;
        uint32                         getSubtreeHeight( uint32 id ) const;
        void                           detachFromParent( BehaviorTreeEditNode& node );
        void                           collectSubtree( uint32 id, vector<uint32>& outListID ) const;
        /** @brief @p source 의 노드 @p sourceID 와 그 아래를 새 번호로 이 모델에 더하고(부모 목록에는 넣지 않는다) 새 번호를 돌려줍니다. 자리 검사는 부르는 쪽이 했다. */
        uint32                         graftSubtree( const BehaviorTreeEditModel& source, uint32 sourceID, uint32 parentID );
        [[nodiscard]] expected<uint32> loadNode( const XMLNode& node, uint32 parentID, uint32 depth );
        void                           writeNode( uint32 id, const XMLNode& parentXML ) const;
        /** @brief 편집 연산 안에서 노드를 고치려고 찾습니다. 세대를 올린다(고치지 않고 돌아와도 캐시만 버려진다). */
        BehaviorTreeEditNode* findMutable( uint32 id );

    private:
        vector<BehaviorTreeEditNode>         _listNode{}; ///< 번호(`_id`) 오름차순. 새 노드는 `_nextID++` 로 맨 뒤에만 붙고 지우기는 순서를 지켜 `find` 가 이분 탐색한다
        uint32                               _rootID{ kNoNode };
        uint32                               _nextID{ 1 };
        string                               _baseID{};             ///< 읽은 글의 `_base`. `makeSaveText` 가 부모와의 차이로 쓴다
        uint64                               _generation{ 1 };      ///< 노드 내용이 바뀔 때마다 오른다(`findMutable` · `commitNodeParams` · 읽기 · 비우기)
        mutable uint64                       _issueGeneration{ 0 }; ///< `_listIssueCache` 를 만든 세대(0 은 아직 없음)
        mutable vector<EditorGraphNodeIssue> _listIssueCache{};
    };
} // namespace sw::editor
