#include "pch.h"

#include "GameFramework/Kits/Genre/RPG/OpenWorldWestern/WesternSurvival.h"

#include "Core/Math/MathUtil.h"

#include "Engine/Reflection/TypeFqn.h"
#include "Engine/Serialization/Serializer/Archive.h"
#include "Engine/Serialization/Serializer/StateIO.h"

#include "GameFramework/Kits/Genre/RPG/OpenWorldWestern/WesternCatalog.h"
#include "GameFramework/Runtime/Gameplay/Inventory/ItemCatalog.h"
#include "GameFramework/Runtime/World/Environment/WeatherState.h"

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
    } // namespace
} // namespace sw

namespace sw
{
    WesternSurvival::WesternSurvival()
        : _listClothing{}
        , _listMark{}
        , _arrGauge{}
        , _arrCore{}
        , _pCatalog{ nullptr }
        , _pItemCatalog{ nullptr }
        , _deadEyeLevel{ 1 }
        , _bDeadEyeActive{ SW_FALSE }
    {
        for ( float32& core : _arrCore )
        {
            core = kCoreMax;
        }
    }

    bool WesternSurvival::initialize( const WesternCatalog& catalog, const ItemCatalog& items )
    {
        const WesternSurvivalDef& survival = catalog.getSurvival();
        RegenGaugeSettings        healthSettings;
        healthSettings._max        = survival._health;
        healthSettings._regenRate  = survival._healthRegen;
        healthSettings._regenDelay = static_cast<float32>( survival._healthRegenDelaySeconds.toSeconds() );
        RegenGaugeSettings staminaSettings;
        staminaSettings._max              = survival._stamina;
        staminaSettings._regenRate        = survival._staminaRegen;
        staminaSettings._regenDelay       = static_cast<float32>( survival._staminaRegenDelaySeconds.toSeconds() );
        staminaSettings._exhaustThreshold = survival._stamina * survival._exhaustRatio;
        RegenGaugeSettings deadEyeSettings;
        deadEyeSettings._max            = survival._deadEye;
        deadEyeSettings._regenRate      = survival._deadEyeRegen;
        deadEyeSettings._regenDelay     = static_cast<float32>( survival._deadEyeRegenDelaySeconds.toSeconds() );
        deadEyeSettings._drainPerSecond = survival._deadEyeDrain;
        // 따로 만들어 셋 다 받아들여질 때만 바꾼다 — 하나라도 거절되면 상태는 그대로다.
        RegenGauge health;
        RegenGauge stamina;
        RegenGauge deadEye;
        const bool bHealthAccepted  = health.initialize( healthSettings );
        const bool bStaminaAccepted = stamina.initialize( staminaSettings );
        const bool bDeadEyeAccepted = deadEye.initialize( deadEyeSettings );
        const bool bAllAccepted     = bHealthAccepted && bStaminaAccepted && bDeadEyeAccepted;
        if ( bAllAccepted == false )
            return false;
        _pCatalog                                              = &catalog;
        _pItemCatalog                                          = &items;
        _arrGauge[static_cast<size_t>( WesternCore::Health )]  = health;
        _arrGauge[static_cast<size_t>( WesternCore::Stamina )] = stamina;
        _arrGauge[static_cast<size_t>( WesternCore::DeadEye )] = deadEye;
        for ( float32& core : _arrCore )
        {
            core = kCoreMax;
        }
        _listClothing.clear();
        _listMark.clear();
        _deadEyeLevel   = 1;
        _bDeadEyeActive = SW_FALSE;
        return true;
    }

    void WesternSurvival::update( GameSeconds frameTime, float32 gameHours, float32 airTemperature )
    {
        const float32 deltaTime = frameTime.count();
        if ( _pCatalog == nullptr )
            return;
        const WesternSurvivalDef& survival = _pCatalog->getSurvival();
        if ( gameHours > 0.0f )
        {
            const float32 felt    = computeFeltTemperature( airTemperature );
            const float32 cold    = MathUtil::max( 0.0f, survival._comfortMin - felt );
            const float32 heat    = MathUtil::max( 0.0f, felt - survival._comfortMax );
            const float32 base    = survival._coreDrainPerHour * gameHours;
            float32&      health  = _arrCore[static_cast<size_t>( WesternCore::Health )];
            float32&      stamina = _arrCore[static_cast<size_t>( WesternCore::Stamina )];
            float32&      deadEye = _arrCore[static_cast<size_t>( WesternCore::DeadEye )];
            health                = MathUtil::max( 0.0f, health - base - cold * survival._temperatureDrain * gameHours );
            stamina               = MathUtil::max( 0.0f, stamina - base - heat * survival._temperatureDrain * gameHours );
            deadEye               = MathUtil::max( 0.0f, deadEye - base );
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
            _arrGauge[index].setRegenScale( computeRegenScale( static_cast<WesternCore>( index ) ) );
            _arrGauge[index].update( frameTime );
        }
    }

    float32 WesternSurvival::computeAirTemperature( const WeatherState& weather, float32 regionBaseTemperature )
    {
        return regionBaseTemperature + weather.computeValue( getTemperatureName() );
    }

    bool WesternSurvival::eat( const hashed_string& foodID )
    {
        const WesternFoodFragment* pFood = _pItemCatalog != nullptr ? _pItemCatalog->findFragment<WesternFoodFragment>( foodID ) : nullptr;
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
            if ( _pItemCatalog == nullptr || _pItemCatalog->findFragment<WesternClothingFragment>( clothingID ) == nullptr )
                return false;
        }
        _listClothing = listClothing;
        return true;
    }

    float32 WesternSurvival::computeWarmth() const
    {
        float32 warmth = 0.0f;
        if ( _pItemCatalog == nullptr )
            return warmth;
        for ( const hashed_string& clothingID : _listClothing )
        {
            const WesternClothingFragment* pClothing = _pItemCatalog->findFragment<WesternClothingFragment>( clothingID );
            warmth += pClothing != nullptr ? pClothing->_warmth : 0.0f;
        }
        return warmth;
    }

    bool WesternSurvival::activateDeadEye()
    {
        if ( _bDeadEyeActive != SW_FALSE || _pCatalog == nullptr )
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

    float32 WesternSurvival::getTimeScale() const
    {
        if ( _bDeadEyeActive == SW_FALSE || _pCatalog == nullptr )
            return 1.0f;
        const WesternDeadEyeLevelDef* pLevel = _pCatalog->findDeadEyeLevel( _deadEyeLevel );
        return pLevel != nullptr ? pLevel->_timeScale : 1.0f;
    }

    int32 WesternSurvival::getMarkLimit() const
    {
        const WesternDeadEyeLevelDef* pLevel = _pCatalog != nullptr ? _pCatalog->findDeadEyeLevel( _deadEyeLevel ) : nullptr;
        return pLevel != nullptr ? pLevel->_markCount : 0;
    }

    void WesternSurvival::setCore( WesternCore core, float32 value )
    {
        _arrCore[static_cast<size_t>( core )] = MathUtil::clamp( value, 0.0f, kCoreMax );
    }

    float32 WesternSurvival::computeRegenScale( WesternCore core ) const
    {
        // `update` 가 카탈로그가 있을 때만 부른다.
        return MathUtil::lerp( _pCatalog->getSurvival()._minRegenScale, 1.0f, MathUtil::saturate( getCore( core ) / kCoreMax ) );
    }

    void WesternSurvival::serializeState( StateIO& io )
    {
        io.reflected( *this );
        for ( RegenGauge& gauge : _arrGauge )
        {
            io.value( gauge ); // 리플렉션 밖 값 — 게이지는 제 본문(남은 과열 시간)이 있다
        }
        if ( io.isOk() )
        {
            // 표시는 켜 둔 동안 단계의 개수까지만 찍는다(`markTarget`). 단계를 읽은 뒤라야 상한을 안다(칸 사이 검사 — 칸마다의 범위는 `PROPERTY( Min · Max )`).
            io.check( _bDeadEyeActive != SW_FALSE ? static_cast<int32>( _listMark.size() ) <= getMarkLimit() : _listMark.empty() );
        }
    }

} // namespace sw
