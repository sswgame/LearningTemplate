#include "pch.h"

#include "Game/Samples/Hub/Shooter3D/ShooterInvasionComponent.h"

#include "Core/Math/MathUtil.h"

#include "Engine/Base/WorldOrigin.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.inl"
#include "Engine/World/Object/GameObject/GameObjectManagerResolve.inl"
#include "Engine/World/Object/GameObject/Subsystem/SceneNetLinkSubsystem.h"
#include "Engine/World/Object/GameObject/Tick/TickContext.h"

#include "Game/Samples/Hub/Shooter3D/ShooterEnemyComponent.h"
#include "Game/Samples/Hub/Shooter3D/ShooterGameModeComponent.h"
#include "Game/Samples/Hub/Shooter3D/ShooterPlayerComponent.h"

namespace sw
{
    namespace
    {
        struct ShooterInvasionComponentInternal
        {
            static constexpr float32 kMaxStepSeconds = 0.1f; ///< 긴 프레임은 자른다(적의 틱과 같다)
            static constexpr float32 kInvaderSpeed   = 1.0f; ///< 걷지 않으므로 값은 몸 이동이 받는 양수면 된다
            static constexpr float32 kEyeFraction    = 0.9f; ///< 저격수 키에서 눈의 높이
            static constexpr float32 kAimBelowEye    = 0.3f; ///< 조준선은 눈 아래로 긋는다 — 눈을 곧장 향하면 선이 점으로만 보인다
            static constexpr float32 kAimLineWidth   = 0.01f;
            static constexpr float32 kShotLineWidth  = 0.05f;
            static constexpr uint32  kAimLineMillis  = 32; ///< 프레임마다 다시 긋는다
            static constexpr uint32  kShotLineMillis = 150;
        };
    } // namespace

    ShooterInvasionComponent::ShooterInvasionComponent( GameObject& owner )
        : GameComponent{ owner }
    {
    }

    void ShooterInvasionComponent::onTick( TickContext& context )
    {
        Component::onTick( context );
        _stepSeconds      = MathUtil::min( context.getDeltaTime().count(), ShooterInvasionComponentInternal::kMaxStepSeconds );
        const bool bNever = _killsToInvade <= 0 && _invasion._state == ShooterInvasionState::Dormant;
        if ( bNever || _stepSeconds <= 0.0f )
            return;
        // 세우기(구조 변경)와 피해(남의 오브젝트에 쓰기)는 틱 뒤 게임 스레드에서 한다.
        context.deferPostTickOnComponent( *this, []( ShooterInvasionComponent& self )
        { self.flushInvasion(); } );
    }

    void ShooterInvasionComponent::flushInvasion()
    {
        GameObjectManager* const pManager = findMutableManager();
        if ( pManager != nullptr && SceneNetLinkSubsystem::findBoundFor( *this ) == nullptr )
            stepInvasion( *pManager );
    }

    void ShooterInvasionComponent::stepInvasion( GameObjectManager& manager )
    {
        using Internal                            = ShooterInvasionComponentInternal;
        ShooterGameModeComponent* const pGame     = findMutableGameMode<ShooterGameModeComponent>( manager );
        ShooterPlayerComponent* const   pPlayer   = getOwner().getComponent<ShooterPlayerComponent>();
        const bool                      bNoPlayer = pPlayer == nullptr || pPlayer->isAlive() == false;
        if ( pGame == nullptr || bNoPlayer )
            return;
        const uint32 kills = pGame->getKillCount();
        _baseKillCount     = MathUtil::min( _baseKillCount, kills ); // 감독이 처치 수를 처음부터 다시 셀 수 있다
        if ( _killsToInvade > 0 && kills - _baseKillCount >= static_cast<uint32>( _killsToInvade ) )
            _invasion.call();
        if ( isWarning() && _warningCount == 0 )
        {
            ++_warningCount;
            pPlayer->announceInvasion();
        }

        GameObject* const                  pObject = manager.resolveGameObject( pGame->findEnemyObject( _invaderNetID ) );
        const ShooterEnemyComponent* const pEnemy  = pObject != nullptr ? pObject->getComponent<ShooterEnemyComponent>() : nullptr;
        const WorldOrigin&                 origin  = manager.getWorldOrigin();
        const float3                       target  = origin.toAbsolute( pPlayer->getEyePosition() );
        float3                             eye{};
        bool                               bInSight = false;
        const bool                         bAlive   = pEnemy != nullptr && pEnemy->isAlive();
        if ( bAlive )
        {
            eye                   = pEnemy->getPosition()._value + float3{ 0.0f, pEnemy->getHeight() * Internal::kEyeFraction, 0.0f };
            const bool bCannotAim = pEnemy->getPhase() == ShooterEnemyPhase::Rising || pEnemy->getPhase() == ShooterEnemyPhase::Staggered;
            bInSight              = bCannotAim == false && pGame->hasClearLine( eye, target );
        }

        const ShooterInvasionAction action = _invasion.step( _stepSeconds, bAlive, bInSight, _warning, _aim, _reload );
        if ( action == ShooterInvasionAction::Spawn )
        {
            const GameObject* const            pNew     = manager.resolveGameObject( pGame->spawnInvader( manager, AbsolutePosition{ target }, _invaderHealth, Internal::kInvaderSpeed ) );
            const ShooterEnemyComponent* const pInvader = pNew != nullptr ? pNew->getComponent<ShooterEnemyComponent>() : nullptr;
            if ( pInvader != nullptr )
                _invaderNetID = pInvader->getNetObjectID();
            else
                _invasion._state = ShooterInvasionState::Resolved; // 세우지 못했다(이유는 감독이 남겼다) — 프레임마다 다시 시도하지 않는다
            return;
        }
        const bool bShoot = action == ShooterInvasionAction::Shoot;
        if ( bShoot == false && _invasion.isAiming() == false )
            return;
        const float3 from = origin.toLocal( AbsolutePosition{ eye } );
        const float3 to   = pPlayer->getEyePosition() - float3{ 0.0f, Internal::kAimBelowEye, 0.0f };
        pGame->spawnTracer( from, to, bShoot ? Internal::kShotLineWidth : Internal::kAimLineWidth, _aimColor,
                            Duration::fromMilliseconds( bShoot ? Internal::kShotLineMillis : Internal::kAimLineMillis ) );
        if ( bShoot )
        {
            ++_shotCount;
            pPlayer->takeDamage( _damage );
        }
    }

    void ShooterInvasionComponent::reset()
    {
        _invasion                                   = ShooterInvasion{};
        _invaderNetID                               = 0;
        _shotCount                                  = 0;
        _warningCount                               = 0;
        const ShooterGameModeComponent* const pGame = findGameMode<ShooterGameModeComponent>();
        _baseKillCount                              = pGame != nullptr ? pGame->getKillCount() : 0u;
    }
} // namespace sw
