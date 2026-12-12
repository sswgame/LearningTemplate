#include "pch.h"

#include "Game/Framework/Kits/Genre/Action/ActionAdventure/AdventureVitals.h"

#include "Core/Math/MathUtil.h"

#include "Engine/Serialization/Serializer/Archive.h"
#include "Engine/Serialization/Serializer/SerializePostReadEntry.h"

#include "Game/Framework/Runtime/Base/GameData/ConfigRangeUtil.h"

#include "Foundation/Reflection/ReflectionValidation.h"
#include "Foundation/Reflection/TypeFqn.h"

namespace sw
{
    AdventureVitals::AdventureVitals()
        : _settings{}
    {
        // 기본 설정은 선언된 범위 안이다(테스트 `AdventureVitalsTest.RefusesOutOfRangeSettingsInsteadOfClamping` 이 지킨다).
        const bool bDefaultsAccepted = initialize( AdventureVitalsRules{} );
        SW_ASSERT( bDefaultsAccepted );
        (void)bDefaultsAccepted;
    }

    bool AdventureVitals::initialize( const AdventureVitalsRules& settings )
    {
        if ( ConfigRangeUtil::acceptRanges( settings, "AdventureVitals" ) == false )
            return false;

        // 따로 만들어 모두 받아들여질 때만 바꾼다 — 하나라도 거절되면 상태는 그대로다.
        HealthRules healthSettings;
        healthSettings._maxHealth = static_cast<float32>( settings._startHeartCount * kQuartersPerHeart );
        RegenGaugeRules magicSettings;
        magicSettings._max       = settings._magicMax;
        magicSettings._regenRate = 0.0f; // 마법은 저절로 차지 않는다(항아리나 물약으로 채운다)
        RegenGaugeRules staminaSettings;
        staminaSettings._max               = settings._staminaMax;
        staminaSettings._regenRate         = settings._staminaRegenRate;
        staminaSettings._regenDelaySeconds = settings._staminaRegenDelaySeconds;
        staminaSettings._exhaustThreshold  = settings._staminaRecoverLevel;
        HealthStateMachine health;
        RegenGauge         magic;
        RegenGauge         stamina;
        const bool         bHealthAccepted  = health.initialize( healthSettings );
        const bool         bMagicAccepted   = magic.initialize( magicSettings );
        const bool         bStaminaAccepted = stamina.initialize( staminaSettings );
        const bool         bAllAccepted     = bHealthAccepted && bMagicAccepted && bStaminaAccepted;
        if ( bAllAccepted == false )
            return false;

        _settings        = settings;
        _heartCount      = settings._startHeartCount;
        _heartPieceCount = 0;
        _bMagicUpgraded  = SW_FALSE;
        _health          = health;
        _magic           = magic;
        _stamina         = stamina;
        return true;
    }

    bool AdventureVitals::resetHealth()
    {
        HealthRules health;
        health._maxHealth = static_cast<float32>( _heartCount * kQuartersPerHeart );
        return _health.initialize( health );
    }

    bool AdventureVitals::applyDamage( int32 quarters )
    {
        if ( quarters <= 0 )
            return false;
        const HealthDamageResult result = _health.applyDamage( static_cast<float32>( quarters ) );
        return result._bDied == SW_TRUE;
    }

    int32 AdventureVitals::heal( int32 quarters )
    {
        if ( quarters <= 0 )
            return 0;
        return MathUtil::roundToInt<int32>( _health.heal( static_cast<float32>( quarters ) ) );
    }

    bool AdventureVitals::addHeartPiece()
    {
        if ( _heartCount >= _settings._maxHeartCount )
            return false;
        ++_heartPieceCount;
        if ( _heartPieceCount < _settings._piecesPerHeart )
            return false;
        _heartPieceCount = 0;
        return addHeartContainer();
    }

    bool AdventureVitals::addHeartContainer()
    {
        if ( _heartCount >= _settings._maxHeartCount )
            return false;
        ++_heartCount;
        _health.setMaxHealth( static_cast<float32>( _heartCount * kQuartersPerHeart ), true ); // 새 그릇은 가득 찬 상태로 시작한다(알림과 상태는 그대로 둔다)
        return true;
    }

    bool AdventureVitals::upgradeMagic()
    {
        if ( _bMagicUpgraded == SW_TRUE )
            return false;
        _bMagicUpgraded = SW_TRUE;
        _magic.setMaxBonus( _settings._magicUpgrade );
        return true;
    }

    AdventureStaminaResult AdventureVitals::updateStamina( AdventureStaminaAction action, GameSeconds frameTime )
    {
        const float32 deltaTime = frameTime.count();
        float32       rate      = 0.0f;
        switch ( action )
        {
            case AdventureStaminaAction::Idle:
            {
                _stamina.update( frameTime );
                return AdventureStaminaResult::Continue;
            }
            case AdventureStaminaAction::Climb:
            {
                rate = _settings._climbDrain;
                break;
            }
            case AdventureStaminaAction::Sprint:
            {
                rate = _settings._sprintDrain;
                break;
            }
            case AdventureStaminaAction::Glide:
            {
                rate = _settings._glideDrain;
                break;
            }
            case AdventureStaminaAction::Swim:
            {
                rate = _settings._swimDrain;
                break;
            }
        }
        if ( _stamina.drain( rate, deltaTime ) )
            return AdventureStaminaResult::Continue;
        switch ( action )
        {
            case AdventureStaminaAction::Climb:
            case AdventureStaminaAction::Glide:
            {
                return AdventureStaminaResult::Fall;
            }
            case AdventureStaminaAction::Swim:
            {
                (void)applyDamage( _settings._drownDamage ); // 죽었는지는 체력이 판단한다. 여기서는 빠졌다는 결과만 알린다
                _stamina.refill();                           // 물가로 돌아가면 다시 헤엄칠 수 있다
                return AdventureStaminaResult::Drown;
            }
            default:
            {
                return AdventureStaminaResult::Stop;
            }
        }
    }

    bool AdventureVitals::addStaminaVessel()
    {
        const float32 bonus = _stamina.getMaxBonus();
        if ( bonus + _settings._staminaVessel > _settings._staminaVesselMax + 0.001f )
            return false;
        _stamina.setMaxBonus( bonus + _settings._staminaVessel );
        return true;
    }

    int32 AdventureVitals::computeHealthQuarters() const
    {
        return MathUtil::roundToInt<int32>( _health.getHealth() );
    }

    void AdventureVitals::serializeState( StateIO& io )
    {
        io.reflected( *this ); // 칸마다의 바닥은 `PROPERTY( Min · Max )`, 설정이 정하는 상한은 `validateRead`, 체력 최대값은 `finishStateRead` 가 맡는다
    }

    void AdventureVitals::validateRead( ValidationContext& context ) const
    {
        // 값은 하트 수와 그릇이 정한 최대를 넘지 못하고, 두 배 마법을 받지 않았으면 마법 보너스가 없다(게이지는 보너스 상한을 보지 않는다).
        const bool bWithinSettings = _heartCount <= _settings._maxHeartCount && _heartPieceCount < _settings._piecesPerHeart;
        const bool bWithinMax      = _health.getHealth() <= static_cast<float32>( getMaxHealthQuarters() ) && _magic.getValue() <= _magic.getMax() && _stamina.getValue() <= _stamina.getMax();
        const bool bBonusValid     = 0.0f <= _magic.getMaxBonus() && 0.0f <= _stamina.getMaxBonus() && _stamina.getMaxBonus() <= _settings._staminaVesselMax + 0.001f &&
                                 ( _bMagicUpgraded == SW_TRUE || _magic.getMaxBonus() <= 0.0f );
        const bool bVitalsValid = bWithinSettings && bWithinMax && bBonusValid;
        if ( bVitalsValid == false )
            context.addError( "adventure vitals are outside their settings" );
    }

    void AdventureVitals::finishStateRead()
    {
        const float32 maxHealth      = static_cast<float32>( _heartCount * kQuartersPerHeart );
        const bool    bHeartsInRange = 1 <= _heartCount && _heartCount <= _settings._maxHeartCount;
        if ( bHeartsInRange == false || _health.getHealth() > maxHealth )
            return; // 설정을 두면 읽기 검사가 거절한다(여기서 설정 오류 로그를 남기지 않는다)
        HealthRules rules = _health.getSettings();
        rules._maxHealth  = maxHealth;
        (void)_health.replaceSettings( rules ); // 실드 · 출혈 체력이 넘으면 오류를 남기고 설정을 둔다 — 그 체력의 읽기 검사가 거절한다
    }

    namespace
    {
        struct AdventureVitalsInternal
        {
            static void finishRead( void* pValuePointer ) { static_cast<AdventureVitals*>( pValuePointer )->finishStateRead(); }
        };
    } // namespace

    // 몸을 칸으로 든 형식(판 진행 · 디렉터)의 상태 읽기도 체력 최대값을 다시 세우게 형식에 단다.
    SW_SERIALIZE_POST_READ( sw::AdventureVitals, AdventureVitals, &AdventureVitalsInternal::finishRead );
} // namespace sw
