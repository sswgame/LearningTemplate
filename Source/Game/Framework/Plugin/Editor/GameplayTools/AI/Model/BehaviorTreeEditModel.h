/**
 * @file BehaviorTreeEditModel.h
 * @brief 행동 트리 편집 창의 화면 없는 편집 모델입니다. 데이터 파일(`*.bt.xml`)을 고칠 수 있는 트리로 읽고, 노드 더하기 · 지우기 · 순서 바꾸기 · 속성 고치기를 받고, 파일 글로 되씁니다.
 * @details ImGui 를 모른다. 로더(`BehaviorTreeAsset`)는 틀린 파일을 읽지 않지만 편집기는 틀린 중간 상태(자식 없는 컴포짓, 아직 안 고른 작업 이름)를
 *          들고 있어야 하므로 트리 짓기는 따로 두고, 구조 문제는 `validate` 가 알린다. 노드 원소의 칸 읽기 · 쓰기는 로더와 같은 `BehaviorTreeXML` 이다(스키마는 `BehaviorTreeNodeData.h`).
 *          저장하면 주석이 사라진다(트리를 글로 새로 쓴다) - 설명은 노드 `name` 에 적는다. 노드 번호(`_id`)는 편집 중에만 안정이고, 파일에는 쓰지 않는다.
 *          노드가 목록이 아니라 트리라 그래프 모델 기반(`EditorGraphEditModel`) 대신 캔버스 상태(`EditorGraphEditState`)만 멤버로 든다. 고름 · 자동 배치 · 복사 정책도 이 모델이 답하고 패널은 그린다.
 *          깊이 우선(앞 자식부터) 순서가 런타임 `BehaviorTree` 의 노드 번호와 같다(`collectPreorder`) - 플레이 중 활성 노드 표시가 이 대응을 쓴다.
 */
#pragma once
#include "Core/Base/TypeAliases.h"
#include "Core/Base/expected.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"

#include "Editor/Base/Workspace/Asset/EditorDocumentModel.h"
#include "Editor/Shell/Widget/Model/EditorGraphEditModel.h"
#include "Editor/Shell/Widget/Model/EditorNodeGraphRules.h"

#include "Game/Framework/Runtime/Character/AI/BehaviorTree.h"
#include "Game/Framework/Runtime/Character/AI/BehaviorTreeNodeData.h"

namespace sw
{
    class DiskPath;
    class XMLNode;

    class ValidationContext;
} // namespace sw

namespace sw::editor
{
    class AssetWriter;
    class DocumentEditRecorder;

    /**
     * @class BehaviorTreeEditModel
     * @brief 노드 트리 하나의 편집 상태입니다. 루트는 하나다.
     * @details 파일 읽기는 기반의 `loadDocument( path )` 다. 읽는 새 값이 이 형식 한 벌이고(`parse` 가 사본에 읽는 것과 같다), 다 읽었을 때만 트리를 넘겨받는다.
     */
    class BehaviorTreeEditModel final : public EditorDocumentModel<BehaviorTreeEditModel>
    {
    public:
        /** @brief 편집 중인 노드 하나입니다. 칸은 런타임과 같은 `BehaviorTreeNodeData` 이고(종류에 맞는 칸만 뜻이 있다), 편집기는 번호 · 부모 · 자식 목록만 더한다. */
        struct Node : BehaviorTreeNodeData
        {
            uint32         _id{ 0 };     ///< 편집 중에만 안정인 번호입니다.
            uint32         _parent{ 0 }; ///< 부모 번호입니다(루트는 `BehaviorTreeEditModel::kNoNode`).
            vector<uint32> _listChild{}; ///< 자식 번호를 앞(우선순위 높음)에서 뒤로 늘어놓았습니다.
        };

        /** @brief 복사 조각입니다 — 하위 트리 하나의 글. 트리는 루트가 하나라 한 번에 하나만 다룬다. */
        struct Fragment
        {
            uint32 _sourceID{ 0 }; ///< 복사한 하위 트리의 루트(복사 버퍼에서 읽은 조각은 0)
            string _text{};        ///< 하위 트리 XML(`writeSubtree`)
        };

        /** @brief "노드 없음" 번호입니다(루트의 부모, 빈 트리의 루트). 번호는 1 부터라 0 이 비어 있다. */
        static constexpr uint32 kNoNode = EditorGraphEditState::kNoNode;

        /**
         * @brief 파일 글을 읽어 모델을 바꿉니다. 모르는 노드 · 속성 이름, 루트가 둘이거나 없는 글은 읽지 않고 이유(`Error`)를 돌려줍니다(모델은 그대로).
         * @details 동작 이름이 레지스트리에 있는지는 보지 않는다 - 그것은 `validate` 의 문제 표시다(편집기는 아직 안 만든 작업의 트리도 열 수 있어야 한다).
         */
        [[nodiscard]] expected<void> parse( string_view xmlText );
        /** @brief 파일 글로 씁니다(`<BehaviorTree>` 루트, 노드마다 한 줄, 탭 들여쓰기). 루트가 없으면 빈 `<BehaviorTree/>` 입니다. */
        string write() const;
        /**
         * @brief 파일에 쓸 글을 만듭니다. 부모(`_base`)를 가리키던 글에서 읽었으면 부모와의 차이(`DataInheritance::tryMakeDelta`, 노드 `id` 가 열쇠)이고, 아니면 `write` 와 같습니다.
         * @details 차이를 다시 읽어 같은 트리가 나올 때만 차이를 돌려줍니다 — 열쇠(`id`) 없는 노드를 고친 편집처럼 차이로 적을 수 없으면 이유(`Error`)를 돌려준다(부모를 끊지 않는다).
         */
        [[nodiscard]] expected<string> makeSaveText() const;
        /** @brief 트리를 @p diskPath 에 저장합니다(에셋 경로 @p assetPath 는 알림에 쓴다). 결과는 상태 줄에 남고, 문제가 있는 트리도 알리고 저장한다. */
        [[nodiscard]] bool saveDocument( AssetWriter& writer, string_view assetPath, const DiskPath& diskPath );
        /** @brief 되돌리기 글입니다(펼친 한 벌). */
        [[nodiscard]] string captureText() const { return write(); }
        /** @brief 되돌리기 글로 트리를 바꿉니다. 문서의 부모(`_base`)는 그대로 둔다 — 저장이 차이로 쓴다. 읽지 못하면 알리고 트리를 그대로 둔 채 false 입니다. */
        [[nodiscard]] bool applyText( string_view text );
        /** @brief 읽은 글이 가리킨 부모의 에셋 id 입니다. 부모 없이 읽었거나 비웠으면 비어 있습니다. */
        const string& getBaseID() const { return _baseID; }

        uint32      getRootID() const { return _rootID; }
        uint32      getNodeCount() const { return static_cast<uint32>( _listNode.size() ); }
        const Node* find( uint32 id ) const;
        /** @brief 칸 그리드가 노드의 칸을 제자리에서 고치도록 내줍니다. 고쳤으면 `commitNodeParams` 를 부른다 — 그때 세대가 올라 `collectNodeIssues` 의 캐시가 버려진다. */
        Node* findForEdit( uint32 id );
        /** @brief 노드 내용이 바뀔 때마다 오르는 번호입니다. 같으면 `validate` 결과도 같다. */
        uint64 getGeneration() const { return _generation; }
        /** @brief 노드가 늘거나 줄거나 자리를 옮길 때마다 오르는 번호입니다(읽기 · 되돌리기 포함). 같으면 `computeLayout` 의 답도 같다. */
        uint64 getStructureGeneration() const { return _structureGeneration; }

        // ------------------------------------------------------------------------------
        // 캔버스 — 고름 · 핀 · 자동 배치
        // ------------------------------------------------------------------------------
        const EditorGraphEditState& getEditState() const { return _editState; }
        /** @brief 캔버스 그리기를 시작합니다. 앞서 더한 노드를 이번 프레임에 고릅니다. */
        void   beginCanvasFrame() { _editState.beginCanvasFrame(); }
        uint32 getSelectedID() const { return _editState.getSelectedNodeID(); }
        /** @brief 캔버스에서 고른 노드입니다. 없는 번호(배경을 눌렀다)면 고름을 풉니다. 이번 프레임에 더한 노드가 있으면 캔버스의 고름은 옛 노드라 따라가지 않는다. */
        void followCanvasSelection( uint32 id );
        /** @brief 노드의 들어오는 핀(부모 쪽) · 나가는 핀(자식 쪽) 번호입니다. 하나씩이다. */
        [[nodiscard]] static uint32 makeInputPinID( uint32 id ) { return kPinCode.encode( id, kInputSlot ); }
        [[nodiscard]] static uint32 makeOutputPinID( uint32 id ) { return kPinCode.encode( id, kOutputSlot ); }
        /** @brief 핀 @p pinID 의 정보입니다. 없는 노드의 핀 · 자식을 못 받는 노드의 나가는 핀이면 비어 있습니다. */
        [[nodiscard]] optional<EditorGraphPinInfo> findPin( uint32 pinID ) const;
        /** @brief 이은 두 핀대로 부모를 바꿉니다(`reparent`). 놓을 수 없는 자리면 이유를 상태 줄에 둡니다. */
        void connectPins( uint32 fromPin, uint32 toPin );
        /** @brief 링크만 지우는 것은 거절한다고 상태 줄에 알립니다(끊으면 루트가 둘이 된다). */
        void rejectLinkRemoval();
        /** @brief 트리 모양대로 놓은 노드 자리입니다. 루트가 왼쪽, 자식이 오른쪽, 형제 순서가 위에서 아래(= 우선순위)다. */
        [[nodiscard]] vector<EditorGraphNodePlacement> computeLayout() const;

        // 복사 · 붙여 넣기 · 복제 정책(계약은 `EditorNodeGraphRules` 머리말). 붙여 넣기는 고른 노드의 맨 뒤 자식(빈 트리면 루트)으로, 복제는 원본 옆 형제로 넣는다.
        [[nodiscard]] optional<Fragment> copyFragment( vector<uint32>& inoutListNodeID ) const;
        [[nodiscard]] string             writeFragment( const Fragment& fragment ) const { return fragment._text; }
        [[nodiscard]] optional<Fragment> readFragment( string_view text ) const { return Fragment{ kNoNode, string{ text } }; } // 검사는 pasteSubtree 가 한다(못 읽으면 상태 줄이 이유를 알린다)
        [[nodiscard]] vector<float2>     collectFragmentPositions( const Fragment& /*fragment*/ ) const { return {}; }          // 자리는 트리 배치가 정한다
        void                             insertFragment( const Fragment& fragment, EditorGraphEditCommand command, const float2& offset );

        /** @brief 고른 노드의 맨 뒤 자식(빈 트리면 루트)으로 @p type 노드를 더합니다. 놓을 수 없으면 이유를 상태 줄에 둡니다. */
        void addNodeToSelection( BehaviorNodeType type );
        /**
         * @brief @p parentID 아래 맨 뒤에 @p type 노드를 더합니다. @p parentID 가 `kNoNode` 이면 루트이고 이미 루트가 있으면 거절합니다.
         * @return 새 노드 번호입니다. 거절하면(잎 아래, 자식이 이미 있는 데코레이터 아래, 루트 중복, 없는 부모, 깊이 상한) 이유를 돌려줍니다.
         */
        [[nodiscard]] expected<uint32> addNode( uint32 parentID, BehaviorNodeType type );
        /** @brief 노드들과 그 아래를 모두 지웁니다(여럿이어도 되돌리기 한 단계). 지운 것이 없으면 false 입니다 — 앞서 부모와 함께 지워진 번호는 건너뛴다. 루트를 지우면 빈 문서가 됩니다. 아래 편집 연산은 성공하면 모델이 정한 되돌리기 이름으로 알린다(감사 E-16). */
        [[nodiscard]] bool removeNodes( const vector<uint32>& listID );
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

        /**
         * @brief `validate` 의 결과를 그래프 위젯 꼴로 옮깁니다(노드 번호 0 은 트리 전체의). 패널 뷰는 리플렉션 헤더를 보지 않으므로 이 꼴만 받는다.
         * @details 세대가 그대로면 지난 결과를 돌려준다(조건식 컴파일을 프레임마다 되풀이하지 않는다).
         *          shortcut: 동작 · 플래그 등록이 바뀐 것(모듈 다시 읽기)은 키에 없다, 다음 편집이나 문서 읽기 때 갱신된다. 등록 변경 번호가 생기면 키에 넣는다.
         */
        void collectNodeIssues( vector<EditorGraphNodeIssue>& outListIssue ) const;
        /** @brief 앞 자식부터 깊이 우선 순서의 노드 번호입니다 - 읽은 `BehaviorTree` 의 노드 번호(`getNode( i )`)와 i 번째가 같은 노드다. */
        void collectPreorder( vector<uint32>& outListID ) const;
        /** @brief 노드의 표시 이름입니다(이름이 있으면 그것, 없으면 동작 이름, 없으면 종류 이름). 노드가 살아 있는 동안만 쓴다(복사하지 않는다). */
        static string_view getDisplayName( const Node& node );

    private:
        static constexpr EditorGraphPinCode kPinCode{ 2 };
        static constexpr uint32             kInputSlot  = 0;
        static constexpr uint32             kOutputSlot = 1;

        /** @brief @p path 의 파일을 @p outStaged 에 읽습니다. 파일을 읽지 못하거나 `parse` 가 거절하면 `Invalid` 이고 까닭은 @p outStatus 와 로그에 남는다. */
        expected<ReadResult, string> readDocument( string_view path, BehaviorTreeEditModel& outStaged, string& outStatus ) const override;
        void                         applyDocument( string_view /*path*/, BehaviorTreeEditModel&& staged, ReadResult /*result*/ ) noexcept override { applyLoadedTree( std::move( staged ) ); }
        /** @brief @p next 의 트리(노드 · 번호 · 부모 id)를 넘겨받습니다. 편집 알림 창구 · 상태 줄은 그대로다(바꾸면 다음 편집이 창구 없이 멈춘다). */
        void applyLoadedTree( BehaviorTreeEditModel&& next ) noexcept;
        /** @brief 편집 연산의 겉입니다. @p mutate 가 바꿨으면 @p pLabel 로 알리고 상태 줄을 비운다(앞 거절의 이유가 남지 않게). */
        template <typename TMutate>
        auto edit( const utf8* pLabel, TMutate&& mutate ) -> decltype( mutate() );
        /** @brief 더한 노드 @p added 를 고르고 다음 캔버스 프레임에 캔버스에서도 고르게 합니다. 거절된 더하기면 아무것도 하지 않습니다. */
        void selectAdded( const expected<uint32>& added );
        /** @brief 노드가 늘거나 줄거나 자리를 옮겼습니다. 두 세대를 올린다. */
        void markStructureChanged();
        /** @brief 노드 @p id 와 그 아래의 자리를 @p inoutListPlacement 에 더하고 그 노드의 줄을 돌려줍니다. @p inoutNextRow 는 다음 잎의 줄이다. */
        float32 placeSubtree( uint32 id, uint32 depth, float32& inoutNextRow, vector<EditorGraphNodePlacement>& inoutListPlacement ) const;
        /** @brief 편집 연산의 본문입니다 — 알리지 않는다(읽기 · 붙여 넣기의 사본 모델도 쓴다). */
        [[nodiscard]] expected<uint32> addNodeWithoutNotify( uint32 parentID, BehaviorNodeType type );
        [[nodiscard]] bool             removeNodeWithoutNotify( uint32 id );
        [[nodiscard]] bool             shiftChild( uint32 id, int32 delta );
        [[nodiscard]] bool             moveUnderParent( uint32 id, uint32 newParentID );
        /** @brief `parse` 의 본문입니다. @p bOwnText 는 이 모델이 쓴 글(되돌리기 · 복제)이고, 아직 채우지 않은 필수 칸 같은 칸 오류로 거절하지 않는다 — 읽은 값은 그대로 남는다. */
        [[nodiscard]] expected<void>   parseTree( string_view xmlText, bool bOwnText );
        [[nodiscard]] expected<uint32> graftText( uint32 parentID, string_view xmlText, int32 insertIndex, bool bOwnText );
        [[nodiscard]] expected<uint32> graftCopy( uint32 id );
        [[nodiscard]] bool             canHoldChild( const Node& parent ) const;
        uint32                         getSubtreeHeight( uint32 id ) const;
        void                           detachFromParent( Node& node );
        void                           collectSubtree( uint32 id, vector<uint32>& outListID ) const;
        /** @brief @p source 의 노드 @p sourceID 와 그 아래를 새 번호로 이 모델에 더하고(부모 목록에는 넣지 않는다) 새 번호를 돌려줍니다. 자리 검사는 부르는 쪽이 했다. */
        uint32                         graftSubtree( const BehaviorTreeEditModel& source, uint32 sourceID, uint32 parentID );
        [[nodiscard]] expected<uint32> loadNode( const XMLNode& node, uint32 parentID, uint32 depth, bool bOwnText );
        void                           writeNode( uint32 id, const XMLNode& parentXML ) const;
        /** @brief 편집 연산 안에서 노드를 고치려고 찾습니다. 세대를 올린다(고치지 않고 돌아와도 캐시만 버려진다). */
        Node* findMutable( uint32 id );
        /** @brief 루트가 0 인 깊이입니다. 없는 번호면 0 입니다. */
        uint32 getDepth( uint32 id ) const;
        // 저장 전에 고쳐야 할 문제: 루트 없음, 자식이 모자란 컴포짓, 자식 수가 하나가 아닌 데코레이터, 빈 작업 · 키, 틀린 조건식, 등록되지 않은 동작 이름, 음수 시간.
        /**
         * @brief 문제를 @p context 에 적습니다. 결과의 출처 id(`_sourceID`)는 문제가 난 노드 번호이고, 트리 전체의 문제면 0 입니다(노드 번호는 1 부터).
         */
        void validate( ValidationContext& context ) const;

    private:
        vector<Node>                         _listNode{}; ///< 번호(`_id`) 오름차순. 새 노드는 `_nextID++` 로 맨 뒤에만 붙고 지우기는 순서를 지켜 `find` 가 이분 탐색한다
        uint32                               _rootID{ kNoNode };
        uint32                               _nextID{ 1 };
        string                               _baseID{};             ///< 읽은 글의 `_base`. `makeSaveText` 가 부모와의 차이로 쓴다
        uint64                               _generation{ 1 };      ///< 노드 내용이 바뀔 때마다 오른다(`findMutable` · `commitNodeParams` · 읽기 · 비우기)
        mutable uint64                       _issueGeneration{ 0 }; ///< `_listIssueCache` 를 만든 세대(0 은 아직 없음)
        mutable vector<EditorGraphNodeIssue> _listIssueCache{};
        uint64                               _structureGeneration{ 1 }; ///< 노드가 늘거나 줄거나 자리를 옮길 때마다 오른다(`markStructureChanged`)
        EditorGraphEditState                 _editState{};              ///< 고른 노드 · 다음 프레임에 고를 노드
    };
} // namespace sw::editor
