#include "pch.h"

#include "Core/Base/TypeAliases.h"
#include "Core/Container/vector.h"
#include "Core/Math/MathUtil.h"
#include "Core/Math/OrientationUtil.h"
#include "Core/Time/Duration.h"

#include "Engine/Base/FormatDesc.h"
#include "Engine/Data/Serialization/Serializer/StateIO.h"
#include "Engine/World/Object/Component/ComponentStateCodec.h"
#include "Engine/World/Object/Component/SceneComponent.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"

#include "Game/Framework/Runtime/Character/AI/AIPerception.h"
#include "Game/Framework/Runtime/Character/AI/AttackTicketComponent.h"
#include "Game/Framework/Runtime/Character/Combat/FlashReactionComponent.h"
#include "Game/Framework/Runtime/Character/Control/Controller/AIControllerComponent.h"
#include "Game/Framework/Runtime/Character/Control/Pawn/PawnComponent.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    /**
     * @class PerceptionAIControllerComponent
     * @brief 판단 차례마다 폰의 눈에서 다른 팀의 자극 원천(`AIStimulusSourceComponent` — 보이는 몸 · 낸 소리)을 감지해 블랙보드에 적습니다. 판단은 행동 트리 데이터입니다.
     * @details 블랙보드: `SeenPosition` · `SeenDistance`(지금 보이는 가장 가까운 대상), `AlertPosition`(보이지 않지만 기억하는 대상 중 가장 새로운 것 — 들린 소리, 놓친 대상), `SelfPosition`.
     *          보이는 대상에 차례표(`AttackTicketComponent`)가 있고 폰이 표를 구하는 몸(`AttackTicketSeekerComponent`)이면 `AttackTicket`(표를 쥐었는가)과, 표가 없을 때 `AttackWaitPosition`(바깥 고리의 자리)을 적는다.
     *          없는 것은 지운다(트리가 `hasBlackboard` 로 묻는다). 언리얼 `AAIController` + `UAIPerceptionComponent` + BT 서비스의 자리다.
     *          가림은 보지 않는다(격자 없는 씬) — 벽을 보는 게임은 자기 조종자가 격자를 넘긴다.
     */
    REFLECT( Category = "AI", DisplayName = "Perception AI Controller", Tooltip = "Senses sight and hearing from the scene's stimulus index into the blackboard; its behavior tree decides" )
    class PerceptionAIControllerComponent : public AIControllerComponent
    {
    private:
        static constexpr StateFormatDesc        kStateFormat{ "AIPC" };
        static constexpr BlackboardKey<float3>  kSelfPositionKey{ "SelfPosition" };
        static constexpr BlackboardKey<float3>  kSeenPositionKey{ "SeenPosition" };
        static constexpr BlackboardKey<float32> kSeenDistanceKey{ "SeenDistance" };
        static constexpr BlackboardKey<float3>  kAlertPositionKey{ "AlertPosition" };
        static constexpr BlackboardKey<bool>    kAttackTicketKey{ "AttackTicket" };
        static constexpr BlackboardKey<float3>  kAttackWaitPositionKey{ "AttackWaitPosition" };

    public:
        REFLECT_BODY();

        explicit PerceptionAIControllerComponent( GameObject& owner );
        ~PerceptionAIControllerComponent() override = default;

        /** @brief 바탕의 되돌림에 더해 기억한 대상을 비웁니다. */
        [[nodiscard]] SpawnStateReset resetToSpawnState() override;
        /** @brief 기억한 대상입니다. 판단의 상태(블랙보드 · 목적지 …)는 바탕의 코덱이 따로 싣는다. */
        SW_DECLARE_STATE_IO( StateReadMode::InPlace );
        AIControllerComponent::SenseView findSense() const override { return AIControllerComponent::SenseView{ &_perception, _eyeHeight }; }

    protected:
        void updateBlackboard( const ControlFrameContext& context, const PawnComponent& pawn ) override;

    private:
        /** @brief 보이는 대상 @p pSeen 의 차례표에 서고 결과를 블랙보드에 적습니다. 대상 · 차례표 · 표 구하는 몸이 없으면 그만둡니다. */
        void updateAttackTicket( const PawnComponent& pawn, const AIPerceivedTarget* pSeen, const float3& feet );

    private:
        PROPERTY( Category = "Perception", DisplayName = "Team", Min = 0, Max = 3, Tooltip = "Own team; stimuli of other teams are sensed" )
        uint8 _team{ 1 };
        PROPERTY( Category = "Perception", DisplayName = "Eye Height", Min = 0.0, Units = m )
        float32 _eyeHeight{ 1.6f };
        PROPERTY( Category = "Perception", DisplayName = "Senses" )
        AIPerceptionSettings _perceptionSettings{};

        PROPERTY( CustomSave )
        AIPerception _perception;
    };

    SW_COMPONENT_STATE_CODEC( PerceptionAIControllerComponent )

    PerceptionAIControllerComponent::PerceptionAIControllerComponent( GameObject& owner )
        : AIControllerComponent{ owner }
        , _perception{}
    {
        requireBehaviorTree();
        getBlackboard().declare( kSelfPositionKey, kSeenPositionKey, kSeenDistanceKey, kAlertPositionKey, kAttackTicketKey, kAttackWaitPositionKey );
    }

    SpawnStateReset PerceptionAIControllerComponent::resetToSpawnState()
    {
        _perception.clearAll();
        return AIControllerComponent::resetToSpawnState();
    }

    void PerceptionAIControllerComponent::serializeState( StateIO& io )
    {
        io.header( kStateFormat );
        io.valueAtomic( _perception );
        io.end();
        // 기억한 대상의 id 는 여기서 알린다(읽기는 옮기고 쓰기는 기록) — `AIPerception` 은 오브젝트가 아닌 번호(판의 플레이어)도 담는다.
        if ( io.isOk() )
            _perception.remapObjectIDs( io );
    }

    void PerceptionAIControllerComponent::updateBlackboard( const ControlFrameContext& context, const PawnComponent& pawn )
    {
        Blackboard&              blackboard = getBlackboard();
        const GameObjectManager* pManager   = pawn.findManager();
        const SceneComponent*    pRoot      = pawn.findOwnerScene();
        if ( pManager == nullptr || pRoot == nullptr )
            return;
        _perception.setSettings( _perceptionSettings ); // 감지마다 넣어 에디터에서 바꾼 값이 바로 듣는다

        const float3  feet = pRoot->getWorldPosition();
        const float3  eye{ feet._x, feet._y + _eyeHeight, feet._z };
        const float32 yaw     = pawn.getIntent()._controlYaw;
        const float3  forward = OrientationUtil::computeForward( yaw );
        FlashReactionComponent::applyTo( _perception, pawn.getOwner() );
        _perception.sense( *pManager, _team, eye, forward, nullptr, context._deltaTime.count() );

        blackboard.set( kSelfPositionKey, feet );
        const AIPerceivedTarget* const pSeen = _perception.findNearestSeen( eye );
        updateAttackTicket( pawn, pSeen, feet );
        if ( pSeen != nullptr )
        {
            blackboard.set( kSeenPositionKey, pSeen->_lastKnownPosition );
            blackboard.set( kSeenDistanceKey, float3::getHorizontalDistance( feet, pSeen->_lastKnownPosition ) );
        }
        else
        {
            blackboard.clearValue( kSeenPositionKey );
            blackboard.clearValue( kSeenDistanceKey );
        }
        const AIPerceivedTarget* pAlert = nullptr;
        for ( const AIPerceivedTarget& target : _perception.getTargets() )
        {
            const bool bLowerAge = pAlert == nullptr || target._age < pAlert->_age;
            if ( target._bSeen == SW_FALSE && bLowerAge )
                pAlert = &target;
        }
        if ( pAlert != nullptr )
            blackboard.set( kAlertPositionKey, float3{ pAlert->_lastKnownPosition._x, feet._y, pAlert->_lastKnownPosition._z } ); // 폰은 땅을 걷는다 — 높이는 폰의 것
        else
            blackboard.clearValue( kAlertPositionKey );
    }

    void PerceptionAIControllerComponent::updateAttackTicket( const PawnComponent& pawn, const AIPerceivedTarget* pSeen, const float3& feet )
    {
        Blackboard&                        blackboard = getBlackboard();
        AttackTicketSeekerComponent* const pSeeker    = pawn.getOwner().getComponent<AttackTicketSeekerComponent>();
        const GameObjectManager* const     pManager   = pawn.findManager();
        const GameObject*                  pTarget    = nullptr;
        if ( pSeen != nullptr && pManager != nullptr )
            pTarget = pManager->resolveGameObject( GameObjectHandle::fromValue( pSeen->_id ) );
        const AttackTicketComponent* pTickets = nullptr;
        if ( pSeeker != nullptr && pTarget != nullptr )
            pTickets = pTarget->getComponent<AttackTicketComponent>();
        if ( pSeeker != nullptr )
            pSeeker->engage( pTickets != nullptr ? pTarget->getHandle() : GameObjectHandle{} );

        if ( pTickets == nullptr )
        {
            blackboard.clearValue( kAttackTicketKey );
            blackboard.clearValue( kAttackWaitPositionKey );
            return;
        }
        blackboard.set( kAttackTicketKey, pSeeker->hasTicket() );
        if ( pSeeker->hasTicket() )
            blackboard.clearValue( kAttackWaitPositionKey );
        else
            blackboard.set( kAttackWaitPositionKey, pTickets->computeWaitPosition( feet ) );
    }
} // namespace sw

#include "PerceptionAIControllerComponent.cpp.gen.inl"
