#include "pch.h"

#include "Game/Framework/Kits/Genre/RPG/OpenWorldWestern/WesternHorse.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Math/MathUtil.h"

#include "Engine/Data/Serialization/Serializer/Archive.h"
#include "Engine/Data/Serialization/Serializer/StateIO.h"

#include "Game/Framework/Kits/Genre/RPG/OpenWorldWestern/WesternCatalog.h"
#include "Game/Framework/Kits/Genre/RPG/OpenWorldWestern/WesternSurvival.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/Item/ItemCatalog.h"

#include "Foundation/Reflection/ReflectTypeName.h"

namespace sw
{
    namespace
    {
        struct WesternHorseInternal
        {
            static const hashed_string& getHealthName()
            {
                static const hashed_string s_name( "health" );
                return s_name;
            }

            static const hashed_string& getStaminaName()
            {
                static const hashed_string s_name( "stamina" );
                return s_name;
            }

            /** @brief 질주한 걸음에 1 인 환경 값입니다. */
            static const hashed_string& getGallopName()
            {
                static const hashed_string s_name( "gallop" );
                return s_name;
            }

            /** @brief 코어 둘은 게임 시간으로 줄고, 질주한 걸음에는 더 줍니다. */
            [[nodiscard]] static bool tryMakeCoreNeeds( const WesternHorseDef& def, NeedCatalog& outCatalog )
            {
                for ( const hashed_string* pName : { &getHealthName(), &getStaminaName() } )
                {
                    NeedDef need{};
                    need._id   = *pName;
                    need._max  = WesternHorse::kCoreMax;
                    need._rate = -def._coreDrainPerHour;
                    NeedStressDef gallop{};
                    gallop._input = getGallopName();
                    gallop._rate  = def._gallopCoreDrainPerHour;
                    need._listStress.push_back( gallop );
                    if ( outCatalog.addNeed( need ) == false )
                        return false;
                }
                return true;
            }
        };
    } // namespace

    // 코어 자르기 · 회복 배율(`WesternSurvivalDef`)을 플레이어와 함께 쓰므로 상한이 같아야 한다.
    static_assert( WesternHorse::kCoreMax == WesternSurvival::kCoreMax, "말과 플레이어의 코어 상한이 다르다" );

    WesternHorse::WesternHorse( const WesternCatalog& catalog, const ItemCatalog& items, const WesternHorseDef& def, NeedCatalog coreNeeds, const RegenGauge& health, const RegenGauge& stamina, uint32 seed )
        : _eventBuffer{}
        , _pCatalog{ &catalog }
        , _pItemCatalog{ &items }
        , _pDef{ &def }
        , _coreNeeds{ std::move( coreNeeds ) }
        , _hoursSinceBrush{ catalog.getBondExperience()._brushCooldownHours }
        , _health{ health }
        , _stamina{ stamina }
    {
        _needs.reset( _coreNeeds );
        _random.setSeed( seed );
        applyBondLevel( getBondLevel() );
        _eventBuffer.clear(); // 첫 단계는 알리지 않는다
    }

    optional<WesternHorse> WesternHorse::make( const WesternCatalog& catalog, const ItemCatalog& items, const hashed_string& horseID, uint32 seed )
    {
        const WesternHorseDef* pDef = catalog.findHorse( horseID );
        if ( pDef == nullptr )
            return nullopt;
        RegenGaugeRules healthSettings;
        healthSettings._max        = pDef->_health;
        healthSettings._regenRate  = pDef->_health * pDef->_healthRegenRatio;
        healthSettings._regenDelay = pDef->_healthRegenDelay;
        RegenGaugeRules staminaSettings;
        staminaSettings._max              = pDef->_stamina;
        staminaSettings._regenRate        = pDef->_stamina * pDef->_staminaRegenRatio;
        staminaSettings._regenDelay       = pDef->_staminaRegenDelay;
        staminaSettings._drainPerSecond   = pDef->_gallopDrain;
        staminaSettings._exhaustThreshold = pDef->_stamina * pDef->_exhaustRatio; // 바닥나면 이 비율까지 쉬어야 다시 달릴 수 있다
        RegenGauge health;
        RegenGauge stamina;
        if ( health.initialize( healthSettings ) == false || stamina.initialize( staminaSettings ) == false )
            return nullopt; // 게이지 설정이 거절된 말은 서지 않는다
        NeedCatalog coreNeeds;
        if ( WesternHorseInternal::tryMakeCoreNeeds( *pDef, coreNeeds ) == false )
            return nullopt;
        return WesternHorse{ catalog, items, *pDef, std::move( coreNeeds ), health, stamina, seed };
    }

    void WesternHorse::update( GameSeconds frameTime, float32 gameHours )
    {
        const float32 deltaTime = frameTime.count();
        if ( deltaTime > 0.0f )
        {
            _health.setRegenScale( _pCatalog->getSurvival().computeRegenScale( getHealthCore() ) );
            _stamina.setRegenScale( _pCatalog->getSurvival().computeRegenScale( getStaminaCore() ) );
            _health.update( frameTime );
            _stamina.update( frameTime );
            _fear = MathUtil::max( 0.0f, _fear - _pDef->_fearDecayPerSecond * deltaTime );
            if ( _bRidden != SW_FALSE )
                addBondXP( _pCatalog->getBondExperience()._ridePerSecond * deltaTime );
        }
        if ( gameHours > 0.0f )
        {
            NeedEnvironment environment{};
            environment.set( WesternHorseInternal::getGallopName(), _bGalloping != SW_FALSE ? 1.0f : 0.0f );
            _needs.advance( _coreNeeds, gameHours, environment );
            _hoursSinceBrush += gameHours;
        }
        _bGalloping = SW_FALSE;
    }

    bool WesternHorse::gallop( float32 deltaTime )
    {
        const bool bWasLocked = _stamina.isExhausted();
        const bool bGalloping = _stamina.drain( deltaTime );
        _bGalloping           = bWasLocked ? SW_FALSE : SW_TRUE; // 탈진해 달리지 못한 걸음은 질주가 아니다(코어가 더 줄지 않는다)
        if ( bGalloping == false && bWasLocked == false )
        {
            WesternHorseEvent event;
            event._kind = WesternHorseEvent::Kind::Exhausted;
            _eventBuffer.push( event );
        }
        return bGalloping;
    }

    bool WesternHorse::brush()
    {
        const WesternBondExperience& bondExperience = _pCatalog->getBondExperience();
        if ( _hoursSinceBrush < bondExperience._brushCooldownHours )
            return false;
        _hoursSinceBrush = 0.0f;
        addBondXP( bondExperience._brush );
        return true;
    }

    bool WesternHorse::feed( const hashed_string& foodID )
    {
        const WesternFoodFragment* pFood = _pItemCatalog->findFragment<WesternFoodFragment>( foodID );
        if ( pFood == nullptr )
            return false;
        (void)_needs.addValue( _coreNeeds, WesternHorseInternal::getHealthName(), pFood->_healthCore ); // 바뀐 양은 쓰지 않는다
        (void)_needs.addValue( _coreNeeds, WesternHorseInternal::getStaminaName(), pFood->_staminaCore );
        _health.restore( pFood->_health );
        _stamina.restore( pFood->_stamina );
        addBondXP( pFood->_bond > 0.0f ? pFood->_bond : _pCatalog->getBondExperience()._feed );
        return true;
    }

    WesternHorseReaction WesternHorse::frighten( float32 amount )
    {
        if ( amount <= 0.0f )
            return WesternHorseReaction::Calm;
        const float32 resist = MathUtil::saturate( computeFearResist() );
        _fear += amount * ( 1.0f - resist );
        if ( _fear < kFearThreshold )
            return WesternHorseReaction::Calm;
        _fear = 0.0f;
        WesternHorseEvent event;
        // 탄 사람이 있을 때만 떨어뜨릴 수 있다. 난수는 항상 하나 쓴다(탔는지와 상관없이 같은 수열이 나온다).
        const bool bBuck = _random.nextChance( ( 1.0f - resist ) * _pDef->_buckChanceScale ) && _bRidden != SW_FALSE;
        event._kind      = bBuck ? WesternHorseEvent::Kind::ThrewRider : WesternHorseEvent::Kind::Spooked;
        _eventBuffer.push( event );
        if ( bBuck )
            _bRidden = SW_FALSE;
        return bBuck ? WesternHorseReaction::Bucked : WesternHorseReaction::Rearing;
    }

    WesternHorseReaction WesternHorse::takeDamage( float32 amount )
    {
        (void)_health.reduce( amount );
        const bool bCollapsed = _health.getValue() <= 0.0f && _bRidden != SW_FALSE; // 탈진 잠금은 품종의 문턱이 정하므로 값으로 본다
        if ( bCollapsed == false )
            return WesternHorseReaction::Calm;
        WesternHorseEvent event;
        event._kind = WesternHorseEvent::Kind::ThrewRider;
        _eventBuffer.push( event );
        _bRidden = SW_FALSE;
        return WesternHorseReaction::Bucked;
    }

    bool WesternHorse::calm()
    {
        if ( _fear <= 0.0f )
            return false;
        _fear = 0.0f;
        addBondXP( _pCatalog->getBondExperience()._calm );
        return true;
    }

    bool WesternHorse::canUseFood( const hashed_string& foodID ) const
    {
        const WesternFoodFragment* pFood = _pItemCatalog->findFragment<WesternFoodFragment>( foodID );
        if ( pFood == nullptr )
            return false;
        const bool bHealthCore  = pFood->_healthCore > 0.0f && getHealthCore() + pFood->_healthCore <= kCoreMax;
        const bool bStaminaCore = pFood->_staminaCore > 0.0f && getStaminaCore() + pFood->_staminaCore <= kCoreMax;
        const bool bHealth      = pFood->_health > 0.0f && _health.getValue() + pFood->_health <= _health.getMax();
        const bool bStamina     = pFood->_stamina > 0.0f && _stamina.getValue() + pFood->_stamina <= _stamina.getMax();
        return bHealthCore || bStaminaCore || bHealth || bStamina;
    }

    bool WesternHorse::isCareActivity( const hashed_string& activityID )
    {
        for ( const utf8* pCareActivity : kArrCareActivity )
        {
            if ( activityID == hashed_string( pCareActivity ) )
                return true;
        }
        return false;
    }

    bool WesternHorse::canCare( const hashed_string& activityID, const hashed_string& foodID ) const
    {
        if ( activityID == hashed_string( kCalmActivity ) )
            return _fear > 0.0f;
        if ( activityID == hashed_string( kBrushActivity ) )
        {
            const bool bCooled = _hoursSinceBrush >= _pCatalog->getBondExperience()._brushCooldownHours;
            return _bRidden == SW_FALSE && bCooled; // 탄 채로는 솔질할 수 없다(달래기 · 먹이만)
        }
        return activityID == hashed_string( kFeedActivity ) && canUseFood( foodID );
    }

    bool WesternHorse::applyCare( const hashed_string& activityID, const hashed_string& foodID )
    {
        if ( canCare( activityID, foodID ) == false )
            return false;
        if ( activityID == hashed_string( kCalmActivity ) )
            return calm();
        if ( activityID == hashed_string( kBrushActivity ) )
            return brush();
        return feed( foodID );
    }

    bool WesternHorse::breed( WesternHorse& partner )
    {
        const WesternBreedingDef& rule   = _pCatalog->getBreeding();
        const bool                bLevel = getBondLevel() >= rule._bondLevel && partner.getBondLevel() >= rule._bondLevel;
        const bool                bLeft  = _breedCount < rule._maxBreed && partner._breedCount < rule._maxBreed;
        const bool                bPair  = &partner != this && bLevel;
        if ( bPair == false || bLeft == false )
            return false;
        const int32 step = _random.nextChance( rule._upChance ) ? 1 : 0;
        _generation      = MathUtil::min( rule._maxGeneration, MathUtil::min( _generation, partner._generation ) + step );
        ++partner._breedCount;
        _breedCount  = 0;
        _bond        = BondValue{};
        _bondXPCarry = 0.0f;
        _listAbility.clear();
        _hoursSinceBrush = _pCatalog->getBondExperience()._brushCooldownHours;
        applyBondLevel( getBondLevel() );
        return true;
    }

    void WesternHorse::addBondXP( float32 amount )
    {
        if ( amount <= 0.0f )
            return;
        // 기반 레벨 진행은 정수 경험치를 쓴다. 소수(초당 타기)는 1이 될 때까지 따로 보관한다.
        const float32 total = _bondXPCarry + amount;
        const int64   whole = MathUtil::roundToIntClamped<int64>( MathUtil::floor( total ) );
        _bondXPCarry        = total - static_cast<float32>( whole );
        if ( whole <= 0 )
            return;
        const ExperienceCurve& curve    = _pCatalog->getBondCurve();
        const int32            oldLevel = curve.computeLevel( _bond._value );
        (void)_bond.add( whole, 0, computeMaxBondXP() ); // 바뀐 양은 쓰지 않는다
        if ( curve.computeLevel( _bond._value ) > oldLevel )
            applyBondLevel( getBondLevel() );
    }

    int32 WesternHorse::computeMaxBondXP() const
    {
        const ExperienceCurve& curve = _pCatalog->getBondCurve();
        return static_cast<int32>( MathUtil::clamp<int64>( curve.computeTotalXP( curve.getMaxLevel() ), 0, MathUtil::kMaxInt32 ) );
    }

    bool WesternHorse::hasAbility( const hashed_string& abilityID ) const
    {
        return VectorUtil::contains( _listAbility, abilityID );
    }

    float32 WesternHorse::getHealthCore() const
    {
        return _needs.getValue( WesternHorseInternal::getHealthName() );
    }

    float32 WesternHorse::getStaminaCore() const
    {
        return _needs.getValue( WesternHorseInternal::getStaminaName() );
    }

    void WesternHorse::pollEvents( vector<WesternHorseEvent>& outListEvent )
    {
        _eventBuffer.takeAll( outListEvent );
    }

    void WesternHorse::serializeState( StateIO& io )
    {
        hashed_string horseID = _pDef->_id;
        io.value( horseID ); // 리플렉션 밖 값 — 품종 포인터는 id 로 싣는다
        if ( io.isOk() == false )
            return;
        // 품종이 다르면 그 품종으로 새로 만들어 게이지 설정을 맞춘다(값은 아래에서 덮어쓴다).
        if ( io.isReading() && _pDef->_id != horseID )
        {
            optional<WesternHorse> breed = make( *_pCatalog, *_pItemCatalog, horseID, 1 );
            if ( io.validate( breed.has_value() ) == false )
                return;
            *this = std::move( *breed );
        }
        io.reflected( *this ); // 난수 · 체력 · 스태미나 게이지도 반사 칸이다
        if ( io.isWriting() || io.isOk() == false )
            return;
        // 카탈로그 · 칸 사이 검사만 손으로 — 칸마다의 범위(코어, 공포, 솔질, 깃발)는 `PROPERTY( Min · Max )` 가 지킨다. 유대의 상한은 카탈로그가 정한다.
        const bool bBondInRange = 0 <= _bond._value && _bond._value <= computeMaxBondXP();
        io.validate( _bondXPCarry < 1.0f && bBondInRange );
        io.validate( hasUnlockedAbilities() );
        io.validate( _needs.isMatching( _coreNeeds ) );
        _eventBuffer.clear();
    }

    bool WesternHorse::hasUnlockedAbilities() const
    {
        if ( VectorUtil::findDuplicate( _listAbility ) != nullptr )
            return false;
        const int32 bondLevel = getBondLevel();
        for ( const hashed_string& ability : _listAbility )
        {
            const bool bUnlocked = ContainerUtil::containsIf( _pCatalog->getBondLevels(), [bondLevel, &ability]( const WesternBondLevelDef& bond )
            { return bond._level <= bondLevel && VectorUtil::contains( bond._listUnlock, ability ); } );
            if ( bUnlocked == false )
                return false;
        }
        return true;
    }

    int32 WesternHorse::getBondLevel() const
    {
        const int32 progressLevel = _pCatalog->getBondCurve().computeLevel( _bond._value );
        if ( _pCatalog->getBondLevels().empty() )
            return progressLevel;
        const vector<WesternBondLevelDef>& listBond = _pCatalog->getBondLevels();
        const int32                        index    = MathUtil::clamp( progressLevel - 1, 0, static_cast<int32>( listBond.size() ) - 1 );
        return listBond[static_cast<size_t>( index )]._level;
    }

    void WesternHorse::applyBondLevel( int32 level )
    {
        float32 staminaBonus = 0.0f;
        float32 healthBonus  = 0.0f;
        for ( const WesternBondLevelDef& bond : _pCatalog->getBondLevels() )
        {
            if ( bond._level > level )
                break;
            staminaBonus = bond._staminaBonus;
            healthBonus  = bond._healthBonus;
            for ( const hashed_string& unlock : bond._listUnlock )
            {
                if ( hasAbility( unlock ) )
                    continue;
                _listAbility.push_back( unlock );
                WesternHorseEvent event;
                event._kind    = WesternHorseEvent::Kind::AbilityUnlocked;
                event._ability = unlock;
                event._value   = bond._level;
                _eventBuffer.push( event );
            }
        }
        const float32 generationRatio = _pCatalog->getBreeding()._bonusPerGeneration * static_cast<float32>( _generation - 1 );
        _stamina.setMaxBonus( staminaBonus + _pDef->_stamina * generationRatio );
        _health.setMaxBonus( healthBonus + _pDef->_health * generationRatio );
        WesternHorseEvent event;
        event._kind  = WesternHorseEvent::Kind::BondLevelUp;
        event._value = level;
        _eventBuffer.push( event );
    }

    float32 WesternHorse::computeFearResist() const
    {
        const float32              courage = _pDef->_courage;
        const WesternBondLevelDef* pBond   = _pCatalog->findBondLevel( getBondLevel() );
        return pBond != nullptr ? courage + pBond->_fearResist : courage;
    }
} // namespace sw
