#include "pch.h"

#include "Game/Framework/Kits/Genre/Action/Metroidvania/MetroidvaniaDuelist.h"

#include "Core/Math/MathUtil.h"

#include "Engine/Serialization/Serializer/Archive.h"
#include "Engine/Serialization/Serializer/StateIO.h"

#include "Game/Framework/Kits/Genre/Action/Metroidvania/MetroidvaniaCatalog.h"
#include "Game/Framework/Runtime/Character/Input/TimingJudge.h"

#include "Foundation/Reflection/TypeFqn.h"

namespace sw
{
    namespace
    {
        struct MetroidvaniaDuelistInternal
        {
            static constexpr float32 kGuardPoiseRatio = 0.5f; ///< 막으면 강인도 피해가 절반이 된다
        };
    } // namespace
} // namespace sw

namespace sw
{
    MetroidvaniaDuelist::MetroidvaniaDuelist()
        : _pCatalog{ nullptr }
        , _healthMachine{}
        , _stamina{}
        , _riposteWindow{}
    {
    }

    bool MetroidvaniaDuelist::initialize( const MetroidvaniaCatalog& catalog )
    {
        // 따로 만들어 둘 다 받아들여질 때만 바꾼다 — 하나라도 거절되면 상태는 그대로다.
        HealthStateMachine healthMachine;
        RegenGauge         stamina;
        if ( healthMachine.initialize( catalog.getRules()._health ) == false || stamina.initialize( catalog.getRules()._stamina ) == false )
            return false;
        _pCatalog      = &catalog;
        _healthMachine = healthMachine;
        _stamina       = stamina;
        _sinceParryPress.reset();
        _damageTakenScale = 1.0f;
        _bGuarding        = SW_FALSE;
        _riposteWindow.clear();
        return true;
    }

    void MetroidvaniaDuelist::update( GameSeconds frameTime )
    {
        const float32 deltaTime = frameTime.count();
        if ( deltaTime <= 0.0f )
            return;
        if ( _sinceParryPress.has_value() && _pCatalog != nullptr )
        {
            *_sinceParryPress += deltaTime;
            if ( *_sinceParryPress > _pCatalog->getRules()._parryJudge.getEarliestWidth() )
                _sinceParryPress.reset(); // 이보다 늦게 닿는 공격은 이 누름으로 받아낼 수 없다
        }
        _riposteWindow.update( frameTime );
        _healthMachine.update( frameTime );
        _stamina.update( frameTime );
    }

    bool MetroidvaniaDuelist::tryAttack()
    {
        return _pCatalog != nullptr && _healthMachine.isAlive() && _stamina.trySpend( _pCatalog->getRules()._attackStaminaCost );
    }

    bool MetroidvaniaDuelist::tryDodge()
    {
        return _pCatalog != nullptr && _healthMachine.isAlive() && _stamina.trySpend( _pCatalog->getRules()._dodgeStaminaCost );
    }

    void MetroidvaniaDuelist::pressParry()
    {
        _sinceParryPress = 0.0f;
    }

    MetroidvaniaDefenseOutcome MetroidvaniaDuelist::receiveAttack( float32 damage, float32 poiseDamage, int32 attackerID )
    {
        MetroidvaniaDefenseOutcome result;
        // 죽었거나 무적(시간 · 면역)이면 맞은 것이 아니다 — 가드 스태미나를 쓰거나 패리 창을 열거나 맞음 연출을 낼 결과를 주지 않는다.
        const bool bNothingHappens = _pCatalog == nullptr || _healthMachine.isAlive() == false || _healthMachine.shouldIgnoreDamage();
        if ( bNothingHappens )
        {
            result._result = MetroidvaniaDefenseResult::Ignored;
            return result;
        }
        const MetroidvaniaRules& rules = _pCatalog->getRules();
        // 음수 피해는 막기 비용이 음수라 가드가 깨지고, NaN 피해는 막기 비용으로 스태미나를 NaN 으로 만든다. 없는 피해로 친다.
        damage      = damage > 0.0f ? damage : 0.0f;
        poiseDamage = poiseDamage > 0.0f ? poiseDamage : 0.0f;

        // 패리다. 누른 때가 공격이 닿는 지금의 창 안이면 피해 없이 반격 창을 연다. 누름은 한 번만 쓴다. 누른 때는 지금보다 앞이라 차이가 음수다.
        const TimingResult parry = _sinceParryPress.has_value() ? rules._parryJudge.judge( 0.0f, -*_sinceParryPress ) : TimingResult{};
        if ( parry.isHit() )
        {
            _sinceParryPress.reset();
            _riposteWindow.start( rules._riposteTimeSeconds );
            result._result     = MetroidvaniaDefenseResult::Parried;
            result._parryGrade = parry._pWindow->_grade;
            return result;
        }

        float32 healthDamage = damage * _damageTakenScale;
        float32 poise        = poiseDamage;
        result._result       = MetroidvaniaDefenseResult::Hit;
        if ( _bGuarding == SW_TRUE )
        {
            if ( _stamina.trySpend( damage * rules._guardStaminaPerDamage ) )
            {
                result._result = MetroidvaniaDefenseResult::Blocked;
                healthDamage   = healthDamage * rules._guardChipRatio;
                poise          = poise * MetroidvaniaDuelistInternal::kGuardPoiseRatio;
            }
            else
            {
                // 가드 붕괴다. 남은 스태미나를 모두 잃고 그대로 맞는다.
                result._result = MetroidvaniaDefenseResult::GuardBroken;
                (void)_stamina.reduce( _stamina.getValue() );
            }
        }
        const HealthDamageResult damageResult = _healthMachine.applyDamage( healthDamage, poise, attackerID );
        result._healthDamage                  = damageResult._healthDamage;
        result._bStaggered                    = damageResult._bPoiseBroken;
        return result;
    }

    float32 MetroidvaniaDuelist::applyRiposteMultiplier( float32 baseDamage, const MetroidvaniaDuelist& target )
    {
        if ( _pCatalog == nullptr )
            return baseDamage;
        const float32 multiplier = _pCatalog->getRules()._riposteMultiplier;
        if ( _riposteWindow.isActive() )
        {
            _riposteWindow.clear();
            return baseDamage * multiplier;
        }
        if ( target.getHealthMachine().isPoiseBroken() )
            return baseDamage * multiplier;
        return baseDamage;
    }

    void MetroidvaniaDuelist::serializeState( StateIO& io )
    {
        io.reflected( *this ); // 받는 피해 배율 · 막기
        io.value( _sinceParryPress );
        io.check( _sinceParryPress.has_value() == false || 0.0f <= *_sinceParryPress ); // NaN 은 비교가 거짓이라 함께 걸린다
        io.value( _healthMachine );                                                     // 리플렉션 밖 값 — 자기 `serializeState` 가 있는 형식과 `Countdown`
        io.value( _stamina );
        io.value( _riposteWindow );
        io.check( 0.0f < _damageTakenScale ); // 0 을 뺀 바닥이라 Min(포함)으로는 못 적는다
    }

} // namespace sw
