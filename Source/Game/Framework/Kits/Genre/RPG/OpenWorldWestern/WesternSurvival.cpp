#include "pch.h"

#include "Game/Framework/Kits/Genre/RPG/OpenWorldWestern/WesternSurvival.h"

#include "Core/Math/MathUtil.h"

#include "Engine/Data/Serialization/Serializer/Archive.h"
#include "Engine/Data/Serialization/Serializer/StateIO.h"

#include "Game/Framework/Kits/Genre/RPG/OpenWorldWestern/WesternCatalog.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/ItemCatalog.h"
#include "Game/Framework/Runtime/World/Environment/WeatherState.h"

#include "Foundation/Reflection/ReflectionValidation.h"
#include "Foundation/Reflection/TypeFqn.h"

namespace sw
{
    namespace
    {
        /** @brief 틱마다 쓰는 이름입니다. 리터럴을 매번 intern 하지 않도록 한 번만 만듭니다. */
        const hashed_string& getTemperatureName()
        {
            static const hashed_string name( "temperature" );
            return name;
        }

        /** @brief 코어의 욕구 수치 이름입니다(`WesternCore` 순서). */
        const hashed_string& getCoreName( WesternCore core )
        {
            static const hashed_string healthName( "health" );
            static const hashed_string staminaName( "stamina" );
            static const hashed_string deadEyeName( "deadEye" );
            if ( core == WesternCore::Health )
                return healthName;
            return core == WesternCore::Stamina ? staminaName : deadEyeName;
        }

        const hashed_string& getColdName()
        {
            static const hashed_string name( "cold" );
            return name;
        }

        const hashed_string& getHeatName()
        {
            static const hashed_string name( "heat" );
            return name;
        }

        /** @brief 코어 셋은 시간이 지나면 줄고, 추위는 체력 코어를 · 더위는 스태미나 코어를 더 깎습니다. */
        [[nodiscard]] bool buildCoreNeeds( const WesternSurvivalDef& survival, NeedCatalog& outCatalog )
        {
            for ( size_t index = 0; index < kEnumCount<WesternCore>; ++index )
            {
                const WesternCore core = static_cast<WesternCore>( index );
                NeedDef           def{};
                def._id   = getCoreName( core );
                def._max  = WesternSurvival::kCoreMax;
                def._rate = -survival._coreDrainPerHour;
                if ( core != WesternCore::DeadEye )
                {
                    NeedStressDef temperature{};
                    temperature._input = core == WesternCore::Health ? getColdName() : getHeatName();
                    temperature._rate  = survival._temperatureDrain;
                    def._listStress.push_back( temperature );
                }
                if ( outCatalog.addNeed( def ) == false )
                    return false;
            }
            return true;
        }
    } // namespace
} // namespace sw

namespace sw
{
    WesternSurvival::WesternSurvival( const WesternCatalog& catalog, const ItemCatalog& items, NeedCatalog coreNeeds, const RegenGauge& health, const RegenGauge& stamina, const RegenGauge& deadEye )
        : _coreNeeds{ std::move( coreNeeds ) }
        , _pCatalog{ &catalog }
        , _pItemCatalog{ &items }
    {
        _needs.reset( _coreNeeds );
        _arrGauge[static_cast<size_t>( WesternCore::Health )]  = health;
        _arrGauge[static_cast<size_t>( WesternCore::Stamina )] = stamina;
        _arrGauge[static_cast<size_t>( WesternCore::DeadEye )] = deadEye;
    }

    optional<WesternSurvival> WesternSurvival::make( const WesternCatalog& catalog, const ItemCatalog& items )
    {
        const WesternSurvivalDef& survival = catalog.getSurvival();
        RegenGaugeRules           healthSettings;
        healthSettings._max        = survival._health;
        healthSettings._regenRate  = survival._healthRegen;
        healthSettings._regenDelay = survival._healthRegenDelay;
        RegenGaugeRules staminaSettings;
        staminaSettings._max              = survival._stamina;
        staminaSettings._regenRate        = survival._staminaRegen;
        staminaSettings._regenDelay       = survival._staminaRegenDelay;
        staminaSettings._exhaustThreshold = survival._stamina * survival._exhaustRatio;
        RegenGaugeRules deadEyeSettings;
        deadEyeSettings._max            = survival._deadEye;
        deadEyeSettings._regenRate      = survival._deadEyeRegen;
        deadEyeSettings._regenDelay     = survival._deadEyeRegenDelay;
        deadEyeSettings._drainPerSecond = survival._deadEyeDrain;
        // 셋 다 받아들여질 때만 만든다.
        RegenGauge  health;
        RegenGauge  stamina;
        RegenGauge  deadEye;
        const bool  bHealthAccepted  = health.initialize( healthSettings );
        const bool  bStaminaAccepted = stamina.initialize( staminaSettings );
        const bool  bDeadEyeAccepted = deadEye.initialize( deadEyeSettings );
        const bool  bAllAccepted     = bHealthAccepted && bStaminaAccepted && bDeadEyeAccepted;
        NeedCatalog coreNeeds;
        if ( bAllAccepted == false || buildCoreNeeds( survival, coreNeeds ) == false )
            return nullopt;
        return WesternSurvival{ catalog, items, std::move( coreNeeds ), health, stamina, deadEye };
    }

    void WesternSurvival::update( GameSeconds frameTime, float32 gameHours, float32 airTemperature )
    {
        const float32             deltaTime = frameTime.count();
        const WesternSurvivalDef& survival  = _pCatalog->getSurvival();
        if ( gameHours > 0.0f )
        {
            const float32   felt = computeFeltTemperature( airTemperature );
            NeedEnvironment environment{};
            environment.set( getColdName(), MathUtil::max( 0.0f, survival._comfortMin - felt ) );
            environment.set( getHeatName(), MathUtil::max( 0.0f, felt - survival._comfortMax ) );
            _needs.advance( _coreNeeds, gameHours, environment );
        }
        if ( deltaTime <= 0.0f )
            return;
        RegenGauge& deadEyeGauge = getGauge( WesternCore::DeadEye );
        if ( _bDeadEyeActive != SW_FALSE && deadEyeGauge.drain( deltaTime ) == false )
            deactivateDeadEye(); // 바닥났다. 표시한 대상은 게임이 이미 쐈거나 놓친 것이다
        for ( size_t index = 0; index < kCoreCount; ++index )
        {
            if ( index == static_cast<size_t>( WesternCore::DeadEye ) && _bDeadEyeActive != SW_FALSE )
                continue; // 켜 둔 동안은 차지 않는다
            _arrGauge[index].setRegenScale( _pCatalog->getSurvival().computeRegenScale( getCore( static_cast<WesternCore>( index ) ) ) );
            _arrGauge[index].update( frameTime );
        }
    }

    float32 WesternSurvival::computeAirTemperature( const WeatherState& weather, float32 regionBaseTemperature )
    {
        return regionBaseTemperature + weather.computeValue( getTemperatureName() );
    }

    bool WesternSurvival::eat( const hashed_string& foodID )
    {
        const WesternFoodFragment* pFood = _pItemCatalog->findFragment<WesternFoodFragment>( foodID );
        if ( pFood == nullptr )
            return false;
        setCore( WesternCore::Health, getCore( WesternCore::Health ) + pFood->_healthCore );
        setCore( WesternCore::Stamina, getCore( WesternCore::Stamina ) + pFood->_staminaCore );
        setCore( WesternCore::DeadEye, getCore( WesternCore::DeadEye ) + pFood->_deadEyeCore );
        getGauge( WesternCore::Health ).restore( pFood->_health );
        getGauge( WesternCore::Stamina ).restore( pFood->_stamina );
        return true;
    }

    bool WesternSurvival::setClothing( const vector<hashed_string>& listClothing )
    {
        for ( const hashed_string& clothingID : listClothing )
        {
            if ( _pItemCatalog->findFragment<WesternClothingFragment>( clothingID ) == nullptr )
                return false;
        }
        _listClothing = listClothing;
        return true;
    }

    float32 WesternSurvival::computeWarmth() const
    {
        float32 warmth = 0.0f;
        for ( const hashed_string& clothingID : _listClothing )
        {
            const WesternClothingFragment* pClothing = _pItemCatalog->findFragment<WesternClothingFragment>( clothingID );
            warmth += pClothing != nullptr ? pClothing->_warmth : 0.0f;
        }
        return warmth;
    }

    bool WesternSurvival::isMasked() const
    {
        for ( const hashed_string& clothingID : _listClothing )
        {
            const WesternClothingFragment* pClothing = _pItemCatalog->findFragment<WesternClothingFragment>( clothingID );
            if ( pClothing != nullptr && pClothing->_bMask )
                return true;
        }
        return false;
    }

    bool WesternSurvival::activateDeadEye()
    {
        if ( _bDeadEyeActive != SW_FALSE )
            return false;
        const RegenGauge& gauge = getGauge( WesternCore::DeadEye );
        if ( gauge.canUse() == false || gauge.getValue() < _pCatalog->getSurvival()._deadEyeMinimum )
            return false;
        _bDeadEyeActive = SW_TRUE;
        _listMark.clear();
        return true;
    }

    bool WesternSurvival::markTarget( uint64 targetID )
    {
        if ( _bDeadEyeActive == SW_FALSE || static_cast<int32>( _listMark.size() ) >= getMarkLimit() )
            return false;
        _listMark.push_back( targetID ); // 같은 대상에 여러 번 표시해도 된다(한 발씩 쏜다)
        return true;
    }

    void WesternSurvival::remapObjectIDs( const StateIO& io )
    {
        for ( uint64& targetID : _listMark )
        {
            io.remapObjectID( targetID );
        }
    }

    float32 WesternSurvival::getTimeScale() const
    {
        if ( _bDeadEyeActive == SW_FALSE )
            return 1.0f;
        const WesternDeadEyeLevelDef* pLevel = _pCatalog->findDeadEyeLevel( _deadEyeLevel );
        return pLevel != nullptr ? pLevel->_timeScale : 1.0f;
    }

    int32 WesternSurvival::getMarkLimit() const
    {
        const WesternDeadEyeLevelDef* pLevel = _pCatalog->findDeadEyeLevel( _deadEyeLevel );
        return pLevel != nullptr ? pLevel->_markCount : 0;
    }

    float32 WesternSurvival::getCore( WesternCore core ) const
    {
        return _needs.getValue( getCoreName( core ) );
    }

    void WesternSurvival::setCore( WesternCore core, float32 value )
    {
        _needs.setValue( _coreNeeds, getCoreName( core ), value );
    }

    void WesternSurvival::validateRead( ValidationContext& context ) const
    {
        if ( _needs.isMatching( _coreNeeds ) == false )
            context.addError( "core needs do not match the survival settings or exceed the core maximum" );
        // 표시는 켜 둔 동안 단계의 개수까지만 찍는다(`markTarget`)
        const bool bMarksFit = _bDeadEyeActive != SW_FALSE ? static_cast<int32>( _listMark.size() ) <= getMarkLimit() : _listMark.empty();
        if ( bMarksFit == false )
            context.addError( "dead eye marks exceed the level's mark count or remain while it is off" );
    }
} // namespace sw
