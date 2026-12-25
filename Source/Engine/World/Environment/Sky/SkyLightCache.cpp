#include "pch.h"

#include "Engine/World/Environment/Sky/SkyLightCache.h"

#include "Core/Hash/Hash.h"
#include "Core/Log/LogOnce.h"
#include "Core/Math/MathUtil.h"

#include "Engine/System/Config/EngineConfig.h"

namespace sw
{
    namespace
    {
        struct SkyLightCacheInternal
        {
            /// @brief 구 전체의 입체각(sr) — SH 투영의 가중치 합이다.
            static constexpr float32 kSphereSolidAngle = 4.0f * MathUtil::kPi;

            /** @brief `SkyLightData::make` 의 성패를 정하는 값들의 해시입니다. 해 · 색은 성패를 바꾸지 않아 뺀다(넣으면 시간대가 흐를 때마다 다시 시도한다). */
            static uint64 computeFilterKey( const SkyGradient& sky, const SkyLightSettings& config )
            {
                Hasher hasher;
                hasher.add( sky._mode ).add( sky._hdriRadianceMap ).add( config._resolution ).add( config._levelCount ).add( config._filterSampleCount ).add( config._filterMipCount );
                return hasher.finish();
            }
        };
    } // namespace

    expected<void> SkyLightData::make( const SkyGradient& sky, const OctahedralRadianceMap* pHdriRadiance, const SkyLightSettings& config, SkyLightData& outData )
    {
        outData._ambient         = SH9Color{};
        expected<void> allocated = outData._reflection.allocate( float3{}, config._resolution, config._levelCount );
        if ( allocated.has_value() == false )
            return allocated;
        const bool bHdri            = sky._mode == SkyMode::Hdri;
        const bool bRadianceMissing = pHdriRadiance == nullptr || pHdriRadiance->getMipCount() == 0;
        if ( bHdri && bRadianceMissing )
        {
            outData._reflection.clear();
            return unexpected( Error{ ErrorKind::InvalidArgument, "HDRI sky has no radiance map (_hdriRadianceMap) - run Scripts/content_baking/make_sky_hdri_prefabs.py" } );
        }

        // 원본 밉 0 — 텍셀 중심 방향의 하늘빛. 같은 순회에서 SH9 를 투영한다: 옥타헤드럴 사각형의 같은 넓이는 팔면체 면의 같은 넓이이고, 그 조각이 구에서 차지하는
        // 입체각은 원점까지 거리의 세제곱에 반비례한다. 팔면체 위의 점은 단위 방향 / (방향의 L1 길이)라 가중치는 L1 길이³ 이고, 합이 4π 가 되게 나중에 맞춘다.
        const uint32   sourceResolution = bHdri ? pHdriRadiance->getResolution() : config._resolution;
        vector<float3> listSourceTexel( static_cast<size_t>( sourceResolution ) * sourceResolution );
        float32        weightSum = 0.0f;
        for ( uint32 y = 0; y < sourceResolution; ++y )
        {
            for ( uint32 x = 0; x < sourceResolution; ++x )
            {
                const float3  direction                                          = OctahedralRadianceMap::computeTexelDirection( sourceResolution, x, y );
                const float3  radiance                                           = bHdri ? pHdriRadiance->sample( sky.computeHdriLookupDirection( direction ), 0.0f ) * sky._intensity : sky.evaluateRadiance( direction );
                const float32 axisSum                                            = MathUtil::abs( direction._x ) + MathUtil::abs( direction._y ) + MathUtil::abs( direction._z );
                const float32 weight                                             = axisSum * axisSum * axisSum;
                listSourceTexel[static_cast<size_t>( y ) * sourceResolution + x] = radiance;
                outData._ambient.addSample( direction, radiance, weight );
                weightSum += weight;
            }
        }
        outData._ambient.scale( SkyLightCacheInternal::kSphereSolidAngle / weightSum );

        OctahedralRadianceMap source;
        expected<void>        filtered = source.assignBase( sourceResolution, std::move( listSourceTexel ) );
        if ( filtered.has_value() )
            filtered = source.buildMips( config._filterMipCount );
        if ( filtered.has_value() )
            filtered = outData._reflection.filterRoughnessLevels( source, config._filterSampleCount );
        if ( filtered.has_value() == false )
        {
            outData._reflection.clear();
            outData._ambient = SH9Color{};
            return filtered;
        }
        return {};
    }

    const OctahedralRadianceMap* SkyLightCache::findHdriRadiance( const SkyGradient& sky )
    {
        if ( sky._mode != SkyMode::Hdri )
            return nullptr;
        if ( sky._hdriRadianceMap != _hdriRadiancePath )
        {
            _hdriRadiancePath = sky._hdriRadianceMap;
            _hdriRadiance.clear();
            if ( _hdriRadiancePath.empty() == false )
            {
                const expected<void> loaded = _hdriRadiance.loadFromAsset( AssetID{ _hdriRadiancePath.view() } );
                if ( loaded.has_value() == false )
                    SW_LOG_ERROR_ID( "SkyLight.HdriRadianceMapLoad", "HDRI radiance map '%#' could not be loaded (%#) - the sky gives no sky light", _hdriRadiancePath.c_str(), loaded.error() );
            }
        }
        return _hdriRadiance.getMipCount() > 0 ? &_hdriRadiance : nullptr;
    }

    bool SkyLightCache::hasRadianceChanged( const SkyGradient& sky, const SkyLightSettings& config ) const
    {
        // 문턱 안의 해는 지난 해로 바꿔 견준다 — 문턱 밖이면 해 방향 차이가 그대로 `hasSameRadiance` 에 든다(문턱 0 은 그 함수의 허용 오차만 남는다).
        const float32 cosThreshold = MathUtil::cos( config._captureSunAngle.radians() );
        SkyGradient   compared     = sky;
        if ( _source._toSunDirection.dot( sky._toSunDirection ) >= cosThreshold )
            compared._toSunDirection = _source._toSunDirection;
        return _source.hasSameRadiance( compared ) == false;
    }

    const SkyLightData* SkyLightCache::update( const SkyGradient* pSky, const SkyLightSettings& config )
    {
        if ( pSky == nullptr )
        {
            _bCaptured       = SW_FALSE;
            _failedFilterKey = 0;
            return nullptr;
        }
        // 처음 보는 하늘 — 스카이 라이트가 없었거나, 다른 하늘 컴포넌트이거나(장면 전환 · 레이어로 갈아 끼움), 거르기 설정(품질 단계)이 바뀌었다. 지난 하늘의 빛을 한 프레임도 쓰지 않는다.
        const bool bNewSky = _bCaptured == SW_FALSE || _source._sourceID != pSky->_sourceID || _data._reflection._resolution != config._resolution ||
                             _data._reflection._levelCount != config._levelCount || _filterSampleCount != config._filterSampleCount || _filterMipCount != config._filterMipCount;
        if ( _bCaptured == SW_TRUE && _framesSinceCapture < config._captureIntervalFrames )
            ++_framesSinceCapture;
        // 같은 하늘의 값이 바뀜(시간대 · 날씨) — 간격이 찼을 때만 다시 거른다. 그 사이 프레임은 지난 빛을 쓴다. 해가 문턱 각보다 덜 움직였으면 해는 그대로로 본다.
        const bool bDue = bNewSky || ( _framesSinceCapture >= config._captureIntervalFrames && hasRadianceChanged( *pSky, config ) );
        if ( bDue )
        {
            const uint64 filterKey = SkyLightCacheInternal::computeFilterKey( *pSky, config );
            if ( filterKey == _failedFilterKey )
            {
                _bCaptured = SW_FALSE;
                return nullptr;
            }
            const expected<void> made = SkyLightData::make( *pSky, findHdriRadiance( *pSky ), config, _data );
            if ( made.has_value() == false )
            {
                SW_LOG_ERROR_ONCE_ID( "SkyLight.FilterFailed", "Sky light could not be filtered (%#) - the scene gets no sky light. Check EngineConfig _render._skyLight", made.error() );
                _bCaptured       = SW_FALSE;
                _failedFilterKey = filterKey;
                return nullptr;
            }
            _failedFilterKey    = 0;
            _source             = *pSky;
            _filterSampleCount  = config._filterSampleCount;
            _filterMipCount     = config._filterMipCount;
            _framesSinceCapture = 0;
            _bCaptured          = SW_TRUE;
            ++_data._revision;
        }
        return &_data;
    }
} // namespace sw
