#include "pch.h"

#include "Game/Framework/Kits/Genre/Action/ActionAdventure/AdventureVitals.h"

#include "Core/Container/EnumArray.h"
#include "Core/Math/MathUtil.h"

#include "Engine/Data/Serialization/Serializer/Archive.h"
#include "Engine/Data/Serialization/Serializer/SerializePostReadEntry.h"

#include "Game/Framework/Runtime/Base/GameData/ConfigRangeUtil.h"

#include "Foundation/Reflection/ReflectTypeName.h"
#include "Foundation/Reflection/ReflectionValidation.h"

namespace sw
{
    namespace
    {
        struct AdventureVitalsInternal
        {
            static const hashed_string& getMagicID()
            {
                static const hashed_string kID{ "magic" };
                return kID;
            }

            static const hashed_string& getStaminaID()
            {
                static const hashed_string kID{ "stamina" };
                return kID;
            }

            /** @brief 설정 값으로 마력 · 지구력 표를 만듭니다. 마력은 저절로 차지 않는다(항아리나 물약으로 채운다). 시간 단위는 초입니다. */
            static bool tryMakeNeedCatalog( const AdventureVitalsRules& settings, NeedCatalog& outCatalog )
            {
                NeedDef magic{};
                magic._id  = getMagicID();
                magic._max = settings._magicMax;
                NeedDef stamina{};
                stamina._id                 = getStaminaID();
                stamina._max                = settings._staminaMax;
                stamina._rate               = settings._staminaRegenRate;
                stamina._recoveryDelayUnits = settings._staminaRegenDelay.toSecondsFloat32();
                stamina._exhaustRecover     = settings._staminaRecoverLevel;
                return outCatalog.addNeed( magic ) && outCatalog.addNeed( stamina );
            }
        };

        /** @brief 행동 하나가 쓰는 스태미나와, 다 썼을 때의 결과입니다. 소모 칸이 nullptr 이면 쓰지 않고 다시 찹니다. */
        struct AdventureStaminaRow
        {
            float32 AdventureVitalsRules::* _pDrain;
            AdventureStaminaResult          _exhausted;
        };

        constexpr EnumArray<AdventureStaminaAction, AdventureStaminaRow> kAdventureStaminaRows = EnumArray<AdventureStaminaAction, AdventureStaminaRow>::makeKeyed( {
            {  AdventureStaminaAction::Idle,                         { nullptr, AdventureStaminaResult::Continue }},
            { AdventureStaminaAction::Climb,  { &AdventureVitalsRules::_climbDrain, AdventureStaminaResult::Fall }},
            {AdventureStaminaAction::Sprint, { &AdventureVitalsRules::_sprintDrain, AdventureStaminaResult::Stop }},
            { AdventureStaminaAction::Glide,  { &AdventureVitalsRules::_glideDrain, AdventureStaminaResult::Fall }},
            {  AdventureStaminaAction::Swim,  { &AdventureVitalsRules::_swimDrain, AdventureStaminaResult::Drown }},
        } );
    } // namespace

    AdventureVitals::AdventureVitals()
        : _settings{}
    {
        // 기본 설정은 선언된 범위 안이다(테스트 `AdventureVitalsTest.RefusesOutOfRangeSettingsInsteadOfClamping` 이 지킨다).
        [[maybe_unused]] const bool bDefaultsAccepted = initialize( AdventureVitalsRules{} );
        SW_ASSERT( bDefaultsAccepted );
    }

    bool AdventureVitals::initialize( const AdventureVitalsRules& settings )
    {
        if ( ConfigRangeUtil::validateRanges( settings, "AdventureVitals" ) == false )
            return false;

        // 따로 만들어 모두 받아들여질 때만 바꾼다 — 하나라도 거절되면 상태는 그대로다.
        HealthRules        healthSettings = HealthRules::fromMaxHealth( static_cast<float32>( settings._startHeartCount * kQuartersPerHeart ) );
        HealthStateMachine health;
        NeedCatalog        needCatalog;
        const bool         bHealthAccepted = health.initialize( healthSettings );
        const bool         bNeedsAccepted  = AdventureVitalsInternal::tryMakeNeedCatalog( settings, needCatalog );
        if ( bHealthAccepted == false || bNeedsAccepted == false )
            return false;

        _settings        = settings;
        _heartCount      = settings._startHeartCount;
        _heartPieceCount = 0;
        _bMagicUpgraded  = SW_FALSE;
        _health          = std::move( health );
        _needCatalog     = std::move( needCatalog );
        _needs.reset( _needCatalog );
        return true;
    }

    bool AdventureVitals::revive()
    {
        HealthRules health = HealthRules::fromMaxHealth( static_cast<float32>( getMaxHealthQuarters() ) );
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
        _health.setMaxHealth( static_cast<float32>( getMaxHealthQuarters() ), true ); // 새 그릇은 가득 찬 상태로 시작한다(알림과 상태는 그대로 둔다)
        return true;
    }

    bool AdventureVitals::upgradeMagic()
    {
        if ( _bMagicUpgraded == SW_TRUE )
            return false;
        _bMagicUpgraded = SW_TRUE;
        _needs.setMaxBonus( _needCatalog, AdventureVitalsInternal::getMagicID(), _settings._magicUpgrade );
        return true;
    }

    AdventureStaminaResult AdventureVitals::updateStamina( AdventureStaminaAction action, GameSeconds frameTime )
    {
        const float32              deltaTime = frameTime.count();
        const AdventureStaminaRow& row       = kAdventureStaminaRows[action];
        if ( row._pDrain == nullptr )
        {
            _needs.advance( _needCatalog, deltaTime, NeedEnvironment{} );
            return row._exhausted;
        }
        const float32        rate      = _settings.*row._pDrain;
        const hashed_string& staminaID = AdventureVitalsInternal::getStaminaID();
        // 탈진한 동안은 깎지 않는다(회복 지연도 다시 세지 않는다).
        if ( _needs.isExhausted( staminaID ) == false )
            (void)_needs.addValue( _needCatalog, staminaID, -MathUtil::max( 0.0f, rate ) * MathUtil::max( 0.0f, deltaTime ) );
        if ( _needs.isExhausted( staminaID ) == false )
            return AdventureStaminaResult::Continue;
        if ( row._exhausted == AdventureStaminaResult::Drown )
        {
            (void)applyDamage( _settings._drownDamage ); // 죽었는지는 체력이 판단한다. 여기서는 빠졌다는 결과만 알린다
            _needs.refill( _needCatalog, staminaID );    // 물가로 돌아가면 다시 헤엄칠 수 있다
        }
        return row._exhausted;
    }

    bool AdventureVitals::addStaminaVessel()
    {
        const hashed_string& staminaID = AdventureVitalsInternal::getStaminaID();
        const NeedValue*     pStamina  = _needs.find( staminaID );
        SW_ASSERT( pStamina != nullptr );
        const float32 bonus = pStamina->_maxBonus + _settings._staminaVessel;
        if ( bonus > _settings._staminaVesselMax + MathUtil::kLooseEpsilon )
            return false;
        _needs.setMaxBonus( _needCatalog, staminaID, bonus );
        return true;
    }

    float32 AdventureVitals::getStamina() const
    {
        return _needs.getValue( AdventureVitalsInternal::getStaminaID() );
    }

    float32 AdventureVitals::getStaminaMax() const
    {
        return _needs.getMax( _needCatalog, AdventureVitalsInternal::getStaminaID() );
    }

    bool AdventureVitals::isStaminaExhausted() const
    {
        return _needs.isExhausted( AdventureVitalsInternal::getStaminaID() );
    }

    int32 AdventureVitals::computeHealthQuarters() const
    {
        return MathUtil::roundToInt<int32>( _health.getHealth() );
    }

    void AdventureVitals::validateRead( ValidationContext& context ) const
    {
        // 값은 하트 수와 그릇이 정한 최대를 넘지 못하고, 두 배 마법을 받지 않았으면 마법 보너스가 없다(수치 묶음은 보너스 상한을 보지 않는다).
        const bool bWithinSettings = _heartCount <= _settings._maxHeartCount && _heartPieceCount < _settings._piecesPerHeart;
        const bool bWithinMax      = _health.getHealth() <= static_cast<float32>( getMaxHealthQuarters() ) && _needs.isMatching( _needCatalog );
        bool       bBonusValid     = false;
        if ( bWithinMax )
        {
            const float32 magicBonus   = _needs.find( AdventureVitalsInternal::getMagicID() )->_maxBonus;
            const float32 staminaBonus = _needs.find( AdventureVitalsInternal::getStaminaID() )->_maxBonus;
            const bool    bMagicValid  = 0.0f <= magicBonus && magicBonus <= ( _bMagicUpgraded == SW_TRUE ? _settings._magicUpgrade : 0.0f );
            bBonusValid                = bMagicValid && 0.0f <= staminaBonus && staminaBonus <= _settings._staminaVesselMax + MathUtil::kLooseEpsilon;
        }
        const bool bVitalsValid = bWithinSettings && bWithinMax && bBonusValid;
        if ( bVitalsValid == false )
            context.addError( "adventure vitals are outside their settings" );
    }

    void AdventureVitals::finishStateRead()
    {
        const float32 maxHealth      = static_cast<float32>( getMaxHealthQuarters() );
        const bool    bHeartsInRange = 1 <= _heartCount && _heartCount <= _settings._maxHeartCount;
        if ( bHeartsInRange == false || _health.getHealth() > maxHealth )
            return; // 설정을 두면 읽기 검사가 거절한다(여기서 설정 오류 로그를 남기지 않는다)
        HealthRules rules = _health.getSettings();
        rules._maxHealth  = maxHealth;
        (void)_health.replaceSettings( rules ); // 실드 · 출혈 체력이 넘으면 오류를 남기고 설정을 둔다 — 그 체력의 읽기 검사가 거절한다
    }

    // 몸을 칸으로 든 형식(판 진행 · 디렉터)의 상태 읽기도 체력 최대값을 다시 세우게 형식에 단다.
    SW_SERIALIZE_POST_READ( sw::AdventureVitals, AdventureVitals, &sw::AdventureVitals::finishStateRead );
} // namespace sw
