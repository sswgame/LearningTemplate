#include "pch.h"

#include "Game/Framework/Runtime/Gameplay/Gimmick/Combat/EnergyBladeComponent.h"

#include "Core/String/Name/hashed_string.h"
#include "Core/Time/TimeSeconds.h"

#include "Engine/World/Object/Component/SceneComponent.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Object/GameObject/GameObjectManagerResolve.inl"
#include "Engine/World/Object/GameObject/Tick/TickContext.h"

#include "Game/Framework/Runtime/Gameplay/Gimmick/Combat/TurretComponent.h"
#include "Game/Framework/Runtime/Gameplay/Gimmick/GimmickUtil.h"
#include "Game/Framework/Runtime/Gameplay/Match/TagProximity.h"

namespace sw
{
    namespace
    {
        constexpr const utf8* kBladeDamageKind = "blade";
        /** @brief 한 걸음에 한 포탑에서 되받아치는 탄의 상한입니다. */
        constexpr uint32 kMaxDeflectPerStep = 16;
    } // namespace

    EnergyBladeComponent::EnergyBladeComponent( GameObject& owner )
        : Component{ owner }
    {
    }

    void EnergyBladeComponent::onTick( TickContext& context )
    {
        Component::onTick( context );
        context.forEachStep( *this, &EnergyBladeComponent::queueStep );
        context.deferPostTickOnComponent( *this, []( EnergyBladeComponent& blade, GameObjectManager& manager )
        { blade.advance( manager ); } );
    }

    void EnergyBladeComponent::advance( GameObjectManager& manager )
    {
        for ( ; _pendingStepCount > 0; --_pendingStepCount )
        {
            const GameSeconds stepTime{ kTickInterval.toSecondsFloat32() };
            _health.update( stepTime );
            _defense.update( _rules, stepTime );
            _guardGauge.update( stepTime );
            if ( _swingWait.isActive() )
                (void)_swingWait.update( stepTime );
            if ( _defense.isReflectActive() && _health.isAlive() )
                deflect( manager );
        }
    }

    void EnergyBladeComponent::deflect( GameObjectManager& manager )
    {
        const SceneComponent* const pScene = getOwner().getPrimarySceneComponent();
        if ( pScene == nullptr )
            return;
        const float3 center = pScene->getWorldPosition();
        manager.forEachActiveRegistered<TurretComponent>( _listTurretScratch, [this, &center]( TurretComponent& turret )
        {
            _listCaught.clear();
            (void)turret.takeProjectiles( center, _rules._reflectRadius, kMaxDeflectPerStep, _listCaught );
            for ( ProjectileState& projectile : _listCaught )
            {
                if ( _defense.tryReflect( _rules, projectile, center, _team ) == false )
                    continue;
                ++_reflectCount;
                // shortcut: 되받아친 탄은 날아가지 않고 쏜 포탑에 바로 닿는다, 되받아친 탄이 다른 것을 맞혀야 하면 투사체 시뮬레이션을 이 컴포넌트에 둔다
                GimmickUtil::applyDamage( turret.getOwner(), &getOwner(), hashed_string{ kBladeDamageKind }, _damage * _rules._reflectDamage );
            }
        } );
    }

    void EnergyBladeComponent::receiveHit( const HitInfo& hit )
    {
        if ( _health.isAlive() == false )
            return;
        DefenseAttack attack;
        attack._damage = hit._damage;

        const SceneComponent* const pScene    = getOwner().getPrimarySceneComponent();
        const SceneComponent* const pAttacker = hit._pInstigator != nullptr ? hit._pInstigator->getPrimarySceneComponent() : nullptr;
        if ( pScene != nullptr && pAttacker != nullptr )
        {
            const float3 toward  = float3{ pAttacker->getWorldPosition() - pScene->getWorldPosition() }.normalize();
            const float3 forward = float3::transformVector( float3{ 0.0f, 0.0f, 1.0f }, pScene->getWorldMatrix() ).normalize();
            attack._facingDot    = forward.dot( toward );
        }

        const DefenseResult result = _defense.resolve( _rules, attack, &_guardGauge );
        if ( result._kind == DefenseKind::GuardBroken )
            ++_guardBreakCount;
        else if ( result._kind != DefenseKind::Hit )
            ++_blockCount;
        (void)_health.applyDamage( hit._damage * result._damageScale );
        if ( _health.isAlive() == false )
            _health.kill();
        IHealthSource::notifyHealthChanged( _healthSourcePort, &getOwner(), false );
    }

    HealthReading EnergyBladeComponent::getHealthReading() const
    {
        HealthReading reading;
        reading._health    = _health.getHealth();
        reading._maxHealth = _health.getSettings()._maxHealth;
        reading._bDead     = _health.isAlive() ? SW_FALSE : SW_TRUE;
        return reading;
    }

    bool EnergyBladeComponent::guard()
    {
        if ( _health.isAlive() == false )
            return false;
        _defense.setStance( DefenseStance::Standing );
        _defense.pressGuard( _rules );
        return true;
    }

    bool EnergyBladeComponent::lower()
    {
        _defense.setStance( DefenseStance::None );
        return true;
    }

    bool EnergyBladeComponent::swing()
    {
        GameObjectManager* const pManager = getOwner().getMutableManager();
        const bool               bBusy    = _health.isAlive() == false || isSwingActive();
        if ( pManager == nullptr || bBusy )
            return false;
        TagProximity::collectWithin( *pManager, _targetTags, getOwner(), _reach, _listTagged );
        if ( _listTagged.empty() )
            return false;
        _swingWait.start( _swingTime );
        GameObject&                 target = *_listTagged.front();
        EnergyBladeComponent* const pOther = target.getComponent<EnergyBladeComponent>();
        if ( pOther != nullptr && pOther->isSwingActive() )
        {
            ++_clashCount;
            ++pOther->_clashCount;
            return true;
        }
        GimmickUtil::applyDamage( target, &getOwner(), hashed_string{ kBladeDamageKind }, _damage );
        return true;
    }
} // namespace sw
