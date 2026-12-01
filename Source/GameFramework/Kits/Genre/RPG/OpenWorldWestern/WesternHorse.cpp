#include "pch.h"

#include "GameFramework/Kits/Genre/RPG/OpenWorldWestern/WesternHorse.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Math/MathUtil.h"

#include "Engine/Reflection/TypeFqn.h"
#include "Engine/Serialization/Serializer/Archive.h"
#include "Engine/Serialization/Serializer/StateIO.h"

#include "GameFramework/Kits/Genre/RPG/OpenWorldWestern/WesternCatalog.h"
#include "GameFramework/Runtime/Foundation/GameData/DepletingValue.h"
#include "GameFramework/Runtime/Gameplay/Inventory/ItemCatalog.h"

namespace sw
{
    namespace
    {
        struct WesternHorseInternal
        {
        };
    } // namespace
} // namespace sw

namespace sw
{
    WesternHorse::WesternHorse()
        : _eventBuffer{}
        , _listAbility{}
        , _health{}
        , _stamina{}
        , _random{}
        , _pCatalog{ nullptr }
        , _pItemCatalog{ nullptr }
        , _pDef{ nullptr }
        , _healthCore{ kCoreMax }
        , _staminaCore{ kCoreMax }
        , _bond{}
        , _bondXPCarry{ 0.0f }
        , _fear{ 0.0f }
        , _hoursSinceBrush{ 0.0f }
        , _bRidden{ SW_FALSE }
        , _bGalloping{ SW_FALSE }
    {
    }

    bool WesternHorse::initialize( const WesternCatalog& catalog, const ItemCatalog& items, const hashed_string& horseID, uint32 seed )
    {
        _pCatalog     = &catalog;
        _pItemCatalog = &items;
        _pDef         = catalog.findHorse( horseID );
        if ( _pDef == nullptr )
            return false;
        RegenGaugeSettings healthSettings;
        healthSettings._max        = _pDef->_health;
        healthSettings._regenRate  = _pDef->_health * _pDef->_healthRegenRatio;
        healthSettings._regenDelay = static_cast<float32>( _pDef->_healthRegenDelaySeconds.toSeconds() );
        RegenGaugeSettings staminaSettings;
        staminaSettings._max              = _pDef->_stamina;
        staminaSettings._regenRate        = _pDef->_stamina * _pDef->_staminaRegenRatio;
        staminaSettings._regenDelay       = static_cast<float32>( _pDef->_staminaRegenDelaySeconds.toSeconds() );
        staminaSettings._drainPerSecond   = _pDef->_gallopDrain;
        staminaSettings._exhaustThreshold = _pDef->_stamina * _pDef->_exhaustRatio; // 바닥나면 이 비율까지 쉬어야 다시 달릴 수 있다
        if ( _health.initialize( healthSettings ) == false || _stamina.initialize( staminaSettings ) == false )
        {
            _pDef = nullptr; // 게이지 설정이 거절된 말은 서지 않는다(update 가 _pDef 없음으로 멈춘다)
            return false;
        }
        _random.setSeed( seed );
        _eventBuffer.clear();
        _listAbility.clear();
        _healthCore      = kCoreMax;
        _staminaCore     = kCoreMax;
        _bond            = LevelProgress{};
        _bondXPCarry     = 0.0f;
        _fear            = 0.0f;
        _hoursSinceBrush = catalog.getBondExperience()._brushCooldownHours;
        _bRidden         = SW_FALSE;
        _bGalloping      = SW_FALSE;
        applyBondLevel( getBondLevel() );
        _eventBuffer.clear(); // 첫 단계는 알리지 않는다
        return true;
    }

    void WesternHorse::update( GameSeconds frameTime, float32 gameHours )
    {
        const float32 deltaTime = frameTime.count();
        if ( _pDef == nullptr )
            return;
        if ( deltaTime > 0.0f )
        {
            _health.setRegenScale( computeRegenScale( _healthCore ) );
            _stamina.setRegenScale( computeRegenScale( _staminaCore ) );
            _health.update( frameTime );
            _stamina.update( frameTime );
            _fear = MathUtil::max( 0.0f, _fear - _pDef->_fearDecayPerSecond * deltaTime );
            if ( _bRidden != SW_FALSE )
                addBondExperience( _pCatalog->getBondExperience()._ridePerSecond * deltaTime );
        }
        if ( gameHours > 0.0f )
        {
            const float32 drain = ( _pDef->_coreDrainPerHour + ( _bGalloping != SW_FALSE ? _pDef->_gallopCoreDrainPerHour : 0.0f ) ) * gameHours;
            DepletingValue::take( _healthCore, drain );
            DepletingValue::take( _staminaCore, drain );
            _hoursSinceBrush += gameHours;
        }
        _bGalloping = SW_FALSE;
    }

    bool WesternHorse::gallop( float32 deltaTime )
    {
        if ( _pDef == nullptr )
            return false;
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
        if ( _pCatalog == nullptr )
            return false;
        const WesternBondExperience& bondExperience = _pCatalog->getBondExperience();
        if ( _hoursSinceBrush < bondExperience._brushCooldownHours )
            return false;
        _hoursSinceBrush = 0.0f;
        addBondExperience( bondExperience._brush );
        return true;
    }

    bool WesternHorse::feed( const hashed_string& foodID )
    {
        const WesternFoodFragment* pFood = _pItemCatalog != nullptr ? _pItemCatalog->findFragment<WesternFoodFragment>( foodID ) : nullptr;
        if ( pFood == nullptr || _pDef == nullptr )
            return false;
        _healthCore  = MathUtil::clamp( _healthCore + pFood->_healthCore, 0.0f, kCoreMax );
        _staminaCore = MathUtil::clamp( _staminaCore + pFood->_staminaCore, 0.0f, kCoreMax );
        _health.restore( pFood->_health );
        _stamina.restore( pFood->_stamina );
        addBondExperience( pFood->_bond > 0.0f ? pFood->_bond : _pCatalog->getBondExperience()._feed );
        return true;
    }

    WesternHorseReaction WesternHorse::frighten( float32 amount )
    {
        if ( _pDef == nullptr || amount <= 0.0f )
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

    void WesternHorse::calm()
    {
        _fear = 0.0f;
        if ( _pCatalog != nullptr )
            addBondExperience( _pCatalog->getBondExperience()._calm );
    }

    void WesternHorse::addBondExperience( float32 amount )
    {
        if ( _pCatalog == nullptr || amount <= 0.0f )
            return;
        // 기반 레벨 진행은 정수 경험치를 쓴다. 소수(초당 타기)는 1이 될 때까지 따로 보관한다.
        const float32 total = _bondXPCarry + amount;
        const int64   whole = static_cast<int64>( MathUtil::floor( total ) );
        _bondXPCarry        = total - static_cast<float32>( whole );
        if ( whole > 0 && _bond.addXP( _pCatalog->getBondCurve(), whole ) > 0 )
            applyBondLevel( getBondLevel() );
    }

    bool WesternHorse::hasAbility( const hashed_string& abilityID ) const
    {
        return VectorUtil::contains( _listAbility, abilityID );
    }

    float32 WesternHorse::computeRegenScale( float32 core ) const
    {
        // `update` 가 말 정의(`_pDef`)가 있을 때만 부른다 — 정의는 카탈로그에서 나오므로 카탈로그도 있다.
        return MathUtil::lerp( _pCatalog->getSurvival()._minRegenScale, 1.0f, MathUtil::saturate( core / kCoreMax ) );
    }

    void WesternHorse::pollEvents( vector<WesternHorseEvent>& outListEvent )
    {
        _eventBuffer.moveAllTo( outListEvent );
    }

    void WesternHorse::serializeState( StateIO& io )
    {
        if ( io.check( _pCatalog != nullptr && _pItemCatalog != nullptr ) == false )
            return;
        hashed_string horseID = _pDef != nullptr ? _pDef->_id : hashed_string{};
        io.value( horseID ); // 리플렉션 밖 값 — 품종 포인터는 id 로 싣는다
        if ( io.isOk() == false )
            return;
        // 품종이 다르면 그 품종으로 열어 게이지 설정을 맞춘다(값은 아래에서 덮어쓴다).
        if ( io.isReading() && ( _pDef == nullptr || _pDef->_id != horseID ) && io.check( initialize( *_pCatalog, *_pItemCatalog, horseID, 1 ) ) == false )
            return;
        io.reflected( *this );
        io.value( _health ); // 리플렉션 밖 값 — 게이지는 제 본문(남은 과열 시간), 난수는 손 코덱이다
        io.value( _stamina );
        io.value( _random );
        if ( io.isWriting() || io.isOk() == false )
            return;
        // 카탈로그 · 칸 사이 검사만 손으로 — 칸마다의 범위(코어, 공포, 솔질, 깃발)는 `PROPERTY( Min · Max )` 가 지킨다. 유대는 안쪽 구조체 칸이라 그 형식의 칸 사이 검사를 여기서 한다.
        io.check( _bondXPCarry < 1.0f && _bond.getXP() <= _bond.getTotalXP() && _bond.getLevel() <= MathUtil::max( 1, _pCatalog->getBondCurve().getMaxLevel() ) );
        io.check( areAbilitiesUnlocked() );
        _eventBuffer.clear();
    }

    bool WesternHorse::areAbilitiesUnlocked() const
    {
        if ( VectorUtil::findDuplicate( _listAbility ) != nullptr )
            return false;
        const int32 bondLevel = getBondLevel();
        for ( const hashed_string& ability : _listAbility )
        {
            bool bUnlocked = false;
            for ( const WesternBondLevelDef& bond : _pCatalog->getBondLevels() )
            {
                bUnlocked = bUnlocked || ( bond._level <= bondLevel && VectorUtil::contains( bond._listUnlock, ability ) );
            }
            if ( bUnlocked == false )
                return false;
        }
        return true;
    }

    int32 WesternHorse::getBondLevel() const
    {
        const int32 progressLevel = _bond.getLevel();
        if ( _pCatalog == nullptr || _pCatalog->getBondLevels().empty() )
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
        _stamina.setMaxBonus( staminaBonus );
        _health.setMaxBonus( healthBonus );
        WesternHorseEvent event;
        event._kind  = WesternHorseEvent::Kind::BondLevelUp;
        event._value = level;
        _eventBuffer.push( event );
    }

    float32 WesternHorse::computeFearResist() const
    {
        float32 resist = _pDef != nullptr ? _pDef->_courage : 0.0f;
        if ( _pCatalog == nullptr )
            return resist;
        const int32 bondLevel = getBondLevel();
        for ( const WesternBondLevelDef& bond : _pCatalog->getBondLevels() )
        {
            if ( bond._level <= bondLevel )
                resist = ( _pDef != nullptr ? _pDef->_courage : 0.0f ) + bond._fearResist;
        }
        return resist;
    }
} // namespace sw
