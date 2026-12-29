#include "pch.h"

#include "Game/Framework/Kits/Genre/Action/Metroidvania/MetroidvaniaCombatant.h"

#include "Core/Math/MathUtil.h"

#include "Engine/Data/Serialization/Serializer/Archive.h"
#include "Engine/Data/Serialization/Serializer/StateIO.h"

#include "Game/Framework/Kits/Genre/Action/Metroidvania/MetroidvaniaCatalog.h"

#include "Foundation/Reflection/ReflectTypeName.h"

namespace sw
{
    MetroidvaniaCombatant::MetroidvaniaCombatant( const MetroidvaniaCatalog& catalog, HealthStateMachine healthMachine, const RegenGauge& stamina )
        : _pCatalog{ &catalog }
        , _healthStateMachine{ std::move( healthMachine ) }
        , _stamina{ stamina }
    {
    }

    optional<MetroidvaniaCombatant> MetroidvaniaCombatant::make( const MetroidvaniaCatalog& catalog )
    {
        HealthStateMachine healthMachine;
        RegenGauge         stamina;
        if ( healthMachine.initialize( catalog.getRules()._health ) == false || stamina.initialize( catalog.getRules()._stamina ) == false )
            return nullopt;
        return optional<MetroidvaniaCombatant>{
            MetroidvaniaCombatant{ catalog, std::move( healthMachine ), stamina }
        };
    }

    void MetroidvaniaCombatant::update( GameSeconds frameTime )
    {
        const float32 deltaTime = frameTime.count();
        if ( deltaTime <= 0.0f )
            return;
        _defense.update( _pCatalog->getRules()._defense, frameTime );
        _healthStateMachine.update( frameTime );
        _stamina.update( frameTime );
    }

    bool MetroidvaniaCombatant::tryAttack()
    {
        return _healthStateMachine.isAlive() && _stamina.trySpend( _pCatalog->getRules()._attackStaminaCost );
    }

    bool MetroidvaniaCombatant::tryHeavyAttack()
    {
        return _healthStateMachine.isAlive() && _stamina.trySpend( _pCatalog->getRules()._heavyAttackStaminaCost );
    }

    bool MetroidvaniaCombatant::tryDodge()
    {
        return canDodge() && _stamina.trySpend( _pCatalog->getRules()._dodgeStaminaCost );
    }

    bool MetroidvaniaCombatant::canDodge() const
    {
        return _healthStateMachine.isAlive() && _stamina.canSpend( _pCatalog->getRules()._dodgeStaminaCost );
    }

    void MetroidvaniaCombatant::pressGuard()
    {
        _defense.pressGuard( _pCatalog->getRules()._defense );
    }

    MetroidvaniaCombatant::HitResult MetroidvaniaCombatant::receiveAttack( float32 damage, float32 poiseDamage, int32 attackerID, float32 facingDot )
    {
        HitResult result;
        // 죽었거나 무적(시간 · 면역)이면 맞은 것이 아니다 — 가드 스태미나를 쓰거나 패리 창을 열거나 맞음 연출을 낼 결과를 주지 않는다.
        const bool bNothingHappens = _healthStateMachine.isAlive() == false || _healthStateMachine.shouldIgnoreDamage();
        if ( bNothingHappens )
        {
            result._defense._type = DefenseType::Ignored;
            return result;
        }
        // 음수 · NaN 피해는 없는 피해로 친다.
        DefenseState::Attack attack;
        attack._damage    = damage > 0.0f ? damage : 0.0f;
        attack._facingDot = facingDot;
        poiseDamage       = poiseDamage > 0.0f ? poiseDamage : 0.0f;

        result._defense = _defense.resolve( _pCatalog->getRules()._defense, attack, &_stamina );
        if ( result._defense._type == DefenseType::Parried )
            return result;
        const HealthStateMachine::DamageResult damageResult = _healthStateMachine.applyDamage( attack._damage * _damageTakenScale * result._defense._damageScale,
                                                                                               poiseDamage * result._defense._poiseScale, attackerID );
        result._healthDamage                                = damageResult._healthDamage;
        result._bStaggered                                  = damageResult._bPoiseBroken;
        return result;
    }

    float32 MetroidvaniaCombatant::applyRiposteMultiplier( float32 baseDamage, const MetroidvaniaCombatant& target )
    {
        const DefenseRules& rules = _pCatalog->getRules()._defense;
        if ( _defense.isRiposteReady() )
            return baseDamage * _defense.takeRiposte( rules );
        if ( target.getHealthStateMachine().isPoiseBroken() )
            return baseDamage * rules._riposteMultiplier;
        return baseDamage;
    }

    void MetroidvaniaCombatant::serializeState( StateIO& io )
    {
        io.reflected( *this );                   // 체력 · 지구력 · 받는 피해 배율 · 방어 상태(Min 이 NaN 도 거절한다)
        io.validate( 0.0f < _damageTakenScale ); // 0 을 뺀 바닥이라 Min(포함)으로는 못 적는다
    }

} // namespace sw
