#include "pch.h"

#include "Game/Framework/Runtime/World/Environment/WeatherSceneWriter.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Math/BitUtil.h"
#include "Core/Math/Color.h"
#include "Core/Math/MathUtil.h"

#include "Engine/Data/Content/AssetID.h"
#include "Engine/Rendering/Graphics/Material/MaterialParameterCollection.h"
#include "Engine/Rendering/Visual/Component/LightComponent.h"
#include "Engine/Rendering/Visual/Component/PostProcessVolumeComponent.h"
#include "Engine/World/Environment/EnvironmentUtil.h"
#include "Engine/World/Environment/Fog/FogComponent.h"
#include "Engine/World/Environment/Sky/SkyComponent.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Object/GameObject/Registry/ComponentRegistry.h"
#include "Engine/World/Physics/Wind/WindComponent.h"

#include "Game/Framework/Runtime/Base/GameMode/GameSound.h"
#include "Game/Framework/Runtime/World/Environment/WeatherShelter.h"
#include "Game/Framework/Runtime/World/Environment/WeatherState.h"

namespace sw
{
    namespace
    {
        struct WeatherSceneWriterInternal
        {
            static constexpr uint32 kTargetCount = static_cast<uint32>( WeatherSceneTarget::WindBodyPush ) + 1u; ///< 마지막 대상 다음
            static_assert( kTargetCount <= 8, "the bound target mask is 8 bits" );

            static constexpr float32 kHoursPerDay = 24.0f;

            static constexpr uint8 makeBit( uint32 target ) { return static_cast<uint8>( BitUtil::bit( target ) ); }

            /** @brief 시각 @p from 에서 @p to 까지 앞으로 간 시간(0 < 값 <= 24)입니다. 같은 시각은 한 바퀴다. */
            static float32 computeHoursAhead( float32 from, float32 to )
            {
                const float32 hours = to - from;
                return hours > 0.0f ? hours : hours + kHoursPerDay;
            }

            /** @brief 두 색조를 @p blend(0 = from, 1 = to)로 섞습니다. */
            static WeatherColorKey blendColor( const WeatherColorKey& from, const WeatherColorKey& to, float32 blend )
            {
                WeatherColorKey color = to;
                color._fogTint        = SRGBColor::lerp( from._fogTint, to._fogTint, blend );
                color._ambientTint    = SRGBColor::lerp( from._ambientTint, to._ambientTint, blend );
                color._gain           = float3::lerp( from._gain, to._gain, blend );
                color._saturation     = MathUtil::lerp( from._saturation, to._saturation, blend );
                return color;
            }

            /** @brief 날씨 @p weatherID 의 키(제 키가 없으면 공통 키)만으로 시각 @p hour 의 색조를 섞습니다. 쓸 키가 없으면 흰색 · 1 입니다. */
            static WeatherColorKey computeColorAt( const vector<WeatherColorKey>& listKey, const hashed_string& weatherID, float32 hour )
            {
                const bool             bOwnKeys = weatherID.empty() == false && VectorUtil::findBy<&WeatherColorKey::_weather>( listKey, weatherID ) != nullptr;
                const hashed_string    keyOwner = bOwnKeys ? weatherID : hashed_string{};
                const WeatherColorKey* pBefore  = nullptr;
                const WeatherColorKey* pAfter   = nullptr;
                float32                sinceKey = 0.0f; // 앞 키에서 지금까지
                float32                untilKey = 0.0f; // 지금에서 뒤 키까지
                for ( const WeatherColorKey& key : listKey )
                {
                    if ( key._weather != keyOwner )
                        continue;
                    const float32 until = computeHoursAhead( hour, key._hour );
                    const float32 since = kHoursPerDay - until; // 키 시각이 지금이면 0 이다
                    if ( pBefore == nullptr || since < sinceKey )
                    {
                        pBefore  = &key;
                        sinceKey = since;
                    }
                    if ( pAfter == nullptr || until < untilKey )
                    {
                        pAfter   = &key;
                        untilKey = until;
                    }
                }
                if ( pBefore == nullptr || pAfter == nullptr )
                    return WeatherColorKey{};
                return blendColor( *pBefore, *pAfter, sinceKey / ( sinceKey + untilKey ) ); // 뒤 키까지는 0 보다 커서 나눌 수 있다
            }
        };
    } // namespace

    WeatherSceneWriter::WeatherSceneWriter()
        : _pCatalog{ nullptr }
        , _listSoundState{}
        , _skyOpenness{ 1.0f }
        , _boundTargetMask{ 0 }
        , _bHasColorKey{ SW_FALSE }
    {
    }

    void WeatherSceneWriter::open( const WeatherCatalog* pCatalog )
    {
        close( nullptr );
        if ( pCatalog == nullptr )
            return;
        const bool bHasColorKey = pCatalog->getColorKeys().empty() == false;
        const bool bHasBinding  = pCatalog->getSceneBindings().empty() == false || pCatalog->getSoundBindings().empty() == false;
        if ( bHasBinding == false && bHasColorKey == false )
            return;
        _pCatalog     = pCatalog;
        _bHasColorKey = bHasColorKey ? SW_TRUE : SW_FALSE;
        _listSoundState.assign( pCatalog->getSoundBindings().size(), SoundState{} );
        for ( const WeatherSceneBinding& binding : pCatalog->getSceneBindings() )
        {
            _boundTargetMask = static_cast<uint8>( _boundTargetMask | WeatherSceneWriterInternal::makeBit( static_cast<uint32>( binding._target ) ) );
        }
    }

    float32 WeatherSceneWriter::computeScale( const WeatherCatalog& catalog, const WeatherState& weather, WeatherSceneTarget target )
    {
        float32 scale = 1.0f;
        for ( const WeatherSceneBinding& binding : catalog.getSceneBindings() )
        {
            if ( binding._target == target )
                scale *= MathUtil::lerp( binding._atZero, binding._atOne, MathUtil::saturate( weather.computeValue( binding._value ) ) );
        }
        return scale;
    }

    WeatherColorKey WeatherSceneWriter::computeColor( const WeatherCatalog& catalog, const WeatherState& weather, float32 hour )
    {
        const vector<WeatherColorKey>& listKey = catalog.getColorKeys();
        const WeatherColorKey          current = WeatherSceneWriterInternal::computeColorAt( listKey, weather.getCurrent(), hour );
        const float32                  blend   = weather.getBlend();
        if ( blend >= 1.0f )
            return current;
        return WeatherSceneWriterInternal::blendColor( WeatherSceneWriterInternal::computeColorAt( listKey, weather.getPrevious(), hour ), current, blend );
    }

    void WeatherSceneWriter::writeColor( GameObjectManager& manager, const WeatherColorKey& color )
    {
        ComponentRegistry& registry = manager.getComponentRegistry();
        for ( FogComponent* pFog : registry.getAll<FogComponent>() )
        {
            pFog->setColorTint( color._fogTint );
        }
        for ( SkyComponent* pSky : registry.getAll<SkyComponent>() )
        {
            pSky->setColorTint( color._ambientTint );
        }
        for ( PostProcessVolumeComponent* pVolume : registry.getAll<PostProcessVolumeComponent>() )
        {
            pVolume->setGradeScale( color._gain, color._saturation );
        }
    }

    void WeatherSceneWriter::writeScale( GameObjectManager& manager, WeatherSceneTarget target, float32 scale )
    {
        ComponentRegistry& registry = manager.getComponentRegistry();
        switch ( target )
        {
            case WeatherSceneTarget::SunIntensity:
            {
                for ( LightComponent* pLight : registry.getAll<LightComponent>( LightComponent::getRegistryIndex( LightKind::Directional ) ) )
                {
                    pLight->setIntensityScale( scale );
                }
                break;
            }
            case WeatherSceneTarget::SkyIntensity:
            {
                for ( SkyComponent* pSky : registry.getAll<SkyComponent>() )
                {
                    pSky->setIntensityScale( scale );
                }
                break;
            }
            case WeatherSceneTarget::FogDensity:
            {
                for ( FogComponent* pFog : registry.getAll<FogComponent>() )
                {
                    pFog->setDensityScale( scale );
                }
                break;
            }
            case WeatherSceneTarget::WindStrength:
            {
                for ( WindComponent* pWind : registry.getAll<WindComponent>() )
                {
                    pWind->setStrengthScale( scale );
                }
                break;
            }
            case WeatherSceneTarget::WindSpeed:
            {
                for ( WindComponent* pWind : registry.getAll<WindComponent>() )
                {
                    pWind->setSpeedScale( scale );
                }
                break;
            }
            case WeatherSceneTarget::SightRange:
            {
                for ( FogComponent* pFog : registry.getAll<FogComponent>() )
                {
                    pFog->setSightScale( scale );
                }
                break;
            }
            case WeatherSceneTarget::WindBodyPush:
            {
                for ( WindComponent* pWind : registry.getAll<WindComponent>() )
                {
                    pWind->setBodyPushScale( scale );
                }
                break;
            }
        }
    }

    void WeatherSceneWriter::apply( GameObjectManager& manager, const WeatherState& weather, float32 hour )
    {
        if ( _pCatalog == nullptr )
            return;
        for ( uint32 target = 0; target < WeatherSceneWriterInternal::kTargetCount; ++target )
        {
            if ( ( _boundTargetMask & WeatherSceneWriterInternal::makeBit( target ) ) != 0 )
                writeScale( manager, static_cast<WeatherSceneTarget>( target ), computeScale( *_pCatalog, weather, static_cast<WeatherSceneTarget>( target ) ) );
        }
        if ( _bHasColorKey == SW_TRUE )
            writeColor( manager, computeColor( *_pCatalog, weather, hour ) );
        updateAudio( manager, weather );
    }

    void WeatherSceneWriter::updateAudio( GameObjectManager& manager, const WeatherState& weather )
    {
        const vector<WeatherSoundBinding>& listBinding = _pCatalog->getSoundBindings();
        bool                               bAnySound   = false;
        for ( size_t index = 0; index < listBinding.size() && index < _listSoundState.size(); ++index )
        {
            const WeatherSoundBinding& binding = listBinding[index];
            SoundState&                state   = _listSoundState[index];
            const float32              value   = weather.computeValue( binding._value );
            const bool                 bSound  = value > 0.0f;
            if ( value != state._written )
            {
                GameSound::setParameter( binding._parameter, value );
                state._written = value;
            }
            if ( bSound && state._bPlaying == SW_FALSE )
                state._playingID = GameSound::postEvent( binding._event );
            else if ( bSound == false && state._bPlaying == SW_TRUE )
                GameSound::stop( state._playingID, ISoundPlayer::kEventFade );
            state._bPlaying = bSound ? SW_TRUE : SW_FALSE;
            bAnySound       = bAnySound || ( bSound && binding._opennessParameter.empty() == false );
        }
        float3 listener{};
        if ( bAnySound == false || EnvironmentUtil::findViewPosition( manager, listener ) == false )
            return;
        const float32 openness = WeatherShelter::computeSkyOpenness( manager, listener, WeatherShelter::kShelterDistance );
        _skyOpenness           = openness;
        for ( const WeatherSoundBinding& binding : listBinding )
        {
            if ( binding._opennessParameter.empty() == false )
                GameSound::setParameter( binding._opennessParameter, openness ); // 라이브러리의 `_seekSpeed` 가 부드럽게 따라간다
        }
    }

    void WeatherSceneWriter::close( GameObjectManager* pManager )
    {
        for ( const SoundState& state : _listSoundState )
        {
            if ( state._bPlaying == SW_TRUE )
                GameSound::stop( state._playingID, ISoundPlayer::kEventFade );
        }
        for ( uint32 target = 0; pManager != nullptr && target < WeatherSceneWriterInternal::kTargetCount; ++target )
        {
            if ( ( _boundTargetMask & WeatherSceneWriterInternal::makeBit( target ) ) != 0 )
                writeScale( *pManager, static_cast<WeatherSceneTarget>( target ), 1.0f );
        }
        if ( pManager != nullptr && _bHasColorKey == SW_TRUE )
            writeColor( *pManager, WeatherColorKey{} );
        _pCatalog = nullptr;
        _listSoundState.clear();
        _skyOpenness     = 1.0f;
        _boundTargetMask = 0;
        _bHasColorKey    = SW_FALSE;
    }

    bool WeatherSceneWriter::isSoundPlaying( const hashed_string& event ) const
    {
        if ( _pCatalog == nullptr )
            return false;
        const vector<WeatherSoundBinding>& listBinding = _pCatalog->getSoundBindings();
        for ( size_t index = 0; index < listBinding.size() && index < _listSoundState.size(); ++index )
        {
            if ( listBinding[index]._event == event && _listSoundState[index]._bPlaying == SW_TRUE )
                return true;
        }
        return false;
    }

    WeatherMaterialWriter::WeatherMaterialWriter()
        : _pCatalog{ nullptr }
        , _pCollection{}
        , _listSlotState{}
    {
    }

    WeatherMaterialWriter::~WeatherMaterialWriter()
    {
        close();
    }

    float4 WeatherMaterialWriter::computeValue( const WeatherMaterialBinding& binding, const float4& fileValue, const WeatherState* pWeather )
    {
        const auto read = [pWeather]( const hashed_string& name, float32 fileChannel )
        {
            if ( name.empty() )
                return fileChannel; // 적지 않은 채널은 파일 값 그대로(설선 높이처럼 날씨가 정하지 않는 값)
            return pWeather != nullptr ? pWeather->computeValue( name ) : 0.0f;
        };
        return float4{ read( binding._valueX, fileValue._x ), read( binding._valueY, fileValue._y ), read( binding._valueZ, fileValue._z ), read( binding._valueW, fileValue._w ) };
    }

    void WeatherMaterialWriter::open( const WeatherCatalog* pCatalog )
    {
        close();
        if ( pCatalog == nullptr || pCatalog->getMaterialBindings().empty() )
            return; // 강수를 칸으로 적지 않은 날씨 — 머티리얼은 파일 값 그대로다
        const vector<WeatherMaterialBinding>& listBinding = pCatalog->getMaterialBindings();
        _pCollection                                      = MaterialParameterCollection::acquire( AssetID{ pCatalog->getMaterialCollection() } ); // 읽지 못하면 받기가 오류를 남긴다
        if ( _pCollection == nullptr )
            return;
        _pCatalog = pCatalog;
        _listSlotState.assign( listBinding.size(), SlotState{} );
        for ( size_t index = 0; index < listBinding.size(); ++index )
        {
            const float4* pValue = _pCollection->findValue( listBinding[index]._parameter );
            if ( pValue == nullptr )
            {
                SW_LOG_ERROR_ID( "WeatherMaterial.ParameterMissing", "Weather: parameter '%#' is not in '%#' - the weather does not write it", listBinding[index]._parameter.c_str(),
                                 pCatalog->getMaterialCollection().c_str() );
                continue;
            }
            _listSlotState[index]._startValue = *pValue;
            _listSlotState[index]._bUsable    = true;
        }
    }

    void WeatherMaterialWriter::apply( const WeatherState& weather )
    {
        if ( _pCollection == nullptr || _pCatalog == nullptr )
            return;
        const vector<WeatherMaterialBinding>& listBinding = _pCatalog->getMaterialBindings();
        for ( size_t index = 0; index < listBinding.size() && index < _listSlotState.size(); ++index )
        {
            SlotState& slot = _listSlotState[index];
            if ( slot._bUsable == false )
                continue;
            const float4 value      = computeValue( listBinding[index], slot._startValue, &weather );
            const bool   bUnchanged = slot._bHasWritten && value == slot._written;
            if ( bUnchanged )
                continue; // 날씨가 그대로다 — 그사이 개발 명령이 바꾼 값을 덮지 않는다
            (void)_pCollection->setValue( listBinding[index]._parameter, value );
            slot._written     = value;
            slot._bHasWritten = true;
        }
    }

    void WeatherMaterialWriter::close()
    {
        // 묶음은 프로세스에 한 벌이다 — 다음 씬이 이 판의 비를 물려받지 않게 연 때의 값으로 되돌린다.
        if ( _pCollection != nullptr && _pCatalog != nullptr )
        {
            const vector<WeatherMaterialBinding>& listBinding = _pCatalog->getMaterialBindings();
            for ( size_t index = 0; index < listBinding.size() && index < _listSlotState.size(); ++index )
            {
                const SlotState& slot = _listSlotState[index];
                if ( slot._bUsable && slot._bHasWritten )
                    (void)_pCollection->setValue( listBinding[index]._parameter, slot._startValue );
            }
        }
        _pCollection.reset();
        _pCatalog = nullptr;
        _listSlotState.clear();
    }
} // namespace sw
