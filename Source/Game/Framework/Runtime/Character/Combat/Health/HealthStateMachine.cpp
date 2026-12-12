#include "pch.h"

#include "Game/Framework/Runtime/Character/Combat/Health/HealthStateMachine.h"

#include "Core/Base/Constants.h"
#include "Core/Math/MathUtil.h"

#include "Engine/Serialization/Serializer/Archive.h"
#include "Engine/Serialization/Serializer/SerializePostReadEntry.h"
#include "Engine/Serialization/Serializer/StateIO.h"

#include "Game/Framework/Runtime/Base/GameData/ConfigRangeUtil.h"
#include "Game/Framework/Runtime/Base/GameData/DepletingValue.h"

#include "Foundation/Reflection/ReflectionValidation.h"
#include "Foundation/Reflection/TypeFqn.h"

#include <utility>

namespace sw
{
    namespace
    {
        /** @brief 이번 걸음 중 지연이 끝난 뒤의 시간입니다(@p elapsed 는 이번 걸음을 더한 뒤의 값). */
        float32 computeRegenTime( float32 elapsed, Duration delay, float32 deltaTime )
        {
            return MathUtil::clamp( elapsed - delay.toSecondsFloat32(), 0.0f, deltaTime );
        }
    } // namespace
} // namespace sw

namespace sw
{
    HealthStateMachine::HealthStateMachine()
        : _settings{}
        , _eventBuffer{}
        , _bDamageImmune{ SW_FALSE }
    {
        // 기본 설정은 선언된 범위 안이다(테스트 `VitalityDefaultSettingsAreInRange` 가 지킨다) — 검사하지 않고 바로 쓴다.
        applySettings( HealthRules{} );
    }

    bool HealthStateMachine::initialize( const HealthRules& settings )
    {
        if ( ConfigRangeUtil::acceptRanges( settings, "HealthStateMachine" ) == false )
            return false;
        applySettings( settings );
        return true;
    }

    bool HealthStateMachine::replaceSettings( const HealthRules& settings )
    {
        if ( ConfigRangeUtil::acceptRanges( settings, "HealthStateMachine" ) == false )
            return false;
        const bool bOverLimit = _health > settings._maxHealth || _shield > settings._maxShield || _downedHealth > settings._downedHealth;
        if ( bOverLimit )
        {
            SW_LOG_ERROR_ID( "HealthStateMachine.RestoredStateAboveSettings", "HealthStateMachine: the restored state (health %#, shield %#, downed %#) is above the settings (%#, %#, %#)", _health, _shield,
                             _downedHealth, settings._maxHealth, settings._maxShield, settings._downedHealth );
            return false;
        }
        _settings = settings;
        return true;
    }

    void HealthStateMachine::reset()
    {
        applySettings( HealthRules( _settings ) );
    }

    void HealthStateMachine::applySettings( const HealthRules& settings )
    {
        _settings = settings;
        _eventBuffer.clear();
        _downCount = 0;
        respawn();
    }

    void HealthStateMachine::respawn()
    {
        _state                = LifeState::Alive;
        _health               = _settings._maxHealth;
        _shield               = _settings._maxShield;
        _downedHealth         = 0.0f;
        _poise                = _settings._poiseMax;
        _timeSinceDamage      = 0.0f;
        _timeSincePoiseDamage = 0.0f;
        _poiseBreak.clear();
        _invulnerable.clear();
        _reviveElapsed    = 0.0f;
        _reviveSpeedScale = 1.0f;
        _reviverID        = constant::invalid_index::kInt32;
        _bReviving        = SW_FALSE;
        _lastInstigatorID = nullopt;
    }

    void HealthStateMachine::setMaxHealth( float32 maxHealth, bool bFill )
    {
        if ( MathUtil::isFinite( maxHealth ) == false || maxHealth <= 0.0f )
            return;
        _settings._maxHealth = maxHealth;
        if ( isAlive() && bFill )
        {
            const float32 healed = maxHealth - _health;
            _health              = maxHealth;
            if ( healed > 0.0f )
                pushEvent( HealthEventKind::Healed, healed, nullopt );
            return;
        }
        _health = MathUtil::min( _health, maxHealth );
    }

    HealthDamageResult HealthStateMachine::applyDamage( float32 amount, float32 poiseDamage, const optional<int32>& instigatorID )
    {
        HealthDamageResult result;
        // 0 을 뒤에 둬야 NaN 이 0 이 된다(`MathUtil::max` 는 NaN 이면 뒤 인자). 앞에 두면 NaN 이 실드 · 체력에 남아 다시는 죽지 않는다
        amount      = MathUtil::max( amount, 0.0f );
        poiseDamage = MathUtil::max( poiseDamage, 0.0f );
        if ( shouldIgnoreDamage() )
        {
            result._bIgnored = SW_TRUE;
            return result;
        }
        _lastInstigatorID = instigatorID;
        _timeSinceDamage  = 0.0f;

        if ( _state == LifeState::Downed )
        {
            // 기절 중 — 실드 · 경직은 없다. 출혈 체력을 깎고, 설정이면 부활을 끊는다.
            result._healthDamage = DepletingValue::take( _downedHealth, amount )._taken;
            if ( result._healthDamage > 0.0f )
                pushEvent( HealthEventKind::Damaged, result._healthDamage, instigatorID );
            const bool bReviveInterrupted = amount > 0.0f && isReviving() && _settings._bDamageInterruptsRevive == SW_TRUE;
            if ( bReviveInterrupted )
            {
                pushEvent( HealthEventKind::ReviveInterrupted, 0.0f, instigatorID );
                stopRevive();
            }
            if ( _downedHealth <= 0.0f && amount > 0.0f )
            {
                enterDead( instigatorID );
                result._bDied = SW_TRUE;
            }
            return result;
        }

        // 실드가 먼저, 넘친 만큼 체력.
        const bool bHadShield  = _shield > 0.0f;
        result._shieldAbsorbed = DepletingValue::take( _shield, amount )._taken;
        result._healthDamage   = DepletingValue::take( _health, amount - result._shieldAbsorbed )._taken;
        if ( result._shieldAbsorbed + result._healthDamage > 0.0f )
            pushEvent( HealthEventKind::Damaged, result._shieldAbsorbed + result._healthDamage, instigatorID );
        if ( bHadShield && _shield <= 0.0f )
        {
            _shield               = 0.0f;
            result._bShieldBroken = SW_TRUE;
            pushEvent( HealthEventKind::ShieldBroken, 0.0f, instigatorID );
        }

        // 경직 — 붕괴 중에는 더 쌓지 않는다(붕괴가 끝나면 가득 찬다).
        const bool bPoiseDamageApplies = _settings._poiseMax > 0.0f && poiseDamage > 0.0f && isPoiseBroken() == false;
        if ( bPoiseDamageApplies )
        {
            _timeSincePoiseDamage = 0.0f;
            _poise                = MathUtil::max( 0.0f, _poise - poiseDamage );
            if ( _poise <= 0.0f )
            {
                _poiseBreak.start( MathUtil::max( _settings._poiseBreakDurationSeconds, Duration::fromMicroseconds( 1 ) ) );
                result._bPoiseBroken = SW_TRUE;
                pushEvent( HealthEventKind::PoiseBroken, poiseDamage, instigatorID );
            }
        }

        if ( _health <= 0.0f && amount > 0.0f )
        {
            _health                   = 0.0f;
            const bool bDownLimitLeft = _settings._maxDownCount == 0 || _downCount < _settings._maxDownCount;
            const bool bEnterDowned   = _settings._bDownedEnabled == SW_TRUE && bDownLimitLeft && _settings._downedHealth > 0.0f;
            if ( bEnterDowned )
            {
                enterDowned( instigatorID );
                result._bDowned = SW_TRUE;
            }
            else
            {
                enterDead( instigatorID );
                result._bDied = SW_TRUE;
            }
        }
        return result;
    }

    float32 HealthStateMachine::heal( float32 amount )
    {
        if ( _state != LifeState::Alive || ( amount > 0.0f ) == false ) // NaN 도 거른다. 지나면 `min` 이 남은 칸 전부를 골라 가득 채운다
            return 0.0f;
        const float32 healed = MathUtil::min( amount, _settings._maxHealth - _health );
        _health += healed;
        if ( healed > 0.0f )
            pushEvent( HealthEventKind::Healed, healed, nullopt );
        return healed;
    }

    float32 HealthStateMachine::addShield( float32 amount )
    {
        if ( _state != LifeState::Alive || ( amount > 0.0f ) == false ) // NaN 도 거른다(`heal` 과 같다)
            return 0.0f;
        const float32 added = MathUtil::min( amount, _settings._maxShield - _shield );
        _shield += added;
        return added;
    }

    void HealthStateMachine::update( GameSeconds frameTime )
    {
        const float32 deltaTime = frameTime.count();
        if ( deltaTime <= 0.0f || _state == LifeState::Dead )
            return;
        _invulnerable.update( frameTime );

        if ( _state == LifeState::Downed )
        {
            if ( isReviving() )
            {
                // 살리는 동안은 출혈이 멈춘다.
                _reviveElapsed += deltaTime * _reviveSpeedScale;
                if ( _reviveElapsed >= _settings._reviveTimeSeconds.toSecondsFloat32() )
                    finishRevive();
                return;
            }
            if ( DepletingValue::take( _downedHealth, _settings._bleedoutRate * deltaTime )._bDepleted == SW_TRUE )
                enterDead( _lastInstigatorID );
            return;
        }

        _timeSinceDamage += deltaTime;
        const float32 shieldRegenTime = computeRegenTime( _timeSinceDamage, _settings._shieldRegenDelaySeconds, deltaTime );
        _shield                       = MathUtil::min( _settings._maxShield, _shield + _settings._shieldRegenRate * shieldRegenTime );
        const float32 healthRegenTime = computeRegenTime( _timeSinceDamage, _settings._healthRegenDelaySeconds, deltaTime );
        _health                       = MathUtil::min( _settings._maxHealth, _health + _settings._healthRegenRate * healthRegenTime );

        if ( _settings._poiseMax <= 0.0f )
            return;
        if ( isPoiseBroken() )
        {
            if ( _poiseBreak.update( frameTime ) )
            {
                _poise                = _settings._poiseMax;
                _timeSincePoiseDamage = 0.0f;
                pushEvent( HealthEventKind::PoiseRecovered, 0.0f, nullopt );
            }
            return;
        }
        _timeSincePoiseDamage += deltaTime;
        const float32 poiseRegenTime = computeRegenTime( _timeSincePoiseDamage, _settings._poiseRegenDelaySeconds, deltaTime );
        _poise                       = MathUtil::min( _settings._poiseMax, _poise + _settings._poiseRegenRate * poiseRegenTime );
    }

    bool HealthStateMachine::startRevive( int32 reviverID, float32 speedScale )
    {
        if ( _state != LifeState::Downed )
            return false;
        _reviveSpeedScale = MathUtil::max( speedScale, 0.0f ); // NaN 은 0(멈춘 부활)이다. 앞에 두면 진행이 NaN 이 돼 끝나지 않는다
        _reviverID        = reviverID;
        if ( isReviving() == false )
        {
            _bReviving = SW_TRUE;
            pushEvent( HealthEventKind::ReviveStarted, 0.0f, reviverID );
        }
        if ( _settings._reviveTimeSeconds <= Duration::zero() )
            finishRevive();
        return true;
    }

    void HealthStateMachine::stopRevive()
    {
        if ( isReviving() == false )
            return;
        _bReviving        = SW_FALSE;
        _reviverID        = constant::invalid_index::kInt32;
        _reviveSpeedScale = 1.0f;
        if ( _settings._bKeepReviveProgress == SW_FALSE )
            _reviveElapsed = 0.0f;
    }

    void HealthStateMachine::setInvulnerable( Duration duration )
    {
        _invulnerable.extendTo( duration );
    }

    void HealthStateMachine::kill( optional<int32> instigatorID )
    {
        if ( _state == LifeState::Dead )
            return;
        enterDead( std::move( instigatorID ) );
    }

    void HealthStateMachine::pollEvents( vector<HealthEvent>& outListEvent )
    {
        _eventBuffer.moveAllTo( outListEvent );
    }

    float32 HealthStateMachine::getHealthRatio() const
    {
        return DepletingValue::ratio( _health, _settings._maxHealth );
    }

    float32 HealthStateMachine::getReviveProgress() const
    {
        if ( _settings._reviveTimeSeconds <= Duration::zero() )
            return _state == LifeState::Downed ? 0.0f : 1.0f;
        return MathUtil::saturate( _reviveElapsed / _settings._reviveTimeSeconds.toSecondsFloat32() );
    }

    void HealthStateMachine::enterDowned( optional<int32> instigatorID )
    {
        _state        = LifeState::Downed;
        _health       = 0.0f;
        _shield       = 0.0f;
        _downedHealth = _settings._downedHealth;
        _poiseBreak.clear();
        _reviveElapsed = 0.0f;
        _reviverID     = constant::invalid_index::kInt32;
        _bReviving     = SW_FALSE;
        ++_downCount;
        pushEvent( HealthEventKind::Downed, 0.0f, std::move( instigatorID ) );
    }

    void HealthStateMachine::enterDead( optional<int32> instigatorID )
    {
        _state        = LifeState::Dead;
        _health       = 0.0f;
        _shield       = 0.0f;
        _downedHealth = 0.0f;
        _poiseBreak.clear();
        _reviverID = constant::invalid_index::kInt32;
        _bReviving = SW_FALSE;
        pushEvent( HealthEventKind::Died, 0.0f, std::move( instigatorID ) );
    }

    void HealthStateMachine::finishRevive()
    {
        const int32 reviverID = _reviverID;
        _state                = LifeState::Alive;
        _health               = _settings._maxHealth * _settings._reviveHealthRatio;
        _shield               = 0.0f;
        _downedHealth         = 0.0f;
        _poise                = _settings._poiseMax;
        _timeSinceDamage      = 0.0f;
        _timeSincePoiseDamage = 0.0f;
        _reviveElapsed        = 0.0f;
        _reviveSpeedScale     = 1.0f;
        _reviverID            = constant::invalid_index::kInt32;
        _bReviving            = SW_FALSE;
        _invulnerable.extendTo( _settings._invulnerableAfterReviveSeconds );
        pushEvent( HealthEventKind::Revived, _health, reviverID );
    }

    void HealthStateMachine::pushEvent( HealthEventKind type, float32 amount, optional<int32> instigatorID )
    {
        HealthEvent event;
        event._type         = type;
        event._amount       = amount;
        event._instigatorID = std::move( instigatorID );
        _eventBuffer.push( event );
    }

    void HealthStateMachine::serializeState( StateIO& io )
    {
        io.reflected( *this ); // 칸마다의 범위 · 열거자는 `PROPERTY( Min · Max )` 와 열거 리플렉션이, 남은 시간은 `Countdown` 의 코덱이 지킨다
    }

    void HealthStateMachine::validateRead( ValidationContext& context ) const
    {
        const bool bWithinSettings = _health <= _settings._maxHealth && _shield <= _settings._maxShield && _downedHealth <= _settings._downedHealth; // 칸 사이 검사 — 상한은 설정이다
        if ( bWithinSettings == false )
            context.addError( "health state is above its settings" );
    }

    namespace
    {
        struct HealthStateMachineInternal
        {
            static void finishRead( void* pValuePointer ) { static_cast<HealthStateMachine*>( pValuePointer )->discardEvents(); }
        };
    } // namespace

    // 체력을 칸으로 든 형식의 상태 읽기도 읽기 전 알림을 버리게 형식에 단다. 설정 · 피해 면역(개발 스위치)은 칸이 아니라 그대로 남는다.
    SW_SERIALIZE_POST_READ( sw::HealthStateMachine, HealthStateMachine, &HealthStateMachineInternal::finishRead );
} // namespace sw
