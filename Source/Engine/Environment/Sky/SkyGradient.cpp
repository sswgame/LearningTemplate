#include "pch.h"

#include "Engine/Environment/Sky/SkyGradient.h"

#include "Core/Log/Logger.h"
#include "Core/Math/MathUtil.h"

#include "Engine/Config/EngineConfig.h"

namespace sw
{
    namespace
    {
        /**
         * @brief 대기 식의 조각입니다 — sky.hlsl 의 같은 이름 함수와 한 줄씩 같다. 반직선은 늘 반지름 r · 천정 코사인 μ 로 받는다(행성 반지름이 6360 km 라 좌표 제곱끼리 빼면 자리 수를 잃는다).
         */
        struct SkyGradientInternal
        {
            /// 이보다 작은 소멸(1/km)은 구간 적분을 S · 길이로 센다 — 1 − T 가 float 자리 수를 잃는다(sky.hlsl kMinExtinctionPerKm).
            static constexpr float32 kMinExtinctionPerKm = 1.0e-6f;
            static constexpr float32 kInvFourPi          = 1.0f / ( 4.0f * MathUtil::kPi );

            /** @brief 높이 하나의 매질 — 레일리 산란(rgb) · 미 산란 · 소멸(레일리 + 미 소멸 + 오존 흡수)입니다. */
            struct Medium
            {
                float3  _rayleigh{};
                float32 _mie{ 0.0f };
                float3  _extinction{};
            };

            static Medium sampleMedium( const SkyAtmosphere& atmosphere, float32 heightKm )
            {
                const float32 height       = MathUtil::max( heightKm, 0.0f );
                const float32 densityOzone = MathUtil::max( 0.0f, 1.0f - MathUtil::abs( height - SkyAtmosphere::kOzoneCenterKm ) / SkyAtmosphere::kOzoneHalfWidthKm );
                Medium        medium{};
                medium._rayleigh            = atmosphere.computeRayleighBeta() * MathUtil::exp( -height / SkyAtmosphere::kRayleighScaleHeightKm );
                medium._mie                 = atmosphere.computeMieBeta() * MathUtil::exp( -height / SkyAtmosphere::kMieScaleHeightKm );
                const float32 mieExtinction = medium._mie * SkyAtmosphere::kMieExtinctionRatio;
                medium._extinction          = medium._rayleigh + float3{ mieExtinction, mieExtinction, mieExtinction } + SkyAtmosphere::computeOzoneAbsorption() * densityOzone;
                return medium;
            }

            static float3 expNegative( const float3& depth ) { return float3{ MathUtil::exp( -depth._x ), MathUtil::exp( -depth._y ), MathUtil::exp( -depth._z ) }; }

            /** @brief 구간 하나를 지나며 쌓이는 빛 — 구간 안의 감쇠까지 적분한 꼴(Hillaire 2015, (S − S·T) / σt)이다. 소멸이 아주 작은 성분은 S · 길이다. */
            static float3 integrateStep( const float3& source, const float3& extinction, const float3& stepTransmittance, float32 stepLength )
            {
                const auto integrate = []( float32 value, float32 extinctionValue, float32 transmit, float32 length )
                { return extinctionValue >= kMinExtinctionPerKm ? ( value - value * transmit ) / extinctionValue : value * length; };
                return float3{ integrate( source._x, extinction._x, stepTransmittance._x, stepLength ), integrate( source._y, extinction._y, stepTransmittance._y, stepLength ),
                               integrate( source._z, extinction._z, stepTransmittance._z, stepLength ) };
            }

            /** @brief 반지름 r · 천정 코사인 μ 의 반직선과 반지름 @p radius 의 구의 판별식 r²(μ² − 1) + radius² 입니다. */
            static float32 computeDiscriminant( float32 r, float32 cosZenith, float32 radius ) { return ( radius - r ) * ( radius + r ) + r * r * cosZenith * cosZenith; }

            static float32 computeDistanceToTop( float32 r, float32 cosZenith, float32 topRadius )
            {
                return MathUtil::max( 0.0f, -r * cosZenith + MathUtil::sqrt( MathUtil::max( computeDiscriminant( r, cosZenith, topRadius ), 0.0f ) ) );
            }

            static bool tryComputeDistanceToGround( float32 r, float32 cosZenith, float32 planetRadius, float32& outDistance )
            {
                const float32 discriminant = computeDiscriminant( r, cosZenith, planetRadius );
                if ( cosZenith >= 0.0f || discriminant < 0.0f )
                    return false;
                outDistance = MathUtil::max( 0.0f, -r * cosZenith - MathUtil::sqrt( discriminant ) );
                return true;
            }

            /** @brief 반지름 r · 천정 코사인 μ 의 반직선 위 거리 @p t 인 점의 높이(km)입니다. r_t² − R² 를 바로 세어 뺄셈의 자리 수를 지킨다. */
            static float32 computeHeightAt( float32 r, float32 cosZenith, float32 t, float32 planetRadius )
            {
                const float32 squaredOverPlanet = t * t + 2.0f * r * cosZenith * t + ( r - planetRadius ) * ( r + planetRadius );
                const float32 radius            = MathUtil::sqrt( MathUtil::max( planetRadius * planetRadius + squaredOverPlanet, 0.0f ) );
                return squaredOverPlanet / ( radius + planetRadius );
            }

            /** @brief 0..1 값을 텍셀 가운데 사이로 옮긴다(첫 · 끝 텍셀 가운데가 0 · 1 — Bruneton 2017). */
            static float32 toSubUV( float32 value, uint32 size ) { return 0.5f / static_cast<float32>( size ) + value * ( 1.0f - 1.0f / static_cast<float32>( size ) ); }
            static float32 fromSubUV( float32 uv, uint32 size ) { return ( uv - 0.5f / static_cast<float32>( size ) ) / ( 1.0f - 1.0f / static_cast<float32>( size ) ); }

            /** @brief 전달률 LUT 의 UV 입니다(Bruneton 매개화 — 가로 μ, 세로 r). 행성에 닿는 방향은 받지 않는다(부르는 쪽이 가린다). */
            static float2 computeTransmittanceUV( float32 planetRadius, float32 topRadius, float32 r, float32 cosZenith )
            {
                const float32 topHorizonDistance = MathUtil::sqrt( ( topRadius - planetRadius ) * ( topRadius + planetRadius ) );
                const float32 horizonDistance    = MathUtil::sqrt( MathUtil::max( ( r - planetRadius ) * ( r + planetRadius ), 0.0f ) );
                const float32 distance           = computeDistanceToTop( r, cosZenith, topRadius );
                const float32 minimum            = topRadius - r;
                const float32 maximum            = horizonDistance + topHorizonDistance;
                const float32 distanceRatio      = maximum > minimum ? ( distance - minimum ) / ( maximum - minimum ) : 0.0f;
                return float2{ toSubUV( MathUtil::saturate( distanceRatio ), SkyAtmosphereTables::kTransmittanceWidth ), toSubUV( MathUtil::saturate( horizonDistance / topHorizonDistance ), SkyAtmosphereTables::kTransmittanceHeight ) };
            }

            /** @brief `computeTransmittanceUV` 의 역입니다 — 텍셀 UV 에서 반지름 · 천정 코사인을 낸다. */
            static void computeTransmittanceParams( float32 planetRadius, float32 topRadius, float32 u, float32 v, float32& outRadius, float32& outCosZenith )
            {
                const float32 distanceRatio      = MathUtil::saturate( fromSubUV( u, SkyAtmosphereTables::kTransmittanceWidth ) );
                const float32 radiusRatio        = MathUtil::saturate( fromSubUV( v, SkyAtmosphereTables::kTransmittanceHeight ) );
                const float32 topHorizonDistance = MathUtil::sqrt( ( topRadius - planetRadius ) * ( topRadius + planetRadius ) );
                const float32 horizonDistance    = topHorizonDistance * radiusRatio;
                const float32 r                  = MathUtil::sqrt( horizonDistance * horizonDistance + planetRadius * planetRadius );
                const float32 minimum            = topRadius - r;
                const float32 maximum            = horizonDistance + topHorizonDistance;
                const float32 distance           = minimum + distanceRatio * ( maximum - minimum );
                outRadius                        = r;
                outCosZenith                     = distance <= 0.0f ? 1.0f : MathUtil::clamp( ( ( topRadius - r ) * ( topRadius + r ) - distance * distance ) / ( 2.0f * r * distance ), -1.0f, 1.0f );
            }

            /** @brief 반지름 r · 천정 코사인 μ 에서 대기 끝까지의 전달률 — 전달률 LUT 텍셀 하나의 적분이다. */
            static float3 integrateTransmittance( const SkyAtmosphere& atmosphere, float32 r, float32 cosZenith )
            {
                const float32 planetRadius = atmosphere._planetRadiusKm;
                const float32 stepLength   = computeDistanceToTop( r, cosZenith, planetRadius + atmosphere._atmosphereHeightKm ) / static_cast<float32>( SkyAtmosphere::kTransmittanceStepCount );
                float3        depth{};
                for ( uint32 step = 0; step < SkyAtmosphere::kTransmittanceStepCount; ++step )
                {
                    const float32 t = ( static_cast<float32>( step ) + 0.5f ) * stepLength;
                    depth += sampleMedium( atmosphere, computeHeightAt( r, cosZenith, t, planetRadius ) )._extinction * stepLength;
                }
                return expNegative( depth );
            }

            /** @brief 클램프 쌍선형 읽기입니다(텍셀 가운데가 (i + 0.5) / 크기 — GPU 엔진 텍스처 샘플러와 같다). */
            static float3 sampleBilinear( const vector<float3>& listTexel, uint32 width, uint32 height, float32 u, float32 v )
            {
                const float32 x     = u * static_cast<float32>( width ) - 0.5f;
                const float32 y     = v * static_cast<float32>( height ) - 0.5f;
                const float32 baseX = MathUtil::floor( x );
                const float32 baseY = MathUtil::floor( y );
                const int32   x0    = MathUtil::clamp( static_cast<int32>( baseX ), 0, static_cast<int32>( width ) - 1 );
                const int32   x1    = MathUtil::clamp( static_cast<int32>( baseX ) + 1, 0, static_cast<int32>( width ) - 1 );
                const int32   y0    = MathUtil::clamp( static_cast<int32>( baseY ), 0, static_cast<int32>( height ) - 1 );
                const int32   y1    = MathUtil::clamp( static_cast<int32>( baseY ) + 1, 0, static_cast<int32>( height ) - 1 );
                const auto    texel = [&]( int32 column, int32 row ) -> const float3&
                { return listTexel[static_cast<size_t>( row ) * width + static_cast<size_t>( column )]; };
                const float3 bottom = float3::lerp( texel( x0, y0 ), texel( x1, y0 ), x - baseX );
                const float3 top    = float3::lerp( texel( x0, y1 ), texel( x1, y1 ), x - baseX );
                return float3::lerp( bottom, top, y - baseY );
            }

            /**
             * @brief 다중 산란 Ψ(h, μs) 텍셀 하나입니다 — 구 64 방향(층화 균일)의 2 차 산란 L₂ 와 전달 f_ms 를 평균해 L₂ / (1 − f_ms) 를 낸다(Hillaire 2020 5.5 절, 위상은 등방).
             * @details 시선이 땅에 닿으면 땅 반사(알베도 × N·L / π × 해 전달률)를 L₂ 에 더한다. 해 전달률은 이미 구운 전달률 LUT 를 읽는다.
             */
            static float3 integrateMultiScattering( const SkyAtmosphere& atmosphere, const SkyAtmosphereTables& tables, const float3& groundAlbedo, float32 heightKm, float32 cosSunZenith )
            {
                const float32 planetRadius = atmosphere._planetRadiusKm;
                const float32 topRadius    = planetRadius + atmosphere._atmosphereHeightKm;
                const float32 r            = planetRadius + heightKm;
                const float3  toSun{ MathUtil::sqrt( MathUtil::max( 1.0f - cosSunZenith * cosSunZenith, 0.0f ) ), cosSunZenith, 0.0f };
                const uint32  sqrtCount = SkyAtmosphere::kMultiScatteringSqrtSampleCount;
                float3        secondOrder{};
                float3        transfer{};
                for ( uint32 row = 0; row < sqrtCount; ++row )
                {
                    for ( uint32 column = 0; column < sqrtCount; ++column )
                    {
                        const float32 cosTheta = 1.0f - 2.0f * ( static_cast<float32>( row ) + 0.5f ) / static_cast<float32>( sqrtCount );
                        const float32 sinTheta = MathUtil::sqrt( MathUtil::max( 1.0f - cosTheta * cosTheta, 0.0f ) );
                        const float32 phi      = MathUtil::kTwoPi * ( static_cast<float32>( column ) + 0.5f ) / static_cast<float32>( sqrtCount );
                        const float3  direction{ sinTheta * MathUtil::cos( phi ), cosTheta, sinTheta * MathUtil::sin( phi ) };
                        float32       groundDistance{ 0.0f };
                        const bool    bHitsGround = tryComputeDistanceToGround( r, cosTheta, planetRadius, groundDistance );
                        const float32 length      = bHitsGround ? groundDistance : computeDistanceToTop( r, cosTheta, topRadius );
                        const float32 stepLength  = length / static_cast<float32>( SkyAtmosphere::kMultiScatteringStepCount );
                        float3        viewTransmittance{ 1.0f, 1.0f, 1.0f };
                        for ( uint32 step = 0; step < SkyAtmosphere::kMultiScatteringStepCount; ++step )
                        {
                            const float32 t            = ( static_cast<float32>( step ) + 0.5f ) * stepLength;
                            const float32 height       = computeHeightAt( r, cosTheta, t, planetRadius );
                            const float3  position     = float3{ 0.0f, r, 0.0f } + direction * t;
                            const Medium  medium       = sampleMedium( atmosphere, height );
                            const float3  scattering   = medium._rayleigh + float3{ medium._mie, medium._mie, medium._mie };
                            const float3  sunTransmit  = tables.sampleTransmittance( planetRadius + height, position.dot( toSun ) / ( planetRadius + height ) );
                            const float3  stepTransmit = expNegative( medium._extinction * stepLength );
                            const float3  integrated   = float3::multiply( viewTransmittance, integrateStep( scattering, medium._extinction, stepTransmit, stepLength ) );
                            secondOrder += float3::multiply( integrated, sunTransmit ) * kInvFourPi;
                            transfer += integrated;
                            viewTransmittance = float3::multiply( viewTransmittance, stepTransmit );
                        }
                        if ( bHitsGround )
                        {
                            const float3  groundPosition = float3{ 0.0f, r, 0.0f } + direction * groundDistance;
                            const float32 normalDotLight = groundPosition.dot( toSun ) / groundPosition.getLength();
                            const float3  sunTransmit    = tables.sampleTransmittance( planetRadius, normalDotLight );
                            secondOrder += float3::multiply( float3::multiply( viewTransmittance, sunTransmit ), groundAlbedo ) * ( MathUtil::max( normalDotLight, 0.0f ) / MathUtil::kPi );
                        }
                    }
                }
                const float32 inverseCount = 1.0f / static_cast<float32>( sqrtCount * sqrtCount );
                secondOrder                = secondOrder * inverseCount;
                transfer                   = transfer * inverseCount;
                return float3{ secondOrder._x / MathUtil::max( 1.0f - transfer._x, MathUtil::kLooseEpsilon ), secondOrder._y / MathUtil::max( 1.0f - transfer._y, MathUtil::kLooseEpsilon ),
                               secondOrder._z / MathUtil::max( 1.0f - transfer._z, MathUtil::kLooseEpsilon ) };
            }
        };
    } // namespace

    float3 SkyAtmosphere::computeRayleighBeta() const
    {
        return float3{ kRayleighBetaRedPerKm, kRayleighBetaGreenPerKm, kRayleighBetaBluePerKm } * _rayleighScale;
    }

    float32 SkyAtmosphere::computeMieBeta() const
    {
        return kMieBetaPerKm * _mieScale;
    }

    float3 SkyAtmosphere::computeOzoneAbsorption()
    {
        return float3{ kOzoneAbsorptionRedPerKm, kOzoneAbsorptionGreenPerKm, kOzoneAbsorptionBluePerKm };
    }

    float3 SkyAtmosphere::computeSunTransmittance( const float3& toSun, float32 heightAboveObserverKm ) const
    {
        using Internal  = SkyGradientInternal;
        const float32 r = _planetRadiusKm + _observerAltitudeKm + MathUtil::max( heightAboveObserverKm, 0.0f );
        float32       groundDistance{ 0.0f };
        if ( Internal::tryComputeDistanceToGround( r, toSun._y, _planetRadiusKm, groundDistance ) )
            return float3{};
        return Internal::integrateTransmittance( *this, r, toSun._y );
    }

    shared_ptr<const SkyAtmosphereTables> SkyAtmosphere::makeTables( const float3& groundAlbedo ) const
    {
        using Internal                                  = SkyGradientInternal;
        const shared_ptr<SkyAtmosphereTables> pTables   = make_shared<SkyAtmosphereTables>();
        SkyAtmosphereTables&                  tables    = *pTables;
        const float32                         topRadius = _planetRadiusKm + _atmosphereHeightKm;
        tables._rayleighScale                           = _rayleighScale;
        tables._mieScale                                = _mieScale;
        tables._planetRadiusKm                          = _planetRadiusKm;
        tables._atmosphereHeightKm                      = _atmosphereHeightKm;
        tables._groundAlbedo                            = groundAlbedo;
        tables._listTransmittance.resize( static_cast<size_t>( SkyAtmosphereTables::kTransmittanceWidth ) * SkyAtmosphereTables::kTransmittanceHeight );
        for ( uint32 row = 0; row < SkyAtmosphereTables::kTransmittanceHeight; ++row )
        {
            for ( uint32 column = 0; column < SkyAtmosphereTables::kTransmittanceWidth; ++column )
            {
                float32 r{ 0.0f };
                float32 cosZenith{ 0.0f };
                Internal::computeTransmittanceParams( _planetRadiusKm, topRadius, ( static_cast<float32>( column ) + 0.5f ) / static_cast<float32>( SkyAtmosphereTables::kTransmittanceWidth ),
                                                      ( static_cast<float32>( row ) + 0.5f ) / static_cast<float32>( SkyAtmosphereTables::kTransmittanceHeight ), r, cosZenith );
                tables._listTransmittance[static_cast<size_t>( row ) * SkyAtmosphereTables::kTransmittanceWidth + column] = Internal::integrateTransmittance( *this, r, cosZenith );
            }
        }
        // 다중 산란은 위에서 구운 전달률을 읽는다(GPU 패스 차례와 같다).
        const uint32 size = SkyAtmosphereTables::kMultiScatteringSize;
        tables._listMultiScattering.resize( static_cast<size_t>( size ) * size );
        for ( uint32 row = 0; row < size; ++row )
        {
            for ( uint32 column = 0; column < size; ++column )
            {
                const float32 cosSunZenith                                              = MathUtil::saturate( Internal::fromSubUV( ( static_cast<float32>( column ) + 0.5f ) / static_cast<float32>( size ), size ) ) * 2.0f - 1.0f;
                const float32 height                                                    = MathUtil::saturate( Internal::fromSubUV( ( static_cast<float32>( row ) + 0.5f ) / static_cast<float32>( size ), size ) ) * _atmosphereHeightKm;
                tables._listMultiScattering[static_cast<size_t>( row ) * size + column] = Internal::integrateMultiScattering( *this, tables, groundAlbedo, height, cosSunZenith );
            }
        }
        return pTables;
    }

    float3 SkyAtmosphere::evaluateScattering( const float3& direction, const float3& toSun, const float3& groundAlbedo, const SkyAtmosphereTables& tables ) const
    {
        using Internal             = SkyGradientInternal;
        const float32 planetRadius = _planetRadiusKm;
        const float32 topRadius    = planetRadius + _atmosphereHeightKm;
        const float32 r            = planetRadius + _observerAltitudeKm;
        if ( r >= topRadius )
            return float3{};
        const float32 cosZenith = direction._y;

        // 시선은 대기 끝까지, 행성 표면을 먼저 만나면 거기까지다(고도 0 의 아래 시선은 거리 0 에서 땅이다).
        float32       groundDistance{ 0.0f };
        const bool    bHitsGround = Internal::tryComputeDistanceToGround( r, cosZenith, planetRadius, groundDistance );
        const float32 topDistance = Internal::computeDistanceToTop( r, cosZenith, topRadius );
        const float32 length      = bHitsGround ? MathUtil::min( groundDistance, topDistance ) : topDistance;
        const float32 stepLength  = length / static_cast<float32>( kSkyViewStepCount );

        const float32 cosine        = direction.dot( toSun );
        const float32 phaseRayleigh = 3.0f / ( 16.0f * MathUtil::kPi ) * ( 1.0f + cosine * cosine );
        const float32 squaredG      = _mieAnisotropy * _mieAnisotropy;
        const float32 phaseMie      = 3.0f / ( 8.0f * MathUtil::kPi ) * ( ( 1.0f - squaredG ) * ( 1.0f + cosine * cosine ) ) /
                                 ( ( 2.0f + squaredG ) * MathUtil::pow( MathUtil::max( 1.0f + squaredG - 2.0f * _mieAnisotropy * cosine, MathUtil::kLooseEpsilon ), 1.5f ) );

        const float3 origin{ 0.0f, r, 0.0f };
        float3       viewTransmittance{ 1.0f, 1.0f, 1.0f };
        float3       radiance{};
        for ( uint32 step = 0; step < kSkyViewStepCount; ++step )
        {
            const float32          t            = ( static_cast<float32>( step ) + 0.5f ) * stepLength;
            const float32          height       = Internal::computeHeightAt( r, cosZenith, t, planetRadius );
            const float32          sampleRadius = planetRadius + height;
            const float32          cosSun       = ( origin + direction * t ).dot( toSun ) / sampleRadius;
            const Internal::Medium medium       = Internal::sampleMedium( *this, height );
            const float3           sunTransmit  = tables.sampleTransmittance( sampleRadius, cosSun );
            const float3           multiple     = tables.sampleMultiScattering( height, cosSun );
            const float3           scattering   = medium._rayleigh + float3{ medium._mie, medium._mie, medium._mie };
            const float3           single       = float3::multiply( medium._rayleigh * phaseRayleigh + float3{ medium._mie, medium._mie, medium._mie } * phaseMie, sunTransmit );
            const float3           source       = single + float3::multiply( scattering, multiple );
            const float3           stepTransmit = Internal::expNegative( medium._extinction * stepLength );
            radiance += float3::multiply( viewTransmittance, Internal::integrateStep( source, medium._extinction, stepTransmit, stepLength ) );
            viewTransmittance = float3::multiply( viewTransmittance, stepTransmit );
        }

        // 땅 — 해 빛을 받은 알베도가 시선 전달률만큼 줄어 눈에 온다(램버트, 1/π).
        if ( bHitsGround )
        {
            const float3  groundPosition = origin + direction * length;
            const float32 normalDotLight = groundPosition.dot( toSun ) / groundPosition.getLength();
            const float3  sunTransmit    = tables.sampleTransmittance( planetRadius, normalDotLight );
            radiance += float3::multiply( float3::multiply( viewTransmittance, sunTransmit ), groundAlbedo ) * ( MathUtil::max( normalDotLight, 0.0f ) / MathUtil::kPi );
        }
        return radiance;
    }

    bool SkyAtmosphereTables::matches( const SkyAtmosphere& atmosphere, const float3& groundAlbedo ) const
    {
        return _rayleighScale == atmosphere._rayleighScale && _mieScale == atmosphere._mieScale && _planetRadiusKm == atmosphere._planetRadiusKm &&
               _atmosphereHeightKm == atmosphere._atmosphereHeightKm && _groundAlbedo == groundAlbedo;
    }

    float3 SkyAtmosphereTables::sampleTransmittance( float32 radiusKm, float32 cosZenith ) const
    {
        using Internal = SkyGradientInternal;
        float32 groundDistance{ 0.0f };
        if ( Internal::tryComputeDistanceToGround( radiusKm, cosZenith, _planetRadiusKm, groundDistance ) )
            return float3{};
        const float2 uv = Internal::computeTransmittanceUV( _planetRadiusKm, _planetRadiusKm + _atmosphereHeightKm, radiusKm, cosZenith );
        return Internal::sampleBilinear( _listTransmittance, kTransmittanceWidth, kTransmittanceHeight, uv._x, uv._y );
    }

    float3 SkyAtmosphereTables::sampleMultiScattering( float32 heightKm, float32 cosSunZenith ) const
    {
        using Internal  = SkyGradientInternal;
        const float32 u = Internal::toSubUV( MathUtil::saturate( cosSunZenith * 0.5f + 0.5f ), kMultiScatteringSize );
        const float32 v = Internal::toSubUV( MathUtil::saturate( heightKm / _atmosphereHeightKm ), kMultiScatteringSize );
        return Internal::sampleBilinear( _listMultiScattering, kMultiScatteringSize, kMultiScatteringSize, u, v );
    }

    void SkyClouds::applyQuality( const SkyCloudConfig& config )
    {
        if ( _mode != SkyCloudMode::Volumetric )
            return;
        if ( config._bVolumetric == false )
        {
            _mode = SkyCloudMode::Layer;
            return;
        }
        if ( config._viewStepCount == 0 )
            reportFatalError( "EngineConfig _render._skyClouds._viewStepCount is missing - volumetric clouds need a step count" );
        if ( config._scatterOctaveCount == 0 )
            reportFatalError( "EngineConfig _render._skyClouds._scatterOctaveCount is missing - volumetric clouds need a scattering octave count" );
        const bool bSupportedDivisor = config._resolutionDivisor == 1 || config._resolutionDivisor == 2 || config._resolutionDivisor == 4;
        if ( bSupportedDivisor == false )
            reportFatalError( "EngineConfig _render._skyClouds._resolutionDivisor is missing or not 1, 2 or 4 - volumetric clouds need a march resolution" );
        _viewStepCount      = config._viewStepCount;
        _scatterOctaveCount = config._scatterOctaveCount;
        _historyWeight      = config._historyWeight;
        _resolutionDivisor  = config._resolutionDivisor;
    }

    void SkyGradient::prepareAtmosphereTables()
    {
        if ( _mode != SkyMode::Atmosphere )
            return;
        if ( _pAtmosphereTables != nullptr && _pAtmosphereTables->matches( _atmosphere, _groundColor ) )
            return;
        _pAtmosphereTables = _atmosphere.makeTables( _groundColor );
    }

    void SkyGradient::setSun( const float3& lightTravelDirection, const float3& color )
    {
        const float32 length = lightTravelDirection.getLength();
        if ( length <= MathUtil::kEpsilon )
        {
            _sunColor = float3{};
            return;
        }
        _toSunDirection = lightTravelDirection * ( -1.0f / length );
        _sunColor       = color;
    }

    float3 SkyGradient::computeHdriLookupDirection( const float3& unit ) const
    {
        const float32 cosine = MathUtil::cos( _hdriRotation );
        const float32 sine   = MathUtil::sin( _hdriRotation );
        return float3{ unit._x * cosine - unit._z * sine, unit._y, unit._x * sine + unit._z * cosine };
    }

    float3 SkyGradient::evaluateRadiance( const float3& direction ) const
    {
        const float32 length = MathUtil::sqrt( direction.dot( direction ) );
        if ( _mode == SkyMode::Atmosphere )
        {
            if ( _pAtmosphereTables == nullptr || _pAtmosphereTables->matches( _atmosphere, _groundColor ) == false )
                reportFatalError( "SkyGradient atmosphere tables are missing or stale - call prepareAtmosphereTables after changing the atmosphere or ground color (SkyComponent::makeGradient does)" );
            // 길이가 0 인 방향은 지평선(+x)이다. 해 색이 0 이면 산란에 곱해 0 이 된다(해 없는 하늘).
            const float3  unit       = length > 0.0f ? direction * ( 1.0f / length ) : float3{ 1.0f, 0.0f, 0.0f };
            const float3  scattering = _atmosphere.evaluateScattering( unit, _toSunDirection, _groundColor, *_pAtmosphereTables );
            const float32 scale      = _atmosphere._sunIntensity * _intensity;
            return float3::multiply( scattering, _sunColor ) * scale;
        }
        if ( _mode == SkyMode::Hdri )
        {
            const float3 unit     = length > 0.0f ? direction * ( 1.0f / length ) : float3{ 1.0f, 0.0f, 0.0f };
            const float3 radiance = _hdriAmbient.evaluateRadiance( computeHdriLookupDirection( unit ) );
            return float3{ MathUtil::max( radiance._x, 0.0f ), MathUtil::max( radiance._y, 0.0f ), MathUtil::max( radiance._z, 0.0f ) } * _intensity;
        }
        // sky.hlsl 의 evaluateSky 와 같은 식이다. 길이가 0 인 방향은 y 가 0(지평선)이다.
        const float32 y             = length > 0.0f ? MathUtil::clamp( direction._y / length, -1.0f, 1.0f ) : 0.0f;
        const float32 horizonWeight = MathUtil::pow( 1.0f - MathUtil::abs( y ), _horizonExponent );
        const float3& poleColor     = y >= 0.0f ? _zenithColor : _groundColor;
        const float3  gradientColor = float3::lerp( poleColor, _horizonColor, horizonWeight );
        return gradientColor * _intensity;
    }

    SkyCloudLighting SkyGradient::computeCloudLighting() const
    {
        // 반구의 입체각은 높이(y)에 고르다 — 높이 구간마다 가운데 높이의 방위를 고르게 본다. 대기 모드의 방향 하나는 산란 적분 하나라 적은 수로 둔다.
        constexpr uint32  kRingCount    = 2;
        constexpr uint32  kAzimuthCount = 4;
        constexpr float32 kHemisphere   = 0.5f; // 등방 산란은 온 방향 평균이고 하늘과 땅이 반구 하나씩이다
        float3            sum{};
        for ( uint32 ring = 0; ring < kRingCount; ++ring )
        {
            const float32 height = ( static_cast<float32>( ring ) + 0.5f ) / static_cast<float32>( kRingCount );
            const float32 radius = MathUtil::sqrt( 1.0f - height * height );
            for ( uint32 azimuth = 0; azimuth < kAzimuthCount; ++azimuth )
            {
                // 해의 방위에 묶는다(해는 두 표본의 가운데) — 해가 돌아도 표본이 해를 스치며 깜빡이지 않는다.
                const float32 angle = MathUtil::atan2( _toSunDirection._z, _toSunDirection._x ) + ( static_cast<float32>( azimuth ) + 0.5f ) * ( MathUtil::kTwoPi / static_cast<float32>( kAzimuthCount ) );
                sum                 = sum + evaluateRadiance( float3{ radius * MathUtil::cos( angle ), height, radius * MathUtil::sin( angle ) } );
            }
        }
        const float32    openSky = 1.0f - MathUtil::saturate( _clouds._coverage ) * MathUtil::saturate( _clouds._opacity );
        SkyCloudLighting lighting{};
        lighting._sky    = sum * ( kHemisphere / static_cast<float32>( kRingCount * kAzimuthCount ) );
        lighting._ground = evaluateRadiance( float3{ 0.0f, -1.0f, 0.0f } ) * ( kHemisphere * openSky * _clouds._groundLight );
        return lighting;
    }

    bool SkyGradient::hasSameRadiance( const SkyGradient& other ) const
    {
        const SkyAtmosphere& mine   = _atmosphere;
        const SkyAtmosphere& theirs = other._atmosphere;
        const bool           bSky   = _mode == other._mode && _zenithColor == other._zenithColor && _horizonColor == other._horizonColor && _groundColor == other._groundColor &&
                          _intensity == other._intensity && _horizonExponent == other._horizonExponent;
        const bool bAtmosphere = mine._rayleighScale == theirs._rayleighScale && mine._mieScale == theirs._mieScale && mine._mieAnisotropy == theirs._mieAnisotropy &&
                                 mine._sunIntensity == theirs._sunIntensity && mine._planetRadiusKm == theirs._planetRadiusKm && mine._atmosphereHeightKm == theirs._atmosphereHeightKm &&
                                 mine._observerAltitudeKm == theirs._observerAltitudeKm && mine._sunDiscAngle == theirs._sunDiscAngle;
        const bool bSun  = _toSunDirection == other._toSunDirection && _sunColor == other._sunColor;
        bool       bHdri = _hdriTexture == other._hdriTexture && _hdriRotation == other._hdriRotation && _hdriRadianceMap == other._hdriRadianceMap;
        for ( uint32 index = 0; index < SH9Color::kCoefficientCount; ++index )
        {
            bHdri = bHdri && _hdriAmbient._arrCoefficient[index] == other._hdriAmbient._arrCoefficient[index];
        }
        return bSky && bAtmosphere && bSun && bHdri;
    }
} // namespace sw
