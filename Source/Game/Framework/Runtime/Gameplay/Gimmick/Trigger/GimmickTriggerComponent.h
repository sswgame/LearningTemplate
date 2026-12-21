/**
 * @file GimmickTriggerComponent.h
 * @brief 기믹 트리거가 읽는 오브젝트 쪽 상태입니다. 겹친 것(인원, 무게), 받은 피해, 쓰인 횟수, 바깥이 넣는 신호를 담습니다.
 * @details 회로(`GimmickComponent`)의 트리거 노드(Volume, PressurePlate, Damage, Interaction, Signal)가 대상 오브젝트의 이 컴포넌트를 읽는다.
 *          겹침은 엔진의 겹침 사건(`GameObjectEvents::_overlapBegin` · `_overlapEnd`)을 구독해 받으므로, 2D 콜라이더(`BoxCollider2DComponent`)와 3D 물리(트리거 이벤트가 같은 사건으로 올 때)
 *          모두 그대로 동작한다. 이 컴포넌트는 차원을 구분하지 않는다. 같은 오브젝트에 트리거 콜라이더를 둔다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Concurrency/atomic.h"
#include "Core/Container/vector.h"
#include "Core/Delegate/Subscription.h"

#include "Engine/Object/Component/Component.h"
#include "Engine/Object/Component/TagContainer.h"

#include "Game/Framework/Runtime/Base/Trigger/IOverlapOccupantSource.h"

#include "Foundation/Object/GameObjectHandle.h"
#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class OccupantIndex;

    /**
     * @class TriggerWeightOverrideComponent
     * @brief 눌림판이 측정하는 무게입니다. 데이터로 덮어쓸 때 씁니다. 없으면 강체(`RigidBodyComponent`, `RigidBody2DComponent`)의 질량을 쓰고, 그것도 없으면 트리거의 기본 무게를 씁니다.
     */
    REFLECT( Category = "Gimmick", DisplayName = "Gimmick Weight", Tooltip = "Weight a pressure plate measures for this object" )
    class SW_GAME_API TriggerWeightOverrideComponent : public Component
    {
    public:
        REFLECT_BODY();

        TriggerWeightOverrideComponent()           = default;
        ~TriggerWeightOverrideComponent() override = default;

        float32 getWeight() const { return _weight; }
        void    setWeight( float32 weight ) { _weight = weight; }

    private:
        PROPERTY( Category = "Gimmick", DisplayName = "Weight", Min = 0.0, Units = kg )
        float32 _weight{ 1.0f };
    };
} // namespace sw

namespace sw
{
    /**
     * @brief 트리거에서 한 번 읽은 충격 몫입니다. 회로 틱이 `peekDamage` · `peekUses` 로 읽고(남의 오브젝트라 틱에서는 쓰지 않는다)
     *        틱 뒤에 `acknowledgeDamage` · `acknowledgeUses` 로 그만큼만 비운다 — 그 사이 들어온 충격은 다음 틱에 남는다.
     */
    struct GimmickTriggerImpulse
    {
        float32 _amount{ 0.0f };      ///< 회로가 받는 값(쌓인 몫 + 새로 완료된 상호작용 수)
        float32 _pending{ 0.0f };     ///< 읽을 때 쌓여 있던 몫
        uint32  _completedCount{ 0 }; ///< 읽을 때의 `InteractableComponent::getCompletedCount`(사용만)
    };
} // namespace sw

namespace sw
{
    /**
     * @class GimmickTriggerComponent
     * @brief 겹친 오브젝트 목록(태그로 거름), 쌓이는 충격(피해, 사용), 신호 하나를 담습니다. 틱하지 않습니다.
     * @details 겹침 목록은 게임 스레드의 겹침 사건이 바꾸고, 회로는 다음 틱에 읽는다. 피해, 사용, 신호는 아무 스레드(병렬 틱)에서 넣어도 되도록
     *          원자 값으로 두었고, 회로의 스텝이 소비한다(`peekDamage` · `peekUses` 로 읽고 틱 뒤에 비운다). 겹침 목록은 PROPERTY 이므로 핫 리로드와 플레이 복원을 거쳐도 유지된다.
     */
    REFLECT( Category = "Gimmick", DisplayName = "Gimmick Trigger", Tooltip = "Occupants, damage, uses and a signal that gimmick triggers read" )
    class SW_GAME_API GimmickTriggerComponent : public Component
    {
    public:
        REFLECT_BODY();
        SW_REGISTERED_COMPONENT( GimmickTriggerComponent );
        REFLECT_INTERFACE( IOverlapOccupantSource, _occupantSourcePort );

        /**
         * @brief 병렬 틱 중 남(회로)이 읽어도 됩니다 — 겹침 목록은 게임 스레드의 겹침 사건만 바꾸고, 충격 · 신호는 원자 값입니다.
         * @details 단 `computeOccupantWeight` 는 겹친 오브젝트(남)의 컴포넌트를 읽으므로 틱 밖에서만 부른다 — 회로는 틱 뒤에 받은 사본을 쓴다.
         */
        static constexpr bool kTickReadSafe = true;

        GimmickTriggerComponent();
        ~GimmickTriggerComponent() override = default;

        /** @brief 이미 든 겹친 것 목록(저장된 PROPERTY)을 겹침 색인(`OccupantIndex`)에 넣습니다. 복원 · 핫 리로드는 겹침 사건을 다시 내지 않는다. */
        void onBeginPlay() override;
        /** @brief 겹친 것들을 색인에서 뺍니다. 목록은 남아 다음 `onBeginPlay` 가 다시 넣는다. */
        void onEndPlay() override;

        /** @brief 겹친 것으로 인정할 오브젝트인지 판정합니다. 필요한 태그를 모두 가지고 있으면 true 이고, 필요한 태그가 없으면 모든 오브젝트를 인정합니다. */
        bool canAcceptOccupant( const GameObject& object ) const;
        /** @brief 바깥(테스트나 게임 규칙)이 겹친 것을 직접 추가하거나 뺍니다. 겹침 사건과 같은 목록 · 겹침 색인을 씁니다(`_listOccupant` 를 바꾸는 유일한 길). */
        void addOccupant( const GameObject& object );
        void removeOccupant( GameObjectHandle handle );

        int32 getOccupantCount() const { return static_cast<int32>( _listOccupant.size() ); }
        /** @brief 겹친 것들의 무게 합입니다. `TriggerWeightOverrideComponent`, 강체 질량, 기본 무게 순으로 찾아서 씁니다. 사라진 것은 세지 않습니다. */
        FUNCTION( Watch = "Gimmick.OccupantWeight", Tooltip = "Weight of what overlaps the target's gimmick trigger (kg, the pressure plate's reading)" )
        float32                         computeOccupantWeight() const;
        const vector<GameObjectHandle>& getOccupants() const { return _listOccupant; }

        /** @brief 피해를 받습니다. 아무 스레드에서 불러도 됩니다. 다음 회로 스텝의 Damage 트리거가 소비합니다. */
        void applyDamage( float32 amount );
        /** @brief 쓰였음을 알립니다. 상호작용이 완료되면 부르며 아무 스레드에서 불러도 됩니다. 다음 스텝의 Interaction 트리거가 소비합니다. */
        void notifyUsed();
        /** @brief 신호 값을 정합니다. 원소 상태나 게임 규칙이 넣는 수준이며, Signal 트리거가 읽습니다. */
        void    setSignal( float32 value ) { _signal.store( value, std::memory_order_relaxed ); }
        float32 getSignal() const { return _signal.load( std::memory_order_relaxed ); }

        /** @brief 쌓인 피해를 꺼내고 비웁니다. */
        float32 consumeDamage();
        /** @brief 쌓인 피해를 비우지 않고 읽습니다(`GimmickTriggerImpulse`). */
        GimmickTriggerImpulse peekDamage() const;
        /** @brief 쌓인 사용 횟수를 비우지 않고 읽습니다. `notifyUsed` 로 쌓인 것과, 같은 오브젝트의 `InteractableComponent` 가 지난번 이후 완료한 수를 더한 값입니다. */
        GimmickTriggerImpulse peekUses() const;
        /** @brief @p read 로 읽은 피해만큼 비웁니다(읽은 뒤 들어온 것은 남는다). */
        void acknowledgeDamage( const GimmickTriggerImpulse& read );
        /** @brief @p read 로 읽은 사용 횟수만큼 비웁니다(읽은 뒤 들어온 것은 남는다). */
        void acknowledgeUses( const GimmickTriggerImpulse& read );

    protected:
        void onRegister( GameObjectManager& manager ) override;
        void onUnregister( GameObjectManager& manager ) override;

    private:
        /** @brief 겹치기 시작한 것(`GameObjectEvents::_overlapBegin`)을 거름에 맞으면 겹친 것 목록에 넣습니다. */
        void handleOverlapBegin( const OverlapInfo& overlap );
        /** @brief 겹침이 끝난 것(`GameObjectEvents::_overlapEnd`)을 목록에서 뺍니다. 몸과 트리거를 함께 세면 둘 다 나가야 뺍니다. 상대가 사라졌으면 살아 있지 않은 핸들을 모두 뺍니다. */
        void handleOverlapEnd( const OverlapInfo& overlap );

        /** @brief 겹침 색인입니다(등록된 동안 있다). `_listOccupant` 는 `addOccupant` · `removeOccupant` 로만 바꿔 색인과 같이 간다. */
        OccupantIndex* findOccupantIndex() const;

    private:
        OverlapOccupantSourcePort<GimmickTriggerComponent> _occupantSourcePort;       ///< `REFLECT_INTERFACE` 포트(겹친 것 목록을 오르기 구역처럼 기믹을 모르는 쪽에 낸다)
        GameObjectHandle                                   _indexSource{};            ///< 색인에 적는 이 원천의 오브젝트 핸들(`onRegister` 가 받는다 — `onUnregister` 때는 소유자가 이미 끊겼을 수 있다)
        Subscription                                       _overlapBeginSubscription; ///< 겹침 진입 구독(`handleOverlapBegin`)
        Subscription                                       _overlapEndSubscription;   ///< 겹침 이탈 구독(`handleOverlapEnd`)
        PROPERTY( Category = "Trigger", DisplayName = "Required Tags", Tooltip = "Only objects with all of these tags count; empty counts everything" )
        TagContainer _requiredTags{};
        PROPERTY( Category = "Trigger", DisplayName = "Occupants", Tooltip = "Objects overlapping now (runtime)" )
        vector<GameObjectHandle> _listOccupant{};
        PROPERTY( Category = "Trigger", DisplayName = "Body Occupants", Tooltip = "Objects whose body overlaps now (runtime)" )
        vector<GameObjectHandle> _listBodyOccupant{};
        PROPERTY( Category = "Trigger", DisplayName = "Trigger Occupants", Tooltip = "Objects whose trigger overlaps now, counted with Count Triggers (runtime)" )
        vector<GameObjectHandle> _listTriggerOccupant{};
        PROPERTY( Category = "Trigger", DisplayName = "Default Weight", Min = 0.0, Tooltip = "Weight of an occupant without a TriggerWeightOverrideComponent", Units = kg )
        float32 _defaultWeight{ 1.0f };
        PROPERTY( Category = "Trigger", DisplayName = "Count Triggers", Tooltip = "Also count the other object's trigger colliders" )
        uint8 _bCountTriggers : 1;

        PROPERTY( Transient )
        atomic<float32> _pendingDamage;
        PROPERTY( Transient )
        atomic<float32> _pendingUse;
        PROPERTY( Transient )
        atomic<uint32> _seenCompletedCount; ///< 지난번에 읽은 `InteractableComponent::getCompletedCount` 값
        PROPERTY( Transient )
        atomic<float32> _signal;
    };
} // namespace sw
