#include "pch.h"

#include "Core/Base/TypeAliases.h"
#include "Core/Math/Math.h"

#include "Engine/World/Object/Component/Component.h"
#include "Engine/World/Object/Component/SceneComponent.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Object/GameObject/GameObjectManagerResolve.inl"
#include "Engine/World/Object/GameObject/Tick/TickContext.h"
#include "Engine/World/Physics/Component/RigidBodyComponent.h"

#include "Game/Framework/Runtime/Gameplay/Gimmick/Movement/TransformHistory.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    /** @brief 시간 능력이 지금 하는 일입니다. */
    ENUM()
    enum class TimeAbilityMode : uint8
    {
        Idle = 0,
        Frozen,
        Rewinding
    };

    /**
     * @class TimeAbilityComponent
     * @brief 같은 오브젝트의 3D 강체에 정지(`freeze` · `strike`)와 되돌리기(`recall`)를 겁니다.
     * @details 둘 다 강체를 키네마틱으로 바꿨다가 끝에 원래 종류로 되돌립니다. 정지 중에 `strike` 로 준 충격량은 풀릴 때 한 번에 듭니다(야생의 숨결 시간 정지).
     *          쓰는 곳은 `exec <name> freeze|strike|recall` 과 게임 코드입니다.
     *          shortcut: 되감기 기록과 정지 상태는 저장 · 복제하지 않는다. 온라인 판에 넣을 때 상태 칸으로 올린다.
     */
    REFLECT( Category = "Gimmick", DisplayName = "Time Ability", Tooltip = "Stasis (store impacts while frozen) and recall (rewind the path) on this rigid body" )
    class TimeAbilityComponent : public Component
    {
    public:
        REFLECT_BODY();
        SW_REGISTERED_COMPONENT( TimeAbilityComponent );

        explicit TimeAbilityComponent( GameObject& owner );
        ~TimeAbilityComponent() override = default;

        void onTick( TickContext& context ) override;

        /** @brief 동적 강체를 @p seconds 동안 멈춥니다. 이미 다른 일을 하거나 동적 강체가 아니면 false 입니다. 게임 스레드, 틱 밖. */
        FUNCTION( Category = "Time", Exec )
        bool freeze( float32 seconds );
        /** @brief 멈춘 강체에 충격량 @p impulse 를 모읍니다. 멈춘 상태가 아니면 false 입니다. */
        FUNCTION( Category = "Time", Exec )
        bool strike( const float3& impulse );
        /** @brief 지나온 길을 @p seconds 만큼 거슬러 갑니다. 기록이 없거나 다른 일을 하면 false 입니다. */
        FUNCTION( Category = "Time", Exec )
        bool recall( float32 seconds );

        FUNCTION( Watch = "TimeAbility.Mode", Tooltip = "idle, frozen or rewinding" )
        string describeMode() const;
        FUNCTION( Watch = "TimeAbility.Charge", Tooltip = "Stored impulse magnitude while frozen (N s)" )
        float32 getChargeMagnitude() const { return _charge.getMagnitude(); }

    private:
        [[nodiscard]] bool begin( TimeAbilityMode mode, float32 seconds );
        /** @brief 틱 뒤 게임 스레드에서 @p seconds 를 흘립니다(기록 · 되감기 · 끝내기). */
        void advance( float32 seconds );
        void finish( RigidBodyComponent& body );

    private:
        PROPERTY( Category = "Time", Min = 0.0, Tooltip = "Path length that can be rewound", Units = s )
        Duration _historyDuration{ Duration::fromSeconds( 6.0 ) };
        PROPERTY( Category = "Time", Min = 0.0, Tooltip = "Largest impulse a frozen body can store (N s)" )
        float32 _maxStoredImpulse{ 200.0f };

        PROPERTY( Transient )
        TransformHistory _history{};
        PROPERTY( Transient )
        StasisCharge _charge{};
        PROPERTY( Transient, Units = s )
        Duration _remainingDuration{};
        PROPERTY( Transient )
        float32 _pendingSeconds{ 0.0f };
        PROPERTY( Transient )
        PhysicsBodyType _savedBodyType{ PhysicsBodyType::Dynamic };
        PROPERTY( Transient )
        TimeAbilityMode _mode{ TimeAbilityMode::Idle };
    };
} // namespace sw

namespace sw
{
    TimeAbilityComponent::TimeAbilityComponent( GameObject& owner )
        : Component{ owner }
    {
    }

    void TimeAbilityComponent::onTick( TickContext& context )
    {
        Component::onTick( context );
        // 트랜스폼 · 강체는 자기 틱의 다른 컴포넌트도 쓰므로 틱 뒤 게임 스레드에서 읽고 쓴다.
        _pendingSeconds += context.getDeltaTime().count();
        context.deferPostTickOnComponent( *this, []( TimeAbilityComponent& ability, GameObjectManager& )
        {
            const float32 seconds   = ability._pendingSeconds;
            ability._pendingSeconds = 0.0f;
            ability.advance( seconds );
        } );
    }

    bool TimeAbilityComponent::freeze( float32 seconds )
    {
        return begin( TimeAbilityMode::Frozen, seconds );
    }

    bool TimeAbilityComponent::strike( const float3& impulse )
    {
        if ( _mode != TimeAbilityMode::Frozen )
            return false;
        _charge.add( impulse, _maxStoredImpulse );
        return true;
    }

    bool TimeAbilityComponent::recall( float32 seconds )
    {
        return _history.isEmpty() == false && begin( TimeAbilityMode::Rewinding, seconds );
    }

    string TimeAbilityComponent::describeMode() const
    {
        switch ( _mode )
        {
            case TimeAbilityMode::Idle:
                return string( "idle" );
            case TimeAbilityMode::Frozen:
                return string( "frozen" );
            case TimeAbilityMode::Rewinding:
                return string( "rewinding" );
        }
        return string( "idle" );
    }

    bool TimeAbilityComponent::begin( TimeAbilityMode mode, float32 seconds )
    {
        RigidBodyComponent* pBody    = getOwner().getComponent<RigidBodyComponent>();
        const bool          bCanHold = _mode == TimeAbilityMode::Idle && seconds > 0.0f && pBody != nullptr && pBody->getBodyType() == PhysicsBodyType::Dynamic;
        if ( bCanHold == false )
            return false;
        _savedBodyType     = pBody->getBodyType();
        _mode              = mode;
        _remainingDuration = Duration::fromSeconds( seconds );
        pBody->setBodyType( PhysicsBodyType::Kinematic );
        pBody->setLinearVelocity( float3{} ); // 키네마틱도 속도가 있으면 흐른다
        pBody->setAngularVelocity( float3{} );
        return true;
    }

    void TimeAbilityComponent::advance( float32 seconds )
    {
        RigidBodyComponent* pBody = getOwner().getComponent<RigidBodyComponent>();
        if ( pBody == nullptr || seconds <= 0.0f )
            return;
        const Duration step = Duration::fromSeconds( seconds );
        _history.setCapacity( _historyDuration );
        if ( _mode == TimeAbilityMode::Idle )
        {
            if ( pBody->getBodyType() == PhysicsBodyType::Dynamic )
                _history.record( pBody->getWorldPosition(), pBody->getLocalRotation(), step );
            return;
        }
        _remainingDuration -= step;
        if ( _mode == TimeAbilityMode::Rewinding )
        {
            TransformSample sample{};
            if ( _history.rewind( step, sample ) )
            {
                pBody->setWorldPosition( sample._position );
                pBody->setLocalRotation( sample._rotation );
            }
            else
            {
                _remainingDuration = Duration::zero();
            }
        }
        if ( _remainingDuration <= Duration::zero() )
            finish( *pBody );
    }

    void TimeAbilityComponent::finish( RigidBodyComponent& body )
    {
        body.setBodyType( _savedBodyType );
        body.setLinearVelocity( float3{} );
        if ( _mode == TimeAbilityMode::Frozen )
            body.addImpulse( _charge.take() ); // 같은 물리 프레임에서 종류 → 속도 → 충격 순으로 든다(`RigidBodyMotion::beginFrame`)
        _mode              = TimeAbilityMode::Idle;
        _remainingDuration = Duration::zero();
    }
} // namespace sw

#include "TimeAbilityComponent.cpp.gen.inl"
