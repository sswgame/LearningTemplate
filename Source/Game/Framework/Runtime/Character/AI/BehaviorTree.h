/**
 * @file BehaviorTree.h
 * @brief 행동 트리를 정의합니다.
 * @details 정의(여러 행위자가 공유)와 실행기(행위자마다)를 나눈 언리얼식 트리이다.
 *          노드는 셀렉터, 시퀀스, 데코레이터, 작업, 조건, 대기, 이동이 있다. 이동은 격자와 내비메시가 같이 쓰는 `INavMover` 로 한다.
 *          데코레이터는 반전, 성공 강제, 반복, 쿨다운, 시간 제한, 블랙보드 조건(관찰 중단 포함)을 지원한다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Base/expected.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/Math/Math.h"
#include "Core/Memory/Memory.h"
#include "Core/Registry/NamedEntryRegistry.h"
#include "Core/String/Name/hashed_string.h"
#include "Core/Time/Duration.h"

#include "Engine/Gameplay/Behavior/ConditionExpr.h"
#include "Engine/Gameplay/Behavior/GameActionCall.h"

#include "Game/Framework/Runtime/Character/AI/Blackboard.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class Blackboard;
    class StateIO;

    // 노드 종류의 목록이다. 칸은 이름(데이터 파일의 노드 원소 이름이다, `BehaviorTreeXML`), 자식 규칙으로 가른 분류(`BehaviorNodeCategory`),
    // 데이터 파일에서 그 종류가 읽고 쓰는 칸 구조체(`BehaviorTreeNodeData.h` — 그 헤더를 포함한 `BehaviorTreeAsset.cpp` · `BehaviorTree.cpp` 에서만 펼친다)다.
    // 열거자(`BehaviorNodeType`) · 분류(`BehaviorTree::getCategory`) · 종류와 칸 구조체의 짝(`BehaviorTreeXML`) · 시간 칸을 쓰는 종류(`BehaviorTree::addTimedNode`)가 여기서 나온다 — 종류를 더하면 여기 한 줄이고,
    // 그 종류가 틱마다 하는 일(`BehaviorTreeRunner::tickNode`)과 읽은 칸으로 노드를 짓는 일(`BehaviorTreeAsset.cpp` 의 `BehaviorTreeReader::addNode`)은 각자의 갈래에 적는다.
    // clang-format off
#define SW_BEHAVIOR_NODE_TYPE_LIST( X )                                                                                                                                      \
    X( Selector,            Composite, BehaviorSelectorParams )           /* 자식을 차례로 돌린다. 하나가 성공하면 성공 */                                                    \
    X( Sequence,            Composite, EmptyParams )                      /* 자식을 차례로 돌린다. 하나가 실패하면 실패 */                                                    \
    X( Inverter,            Decorator, EmptyParams )                      /* 자식의 성공과 실패를 뒤집는다 */                                                                \
    X( ForceSuccess,        Decorator, EmptyParams )                      /* 끝나면 늘 성공 */                                                                              \
    X( Repeat,              Decorator, BehaviorRepeatParams )             /* 자식을 `_count` 번 돌린다(0 이면 실패할 때까지). 한 틱에 한 번만 돌린다 */                        \
    X( Cooldown,            Decorator, BehaviorTimedParams )              /* 끝난 뒤 `_duration` 동안은 실패 */                                                             \
    X( TimeLimit,           Decorator, BehaviorTimedParams )              /* `_duration` 안에 안 끝나면 중단하고 실패 */                                                     \
    X( BlackboardCondition, Decorator, BehaviorConditionDecoratorParams ) /* 블랙보드 값이 조건에 맞을 때만 자식을 돌린다 */                                                  \
    X( Action,              Leaf,      BehaviorActionParams )             /* 작업 함수 */                                                                                   \
    X( Condition,           Leaf,      BehaviorConditionParams )          /* 조건 함수(성공 또는 실패) */                                                                    \
    X( Wait,                Leaf,      BehaviorTimedParams )              /* `_duration` 기다린다 */                                                                        \
    X( MoveTo,              Leaf,      BehaviorMoveToParams )             /* 블랙보드 벡터 `_key` 로 러너의 `INavMover` 를 보낸다. 닿으면 성공, 경로가 없으면 실패 */           \
    X( SubTree,             Leaf,      BehaviorSubTreeParams )            /* 데이터의 `<SubTree slot="…"/>`: 쓰는 쪽이 채운 트리를 돌린다(언리얼 Run Behavior Dynamic). `<SubTree tree="…"/>` 는 읽을 때 펼쳐 실행에는 없다 */
    // clang-format on

#define SW_BEHAVIOR_NODE_TYPE_ENUMERATOR( id, category, paramsType ) id,
    /** @brief 노드 종류입니다(`SW_BEHAVIOR_NODE_TYPE_LIST`). 이름이 데이터 파일의 노드 원소 이름이다(`BehaviorTreeXML`). */
    ENUM()
    enum class BehaviorNodeType : uint8
    {
        SW_BEHAVIOR_NODE_TYPE_LIST( SW_BEHAVIOR_NODE_TYPE_ENUMERATOR )
    };
#undef SW_BEHAVIOR_NODE_TYPE_ENUMERATOR

    /**
     * @brief 자식 규칙으로 가른 노드 종류의 분류입니다(`BehaviorTree::getCategory`). 이름은 에디터 노드 목록의 분류 글이고, 글(`EnumNameCache::getEnumText`)은 자식 수 규칙을 어긴 노드에 보인다.
     *        색은 에디터 노드 머리의 색이고, 값은 받는 자식 수(`BehaviorTree::isChildCountValid`)다.
     */
    ENUM( Data = "BehaviorChildCountRange" )
    enum class BehaviorNodeCategory : uint8
    {
        Composite ENUMERATOR( Text = "A composite needs at least one child", Color = "Signal.Info", Data = { 1, static_cast<size_t>( -1 ) } ) = 0, ///< 자식 하나 이상(선택 · 순서)
        Decorator ENUMERATOR( Text = "A decorator needs exactly one child", Color = "Base.Accent", Data = { 1, 1 } ),                              ///< 자식 정확히 하나
        Leaf      ENUMERATOR( Text = "A leaf node cannot have child nodes", Color = "Signal.Warning", Data = { 0, 0 } ),                           ///< 자식 없음(작업 · 조건 · 대기 · 이동 · 하위 트리)
        Count
    };

    /** @brief 노드가 받는 자식 수의 범위입니다(두 끝 포함). */
    struct BehaviorChildCountRange
    {
        size_t _min;
        size_t _max;
    };

    /**
     * @brief 블랙보드 조건의 결과가 바뀔 때 무엇을 멈출지 정합니다. 언리얼의 Observer Aborts 에 해당합니다.
     * @details `Self` 는 이 가지가 도는 중에 조건이 거짓이 되면 가지를 멈춘다.
     *          `LowerPriority` 는 이 가지보다 뒤(우선순위가 낮은) 가지가 도는 중에 조건이 참이 되면 그 가지를 멈추고 처음부터 다시 고른다.
     *          노드는 우선순위 순서(깊이 우선)로 더하므로, `add*` 를 부르는 순서가 곧 우선순위이다.
     */
    ENUM()
    enum class BehaviorAbortMode : uint8
    {
        None = 0,
        Self,
        LowerPriority,
        Both,
    };

    struct BehaviorContext;

    class INavMover;

    /**
     * @brief 코드로 짓는 트리의 작업과 조건 함수입니다. 작업은 끝날 때까지 `Running` 을 반환하고, 중단되면 `_bAborted` 로 한 번 더 불려 뒷정리합니다.
     * @details 데이터 트리의 잎은 공통 조건 · 동작(`GameActionCall` · `ConditionExpr`)를 쓴다. 이 함수 형식은 코드로 트리를 짓는 쪽(언리얼 C++ `UBTTask`)을 위해 남긴다 — 이름이 필요 없다.
     */
    using BehaviorTaskFunction = ActionResult ( * )( BehaviorContext& context );

    /** @brief 작업 함수가 받는 인자입니다. */
    struct BehaviorContext
    {
        Blackboard* _pBlackboard{ nullptr };
        void*       _pOwner{ nullptr }; ///< 게임이 넘긴 행위자
        INavMover*  _pMover{ nullptr }; ///< 행위자의 이동 인터페이스(`BehaviorTreeRunner::setMover`). 없으면 이동 노드가 실패한다
        float32     _deltaTime{ 0.0f };
        int32       _nodeIndex;    ///< 불린 노드 번호. 러너가 부를 때마다 채운다(`BehaviorTreeRunner::invokeTask`)
        uint8       _bJustStarted; ///< 이 작업이 이번 틱에 시작했다. 목적지 정하기처럼 처음 한 번 할 일에 쓴다
        uint8       _bAborted;     ///< 중단되어 불렸다. 돌려준 값은 쓰지 않는다
    };

    /** @brief 트리의 노드 하나입니다. 정의일 뿐이며 상태는 없습니다. */
    struct BehaviorNode
    {
        string               _name{};
        ConditionExpr        _condition{}; ///< 조건 데코레이터 · 조건 잎의 식
        GameActionCall       _action{};    ///< 데이터 트리의 작업 잎
        hashed_string        _key{};       ///< 이동 노드의 블랙보드 키, 하위 트리 노드의 슬롯 이름
        BehaviorTaskFunction _function{ nullptr };
        Duration             _duration{};
        float32              _repathDistance{ 0.0f };
        optional<int32>      _parent{};      ///< 루트는 비어 있다
        optional<int32>      _firstChild{};  ///< 잎은 비어 있다
        optional<int32>      _nextSibling{}; ///< 마지막 형제는 비어 있다
        int32                _count{ 0 };
        BehaviorNodeType     _type{ BehaviorNodeType::Sequence };
        BehaviorAbortMode    _abortMode{ BehaviorAbortMode::None };
        uint8                _bReactive{ SW_FALSE }; ///< 셀렉터가 매 틱 앞 자식부터 다시 본다
    };

    /** @brief 동작 칸 하나가 부르는 블랙보드 키에 바라는 종류입니다. */
    ENUM()
    enum class BlackboardKeyRequirement : uint8
    {
        Any = 0,         ///< 선언만 돼 있으면 된다
        Number,          ///< 실수 · 정수 · 참거짓
        Vector,          ///< 위치
        SameTypeAsFirst, ///< 같은 줄의 첫 칸 키와 같은 종류(`blackboard.copy` 의 받는 쪽)
    };

    /**
     * @brief 동작 하나(`SW_GAME_ACTION` 이름)의 블랙보드 키 칸 목록입니다. `BehaviorTree::validateBlackboard` 가 트리를 붙일 때 이 목록으로 칸의 키를 선언과 대조합니다.
     * @details 언리얼 BT 태스크의 `FBlackboardKeySelector` 칸(허용 종류 필터) 자리다. 칸 구조체가 등록 줄의 것과 다르면 대조 때 오류다.
     */
    struct BlackboardActionKeys
    {
        /** @brief 동작 칸 구조체의 키 칸 하나입니다. `make` 가 칸을 읽는 함수를 컴파일 때 짓는다. */
        struct KeyParam
        {
            const hashed_string& ( *_pRead )( const void* pParams );
            BlackboardKeyRequirement _need;

            template <typename TParams, hashed_string TParams::* pMember>
            static constexpr KeyParam make( BlackboardKeyRequirement need )
            {
                return KeyParam{ &readMember<TParams, pMember>, need };
            }

        private:
            template <typename TParams, hashed_string TParams::* pMember>
            static const hashed_string& readMember( const void* pParams )
            {
                return static_cast<const TParams*>( pParams )->*pMember;
            }
        };

        static constexpr const utf8* kEntryType = "Blackboard action keys";

        const utf8*               _pAction;
        const InstancedStructOps* _pParamsOps;
        const KeyParam*           _pKeyParams;
        uint32                    _keyParamCount;

        const utf8*                                                            getEntryName() const { return _pAction; }
        SW_GAME_API static LockedRegistrationList<const BlackboardActionKeys>& getEntries();
    };

    SW_DEFINE_NAMED_ENTRY_AUTO_REGISTER( BlackboardActionKeysAutoRegister, BlackboardActionKeys );

    /**
     * @brief 동작 @p pAction 의 블랙보드 키 칸을 그 동작의 .cpp 에서 올립니다(`namespace sw` 안, `SW_GAME_ACTION` 옆). 나머지 인자는 `BlackboardActionKeys::KeyParam::make` 줄입니다.
     * @code SW_GAME_BLACKBOARD_ACTION_KEYS( AIMoveTo, "ai.moveTo", AIMoveToParams, BlackboardActionKeys::KeyParam::make<AIMoveToParams, &AIMoveToParams::_key>( BlackboardKeyRequirement::Vector ) ); @endcode
     */
#define SW_GAME_BLACKBOARD_ACTION_KEYS( varName, pAction, TParams, ... )                                                                \
    static constexpr ::sw::BlackboardActionKeys::KeyParam sw_blackboardKeyParams_##varName[] = { __VA_ARGS__ };                         \
    SW_STATIC_REGISTRATION( blackboardActionKeys, ::sw::BlackboardActionKeys, ::sw::BlackboardActionKeysAutoRegister, varName, pAction, \
                            &::sw::InstancedStructOps::of<TParams>(), sw_blackboardKeyParams_##varName,                                 \
                            static_cast<uint32>( SW_COUNT_OF( sw_blackboardKeyParams_##varName ) ) )

    /**
     * @class BehaviorTree
     * @brief 트리 정의입니다. 여러 행위자가 같은 트리를 나눠 쓰고, 상태는 `BehaviorTreeRunner` 가 행위자마다 보관합니다.
     * @details 언리얼의 BT 에셋과 인스턴스의 관계와 같다.
     *          부모 없이(`nullopt`) 더한 첫 노드가 루트이다. 더하기는 새 노드 번호이고, 루트가 둘이거나 부모가 없는 번호이면 그 이유다.
     *          함수 포인터는 게임 모듈의 것이므로 핫 리로드 뒤에는 트리를 다시 만들어야 한다.
     * @code
     *     const int32 root  = tree.addSelector( nullopt, "Root" ).value();
     *     const int32 fight = tree.addBlackboardPresence( root, kTargetKey, true, BehaviorAbortMode::Both ).value();
     *     (void)tree.addAction( fight, "Attack", &attackTarget );
     *     (void)tree.addAction( root, "Wander", &wander );
     * @endcode
     */
    class SW_GAME_API BehaviorTree
    {
    public:
        BehaviorTree();

        [[nodiscard]] expected<int32> addSelector( optional<int32> parent, const utf8* pName = "Selector", bool bReactive = false );
        [[nodiscard]] expected<int32> addSequence( optional<int32> parent, const utf8* pName = "Sequence" );
        [[nodiscard]] expected<int32> addInverter( optional<int32> parent );
        [[nodiscard]] expected<int32> addForceSuccess( optional<int32> parent );
        /** @brief 자식을 @p count 번 되풀이합니다. 0 이면 자식이 실패할 때까지 되풀이합니다. */
        [[nodiscard]] expected<int32> addRepeat( optional<int32> parent, int32 count );
        /** @brief 시간 칸 하나를 쓰는 노드(`Cooldown` · `TimeLimit` · `Wait`)를 더합니다. 음수 시간은 0 이고, 다른 종류는 오류입니다. 이름은 종류 이름입니다. */
        [[nodiscard]] expected<int32> addTimedNode( optional<int32> parent, BehaviorNodeType type, Duration duration );
        /** @brief 블랙보드 값 @p key 를 @p compare 로 @p value 와 비교하는 데코레이터입니다. 없는 키는 어떤 비교도 거짓입니다(언리얼 Arithmetic Key Operation). */
        template <typename T>
        [[nodiscard]] expected<int32> addBlackboardCondition( optional<int32> parent, const BlackboardKey<T>& key, CompareOp compare, float32 value,
                                                              BehaviorAbortMode abortMode = BehaviorAbortMode::None )
        {
            static_assert( BlackboardKey<T>::kType != BlackboardValueType::Vector, "a position key has no number to compare" );
            return addBlackboardConditionNamed( std::move( parent ), key._pName, compare, value, abortMode );
        }
        /** @brief 블랙보드 값 @p key 가 있는지(@p bSet 이 false 면 없는지) 보는 데코레이터입니다(언리얼 Basic Key Operation Is Set · Is Not Set). */
        template <typename T>
        [[nodiscard]] expected<int32> addBlackboardPresence( optional<int32> parent, const BlackboardKey<T>& key, bool bSet, BehaviorAbortMode abortMode = BehaviorAbortMode::None )
        {
            return addBlackboardPresenceNamed( std::move( parent ), key._pName, bSet, abortMode );
        }
        /** @brief 식 @p condition 이 참일 때만 자식을 돌리는 데코레이터입니다. 데이터의 `<BlackboardCondition test="…">` 가 부릅니다. */
        [[nodiscard]] expected<int32> addConditionDecorator( optional<int32> parent, const utf8* pName, const ConditionExpr& condition, BehaviorAbortMode abortMode = BehaviorAbortMode::None );
        [[nodiscard]] expected<int32> addAction( optional<int32> parent, const utf8* pName, BehaviorTaskFunction function );
        /** @brief 등록된 동작을 부르는 작업입니다. */
        [[nodiscard]] expected<int32> addAction( optional<int32> parent, const utf8* pName, const GameActionCall& action );
        /** @brief 식을 평가하는 조건 잎입니다. */
        [[nodiscard]] expected<int32> addCondition( optional<int32> parent, const utf8* pName, const ConditionExpr& condition );
        /** @brief 쓰는 쪽이 채우는 하위 트리 자리입니다(`BehaviorTreeRunner::setSlotTree`). 비어 있으면 실패합니다. */
        [[nodiscard]] expected<int32> addSubTreeSlot( optional<int32> parent, const utf8* pName, const hashed_string& slot );
        /**
         * @brief 블랙보드 벡터 @p destinationKey 로 가는 이동 노드를 더합니다. 언리얼 `BTTask_MoveTo`(블랙보드 키 + 관찰)에 해당합니다.
         * @details 러너의 `INavMover`(내비메시 에이전트든 격자 행위자든)에 목적지를 요청한다. 닿으면 성공, 경로가 없거나 멈추면 실패이고, 가는 동안은 Running 이다.
         *          도는 동안 블랙보드 값이 @p repathDistance 미터보다 멀리 바뀌면 새 목적지를 다시 요청한다(쫓기). 중단되면 이동을 멈춘다.
         *          키가 비었거나 러너에 이동 인터페이스가 없으면 실패한다.
         */
        [[nodiscard]] expected<int32> addMoveTo( optional<int32> parent, const hashed_string& destinationKey, float32 repathDistance = 0.5f );

        /** @brief 트리가 올바르면 true 입니다. 루트가 있고, 데코레이터는 자식이 꼭 하나, 컴포짓은 하나 이상, 작업과 조건은 함수가 있어야 합니다. */
        bool isValid() const;
        /**
         * @brief 트리가 이름으로 부르는 블랙보드 키(조건 `blackboard` · `hasBlackboard`, 키 칸을 올린 동작(`SW_GAME_BLACKBOARD_ACTION_KEYS`), 이동 노드)가 @p blackboard 에 선언돼 있고 종류가 맞는지 봅니다.
         * @details 트리를 쓰는 쪽이 붙일 때 부른다(언리얼 BT 가 BlackboardAsset 의 키를 고르는 자리). 틀린 키마다 오류를 남기고 하나라도 틀리면 false 다.
         */
        [[nodiscard]] bool  validateBlackboard( const Blackboard& blackboard, string_view treeName ) const;
        const BehaviorNode& getNode( int32 index ) const { return _listNode[static_cast<size_t>( index )]; }
        int32               getNodeCount() const { return static_cast<int32>( _listNode.size() ); }
        /** @brief @p type 의 분류입니다. 정본은 이 함수 하나이고 런타임 검사 · 로더 · 에디터가 함께 본다. */
        static BehaviorNodeCategory getCategory( BehaviorNodeType type );
        /** @brief @p type 노드가 자식 @p childCount 개를 가질 수 있으면 true 입니다(합성 하나 이상, 데코레이터 정확히 하나, 잎 0 개). */
        static bool isChildCountValid( BehaviorNodeType type, size_t childCount );
        /** @brief @p type 노드가 자식을 가질 수 있으면 true 입니다. */
        static bool canHaveChild( BehaviorNodeType type ) { return isChildCountValid( type, 1 ); }

    private:
        [[nodiscard]] expected<int32> addNode( optional<int32> parent, BehaviorNodeType type, const utf8* pName );
        [[nodiscard]] expected<int32> addBlackboardConditionNamed( optional<int32> parent, const utf8* pKey, CompareOp compare, float32 value, BehaviorAbortMode abortMode );
        [[nodiscard]] expected<int32> addBlackboardPresenceNamed( optional<int32> parent, const utf8* pKey, bool bSet, BehaviorAbortMode abortMode );

    private:
        vector<BehaviorNode> _listNode;
    };

    /**
     * @class BehaviorTreeRunner
     * @brief 행위자 하나의 트리 실행 상태입니다. 매 틱 루트부터 내려가되, 도는 중인(Running) 가지는 멈춘 곳에서 이어갑니다.
     * @details 루트가 끝나면(성공이든 실패든) 다음 틱에 처음부터 다시 돈다.
     *          `getActiveLeafName` 은 디버그 표시와 자동화 감시 값에 쓴다. 언리얼 BT 디버거에서 깜빡이는 노드와 같다.
     */
    class SW_GAME_API BehaviorTreeRunner
    {
    public:
        /**
         * @brief 실행기 하나의 되살릴 값입니다(`BehaviorTreeRunner::captureState` · `restoreState`). 목록은 노드 번호 차례라 같은 트리에만 되돌린다.
         * @details 언리얼 `UBehaviorTreeComponent` 는 세이브에 블랙보드만 싣지만, 리플레이 키에서 다음 판단이 기록과 같으려면 도는 가지의 커서 · 대기 타이머 · 쿨다운 ·
         *          확률 씨앗(`_tickCount`)까지 있어야 한다. 이동 목적지는 실행기 쪽 로컬 자리 그대로이고, 원점은 싣는 쪽(`AIControllerComponent`)이 옮긴다.
         */
        struct SW_GAME_API State
        {
            vector<int32>   _listCursor{};
            vector<float32> _listTimer{};
            vector<float32> _listCooldownUntil{};
            vector<int32>   _listCounter{};
            vector<uint8>   _listActive{};
            vector<uint8>   _listLastCondition{};
            vector<float3>  _listMoveTarget{};
            vector<uint32>  _listMoveSerial{};
            uint32          _ownMoveSerial{ 0 };
            float32         _elapsedTime{ 0.0f };
            int32           _tickCount{ 0 };

            /** @brief 트리를 받은(`BehaviorTreeRunner::initialize`) 실행기에서 떴으면 true 입니다. 목록이 비었으면 첫 틱 전이라 트리를 아직 읽지 않은 행위자다. */
            bool isStarted() const { return _listActive.empty() == false; }
            /** @brief 목록 수 뒤에 칸을 싣습니다. 읽을 때 목록 길이가 서로 다르거나, 깃발이 0 · 1 이 아니거나, 커서 · 반복 수 · 틱 수가 음수면 거절한다. 실수는 `Archive` 가 유한 검사를 한다. */
            void serializeState( StateIO& io );
        };

        BehaviorTreeRunner();
        // 행위자 하나의 실행 상태다 — 복사본이 슬롯 러너를 나눠 들면 두 행위자가 한 가지의 커서 · 타이머를 함께 돌린다(언리얼 `UBehaviorTreeComponent` 도 행위자마다 하나, 복사하지 않는다).
        BehaviorTreeRunner( const BehaviorTreeRunner& )            = delete;
        BehaviorTreeRunner& operator=( const BehaviorTreeRunner& ) = delete;
        BehaviorTreeRunner( BehaviorTreeRunner&& )                 = delete;
        BehaviorTreeRunner& operator=( BehaviorTreeRunner&& )      = delete;

        void initialize( const BehaviorTree* pTree );
        /** @brief 이동 노드(`addMoveTo`)가 쓸 행위자의 이동 인터페이스입니다. 행위자보다 먼저 사라지면 nullptr 로 바꿉니다. */
        void setMover( INavMover* pMover ) { _context._pMover = pMover; }
        /** @brief 조건 · 동작이 쓸 문맥의 바탕입니다(플래그 · 태그 · 달력 칸). 값을 복사합니다. 블랙보드 칸과 씨앗은 틱마다 얹습니다. */
        void setGameplayContext( const GameplayContext& context ) { _world = context; }
        /**
         * @brief 슬롯 @p slot 을 트리 @p pTree 로 채웁니다(언리얼 `SetDynamicSubtree`). nullptr 이면 비웁니다. 도는 트리는 중단합니다. 트리는 이 러너보다 오래 살아야 합니다.
         * @details 슬롯은 러너마다 다르다 — 같은 트리를 공유하며 행위자마다 전투 가지만 바꾼다.
         */
        void setSlotTree( const hashed_string& slot, const BehaviorTree* pTree );
        /** @brief 한 틱 돌리고 루트의 상태를 반환합니다. */
        ActionResult tick( Blackboard& blackboard, void* pOwner, float32 deltaTime );
        /** @brief 도는 작업을 모두 중단하고 처음 상태로 돌립니다. */
        void reset();
        /** @brief 월드 원점이 옮겨졌습니다 — 이동 노드가 요청해 둔 목적지를 @p delta 만큼 옮깁니다(블랙보드와 함께 옮겨야 다시 길을 잡지 않는다). */
        void shiftWorldOrigin( const float3& delta );
        /**
         * @brief 다음 틱 판단을 바꾸는 실행 상태를 @p outState 에 뜹니다.
         * @details shortcut: 슬롯 러너(`setSlotTree`)는 싣지 않는다. 지금 슬롯을 채우는 실행 코드가 없어서다. 게임 코드가 슬롯을 쓰기 시작하면 슬롯 이름별로 더한다.
         */
        void captureState( State& outState ) const;
        /**
         * @brief 뜬 상태를 되돌립니다. 목록 길이가 지금 트리의 노드 수와 다르면(트리가 바뀌었거나 아직 읽지 않았다) 아무것도 바꾸지 않고 false 입니다. 도는 작업의 시작 · 중단은 부르지 않는다.
         * @details 첫 틱 전에 뜬 상태(`State::isStarted` 가 false)는 트리를 받기 전(`initialize( nullptr )`)으로 받는다. 다시 뜬 바이트가 저장한 바이트와 같고,
         *          주인은 기록처럼 첫 판단에서 트리를 다시 읽는다(`AIControllerComponent::serializeState`). 키가 행위자의 첫 판단 앞에서 찍혀도 되돌린다.
         */
        [[nodiscard]] bool restoreState( const State& state );

        /** @brief 도는 중(Running)인 잎 노드입니다. 없으면 비어 있습니다. */
        optional<int32> getActiveLeaf() const { return _activeLeaf; }
        /**
         * @brief 지난 틱이 머문 잎 노드의 이름입니다. 도는 잎이 있으면 그것, 없으면 그 틱에 마지막으로 성공한 작업입니다. 둘 다 없으면 빈 문자열입니다.
         * @details 한 틱에 끝나는 작업만 있는 트리(경제 AI 처럼 작업마다 성공 강제)는 도는 잎이 늘 없다. 그때 "이번 틱에 실제로 한 일" 을 보여 준다.
         */
        const utf8* getActiveLeafName() const;
        bool        isNodeActive( int32 index ) const;

    private:
        /** @brief 노드 하나를 한 틱 돌립니다. 노드 종류마다 짧은 분기이고, 자식을 여럿 도는 합성 노드는 아래 함수로 나눴습니다. */
        ActionResult tickNode( int32 index );
        /** @brief 시퀀스 한 틱입니다. @p inoutCursor 번째 자식부터 성공하는 동안 다음 자식으로 갑니다. */
        ActionResult tickSequence( const BehaviorNode& node, int32& inoutCursor );
        /**
         * @brief 셀렉터 한 틱입니다. 실패하지 않은 첫 자식의 상태를 돌려줍니다.
         * @details 반응형이면 매 틱 앞 자식부터 봅니다. 앞 자식이 실패하지 않으면 돌던 뒤 자식을 중단하고 그쪽으로 커서를 옮깁니다.
         */
        ActionResult tickSelector( const BehaviorNode& node, int32& inoutCursor );
        /** @brief @p node 의 @p order 번째 자식 노드 번호입니다. 자식이 모자라면 비어 있습니다. */
        optional<int32> findChild( const BehaviorNode& node, int32 order ) const;
        /** @brief 작업 잎 하나를 부릅니다(코드 함수 또는 등록된 동작). */
        ActionResult runAction( const BehaviorNode& node, int32 index, bool bJustStarted );
        /** @brief 작업 함수 @p function 을 노드 @p index 의 문맥으로 부릅니다. 부를 때마다 문맥을 새로 채운다(노드 번호 · 시작 · 중단). */
        ActionResult invokeTask( BehaviorTaskFunction function, int32 index, bool bJustStarted, bool bAborted );
        /** @brief 슬롯 @p slot 의 러너입니다. 비어 있으면 nullptr 입니다. */
        BehaviorTreeRunner* findSlotRunner( const hashed_string& slot );
        /** @brief 이동 노드 한 틱입니다(목적지를 요청하거나 다시 요청하고, 이동 인터페이스의 상태를 노드 상태로 옮긴다). */
        ActionResult tickMoveTo( int32 index, bool bFirst );
        /** @brief 이동 노드 @p index 의 요청이 마지막 요청일 때만 이동을 멈춥니다. 반응 셀렉터는 앞 가지가 새 이동을 낸 뒤에 옛 가지를 중단한다. */
        void stopOwnMove( int32 index );
        /** @brief 노드를 끝난 상태로 돌립니다. 커서, 타이머, 횟수를 비우되 쿨다운은 남깁니다. */
        void finishNode( int32 index );
        /** @brief 도는 노드와 그 아래를 중단합니다. 작업은 `_bAborted` 로 한 번 불립니다. */
        void abortNode( int32 index );
        /** @brief 우선순위가 높은 가지의 조건이 거짓에서 참이 됐으면 true 입니다. 관찰 중단 `LowerPriority` 가 씁니다. */
        bool pollHigherPriorityTrigger();

    private:
        /** @brief 채운 슬롯 하나입니다. 슬롯의 러너는 이 러너만 소유한다(러너는 복사하지 않는다). */
        struct SlotBinding
        {
            hashed_string                  _slot{};
            unique_ptr<BehaviorTreeRunner> _pRunner{};
        };

        const BehaviorTree* _pTree;
        BehaviorContext     _context;
        ActionContext       _actionContext; ///< 데이터 잎이 받는 문맥. 틱마다 `_world` 에 블랙보드와 씨앗을 얹는다
        GameplayContext     _world;
        vector<SlotBinding> _listSlot;
        vector<int32>       _listCursor;
        vector<float32>     _listTimer;
        vector<float32>     _listCooldownUntil;
        vector<int32>       _listCounter;
        vector<uint8>       _listActive;
        vector<uint8>       _listLastCondition; ///< 관찰 중단 조건의 지난 틱 결과
        vector<float3>      _listMoveTarget;    ///< 이동 노드가 마지막으로 요청한 목적지
        vector<uint32>      _listMoveSerial;    ///< 이동 노드가 낸 마지막 요청의 번호
        uint32*             _pMoveSerial;       ///< 이동 인터페이스에 낸 마지막 요청의 번호. 슬롯 러너는 같은 이동 인터페이스를 쓰는 바깥 러너의 것을 가리킨다
        uint32              _ownMoveSerial;
        float32             _elapsedTime;
        int32               _tickCount; ///< 시간이 흐른 틱 수 — 확률 조건의 씨앗
        optional<int32>     _activeLeaf;
        optional<int32>     _lastSucceededLeaf; ///< 이번 틱에 마지막으로 성공한 작업. 도는 잎이 없을 때 `getActiveLeafName` 이 쓴다
    };
} // namespace sw
