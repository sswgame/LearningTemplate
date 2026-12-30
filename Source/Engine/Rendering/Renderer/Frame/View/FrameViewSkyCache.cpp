/**
 * @file FrameViewSkyCache.cpp
 * @brief 하늘 결과를 다시 구울지의 판정(구운 값 비교 · 먼 구름 맵의 열 묶음 고르기)을 구현합니다.
 */
#include "pch.h"

#include "Engine/Rendering/Renderer/Frame/View/FrameViewSkyCache.h"

#include "Core/Math/MathUtil.h"
#include "Core/Memory/Memory.h"
#include "Core/Time/Duration.h"

#include "Engine/Rendering/Renderer/Frame/Resource/FrameSky.h"
#include "Engine/Rendering/Renderer/Pipeline/RenderPassTypeInfo.h"

#include "shared/binding/binding_slots.hlsli" // SW_CLOUD_FAR_START_KM(셰이더와 한 벌)

namespace sw
{
    CloudFarInputs CloudFarInputs::make( const FrameSkyState& sky, const float4& keyLightColor, const float4& keyLight, Duration materialClock, uint32 mapWidth )
    {
        // 맵 방위 텍셀 하나가 가장 가까운 먼 거리에서 덮는 폭(km)이다 — 바람이 이만큼 흘러야 다시 굽는다. 더 먼 구름은 오차가 더 작다.
        const float32  windStepKm = SW_CLOUD_FAR_START_KM * MathUtil::kTwoPi / static_cast<float32>( MathUtil::max( mapWidth, 1u ) );
        CloudFarInputs inputs{};
        inputs._shape              = sky._cloudShape;
        inputs._wind               = sky._cloudWind;
        inputs._color              = sky._cloudColor;
        inputs._volume             = sky._cloudVolume;
        inputs._volume._z          = 0.0f;
        inputs._sun                = sky._cloudSun;
        inputs._ambient            = sky._cloudAmbient;
        inputs._ground             = sky._cloudGround;
        inputs._keyLightColor      = keyLightColor;
        inputs._keyLight           = keyLight;
        inputs._windStepAndMode._x = MathUtil::floor( sky._cloudWind._z * materialClock.toSecondsFloat32() / windStepKm );
        inputs._windStepAndMode._y = sky._atmosphereRayleigh._w;
        return inputs;
    }

    RenderPassCacheInputs FrameViewSkyCache::findUnchangedInputs( const SkyLUTInputs& inputs, const float4x4& viewProj ) const
    {
        if ( Memory::compare( _skyLUTInputs._arrAtmosphere, inputs._arrAtmosphere, sizeof( inputs._arrAtmosphere ) ) != 0 )
            return RenderPassCacheInputs::None;
        if ( Memory::compare( &_skyLUTInputs._toLight, &inputs._toLight, sizeof( float4 ) ) != 0 )
            return RenderPassCacheInputs::Atmosphere;
        if ( Memory::compare( &_skyLUTViewProj, &viewProj, sizeof( float4x4 ) ) != 0 )
            return RenderPassCacheInputs::AtmosphereLight;
        return RenderPassCacheInputs::AtmosphereLightView;
    }

    void FrameViewSkyCache::markCloudFarChange( const CloudFarInputs& inputs )
    {
        if ( Memory::compare( &_cloudFarInputs, &inputs, sizeof( CloudFarInputs ) ) != 0 )
            _cloudFarPendingSlices = CloudFarInputs::kColumnSliceCount;
    }

    void FrameViewSkyCache::selectCloudFarSlice( bool bHadMap )
    {
        if ( bHadMap == false )
        {
            _cloudFarDrawSlice     = CloudFarInputs::kColumnSliceCount;
            _cloudFarPendingSlices = 0;
            return;
        }
        if ( _cloudFarPendingSlices == 0 )
            return;
        _cloudFarDrawSlice   = _cloudFarSliceCursor;
        _cloudFarSliceCursor = ( _cloudFarSliceCursor + 1 ) % CloudFarInputs::kColumnSliceCount;
        --_cloudFarPendingSlices;
    }

    void FrameViewSkyCache::rememberInputs( const SkyLUTInputs& skyLUTInputs, const float4x4& viewProj, const CloudFarInputs& cloudFarInputs )
    {
        _skyLUTInputs   = skyLUTInputs;
        _skyLUTViewProj = viewProj;
        _cloudFarInputs = cloudFarInputs;
    }
} // namespace sw
