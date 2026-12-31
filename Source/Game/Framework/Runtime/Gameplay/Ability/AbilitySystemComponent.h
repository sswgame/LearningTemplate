/**
 * @file AbilitySystemComponent.h
 * @brief 어트리뷰트, 이펙트, 어빌리티, 태그를 한 오브젝트에서 함께 돌리는 컴포넌트입니다(언리얼의 `UAbilitySystemComponent` 에 해당).
 */
#pragma once
#include "Core/Algorithm/VectorUtil.h"
#include "Core/Base/Constants.h"
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Base/expected.h"
#include "Core/Container/RingBuffer.h"
#include "Core/Container/string.h"
#include "Core/Container/unordered_map.h"
#include "Core/Container/vector.h"
#include "Core/Delegate/Delegate.h"
#include "Core/Identity/IDAllocator.h"
#include "Core/Math/Math.h"
#include "Core/Memory/Memory.h"
#include "Core/String/Name/TagID.h"
#include "Core/String/Name/hashed_string.h"
#include "Core/String/StringUtil.h"
#include "Core/Time/TimeSeconds.h"

#include "Engine/Data/Serialization/Reference/CatalogKey.h"
#include "Engine/Data/Serialization/Serializer/StateIO.h"
#include "Engine/World/Character/Hit/IHittable.h"
#include "Engine/World/Object/Component/DeferredStateRestore.h"
#include "Engine/World/Object/Component/ITimeCatchUp.h"
#include "Engine/World/Object/Component/TagContainer.h"
#include "Engine/World/Object/GameObject/GameObjectHandle.h"

#include "Game/Framework/Runtime/Character/Combat/Health/IHealthSource.h"
#include "Game/Framework/Runtime/Character/Movement/IMovementConstraintSource.h"
#include "Game/Framework/Runtime/Gameplay/Ability/AbilityEffectDef.h"
#include "Game/Framework/Runtime/Gameplay/Ability/ActiveEffectHandle.h"
#include "Game/Framework/Runtime/Gameplay/Ability/AttributeSet.h"
#include "Game/Framework/Runtime/Gameplay/Ability/EffectDurationPolicy.h"
#include "Game/Framework/Runtime/Gameplay/Ability/TagCountContainer.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    /**
     * @brief 어빌리티 발동이 실패한 이유입니다. `AbilitySystemComponent::tryActivateAbility` 가 반환합니다.
     * @details 언리얼은 실패 이유를 태그로 반환한다. 여기서는 UI 와 테스트가 바로 읽을 수 있도록 열거형으로 둔다(이름은 `EnumNameCache::getEnumName` 으로 얻는다).
     */
    ENUM()
    enum class AbilityActivationResult : uint8
    {
        Activated = 0,      ///< 발동했다
        InvalidSpec,        ///< 그런 스펙이 없다
        AlreadyActive,      ///< 이미 실행 중이다(다시 발동하기 허용이 꺼져 있다)
        OnCooldown,         ///< 쿨다운 태그가 걸려 있다
        CannotAffordCost,   ///< 비용을 치를 수 없다
        MissingRequiredTag, ///< 주인에게 필요한 태그가 없다
        BlockedByTag,       ///< 주인의 태그나 다른 어빌리티가 막았다
        RejectedByAbility,  ///< 어빌리티의 `canActivateAbility` 가 거절했다
        ConditionNotMet,    ///< 정의의 발동 조건(`when`)이 거짓이다
    };

    struct AbilityCueEvent;
    struct AbilityEventData;
    struct AbilitySaveState;

    class StateIO;

    class AbilityCatalog;
    struct AbilitySetDef;
    struct AbilitySetAttributeSetEntry;
    class AbilityClassRegistry;
    class Ability;

    /** @brief 어트리뷰트의 current 값이 한 번 바뀐 내용입니다(`AbilitySystemComponent::EventPublisher::registerAttributeChanged` 가 전달). */
    struct AttributeChangeData
    {
        AbilitySystemComponent* _pAbilitySystem{ nullptr }; ///< 바뀐 컴포넌트
        hashed_string           _attribute{};               ///< 바뀐 어트리뷰트
        float32                 _oldValue{ 0.0f };          ///< 바뀌기 전 current
        float32                 _newValue{ 0.0f };          ///< 바뀐 뒤 current
    };

    /**
     * @class AbilitySystemComponent
     * @brief 오브젝트 하나의 어빌리티 시스템으로, 어트리뷰트 세트와 적용된 이펙트, 부여된 어빌리티, 태그 개수를 보관하고 시간을 진행합니다.
     * @details 쓰는 법(언리얼 GAS 와 같은 순서):
     *          1. 오브젝트에 붙이고 어트리뷰트 세트를 추가한다. 값의 정본은 데이터다 —
     *             `_abilitySetID` 가 가리키는 카탈로그의 `<AbilitySet>` 이 플레이 시작에 어트리뷰트 세트, 어빌리티, 시작 이펙트, 태그를 한 번에 준다.
     *          2. 어빌리티를 준다(`giveAbility`, `giveAbilityByID`). 입력 번호를 주면 `abilityInputPressed( 번호 )` 가 어빌리티를 발동한다.
     *          3. 어빌리티는 이펙트 스펙(`makeOutgoingSpec`)을 만들어 자기 자신이나 다른 오브젝트에 적용한다(`applyEffectSpecToTarget`).
     *          4. 게임은 델리게이트(어트리뷰트, 태그, 큐, 이벤트)나 "game" 채널(`AbilityOwnerDiedEvent`)로 반응한다.
     *
     *          시간: 컴포넌트 틱이 `advanceTime( 프레임 시간 )` 을 부른다. 시간으로 움직일 것(기간 · 주기 이펙트 — 쿨다운 포함, 켜진 어빌리티와 그 작업)이
     *          없으면 주 틱을 끄고 생기면 켠다(`refreshTickEnabled` — 이펙트 · 어빌리티가 붙고 떨어지는 자리에서만 부른다). 그래서 쉬는 동안 `getTime` 은 멈춘다.
     *          턴제 게임은 `setManualTime( true )` 로 틱을 늘 끄고 턴마다 `advanceTime( 1 )` 을 부르면 된다. 그러면 지속 시간, 주기, 쿨다운이 턴 단위가 된다.
     *          테스트도 이 함수로 시간을 진행한다.
     *
     *          스레드: 컴포넌트 틱은 오브젝트마다 병렬 워커에서 돈다. 자기 상태(시간, 자기 이펙트, 자기 어빌리티)는 바로 바꾼다.
     *          다른 오브젝트에 이펙트를 걸거나 이벤트를 보내면(`applyEffectSpecToTarget`, `sendGameplayEventToTarget`) 틱이 끝난 직후로 미룬다.
     *          맞음(`receiveHit`)도 같은 규칙을 따른다. 체력이 깎일 때 띄우는 피해 숫자도 틱 직후에 만든다.
     *
     *          연결된 UI: 이 컴포넌트는 체력 원천(`IHealthSource`)이다. 체력이나 최대 체력이 바뀔 때마다 같은 오브젝트의
     *          `IHealthListener`(HP 바)에 비율을 알리고, 체력이 0 이면 쓰러짐(`Died`)을 알린다. 이 컴포넌트는 HP 바의 존재를 알지 못한다.
     *          `_bShowDamageNumbers` 가 켜져 있으면 체력이 깎일 때 피해 숫자 창구(`IDamageNumberSink`, 클라이언트 전용 구현)로 숫자를 띄운다.
     *          체력 어트리뷰트의 이름은 `_healthAttribute` 와 `_maxHealthAttribute` 로 바꿀 수 있다.
     *
     *          저장: 설정은 PROPERTY 로, 런타임 상태(어트리뷰트 base, 걸린 이펙트, 이펙트 밖 태그, 실행 중 어빌리티의 진행)는 `ComponentStateCodec` 계약
     *          (`serializeState` / `readState`, `AbilitySaveState`)으로 모든 게임의 상태 스냅샷에 실린다(정적 등록 — 게임이 적지 않는다).
     *          부여한 어빌리티는 싣지 않고 플레이를 시작할 때 세트가 다시 준다. 실행 중이던 어빌리티는 같은 단계로 다시 세운다(`Ability::resumeActivation`).
     */
    REFLECT( Category = "Gameplay", DisplayName = "Ability System Component", Tooltip = "Attributes, gameplay effects, abilities and gameplay tags (Unreal GAS style)" )
    class SW_GAME_API AbilitySystemComponent : public Component
    {
        friend class Ability;

        /**
         * @class PendingList
         * @brief `unique_ptr<T>` 목록입니다. @p T 는 지우기 표시 칸 `_bPendingRemove`(SW_TRUE 면 지운다)를 가진다.
         * @details 스펙 · 활성 이펙트 컨테이너(언리얼 GAS `FGameplayAbilitySpecContainer` · `FActiveGameplayEffectsContainer` 자리)가 함께 쓴다 — 주소가 바뀌지 않는다. 순회 중(잠금 안)에는
         *          표시만 하고, 잠금이 풀리면 표시된 원소를 목록 밖으로 옮겨 낸다(`takePendingRemovals`) — 소멸자가 컴포넌트를 다시 불러도 목록은 이미 정리돼 있다.
         */
        template <typename T>
        class PendingList
        {
        public:
            const vector<unique_ptr<T>>& getList() const { return _list; }
            /** @brief 지우는 중이 아닌 원소 수입니다. */
            uint32 getCount() const
            {
                return static_cast<uint32>( ContainerUtil::countIf( _list, []( const unique_ptr<T>& pElement )
                { return pElement->_bPendingRemove == SW_FALSE; } ) );
            }
            /** @brief 지우는 중이 아닌 원소 가운데 @p predicate 가 true 인 첫 것입니다. 없으면 nullptr 입니다. */
            template <typename TPredicate>
            T* find( TPredicate predicate ) const
            {
                for ( const unique_ptr<T>& pElement : _list )
                {
                    if ( pElement->_bPendingRemove == SW_FALSE && predicate( *pElement ) )
                        return pElement.get();
                }
                return nullptr;
            }
            /** @brief 지우는 중이 아닌 원소마다 @p function 을 부릅니다. 부른 쪽이 잠근 채면 @p function 이 목록을 늘리거나 지우기 표시를 해도 되고, 새로 든 원소는 이번에 돌지 않습니다. */
            template <typename TFunction>
            void forEach( TFunction function ) const
            {
                const size_t count = _list.size();
                for ( size_t index = 0; index < count && index < _list.size(); ++index )
                {
                    T& element = *_list[index];
                    if ( element._bPendingRemove == SW_FALSE )
                        function( element );
                }
            }

            /** @brief 끝에 더합니다. 주소는 지워질 때까지 그대로다. */
            T& add( unique_ptr<T> pElement )
            {
                _list.push_back( std::move( pElement ) );
                return *_list.back();
            }
            void clear() { _list.clear(); }

            /** @brief 지우기 표시된 원소를 목록에서 빼 @p outListRemoved 끝에 옮깁니다(뒤에서부터). 부른 쪽이 잠근 채 버린다. */
            void takePendingRemovals( vector<unique_ptr<T>>& outListRemoved )
            {
                vector<unique_ptr<T>> listPending = VectorUtil::extractIf( _list, []( const unique_ptr<T>& pElement )
                { return pElement->_bPendingRemove == SW_TRUE; } );
                for ( size_t index = listPending.size(); index > 0; --index )
                {
                    outListRemoved.push_back( std::move( listPending[index - 1] ) );
                }
            }

        private:
            vector<unique_ptr<T>> _list;
        };

        /** @brief 부여된 어빌리티 하나입니다(언리얼의 `FGameplayAbilitySpec` 에 해당). 주소가 바뀌지 않도록 `unique_ptr` 로 보관한다. */
        struct AbilitySpec
        {
            AbilitySpecHandle   _handle{};
            unique_ptr<Ability> _pAbility{};
            int32               _level{ 1 };
            int32               _inputID{ AbilitySpecHandle::kNoInputID };
            uint8               _bPendingRemove{ SW_FALSE };
            uint8               _bLearned{ SW_FALSE }; ///< `learnAbility` 로 줬다 — 상태 스냅샷이 싣는다
        };

    public:
        using AttributeChangedDelegate = Delegate<void( const AttributeChangeData& )>;
        using EffectDelegate           = Delegate<void( const ActiveEffect& )>;
        using AbilityEndedDelegate     = Delegate<void( const Ability&, bool )>;
        using AbilityEventDelegate     = Delegate<void( const AbilityEventData& )>;
        using AbilityCueDelegate       = Delegate<void( const AbilityCueEvent& )>;

        /**
         * @class ActiveEffectContainer
         * @brief 걸린 이펙트 목록과 그 조회 · 집계입니다(언리얼 `FActiveGameplayEffectsContainer` 자리). 조회는 모두 지우는 중인 이펙트를 뺀다.
         * @details 걸고 떼는 일은 태그 · 어빌리티 · 큐가 함께 바뀌므로 컴포넌트(`applyEffectSpecToSelf` · `removeActiveEffect`)가 한다. 바깥은 `effects()` 로 읽기만 한다.
         */
        REFLECT( DevReflect )
        class SW_GAME_API ActiveEffectContainer
        {
        public:
            REFLECT_BODY( DevReflect );
            ActiveEffectContainer();
            ~ActiveEffectContainer();
            ActiveEffectContainer( const ActiveEffectContainer& )            = delete;
            ActiveEffectContainer& operator=( const ActiveEffectContainer& ) = delete;

            /** @brief 적용된 이펙트 목록입니다(적용 순서). 지우는 중인 항목(`_bPendingRemove`)도 들어 있으므로 읽는 쪽이 거릅니다. 디버그 창이 씁니다. */
            const vector<unique_ptr<ActiveEffect>>& getList() const { return _list.getList(); }
            uint32                                  getCount() const { return _list.getCount(); }
            /** @brief 적용된 이펙트를 찾습니다. 즉시 이펙트나 이미 해제된 이펙트는 nullptr 입니다. */
            const ActiveEffect* find( ActiveEffectHandle handle ) const;
            ActiveEffect*       findMutable( ActiveEffectHandle handle );
            /** @brief 정의 id 가 @p effectID 인 첫 이펙트의 핸들입니다. 없으면 무효입니다 — 스택 이펙트(가라앉음)는 대상에 하나라 이것으로 짚는다. */
            ActiveEffectHandle findByID( const hashed_string& effectID ) const;
            /**
             * @brief @p sourceName 이 건 @p effectID 이펙트 가운데 가장 늦게 걸린 것의 핸들입니다. 없으면 무효입니다.
             * @details 다시 세우는 발동(`Ability::isRestoringActivation`)은 이펙트를 다시 걸지 않고, 상태가 이미 실어 온 자기 이펙트의 핸들을 이것으로 받는다.
             */
            ActiveEffectHandle findFromSource( const hashed_string& effectID, const hashed_string& sourceName ) const;
            /** @brief 같은 정의로 걸려 있는 스택 이펙트를 찾습니다. */
            ActiveEffect* findStackable( const AbilityEffectDef& def );
            /** @brief 적용된 이펙트의 스택 수입니다. 없으면 0 입니다. */
            int32 getStackCount( ActiveEffectHandle handle ) const;
            /** @brief 적용된 이펙트의 남은 시간입니다. 무한 이펙트이거나 이펙트가 없으면 0 입니다. */
            float32 getRemainingTime( ActiveEffectHandle handle ) const;
            /** @brief 부여 태그가 @p tags 와 일치하는 지속 이펙트 중 가장 늦게 끝나는 것의 남은 시간입니다. 쿨다운 표시에 씁니다. 해당하는 이펙트가 없으면 0 입니다. */
            float32 findLongestRemainingTimeWithGrantedTags( const TagContainer& tags ) const;
            /** @brief 걸린 이펙트가 준 어빌리티면 true 입니다. 그 이펙트와 함께 사라지므로 배운 것 · 저장에서 뺀다. */
            bool isAbilityGranted( AbilitySpecHandle handle ) const;
            /** @brief 시간으로 움직이는(기간 · 주기) 이펙트가 있으면 true 입니다. */
            bool hasTimedEffect() const;
            /** @brief @p baseValue 에 @p attribute 를 바꾸는 걸린 이펙트를 모두 집계한 값입니다(훅 전). */
            float32 computeAggregatedValue( const hashed_string& attribute, float32 baseValue ) const;

            /** @brief 지우는 중이 아닌 이펙트마다 부릅니다(`PendingList::forEach`). */
            template <typename TFunction>
            void forEach( TFunction function )
            {
                _list.forEach( function );
            }
            ActiveEffect& add( unique_ptr<ActiveEffect> pEffect ) { return _list.add( std::move( pEffect ) ); }
            void          takePendingRemovals( vector<unique_ptr<ActiveEffect>>& outListRemoved ) { _list.takePendingRemovals( outListRemoved ); }
            void          clear() { _list.clear(); }

        private:
            PendingList<ActiveEffect> _list;
        };

        /**
         * @class AbilitySpecContainer
         * @brief 부여된 어빌리티 목록과 그 조회입니다(언리얼 `FGameplayAbilitySpecContainer` 자리). 조회는 모두 지우는 중인 것을 뺀다.
         * @details 주고 거두고 발동하는 일은 컴포넌트(`giveAbility` · `clearAbility` · `tryActivateAbility`)가 한다. 바깥은 `abilities()` 로 읽기만 한다.
         */
        REFLECT( DevReflect )
        class SW_GAME_API AbilitySpecContainer
        {
        public:
            REFLECT_BODY( DevReflect );
            AbilitySpecContainer();
            ~AbilitySpecContainer();
            AbilitySpecContainer( const AbilitySpecContainer& )            = delete;
            AbilitySpecContainer& operator=( const AbilitySpecContainer& ) = delete;

            /** @brief 부여된 스펙 목록입니다(부여 순서). 지우는 중인 것도 들어 있습니다(저장이 씁니다). */
            const vector<unique_ptr<AbilitySpec>>& getList() const { return _list.getList(); }
            uint32                                 getCount() const { return _list.getCount(); }
            /** @brief 부여된 어빌리티를 찾습니다. 없거나 제거하는 중이면 nullptr 입니다. */
            Ability* findAbility( AbilitySpecHandle handle ) const;
            /** @brief 카탈로그 id(`AbilityDef::_id`)로 부여된 어빌리티의 핸들을 찾습니다. 없으면 무효 핸들입니다. */
            AbilitySpecHandle findHandle( const hashed_string& abilityID ) const;
            /** @brief 입력 번호 @p inputID 로 부여된 첫 어빌리티의 핸들입니다. 없거나 번호가 없음이면 무효 핸들입니다(조준 미리보기가 씁니다). */
            AbilitySpecHandle findHandleByInput( int32 inputID ) const;
            /** @brief 부여된 어빌리티의 핸들을 부여한 순서대로 채웁니다(먼저 비운다). */
            void collectHandles( vector<AbilitySpecHandle>& outListHandle ) const;
            /** @brief 실행 중인 어빌리티가 있으면 true 입니다. */
            bool hasActiveAbility() const;

            const AbilitySpec* find( AbilitySpecHandle handle ) const;
            AbilitySpec*       findMutable( AbilitySpecHandle handle );
            /** @brief 걸린 이펙트(@p effects)가 주지 않은 @p abilityID 의 첫 스펙입니다. 없으면 nullptr 입니다. */
            const AbilitySpec* findOwned( const hashed_string& abilityID, const ActiveEffectContainer& effects ) const;
            /** @brief 지우는 중이 아닌 스펙마다 부릅니다(`PendingList::forEach`). */
            template <typename TFunction>
            void forEach( TFunction function )
            {
                _list.forEach( function );
            }
            void add( unique_ptr<AbilitySpec> pSpec );
            void takePendingRemovals( vector<unique_ptr<AbilitySpec>>& outListRemoved );

        private:
            PendingList<AbilitySpec> _list;
        };

        /**
         * @class AttributeSetContainer
         * @brief 붙은 어트리뷰트 세트와 이름으로 찾는 길입니다. 이름이 겹치면 먼저 붙은 세트가 이긴다.
         * @details 값을 바꾸는 일은 이펙트 집계 · 무적 · 알림을 지나야 하므로 컴포넌트(`setAttributeBaseValue`)가 한다. current 값은 감시 값이기도 해서 컴포넌트의 `getAttributeValue` 가 답한다.
         */
        REFLECT( DevReflect )
        class SW_GAME_API AttributeSetContainer
        {
        public:
            REFLECT_BODY( DevReflect );
            AttributeSetContainer();
            AttributeSetContainer( const AttributeSetContainer& )            = delete;
            AttributeSetContainer& operator=( const AttributeSetContainer& ) = delete;

            /** @brief 붙은 어트리뷰트 세트 목록입니다(붙인 순서). */
            const vector<unique_ptr<AttributeSet>>& getSets() const { return _listSet; }
            /** @brief 어트리뷰트가 있으면 true 입니다. */
            bool has( const hashed_string& name ) const { return findSetFor( name ) != nullptr; }
            /** @brief base 값입니다. 없는 어트리뷰트면 비어 있습니다. */
            [[nodiscard]] optional<float32> findBaseValue( const hashed_string& name ) const;
            /** @brief 어트리뷰트 @p name 을 가진 세트입니다. 없으면 nullptr 입니다. */
            AttributeSet*        findSetFor( const hashed_string& name ) const;
            const AttributeData* findData( const hashed_string& name ) const;
            /** @brief 쓰기용 값입니다. 찾으면 @p ppOutSet(nullptr 가능)에 그 세트를 적습니다. */
            AttributeData* findDataMutable( const hashed_string& name, AttributeSet** ppOutSet );

            void add( unique_ptr<AttributeSet> pAttributeSet ) { _listSet.push_back( std::move( pAttributeSet ) ); }
            template <typename TPredicate>
            void removeIf( TPredicate shouldRemove )
            {
                VectorUtil::removeIf( _listSet, [&shouldRemove]( const unique_ptr<AttributeSet>& pSet )
                { return shouldRemove( *pSet ); } );
            }
            void clear() { _listSet.clear(); }

        private:
            vector<unique_ptr<AttributeSet>> _listSet;
        };

        /**
         * @class EventPublisher
         * @brief 이 컴포넌트가 바깥에 알리는 일(어트리뷰트 변화 · 이펙트 해제 · 어빌리티 끝 · 게임플레이 이벤트 · 큐)의 구독과 방송입니다. 방송은 컴포넌트만 한다.
         * @details 등록은 모두 구독(`Subscription`)을 돌려주고, 그것이 사라지면 뗀다(컴포넌트가 먼저 사라지면 무효가 된다). 이름 · 태그마다 두는 멀티캐스트는 힙에 있어 맵이 다시 해시해도 구독이 가리키는 주소가 그대로다.
         */
        class SW_GAME_API EventPublisher
        {
        public:
            EventPublisher();
            EventPublisher( const EventPublisher& )            = delete;
            EventPublisher& operator=( const EventPublisher& ) = delete;

            /** @brief current 가 바뀔 때 부를 델리게이트를 겁니다(언리얼 `GetGameplayAttributeValueChangeDelegate`). @p name 이 비면 모든 어트리뷰트입니다. */
            [[nodiscard]] Subscription registerAttributeChanged( const hashed_string& name, const AttributeChangedDelegate& delegate );
            /** @brief 이펙트가 해제된 뒤 호출할 델리게이트를 등록합니다. */
            [[nodiscard]] Subscription registerEffectRemoved( const EffectDelegate& delegate ) { return _effectRemovedMulticast.add( delegate ); }
            /** @brief 어빌리티가 끝난 뒤 호출할 델리게이트를 등록합니다. 두 번째 인자는 취소로 끝났는지 여부입니다. */
            [[nodiscard]] Subscription registerAbilityEnded( const AbilityEndedDelegate& delegate ) { return _abilityEndedMulticast.add( delegate ); }
            /** @brief @p eventTag 나 그 하위 태그의 이벤트가 오면 호출할 델리게이트를 등록합니다. 태그가 무효면 빈 구독입니다. */
            [[nodiscard]] Subscription registerGameplayEvent( TagID eventTag, const AbilityEventDelegate& delegate );
            /** @brief 이 오브젝트의 이펙트가 큐를 낼 때마다 호출할 델리게이트를 등록합니다. 연출 창구보다 먼저 호출됩니다. */
            [[nodiscard]] Subscription registerAbilityCue( const AbilityCueDelegate& delegate ) { return _cueMulticast.add( delegate ); }

            /** @brief 그 어트리뷰트의 구독자, 모든 어트리뷰트의 구독자 순서로 알립니다. */
            void broadcastAttributeChanged( const AttributeChangeData& changeData );
            void broadcastEffectRemoved( const ActiveEffect& activeEffect ) { _effectRemovedMulticast.broadcast( activeEffect ); }
            void broadcastAbilityEnded( const Ability& ability, bool bWasCancelled ) { _abilityEndedMulticast.broadcast( ability, bWasCancelled ); }
            /** @brief 이벤트 태그와 그 조상 태그의 구독자에게 차례로 알립니다("Event.Hit.Fire", "Event.Hit", "Event" 순). */
            void broadcastGameplayEvent( const AbilityEventData& eventData );
            void broadcastCue( const AbilityCueEvent& cueEvent ) { _cueMulticast.broadcast( cueEvent ); }
            /** @brief 게임플레이 이벤트를 뺀 구독을 모두 풉니다(소멸자). 게임플레이 이벤트는 어빌리티의 작업이 듣고, 어빌리티가 지워지며 스스로 푼다. */
            void removeOutsideSubscribers();

        private:
            unordered_map<hashed_string, unique_ptr<MulticastDelegate<void( const AttributeChangeData& )>>> _mapAttributeChangedMulticast;
            unordered_map<TagID, unique_ptr<MulticastDelegate<void( const AbilityEventData& )>>>            _mapGameplayEventMulticast;
            MulticastDelegate<void( const AttributeChangeData& )>                                           _anyAttributeChangedMulticast;
            MulticastDelegate<void( const ActiveEffect& )>                                                  _effectRemovedMulticast;
            MulticastDelegate<void( const Ability&, bool )>                                                 _abilityEndedMulticast;
            MulticastDelegate<void( const AbilityCueEvent& )>                                               _cueMulticast;
        };

        /**
         * @class EffectLog
         * @brief 최근 이펙트 적용 · 거부(까닭) · 제거(원인)의 고정 용량 고리입니다. Ability 디버거가 읽는다(진단 — 저장하지 않는다).
         * @details 그 일이 일어날 때만 한 줄이라 프레임 비용이 없다. 건 길(`AbilityEffectContext::_sourceName`)도 같이 적는다 — 영역 · 상호작용 · 장치 가운데 어디서 왔나.
         */
        class SW_GAME_API EffectLog
        {
        public:
            struct Entry
            {
                hashed_string        _effectID{};   ///< 이펙트 정의 id
                hashed_string        _sourceName{}; ///< 건 길(`AbilityEffectContext::_sourceName`, 비면 어빌리티 · 코드)
                float32              _time{ 0.0f }; ///< 컴포넌트 시간(`AbilitySystemComponent::_time`)
                AbilityEffectLogType _type{ AbilityEffectLogType::Applied };
            };

            static constexpr uint32 kCapacity = 16;

            void record( const AbilityEffectSpec& spec, AbilityEffectLogType type, float32 time );
            /** @brief 오래된 것부터 @p outListEntry 에 채웁니다(먼저 비운다). */
            void collect( vector<Entry>& outListEntry ) const;
            void clear() { _listEntry.clear(); }

        private:
            RingBuffer<Entry, kCapacity> _listEntry;
        };

        REFLECT_BODY();
        SW_REGISTERED_COMPONENT( AbilitySystemComponent );

        /** @brief `removeActiveEffect` 에 주면 스택 수와 상관없이 이펙트를 통째로 지웁니다(0 이하는 모두 같은 뜻). */
        static constexpr int32 kAllStacks = -1;

        explicit AbilitySystemComponent( GameObject& owner );
        ~AbilitySystemComponent() override;

        /**
         * @brief 무기 · 근접 · 장치가 보낸 맞음(`GameObjectEvents::_hitReceived`)을 피해 이펙트로 받습니다(언리얼 GAS 의 TakeDamage → Damage 메타 어트리뷰트 자리).
         * @details 즉시 이펙트(피해 공식 `DamageExecution`, SetByCaller "Damage" = 피해 × 히트 존 배율)를 자기에게 걸어 메타 어트리뷰트 `IncomingDamage` 로 넣는다 —
         *          방어 · 무적 · 쓰러짐(`CombatAttributeSet::postEffectExecute`)과 치명 사건(맞힌 자리를 실은 `CharacterHitResult::deliverFatalHit`)은 어빌리티 피해와 같은 길이다.
         *          체력이 없는 주인은 건너뛴다. 틱 중이면 틱 직후에 건다(`applyEffectSpecToTarget`).
         */
        void receiveHit( const HitInfo& hit );
        /** @brief 이동 제약을 태그(`State.MoveBlocked` · `State.JumpBlocked`)와 속성(`MoveSpeedScale`)에서 계산해 돌려줍니다(이동기가 `IMovementConstraintSource` 포트로 읽는다, `MovementConstraint::read`). */
        [[nodiscard]] MovementConstraint getMovementConstraint() const;

        void onBeginPlay() override;
        void onEndPlay() override;
        /**
         * @brief 풀 반환: 어빌리티(취소 뒤) · 걸린 이펙트 · 남은 태그(쓰러짐 표시) · 어트리뷰트 세트를 모두 걷고 시간을 0 으로 돌립니다. 시작한 뒤면 `_abilitySetID` 를 다시 줍니다(갓 시작한 것과 같다).
         * @details 남이 건 델리게이트(HP 바 · UI 의 어트리뷰트 변화 구독)는 오브젝트와 함께 사는 것이라 그대로 둔다. 코드가 준 세트(`giveAbilitySet`)는 꺼낸 쪽이 다시 준다.
         */
        [[nodiscard]] SpawnStateReset resetToSpawnState() override;
        void                          onTick( TickContext& context ) override;
        /**
         * @brief `ComponentStateCodec` 계약입니다. 어트리뷰트 base, 걸린 이펙트(정의 id · 남은 시간 · 스택 · 계산해 둔 모디파이어), 이펙트 밖 태그, 실행 중 어빌리티(id · 진행)를 놓습니다.
         * @details 읽기는 끝까지 맞고 세트 · 카탈로그 · 부여한 어빌리티와도 맞을 때만 한 번에 적용한다(`applySaveState`). 맞지 않으면 아무것도 바꾸지 않고 거절한다.
         *          세이브와 리플레이 키가 같은 본문이다. 이펙트 · 쿨다운을 이어 가는 이상 그것을 건 발동도 이어 가야 상태가 맞는다.
         */
        SW_DECLARE_STATE_IO( StateReadMode::InPlace );
        /** @brief 플레이 시작 전에 받은 상태는 세트를 준 뒤(`onBeginPlay`) 연다. 세트가 어트리뷰트를 만든 뒤라야 읽힌다. */
        SW_DEFERRED_STATE_RESTORE( _restore );

        // --------------------------------------------------------------------------
        // 0) 묶음 — 조회와 구독은 묶음에 바로 묻는다. 여러 묶음을 함께 바꾸는 일(걸기 · 떼기 · 주기 · 발동)은 아래 함수가 한다
        // --------------------------------------------------------------------------
        const AttributeSetContainer& attributes() const { return _attributes; }
        const ActiveEffectContainer& effects() const { return _effects; }
        const AbilitySpecContainer&  abilities() const { return _abilities; }
        const EffectLog&             effectLog() const { return _effectLog; }
        EventPublisher&              events() { return _events; }

        // --------------------------------------------------------------------------
        // 1) 시간, 카탈로그, 세트
        // --------------------------------------------------------------------------
        /**
         * @brief 스트리밍으로 내려가 있던 세계 시간만큼 지속 · 주기 이펙트(쿨다운 포함)를 한 번에 흘립니다(`_bTimeCatchUp` 일 때).
         * @details 저장 상태는 `onBeginPlay` 가 여므로 그 전에 받은 시간은 들고 있다가 연 뒤에 흘립니다.
         */
        void catchUpTime( GameSeconds away );
        /** @brief true 면 주 틱을 늘 끄고 게임이 `advanceTime` 으로 시간을 넣습니다(턴제). false(기본)면 시간으로 움직일 것이 있을 때만 틱합니다. */
        void setManualTime( bool bManualTime );

        /** @brief id 로 이펙트, 어빌리티, 세트를 찾을 카탈로그를 정합니다. nullptr 이면 게임 서비스(`GameInstanceSubsystem::findSubsystem<const AbilityCatalog>()`)를 씁니다. */
        void setCatalog( const AbilityCatalog* pCatalog ) { _pCatalog = pCatalog; }
        /** @brief 쓸 카탈로그입니다. 정해 둔 카탈로그가 없으면 게임 서비스를 쓰고, 그것도 없으면 nullptr 입니다. */
        const AbilityCatalog* findCatalog() const;
        /** @brief 클래스 이름으로 어빌리티 · 어트리뷰트 세트를 만들 레지스트리를 정합니다. nullptr 이면 게임 서비스(`GameInstanceSubsystem::findSubsystem<AbilityClassRegistry>()`)를 씁니다. */
        void setClassRegistry( const AbilityClassRegistry* pClassRegistry ) { _pClassRegistry = pClassRegistry; }

        /**
         * @brief 카탈로그의 어빌리티 세트 하나를 지금 줍니다. 어트리뷰트 세트와 기본값, 어빌리티(입력 번호 포함), 시작 이펙트, 태그가 들어 있습니다.
         * @details 세트가 값을 적지 않은 어트리뷰트의 값은 @p rowValues(어트리뷰트 세트 클래스 하나와 그 값들)가 정한다. 몬스터 표의 행이 전투 세트의 체력 · 공격력을 정하는 길이다(언리얼 DataTable 행으로 ASC 를 초기화하는 자리).
         *          세트가 값을 다 적었으면 클래스 이름이 빈 행(`AbilitySetAttributeSetEntry{}`)을 넘긴다. 행도 세트도 적지 않은 어트리뷰트, 세트와 행이 함께 적은 어트리뷰트(수치의 정본은 하나다),
         *          세트에 없는 클래스의 행(쓰이지 않은 값이 말없이 버려지지 않게)은 오류다.
         * @return 줬으면 true 입니다. 카탈로그나 세트가 없으면 경고를, 어트리뷰트가 위와 같이 틀리거나 클래스가 없으면 오류를 남기고 아무것도 주지 않은 채 false 입니다.
         */
        bool giveAbilitySet( const hashed_string& setID, const AbilitySetAttributeSetEntry& rowValues );
        /**
         * @brief 플레이를 시작할 때 받을 세트를 프리팹에 적힌 것에서 @p setID 로 바꿉니다. 같은 몸을 여러 캐릭터 정의가 나눠 쓸 때 스폰 직후 부릅니다.
         * @return 이미 시작했으면(앞 세트를 받았다) 바꾸지 않고 false 입니다.
         */
        [[nodiscard]] bool setInitialAbilitySet( const CatalogKey<AbilitySetDef>& setID );

        // --------------------------------------------------------------------------
        // 2) 어트리뷰트
        // --------------------------------------------------------------------------
        /** @brief current 값입니다. 이 컴포넌트에 없는 어트리뷰트면 비어 있습니다 — 부르는 쪽이 없음을 정한다(0 을 지어내지 않는다). */
        [[nodiscard]] FUNCTION( Watch = "Ability.Attribute", Tooltip = "Current value of the attribute named key on the target's ability system" )
        optional<float32> getAttributeValue( const hashed_string& name ) const;
        /**
         * @brief base 값을 정합니다. 세트의 훅으로 클램프하고, current 를 다시 집계한 뒤 알립니다. 어트리뷰트가 없으면 false, @p value 가 유한하지 않으면 오류를 남기고 false 입니다.
         * @details 즉시 이펙트가 아니라 코드에서 직접 바꿀 때 씁니다. 레벨 업, 세이브 불러오기, 디버그가 해당합니다.
         *          개발 명령 `cheat.attribute.object` 는 이름 붙은 오브젝트 하나만 고친다(`cheat.attribute` 는 씬의 모든 어빌리티 시스템에 걸려 기수와 탈것을 가를 수 없다).
         */
        FUNCTION( DevCommand = "cheat.attribute.object", Tooltip = "Set an attribute's base value on the named object's ability system only" )
        bool setAttributeBaseValue( const hashed_string& name, float32 value );

        // --------------------------------------------------------------------------
        // 3) 태그. 개수로 센다(이펙트 둘이 같은 태그를 주면 둘 다 해제되어야 사라진다)
        // --------------------------------------------------------------------------
        /**
         * @brief 가진 태그와 개수입니다. 이펙트 · 어빌리티가 준 태그와 이펙트 없이 붙인 태그(언리얼 Loose Tag, `updateCount`)를 함께 셉니다.
         * @details 태그가 생기거나 사라질 때의 알림은 `registerChanged` 입니다. 조회는 `hasMatchingTag`, `hasAllMatchingTags`, `hasAnyMatchingTags`, `getCount` 입니다.
         */
        TagCountContainer&       getOwnedTagCounts() { return _ownedTagCounts; }
        const TagCountContainer& getOwnedTagCounts() const { return _ownedTagCounts; }
        /** @brief 지금 적용 중인 즉시 이펙트를 건 쪽입니다. 이펙트 밖(코드가 쓴 값 · 지속 이펙트 해제)이면 빈 핸들입니다. */
        GameObjectHandle getExecutingInstigator() const { return _pExecutingContext != nullptr ? _pExecutingContext->_instigator : GameObjectHandle{}; }
        /** @brief 주인이 무적 태그를 가졌으면 true 입니다. */
        bool isInvulnerable() const { return _ownedTagCounts.hasMatchingTag( getInvulnerableTag() ); }
        /**
         * @brief 즉사입니다 — 체력 어트리뷰트의 base 를 0 으로 쓰고, 체력을 가진 세트의 쓰러짐 규칙(`AttributeSet::postFatalDamage`)과 치명 신호(래그돌 · 절단)를 냅니다.
         * @details 지역의 삼켜짐 · 용암 · 구덩이가 동작 `health.kill` 로 부른다. 무적이면 @p bIgnoreInvulnerable 이 아닌 한 막는다(기본은 무적을 존중 — 할 일의 칸으로 정한다).
         *          피해 메타 어트리뷰트를 지나지 않으므로 방어 · 저항이 깎지 않는다(즉사는 저항 대상이 아니다).
         * @return 쓰러졌으면 true 입니다. 체력 어트리뷰트가 없거나, 이미 0 이거나, 무적에 막혔으면 false 입니다.
         */
        bool applyFatalDamage( bool bIgnoreInvulnerable );

        // --------------------------------------------------------------------------
        // 4) 게임플레이 이펙트
        // --------------------------------------------------------------------------
        /** @brief 정의로 이 오브젝트가 거는 스펙을 만듭니다. 컨텍스트, 레벨, 어트리뷰트 스냅샷이 채워집니다. */
        AbilityEffectSpec makeOutgoingSpec( const shared_ptr<const AbilityEffectDef>& pDef, int32 level = 1 ) const;
        /** @brief 카탈로그의 이펙트 id 로 스펙을 만듭니다. id 가 없으면 경고를 남기고 빈 스펙을 반환합니다. */
        AbilityEffectSpec makeOutgoingSpecByID( const hashed_string& effectID, int32 level = 1 ) const;
        /**
         * @brief 스펙을 이 오브젝트에 겁니다(언리얼 `ApplyGameplayEffectSpecToSelf`).
         * @return 걸렸으면 유효한 핸들(즉시 이펙트도 포함). 대상 태그 조건에 막혔거나 스펙이 비었으면 무효 핸들입니다.
         * @details 다른 오브젝트의 틱 안에서 부르지 마십시오. 그 경우에는 적용을 틱 직후로 미루는 `applyEffectSpecToTarget` 을 씁니다.
         */
        ActiveEffectHandle applyEffectSpecToSelf( const AbilityEffectSpec& spec );
        /**
         * @brief 스펙을 @p pTarget 에 겁니다. 틱 중이고 @p pTarget 이 지금 틱하는 오브젝트가 아니면 적용을 틱 직후로 미루고 무효 핸들을 반환합니다.
         * @details 미룬 적용은 대상을 핸들로 다시 찾기 때문에, 그 사이에 대상이 사라져도 안전합니다.
         *          대상은 const 로 받는다 — 틱에서 읽기 매니저로 찾은 대상을 그대로 넘기고, 쓰기는 쓸 수 있는 때(`canMutateNow`)나 틱 뒤에만 한다.
         */
        ActiveEffectHandle applyEffectSpecToTarget( const AbilityEffectSpec& spec, const AbilitySystemComponent* pTarget );
        /**
         * @brief 스펙을 오브젝트 @p target 의 어빌리티 시스템에 겁니다 — 대상의 컴포넌트를 틱 안에서 찾지 않는 길입니다.
         * @details 병렬 틱 안에서 남의 컴포넌트를 찾으면 검사 구성에서 멈춘다(`GameObject::assertParallelTickRead`). 그래서 대상은 핸들로 받고, 찾기와 적용은
         *          틱 밖이면 바로, 틱 중이면 틱 직후 게임 스레드에서 한다(`executeOrDeferPostTickOnScene`). 핸들은 돌려주지 않는다(미룬 적용과 같은 계약).
         *          대상이 사라졌거나 어빌리티 시스템이 없으면 걸지 않는다(언리얼 GAS 도 조용히 넘긴다).
         */
        void applyEffectSpecToTarget( const AbilityEffectSpec& spec, GameObjectHandle target );
        /** @brief 카탈로그의 이펙트 id 로 스펙을 만들어 자기에게 겁니다. 시작 이펙트와 디버그에 씁니다. */
        ActiveEffectHandle applyEffectToSelf( const hashed_string& effectID, int32 level = 1 );
        /**
         * @brief 적용된 이펙트를 지웁니다. @p stacksToRemove 가 0 이하이면 통째로 지우고, 아니면 그만큼 스택을 줄입니다. 스택이 0 이 되면 이펙트를 지웁니다.
         * @return 무엇이든 바뀌었으면 true 입니다.
         */
        [[nodiscard]] bool removeActiveEffect( ActiveEffectHandle handle, int32 stacksToRemove = kAllStacks );
        /** @brief 에셋 태그나 부여 태그가 @p tags 와 일치하는 이펙트를 모두 지우고, 지운 수를 반환합니다. 정화와 디스펠에 씁니다. */
        int32 removeActiveEffectsWithTags( const TagContainer& tags );
        /**
         * @brief 건 길이 @p sourceName 인 이펙트를 모두 지웁니다(효과 영역 이탈 · 상호작용 취소). 지운 수입니다.
         * @details 핸들을 들지 않고 건 길로 지우는 까닭: 영역의 적용은 틱 중이면 미뤄져 핸들을 돌려받지 못하고, 같은 대상이 다시 들어오면 스택 정책이 핸들을 합친다 —
         *          건 길이 곧 그 효과의 주인이다.
         */
        int32 removeActiveEffectsFromSource( const hashed_string& sourceName );
        /** @brief 정의 id 가 @p effectID 인 활성 이펙트(`ActiveEffectContainer::findByID`)의 스택 수입니다. 걸려 있지 않으면 0 입니다. */
        FUNCTION( Watch = "Ability.StackCount", Tooltip = "Stacks of the active effect whose definition id is key on the target (0 when not applied)" )
        int32 countEffectStacks( const hashed_string& effectID ) const { return _effects.getStackCount( _effects.findByID( effectID ) ); }
        /**
         * @brief 스펙을 지금 적용해도 어떤 어트리뷰트도 0 아래로 내려가지 않으면 true 입니다. 비용 검사에 씁니다(언리얼의 `CanApplyAttributeModifiers` 에 해당).
         * @details `Add` 모디파이어만 검사합니다. 없는 어트리뷰트를 깎는 비용은 지불할 수 없으므로 false 입니다.
         */
        bool canApplyAttributeModifiers( const AbilityEffectSpec& spec ) const;

        // --------------------------------------------------------------------------
        // 5) 어빌리티
        // --------------------------------------------------------------------------
        /**
         * @brief 배운 어빌리티입니다(스킬 · 아이템 · 대화). 이펙트가 준 것 말고 이미 가졌으면 레벨만 맞추고, 없으면 주고 배운 것으로 표시합니다.
         * @details 배운 어빌리티는 상태 스냅샷에 실려 불러온 뒤에도 남습니다(어빌리티 세트가 주는 것은 세트가 다시 준다). 카탈로그에 없으면 무효 핸들입니다.
         */
        AbilitySpecHandle learnAbility( const hashed_string& abilityID, int32 level = 1 );
        /** @brief `learnAbility` 로 배운 어빌리티를 잊습니다. 배운 것이 아니면(세트 · 코드 · 이펙트가 준 것) false 입니다. */
        bool removeLearnedAbility( const hashed_string& abilityID );
        /** @brief 부여한 어빌리티의 레벨을 바꿉니다(1 이상). 그 어빌리티가 자기에게 건 지속 · 무한 이펙트도 같은 레벨로 다시 계산합니다. 없으면 false 입니다. */
        bool setAbilityLevel( AbilitySpecHandle handle, int32 level );
        /**
         * @brief 걸려 있는 지속 · 무한 이펙트의 레벨을 바꿉니다(1 이상). 레벨 표 · 레벨당 값(`ScalableFloat`) 모디파이어만 다시 계산합니다 — 걸 때 잡은 값(AttributeBased · SetByCaller)과 남은 시간은 그대로입니다.
         * @details 뗐다 다시 걸지 않으므로 최대 체력 버프의 레벨을 올려도 체력이 잘리지 않습니다. 이 이펙트가 준 어빌리티의 레벨도 따라갑니다.
         * @return 그런 이펙트가 없거나 레벨이 1 미만이면 false 입니다.
         */
        bool setActiveEffectLevel( ActiveEffectHandle handle, int32 level );
        /** @brief 조건을 검사한 뒤 발동합니다. 실패한 이유는 반환값에 담습니다. */
        AbilityActivationResult tryActivateAbility( AbilitySpecHandle handle, const AbilityEventData* pTriggerEvent = nullptr );
        /** @brief 발동할 수 있는지만 검사합니다. 상태를 바꾸지 않으므로 UI 버튼의 비활성 표시에 쓸 수 있습니다. */
        AbilityActivationResult canActivateAbility( AbilitySpecHandle handle, const AbilityEventData* pTriggerEvent = nullptr ) const;
        /** @brief 어빌리티 태그가 @p tags 와 일치하는 어빌리티를 모두 발동해 봅니다. 하나라도 발동했으면 true 입니다. */
        [[nodiscard]] bool tryActivateAbilitiesByTag( const TagContainer& tags );
        /** @brief 실행 중인 어빌리티를 모두 취소합니다. */
        void cancelAllAbilities();
        /** @brief 입력 @p inputID 가 눌렸을 때 부릅니다. 그 번호의 어빌리티가 실행 중이면 알리고, 아니면 발동을 시도합니다. */
        void abilityInputPressed( int32 inputID );
        /** @brief 입력 @p inputID 를 뗐을 때 부릅니다. */
        void abilityInputReleased( int32 inputID );

        // --------------------------------------------------------------------------
        // 6) 게임플레이 이벤트와 큐
        // --------------------------------------------------------------------------
        /**
         * @brief 게임플레이 이벤트를 이 오브젝트에 보냅니다(언리얼의 `HandleGameplayEvent` 에 해당). 트리거 태그가 일치하는 어빌리티가 발동하고, 구독자가 이벤트를 받습니다.
         * @return 이 이벤트로 발동한 어빌리티 수
         */
        int32 handleGameplayEvent( TagID eventTag, const AbilityEventData& payload );
        /**
         * @brief @p pTarget 에 게임플레이 이벤트를 보냅니다(언리얼의 `SendGameplayEventToActor` 에 해당). 틱 중이고 대상이 지금 틱하는 오브젝트가 아니면 틱 직후로 미룹니다.
         */
        static void sendGameplayEventToTarget( AbilitySystemComponent* pTarget, TagID eventTag, const AbilityEventData& payload );

        // --------------------------------------------------------------------------
        // 7) 표시 설정
        // --------------------------------------------------------------------------
        void                 setHealthAttributes( const hashed_string& health, const hashed_string& maxHealth );
        const hashed_string& getHealthAttribute() const { return _healthAttribute; }
        const hashed_string& getMaxHealthAttribute() const { return _maxHealthAttribute; }
        /** @brief 체력 원천의 읽기 값입니다. `_healthAttribute` 와 `_maxHealthAttribute` 의 current 를 읽고, 체력이 0 이하이면 쓰러진 것으로 봅니다. 체력 어트리뷰트가 없으면 `_bHasHealth` 가 SW_FALSE 입니다. */
        HealthReading getHealthReading() const;

    protected:
        void onRegister( GameObjectManager& manager ) override;
        void onUnregister( GameObjectManager& manager ) override;

    private:
        /** @brief 스코프가 끝날 때까지 활성 이펙트와 스펙 목록에서 원소를 빼지 않게 합니다. 제거 요청은 표시만 해 두고 스코프가 끝날 때 실제로 지웁니다. */
        class ScopedListLock
        {
        public:
            explicit ScopedListLock( AbilitySystemComponent& owner );
            ~ScopedListLock();
            ScopedListLock( const ScopedListLock& )            = delete;
            ScopedListLock& operator=( const ScopedListLock& ) = delete;

        private:
            AbilitySystemComponent& _owner;
        };

        // ---- 이펙트 ----
        /** @brief 이 컴포넌트에 @p spec 을 걸 수 있으면 `Applied`, 아니면 거부 까닭(필수 태그 없음 · 차단 태그 있음)입니다. */
        AbilityEffectLogType findApplicationRejection( const AbilityEffectSpec& spec ) const;
        /** @brief 모디파이어 하나의 크기를 계산합니다. 계산하지 못하면 false 입니다. */
        bool tryComputeModifierMagnitude( const AbilityEffectModifier& modifier, const AbilityEffectSpec& spec, float32& outMagnitude ) const;
        /** @brief 정의의 모디파이어마다 크기를 계산해 @p outListModifier 끝에 더합니다. 계산하지 못한 모디파이어는 뺀다. */
        void evaluateDefModifiers( const AbilityEffectSpec& spec, vector<EvaluatedModifier>& outListModifier ) const;
        /** @brief 스펙의 모디파이어와 실행 계산을 돌려, base 에 쓸 변경 목록을 만듭니다. 스택 하나에 해당하는 양입니다. */
        void evaluateExecutionModifiers( const AbilityEffectSpec& spec, int32 stackCount, vector<EvaluatedModifier>& outListModifier ) const;
        /** @brief 즉시 이펙트나 주기 이펙트를 한 번 실행합니다. base 를 바꾸고 세트의 훅과 큐를 부릅니다. */
        void executeSpec( const AbilityEffectSpec& spec, int32 stackCount );
        /** @brief base 에 변경 하나를 씁니다. 클램프, 집계, 훅 호출까지 처리합니다. */
        void applyModifierToBase( const EvaluatedModifier& modifier, float32 stackScale, const AbilityEffectSpec& spec );
        /** @brief 지속 이펙트나 무한 이펙트를 새로 걸거나 스택을 올립니다. */
        ActiveEffectHandle applyDurationSpec( const AbilityEffectSpec& spec );
        /** @brief 적용된 이펙트를 활성 목록에서 해제합니다. 태그, 집계, 큐, 알림을 함께 정리합니다. */
        void removeActiveEffectInternal( ActiveEffect& activeEffect, AbilityEffectLogType cause );
        /** @brief 막 지운 @p activeEffect 의 끝 효과(`<OnEnd>`) 가운데 @p cause 에 맞고 조건이 참인 것을 이 컴포넌트에 겁니다. 상태를 통째로 걷는 중이면 걸지 않습니다. */
        void applyEndEffects( const ActiveEffect& activeEffect, AbilityEffectLogType cause );
        /** @brief 주인을 주체로 @p condition 을 봅니다. 빈 식은 참입니다. `tag()` 는 주인의 어빌리티 태그를 보고, @p rollKey 가 다르면 `chance` 굴림이 다릅니다. */
        [[nodiscard]] bool isConditionMet( const ConditionExpr& condition, uint32 rollKey ) const;
        /** @brief 지우는 중이 아닌 걸린 이펙트 가운데 @p shouldRemove 가 true 인 것을 @p cause 로 지우고 그 수를 돌려줍니다. 잠근 채 처음 수만 돈다(알림이 목록을 늘려도 된다). */
        template <typename TPredicate>
        int32 removeActiveEffectsIf( AbilityEffectLogType cause, TPredicate shouldRemove )
        {
            const ScopedListLock lock{ *this };
            int32                removedCount = 0;
            _effects.forEach( [&]( ActiveEffect& activeEffect )
            {
                if ( shouldRemove( activeEffect ) == false )
                    return;
                removeActiveEffectInternal( activeEffect, cause );
                ++removedCount;
            } );
            return removedCount;
        }
        /**
         * @brief 걸린 이펙트가 대상에 주는 것(부여 태그 · 부여 어빌리티 · 모디파이어 집계)을 붙입니다. `removeActiveEffectGrants` 와 짝입니다.
         * @details 걸 때 · 해제할 때 · 걸린 동안의 태그 조건이 바뀔 때가 모두 이 짝 하나를 지나므로, 주는 것이 하나 늘어도 빠뜨릴 곳이 없습니다.
         */
        void addActiveEffectGrants( ActiveEffect& activeEffect );
        /** @brief `addActiveEffectGrants` 가 붙인 것을 뗍니다. */
        void removeActiveEffectGrants( ActiveEffect& activeEffect );
        /** @brief @p activeEffect 의 모디파이어가 바꾸는 어트리뷰트를 다시 집계합니다(스택 수 · 붙임 · 뗌이 바뀐 뒤). */
        void computeModifiedAttributes( const ActiveEffect& activeEffect );
        /** @brief 걸린 동안의 태그 조건(`_ongoingRequiredTags`)을 지금 태그로 다시 보고, 멈춤 · 재개가 바뀐 이펙트를 떼고 붙입니다. */
        void refreshOngoingTagRequirements();
        /** @brief 가진 태그가 생기거나 사라질 때 부릅니다(`_ownedTagCounts` 구독). 걸린 동안의 조건을 다시 보고, 생긴 태그로 발동하는 어빌리티를 발동합니다. */
        void onOwnedTagChanged( TagID tag, int32 newCount );
        /**
         * @brief 모듈 @p moduleName 을 내리기 전에 그 모듈 타입(`getTypeInfo` 의 모듈 이름)의 어빌리티 · 어트리뷰트 세트와, 그 모듈의 실행 계산을 쓰는 이펙트를 놓습니다.
         * @details 모듈 내림 알림(`ModulePhase::Unloading`, 등록된 동안 구독)이 부른다. 모듈을 다시 올리면 `_abilitySetID` 가 어빌리티를 다시 준다.
         *          게임이 건 델리게이트는 게임이 든 구독이 게임과 함께 푼다.
         */
        void onModuleUnloading( string_view moduleName );
        /** @brief 적용된 이펙트들의 지속 시간과 주기를 @p deltaTime 만큼 진행합니다. */
        void updateActiveEffects( float32 deltaTime );
        /** @brief 이펙트 하나의 큐를 내보냅니다. @p effect 는 걸려 있는 이펙트의 핸들입니다(실행 큐는 풀릴 때가 없어 무효 핸들). */
        void dispatchCues( const AbilityEffectSpec& spec, ActiveEffectHandle effect, AbilityCuePhase phase, float32 magnitude );
        /** @brief 카탈로그의 큐 정의(`<AbilityCue>`)가 있으면 그 연출을 틱 뒤에 냅니다. 풀림이면 @p effect 가 낸 연출을 멈춥니다. 클라이언트 코드가 없는 빌드에서는 아무것도 하지 않습니다. */
        void playCueDef( TagID cueTag, ActiveEffectHandle effect, AbilityCuePhase phase ) const;
        /** @brief 지우라고 표시된 이펙트와 스펙을 실제로 지웁니다. 잠금이 풀렸을 때만 실행합니다. */
        void compactPendingRemovals();
        /** @brief 시간으로 움직일 것(지우는 중이 아닌 기간 · 주기 이펙트, 켜진 어빌리티)이 있으면 true 입니다. */
        bool needsTick() const;
        /** @brief 주 틱을 `needsTick` 에 맞춥니다. 이펙트를 더하고 빼는 곳 · 어빌리티가 켜지고 끝나는 곳에서만 부릅니다(언리얼 GAS 의 이펙트 컨테이너가 타이머를 거는 자리). */
        void refreshTickEnabled();

        // ---- 어트리뷰트 ----
        /** @brief 어트리뷰트 하나의 current 를 base 와 적용된 이펙트로 다시 집계하고, 바뀌었으면 알립니다. 상태를 적용하는 동안(`_bRestoringState`)에는 미룹니다. */
        void computeAttribute( const hashed_string& name );
        /** @brief current 가 바뀐 것을 알립니다. 세트의 훅, 델리게이트, 체력 UI 순서로 알립니다. */
        void notifyAttributeChanged( AttributeSet& attributeSet, const hashed_string& name, float32 oldValue, float32 newValue );

        // ---- 태그 ----
        /** @brief 어빌리티 태그 중 하나라도 막혀 있으면 true 입니다. */
        bool isAbilityBlocked( const TagContainer& abilityTags ) const;

        // ---- 어빌리티 ----
        /** @brief 발동이 확정된 어빌리티의 시작을 처리합니다. 태그, 취소, 막기, 알림이 해당합니다. */
        void handleAbilityActivated( Ability& ability );
        /** @brief 어빌리티가 끝났을 때를 처리합니다. 태그, 막기 해제, 알림이 해당합니다. */
        void handleAbilityEnded( Ability& ability, bool bWasCancelled );
        /** @brief 실행 중인 어빌리티들을 틱합니다. */
        void updateActiveAbilities( GameSeconds frameTime );
        /** @brief 제거할 스펙을 정리합니다. 취소하고 `onRemoved` 를 부른 뒤 제거 표시를 합니다. */
        void retireAbilitySpec( AbilitySpec& spec );

        // ---- 저장 ----
        /** @brief 지금 상태를 @p outState 에 모읍니다. 이펙트 밖 태그는 가진 태그에서 걸린 이펙트와 실행 중 어빌리티가 준 몫을 뺀 것입니다(다시 건 이펙트 · 다시 세운 발동이 붙인다). 실행 중 어빌리티의 발동을 쓰지 못하면 false 입니다(`outState` 는 버린다). */
        [[nodiscard]] bool captureSaveState( AbilitySaveState& outState ) const;
        /**
         * @brief 읽은 상태를 적용합니다. 세트에 없는 어트리뷰트나 카탈로그에 없는 이펙트가 있으면 알리고 아무것도 바꾸지 않은 채 false 입니다.
         * @details 훅을 끈 채 base · 이펙트 · 태그를 모두 쓴 뒤 한 번에 클램프한다. 하나씩 쓰면 체력이 그 순간의 최대 체력(기본값)으로 잘린다(180/200 → 100/200).
         */
        [[nodiscard]] bool applySaveState( const AbilitySaveState& state );

        // ---- 스레드와 연결된 UI ----
        /**
         * @brief 이 컴포넌트를 지금 바꿔도 되면 true 입니다. 틱 중이고 지금 틱하는 오브젝트가 주인이 아니면 false 입니다.
         *        다른 워커가 이 오브젝트를 틱하고 있을 수 있기 때문입니다.
         */
        bool canMutateNow() const;
        /** @brief 깎인 체력 @p amount 를 피해 숫자로 띄웁니다. 틱 중이면 틱 직후에 띄웁니다. */
        void spawnDamageNumber( float32 amount );
        /** @brief base 를 쓰기 직전에 부릅니다. @p name 이 체력이고 무적이면 내려가는 @p inoutNewBase 를 @p oldBase 로 되돌립니다(`getInvulnerableTag`). */
        void guardHealthBaseChange( const hashed_string& name, float32 oldBase, float32& inoutNewBase );
        /** @brief 쓸 클래스 레지스트리입니다. 정해 둔 것이 없으면 게임 서비스를 쓰고, 그것도 없으면 nullptr 입니다. */
        const AbilityClassRegistry* findClassRegistry() const;
        /** @brief 이 오브젝트를 이펙트의 시전자로 하는 컨텍스트를 만듭니다. */
        AbilityEffectContext makeEffectContext() const;
        /** @brief 카탈로그의 어빌리티 id 로 만들어 줍니다. id 가 없으면 경고를 남기고 무효 핸들을 반환합니다. */
        AbilitySpecHandle giveAbilityByID( const hashed_string& abilityID, int32 level = 1, int32 inputID = AbilitySpecHandle::kNoInputID );
        /** @brief 모든 어빌리티를 제거합니다. */
        void clearAllAbilities();
        /** @brief 시간을 @p deltaTime 만큼 진행합니다. 주기 이펙트 실행, 지속 이펙트 만료, 어빌리티와 작업의 틱을 처리합니다. 0 이하이면 아무것도 하지 않습니다. */
        FUNCTION( TestCallable )
        void advanceTime( GameSeconds frameTime );
        /** @brief 어트리뷰트 세트를 붙입니다. 다른 세트와 이름이 겹치는 어트리뷰트는 먼저 붙은 쪽이 우선하고, 경고를 남깁니다. 값이 빠진 세트면 오류를 남기고 nullptr 입니다. */
        FUNCTION( TestCallable )
        AttributeSet* addAttributeSet( unique_ptr<AttributeSet> pAttributeSet );
        /**
         * @brief 무적 태그("State.Invulnerable")입니다. 주인이 이 태그를 가진 동안 체력 어트리뷰트의 base 는 내려가지 않습니다.
         * @details 막는 곳은 base 를 쓰는 두 경로(이펙트 모디파이어 `applyModifierToBase`, 직접 쓰기 `setAttributeBaseValue`)가 함께 지나는
         *          `guardHealthBaseChange` 하나다. `IncomingDamage` 같은 메타 어트리뷰트도 끝내 `setAttributeBaseValue` 로 체력을 쓰므로 함께 막힌다.
         *          이펙트가 부여 태그로 주면 무적 시간(구르기 · 부활 직후)이고, 치트(`cheat.god`)는 이펙트 없는 태그로 단다(언리얼 Lyra 의
         *          `Cheat.GodMode`, `Gameplay.DamageImmunity` 에 해당한다).
         */
        FUNCTION( TestCallable )
        static TagID getInvulnerableTag();
        /**
         * @brief 어빌리티를 줍니다(언리얼 `GiveAbility`). 설정에 `_bActivateOnGranted` 가 있으면 바로 발동을 시도합니다.
         * @param inputID `abilityInputPressed` 로 발동할 번호(`AbilitySpecHandle::kNoInputID` 면 입력 없음)
         */
        FUNCTION( TestCallable )
        AbilitySpecHandle giveAbility( unique_ptr<Ability>&& pAbility, int32 level = 1, int32 inputID = AbilitySpecHandle::kNoInputID );
        /** @brief 어빌리티를 제거합니다. 실행 중이면 취소한 뒤 제거합니다. */
        FUNCTION( TestCallable )
        bool clearAbility( AbilitySpecHandle handle );
        /** @brief 어빌리티 태그가 @p tags 와 일치하는 실행 중 어빌리티를 취소합니다. @p pIgnore 는 취소하지 않습니다. */
        FUNCTION( TestCallable )
        void cancelAbilitiesWithTags( const TagContainer& tags, const Ability* pIgnore = nullptr );

    private:
        // ---- 런타임 상태(`serializeState` 가 싣는다 — 구독 · 델리게이트 · 기록은 싣지 않는다) ----
        PROPERTY( NoSave )
        EventPublisher _events; ///< 어빌리티의 작업이 구독을 들고 있어 어빌리티보다 늦게 사라지도록 앞에 둔다
        PROPERTY( CustomSave )
        AttributeSetContainer _attributes;
        PROPERTY( CustomSave )
        ActiveEffectContainer _effects;
        PROPERTY( CustomSave )
        AbilitySpecContainer _abilities;
        PROPERTY( CustomSave )
        TagCountContainer _ownedTagCounts;
        Subscription      _ownedTagSubscription;        ///< `_ownedTagCounts` 의 변화를 자기가 듣는 구독(`onOwnedTagChanged`)
        Subscription      _moduleUnloadingSubscription; ///< 등록된 동안 모듈 내림을 듣는 구독(`onModuleUnloading`)
        PROPERTY( NoSave )
        TagCountContainer           _blockedAbilityTagCounts; ///< `_blockAbilitiesWithTags` 가 막은 어빌리티 태그(알림 없이 센다)
        const AbilityCatalog*       _pCatalog;
        const AbilityClassRegistry* _pClassRegistry;
        PROPERTY( NoSave )
        IDAllocator<uint64> _handleIDAllocator;
        PROPERTY( NoSave )
        EffectLog _effectLog;
        PROPERTY( NoSave )
        uint32 _listLockDepth;
        PROPERTY( NoSave )
        uint32 _blockedHealthDecreaseCount; ///< 무적이 체력 내림을 막은 횟수(`guardHealthBaseChange`) — `executeSpec` 이 앞뒤를 견줘 막힌 피격의 즉시 큐를 거른다
        PROPERTY( CustomSave )
        float32                     _time;
        const AbilityEffectContext* _pExecutingContext; ///< 지금 적용 중인 즉시 이펙트의 컨텍스트(`executeSpec` 안만). 체력이 0 에 닿으면 그 맞힌 자리로 치명 신호를 낸다
        PROPERTY( NoSave )
        vector<EvaluatedModifier> _listModifierScratch; ///< `executeSpec` 가 빌려 쓰는 평가 목록(용량 재사용). 안에서 다시 들어오면 비어 있어 안쪽이 새 목록을 만든다
        PROPERTY( NoSave )
        GameSeconds _pendingCatchUp{}; ///< 플레이 시작 전에 받은 따라잡을 시간 — 들고 있는 상태를 연 뒤에 흘린다
        PROPERTY( NoSave )
        uint8 _bHasPendingRemoval;
        PROPERTY( NoSave )
        uint8 _bRefreshingOngoingTags; ///< `refreshOngoingTagRequirements` 안이다 — 그 안에서 바뀐 태그로 다시 들어가지 않는다
        PROPERTY( NoSave )
        uint8 _bRestoringState; ///< `applySaveState` 안이다 — 집계 · 태그 반응 · 피해 숫자를 미룬다
        PROPERTY( NoSave )
        uint8 _bDiscardingState; ///< 리셋 · 소멸로 상태를 통째로 걷는 중이다 — 끝 효과를 걸지 않는다
        PROPERTY( NoSave )
        uint32 _activationAttemptCount; ///< 발동을 시도한 횟수. 발동 조건의 `chance` 를 시도마다 새로 굴린다
        PROPERTY( NoSave )
        uint8 _bWantsTick; ///< 마지막으로 요청한 주 틱 — 틱 중 요청은 미뤄져 `canEverTick` 이 늦게 바뀌므로 요청 값과 견준다
        PROPERTY( CustomSave )
        DeferredStateRestore _restore; ///< 플레이 시작 전에 받은 상태

        // ---- 저장되는 설정 ----
        PROPERTY( Category = "Ability System", DisplayName = "Ability Set", Tooltip = "Ability set id in the AbilityCatalog, granted on begin play" )
        CatalogKey<AbilitySetDef> _abilitySetID{};
        PROPERTY( Category = "Ability System", DisplayName = "Health Attribute", Tooltip = "Attribute that drives the health bar and damage numbers" )
        hashed_string _healthAttribute;
        PROPERTY( Category = "Ability System", DisplayName = "Max Health Attribute", Tooltip = "Attribute used as the health bar maximum" )
        hashed_string _maxHealthAttribute;
        PROPERTY( Category = "Feedback", DisplayName = "Damage Number Offset", Tooltip = "Where damage numbers appear, relative to the owner", Units = m, Meta = "Shape=Point, ShapeAxes=World" )
        float3 _damageNumberOffset{ 0.0f, 0.6f, 0.0f };
        PROPERTY( Category = "Feedback", DisplayName = "Show Damage Numbers", Tooltip = "Spawn a floating number whenever health goes down" )
        uint8 _bShowDamageNumbers : 1;
        PROPERTY( Category = "Ability System", DisplayName = "Time Catch Up", Tooltip = "Effects and cooldowns keep running while the object is streamed out (applied when it comes back)" )
        uint8 _bTimeCatchUp : 1;
        PROPERTY( NoSave )
        uint8 _bManualTime; ///< `setManualTime` — 틱을 늘 끈다

    private:
        PROPERTY( Interface = ITimeCatchUp )
        TimeCatchUpPort<AbilitySystemComponent> _catchUpPort{ *this };
        PROPERTY( Interface = IHealthSource )
        HealthSourcePort<AbilitySystemComponent> _healthSourcePort{ *this };
        PROPERTY( Interface = IHittable )
        HitReceiverPort<AbilitySystemComponent> _hitReceiverPort{ *this };
        PROPERTY( Interface = IMovementConstraintSource )
        MovementConstraintPort<AbilitySystemComponent> _movementConstraintPort{ *this };
    };
} // namespace sw
