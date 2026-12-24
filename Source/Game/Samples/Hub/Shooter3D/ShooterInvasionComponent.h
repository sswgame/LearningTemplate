/**
 * @file ShooterInvasionComponent.h
 * @brief 난입 — 처치 수가 차면 판 도중에 상대 저격수가 들어와 먼 자리에서 조준선을 비추다 쏩니다. 쓰러뜨리면 끝납니다(스나이퍼 엘리트의 Invasion 을 혼자 하는 판에 옮긴 것).
 */
#pragma once
#include "Core/Base/Duration.h"
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Math/Math.h"

#include "Game/Framework/Runtime/Base/GameMode/GameComponent.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class GameObjectManager;

    /** @brief 난입의 단계입니다. */
    ENUM()
    enum class ShooterInvasionState : uint8
    {
        Dormant = 0, ///< 아직 부르지 않았다
        Warning,     ///< 난입 예고 — 저격수가 들어오기 전
        Active,      ///< 저격수가 판에 있다
        Resolved,    ///< 저격수를 쓰러뜨렸다(판을 다시 열 때까지 다시 오지 않는다)
    };
} // namespace sw

namespace sw
{
    /** @brief 난입 한 걸음이 시킨 일입니다. */
    enum class ShooterInvasionAction : uint8
    {
        None = 0,
        Spawn, ///< 저격수를 세운다
        Shoot, ///< 조준이 찼다 — 한 발 쏜다
    };

    /** @brief 난입의 시간 규칙(예고 · 조준 · 다음 발까지)입니다. 씬을 모르는 값이라 따로 테스트한다. */
    REFLECT()
    struct ShooterInvasion
    {
        REFLECT_BODY();

        PROPERTY( RuntimeState )
        ShooterInvasionState _state{ ShooterInvasionState::Dormant };
        PROPERTY( RuntimeState )
        float32 _elapsed{ 0.0f }; ///< 예고 중이면 예고 경과, 판에 있으면 조준 경과(s)
        PROPERTY( RuntimeState )
        float32 _reload{ 0.0f }; ///< 다음 조준까지 남은 시간(s)

        /** @brief 난입을 부릅니다. 이미 부른 판에서는 아무것도 하지 않습니다. */
        void call()
        {
            if ( _state != ShooterInvasionState::Dormant )
                return;
            _state   = ShooterInvasionState::Warning;
            _elapsed = 0.0f;
        }

        /** @brief 조준선을 비추는 중이면 true 입니다. */
        bool isAiming() const { return _state == ShooterInvasionState::Active && _elapsed > 0.0f; }

        /**
         * @brief @p seconds 만큼 흐른다. 시야(@p bInSight)가 끊기면 조준은 처음부터다.
         * @return 이 걸음에 할 일입니다.
         */
        ShooterInvasionAction step( float32 seconds, bool bInvaderAlive, bool bInSight, const Duration& warning, const Duration& aim, const Duration& reload )
        {
            if ( _state == ShooterInvasionState::Warning )
            {
                _elapsed += seconds;
                if ( _elapsed < warning.toSecondsFloat32() )
                    return ShooterInvasionAction::None;
                _state   = ShooterInvasionState::Active;
                _elapsed = 0.0f;
                return ShooterInvasionAction::Spawn;
            }
            if ( _state != ShooterInvasionState::Active )
                return ShooterInvasionAction::None;
            if ( bInvaderAlive == false )
            {
                _state   = ShooterInvasionState::Resolved;
                _elapsed = 0.0f;
                return ShooterInvasionAction::None;
            }
            if ( _reload > 0.0f )
            {
                _reload -= seconds;
                return ShooterInvasionAction::None;
            }
            _elapsed = bInSight ? _elapsed + seconds : 0.0f;
            if ( _elapsed < aim.toSecondsFloat32() || bInSight == false )
                return ShooterInvasionAction::None;
            _elapsed = 0.0f;
            _reload  = reload.toSecondsFloat32();
            return ShooterInvasionAction::Shoot;
        }
    };
} // namespace sw

namespace sw
{
    /**
     * @class ShooterInvasionComponent
     * @brief 플레이어 오브젝트에 함께 붙어 난입을 부르고 저격수의 조준과 사격을 돌립니다.
     * @details 저격수의 몸은 감독의 적 종류(`_invaderKind`)라 맞음 · 처치 수 · X선 · 표식 · 시체를 그대로 쓴다. 혼자 하는 판에서만 돈다 — 네트 판의 난입은 접속한 사람이다.
     */
    REFLECT( Category = "Shooter", DisplayName = "Shooter Invasion", Tooltip = "An enemy sniper joins the round after enough kills" )
    class ShooterInvasionComponent : public GameComponent
    {
    public:
        REFLECT_BODY();
        SW_REGISTERED_COMPONENT( ShooterInvasionComponent );

        explicit ShooterInvasionComponent( GameObject& owner );
        ~ShooterInvasionComponent() override = default;

        void onTick( TickContext& context ) override;

        /** @brief 처치 수를 기다리지 않고 난입을 부릅니다(개발 명령 · 시나리오). */
        void callInvasion() { _invasion.call(); }
        /** @brief 저격수가 오기 전 예고 시간이면 true 입니다(HUD 경고). */
        bool isWarning() const { return _invasion._state == ShooterInvasionState::Warning; }
        FUNCTION( Watch = "Shooter.InvasionWarnings", Tooltip = "Warnings given to the player this round" )
        int32 getWarningCount() const { return _warningCount; }
        /** @brief 판을 다시 열 때 부릅니다(틱 뒤). 저격수의 몸은 감독이 거둡니다. */
        void reset();

        FUNCTION( Watch = "Shooter.InvasionState", Tooltip = "0 dormant, 1 warning, 2 sniper in the round, 3 sniper down" )
        int32 getStateCode() const { return static_cast<int32>( _invasion._state ); }
        FUNCTION( Watch = "Shooter.InvaderShots", Tooltip = "Shots the invading sniper fired this round" )
        int32 getShotCount() const { return _shotCount; }

    private:
        void flushInvasion();
        void stepInvasion( GameObjectManager& manager );

    private:
        PROPERTY( Category = "Invasion", DisplayName = "Kills To Invade", Min = 0, Tooltip = "Kills in a round that bring the sniper (0 never)" )
        int32 _killsToInvade{ 0 };
        PROPERTY( Category = "Invasion", DisplayName = "Warning", Min = 0.0, Units = s, Tooltip = "Time between the call and the sniper appearing" )
        Duration _warning{ Duration::fromSeconds( 4 ) };
        PROPERTY( Category = "Invasion", DisplayName = "Aim Time", Min = 0.0, Units = s, Tooltip = "The sniper shows the aim line this long before each shot" )
        Duration _aim{ Duration::fromSeconds( 2 ) };
        PROPERTY( Category = "Invasion", DisplayName = "Reload Time", Min = 0.0, Units = s, Tooltip = "Pause after a shot" )
        Duration _reload{ Duration::fromSeconds( 4 ) };
        PROPERTY( Category = "Invasion", DisplayName = "Damage", Min = 0.0, Tooltip = "Damage of one sniper shot" )
        float32 _damage{ 35.0f };
        PROPERTY( Category = "Invasion", DisplayName = "Sniper Health", Min = 1.0 )
        float32 _invaderHealth{ 100.0f };
        PROPERTY( Category = "Invasion", DisplayName = "Aim Line Color", Tooltip = "Linear HDR color of the aim line and the shot" )
        float4 _aimColor{ 6.0f, 0.2f, 0.2f, 1.0f };

        PROPERTY( RuntimeState )
        ShooterInvasion _invasion{};
        PROPERTY( RuntimeState )
        uint32 _invaderNetID{ 0 }; ///< 저격수의 복제 객체 번호(0 은 없음). 되살리면 감독이 몸을 새로 세워 핸들이 바뀐다
        PROPERTY( RuntimeState )
        uint32 _baseKillCount{ 0 }; ///< 이 판을 연 때의 처치 수
        PROPERTY( RuntimeState )
        int32 _shotCount{ 0 };
        PROPERTY( RuntimeState )
        int32 _warningCount{ 0 };
        PROPERTY( Transient )
        float32 _stepSeconds{ 0.0f };
    };
} // namespace sw
