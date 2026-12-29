#include "pch.h"

#include "Core/Base/Constants.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/EnumArray.h"
#include "Core/Time/Duration.h"

#include "Engine/World/Object/Component/Component.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/Tick/TickContext.h"
#include "Engine/World/Object/GameObject/Tick/TickSchedule.h"

#include "Game/Framework/Runtime/Base/Trigger/OccupantIndex.h"
#include "Game/Framework/Runtime/Gameplay/Gimmick/GimmickUtil.h"
#include "Game/Framework/Runtime/Gameplay/Gimmick/Trigger/GimmickTriggerComponent.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    /** @brief 무너지는 발판의 상태입니다. */
    ENUM()
    enum class CrumbleState : uint8
    {
        Solid = 0, ///< 서 있을 수 있다
        Shaking,   ///< 누군가 올라섰다. `_crumbleDelay` 뒤에 무너진다
        Fallen,    ///< 몸이 꺼졌다. `_respawnDelay` 뒤에 복원되며, 0 이면 복원되지 않는다
        Count,
    };

    /** @class CrumblePlatformComponent */
    REFLECT( Category = "Gimmick", DisplayName = "Crumble Platform", Tooltip = "Falls a while after something stands on it, then respawns" )
    class CrumblePlatformComponent : public Component
    {
    public:
        REFLECT_BODY();

        static constexpr Duration kTickInterval = kFixedStepTickInterval;

        explicit CrumblePlatformComponent( GameObject& owner );
        ~CrumblePlatformComponent() override = default;

        /** @brief 밟힘을 세는 트리거와 감지체가 같은 오브젝트에 있는지 봅니다(없으면 오류 — 영영 무너지지 않는다). */
        void onBeginPlay() override;
        void onTick( TickContext& context ) override;
        /** @brief 몸의 켜짐은 상태에 싣지 않는다 — 되돌린 상태에서 다시 세운다. */
        void onStateApplied( bool bRestored ) override;

    private:
        /** @brief 한 스텝(60 Hz)을 진행합니다. 상태마다의 걸음은 `stepOnce` 의 표 한 줄이다. */
        void stepOnce();
        void stepSolid();
        void stepShaking();
        void stepFallen();

    private:
        PROPERTY( Category = "Crumble", DisplayName = "Crumble Delay", Min = 0.0, Units = s )
        Duration _crumbleDelay;
        PROPERTY( Category = "Crumble", DisplayName = "Respawn Delay", Min = 0.0, Tooltip = "0 never respawns", Units = s )
        Duration _respawnDelay;
        PROPERTY( RuntimeState, Category = "Crumble", DisplayName = "Steps In State", Tooltip = "Runtime" )
        int32 _stepsInState{ 0 };
        PROPERTY( RuntimeState, Category = "Crumble", DisplayName = "State", Tooltip = "Runtime" )
        CrumbleState _state{ CrumbleState::Solid };
    };

    CrumblePlatformComponent::CrumblePlatformComponent( GameObject& owner )
        : Component{ owner }
        , _crumbleDelay{ Duration::fromMilliseconds( 500 ) }
        , _respawnDelay{ Duration::fromSeconds( 3 ) }
    {
    }

    void CrumblePlatformComponent::onBeginPlay()
    {
        Component::onBeginPlay();
        OccupantIndex::requireOverlapSensor( getOwner(), "CrumblePlatformComponent" );
    }

    void CrumblePlatformComponent::onStateApplied( bool /*bRestored*/ )
    {
        GimmickUtil::setBodyActive( getOwner(), _state != CrumbleState::Fallen, this );
    }

    void CrumblePlatformComponent::onTick( TickContext& context )
    {
        Component::onTick( context );
        context.forEachStep( *this, &CrumblePlatformComponent::stepOnce );
    }

    void CrumblePlatformComponent::stepOnce()
    {
        using StepFunction             = void ( CrumblePlatformComponent::* )();
        static constexpr auto kArrStep = EnumArray<CrumbleState, StepFunction>::makeKeyed( {
            {  CrumbleState::Solid,   &CrumblePlatformComponent::stepSolid},
            {CrumbleState::Shaking, &CrumblePlatformComponent::stepShaking},
            { CrumbleState::Fallen,  &CrumblePlatformComponent::stepFallen},
        } );
        ++_stepsInState;
        ( this->*kArrStep[_state] )();
    }

    void CrumblePlatformComponent::stepSolid()
    {
        const GimmickTriggerComponent* pTrigger = getOwner().getComponent<GimmickTriggerComponent>();
        if ( pTrigger != nullptr && pTrigger->getOccupantCount() > 0 )
        {
            _state        = CrumbleState::Shaking;
            _stepsInState = 0;
        }
    }

    void CrumblePlatformComponent::stepShaking()
    {
        // 흔들리기 시작하면 내려와도 무너진다. 되돌리지 않는다.
        if ( _stepsInState >= TickSchedule::computeIntervalCount( kTickInterval, _crumbleDelay, 1 ) )
        {
            _state        = CrumbleState::Fallen;
            _stepsInState = 0;
            GimmickUtil::setBodyActive( getOwner(), false, this );
        }
    }

    void CrumblePlatformComponent::stepFallen()
    {
        if ( _respawnDelay > Duration::zero() && _stepsInState >= TickSchedule::computeIntervalCount( kTickInterval, _respawnDelay, 1 ) )
        {
            _state        = CrumbleState::Solid;
            _stepsInState = 0;
            GimmickUtil::setBodyActive( getOwner(), true, this );
        }
    }
} // namespace sw

#include "CrumblePlatformComponent.cpp.gen.inl"
