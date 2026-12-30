#include "pch.h"

#include "Engine/Rendering/Renderer/Frame/Resource/FrameSky.h"

#include "Core/Math/MathUtil.h"

#include "Engine/Base/Subsystem/EngineSubsystems.h"
#include "Engine/Data/Asset/AssetManager.h"
#include "Engine/Rendering/Graphics/Shader/Binding/ShaderBindingSlots.h"
#include "Engine/Rendering/Graphics/Texture/Texture2D.h"
#include "Engine/Rendering/Renderer/Frame/AttachmentNames.h"
#include "Engine/Rendering/Renderer/Frame/Resource/EngineConstantValues.h"

namespace sw
{
    void FrameSky::applyFrameSky( bool bHasSky, const SkyGradient& sky, const SkyLightConstants& skyLight )
    {
        // 셰이더 상수 배치는 SkyGradient 머리 주석이 기준이다(sky.hlsl 의 evaluateSky 가 같은 순서로 읽는다).
        _bHasSky = bHasSky ? SW_TRUE : SW_FALSE;
        _source  = bHasSky ? sky : SkyGradient{};
        // HDRI 텍스처는 워커가 읽는다 — 다 읽기 전 프레임의 하늘은 검다(캔버스의 경로 이미지와 같다). 핸들이 참조를 쥔다.
        const hashed_string hdriPath = bHasSky && sky._mode == SkyMode::Hdri ? sky._hdriTexture : hashed_string{};
        if ( hdriPath != _hdriPath )
        {
            _hdriPath = hdriPath;
            _hdriLoad = hdriPath.empty() || engine::EngineScopeUtil::isEveryEngineSubsystemBound() == false ? TextureHandle{}
                                                                                                            : engine::EngineScopeUtil::getSubsystem<AssetManager>().getAssetCache<TextureCache>().request( hdriPath.view(), TaskExecutionThread::Worker, TextureStreamingGroup::NeverStream );
        }
        if ( bHasSky == false )
        {
            _constants = FrameSkyState{};
            return;
        }
        // 스카이 라이트의 자리는 같은 패킷의 프로브 원소 묶음(`populate` 가 받는 `_pLightProbe`)을 가리킨다 — 하늘이 없는 프레임은 위에서 0 으로 돌아갔다.
        _constants._skyLight        = skyLight;
        _constants._zenithExponent  = float4{ sky._zenithColor._x, sky._zenithColor._y, sky._zenithColor._z, sky._horizonExponent };
        _constants._horizon         = float4{ sky._horizonColor._x, sky._horizonColor._y, sky._horizonColor._z, sky._hdriRotation };
        _constants._groundIntensity = float4{ sky._groundColor._x, sky._groundColor._y, sky._groundColor._z, sky._intensity };

        // 대기 산란 — 셰이더가 해 방향 · 색을 키 라이트 상수에서 읽으므로 여기에는 대기의 값만 싣는다. w 가 모드를 고른다(그러데이션 0 · 대기 1 · HDRI 2, sky.hlsl 머리 주석).
        const SkyAtmosphere& atmosphere   = sky._atmosphere;
        const float3         rayleigh     = atmosphere.computeRayleighBeta();
        const float32        skyModeValue = static_cast<float32>( static_cast<uint8>( sky._mode ) );
        _constants._atmosphereRayleigh    = float4{ rayleigh._x, rayleigh._y, rayleigh._z, skyModeValue };
        _constants._atmosphereMie         = float4{ atmosphere.computeMieBeta(), SkyAtmosphere::kMieScaleHeightKm, atmosphere._mieAnisotropy, atmosphere._sunIntensity };
        _constants._atmosphereGeometry    = float4{ atmosphere._planetRadiusKm, atmosphere._atmosphereHeightKm, atmosphere._observerAltitudeKm, atmosphere._sunDiscAngle.radians() };

        // 구름 층 — 바람 방향은 라디안을 단위 벡터로 바꿔 싣는다.
        const SkyClouds& clouds = sky._clouds;
        _constants._cloudShape  = float4{ MathUtil::saturate( clouds._coverage ), clouds._altitudeKm, clouds._scale, MathUtil::saturate( clouds._opacity ) };
        _constants._cloudWind   = float4{ MathUtil::cos( clouds._windDirection.radians() ), MathUtil::sin( clouds._windDirection.radians() ), clouds._windSpeedKmPerSecond, clouds._softness };
        _constants._cloudColor  = float4{ clouds._color._x, clouds._color._y, clouds._color._z, static_cast<float32>( static_cast<uint8>( clouds._mode ) ) };
        if ( clouds._mode != SkyCloudMode::Volumetric )
            return;
        // 볼륨 구름의 빛 — 프레임에 한 번 구한다(레이마치 셰이더가 대기를 다시 걷지 않는다). 해 색은 셰이더가 키 라이트 상수로 곱한다(sky.hlsl 의 두 갈래와 같다).
        // 해 전달률은 층 가운데 높이에서 잰다 — 전달률 LUT 텍셀과 같은 적분이라 하늘 · 안개와 같은 값이다.
        const bool                       bAtmosphere = sky._mode == SkyMode::Atmosphere;
        const float32                    cloudMiddle = clouds._altitudeKm + clouds._thicknessKm * 0.5f;
        const float3                     sunScale    = bAtmosphere ? atmosphere.computeSunTransmittance( sky._toSunDirection, cloudMiddle ) * ( atmosphere._sunIntensity * sky._intensity ) : float3{ 1.0f, 1.0f, 1.0f };
        const SkyGradient::CloudLighting light       = sky.computeCloudLighting();
        _constants._cloudVolume                      = float4{ clouds._thicknessKm, clouds._extinctionPerKm, clouds._historyWeight, static_cast<float32>( clouds._viewStepCount ) };
        _constants._cloudSun                         = float4{ sunScale._x, sunScale._y, sunScale._z, static_cast<float32>( clouds._scatterOctaveCount ) };
        _constants._cloudAmbient                     = float4{ light._sky._x, light._sky._y, light._sky._z, MathUtil::saturate( clouds._bottomOcclusion ) };
        _constants._cloudGround                      = float4{ light._ground._x, light._ground._y, light._ground._z, MathUtil::saturate( clouds._multiScattering ) };
    }

    void FrameSky::writeEngineConstants( EngineConstantValues& outValues ) const
    {
        const EngineConstantNames& names = EngineConstantNames::getBuiltin();
        outValues.setFloat4( names.get( EngineConstant::SkyZenith ), _constants._zenithExponent );
        outValues.setFloat4( names.get( EngineConstant::SkyHorizon ), _constants._horizon );
        outValues.setFloat4( names.get( EngineConstant::SkyGround ), _constants._groundIntensity );
        outValues.setFloat4( names.get( EngineConstant::SkyAtmosphereRayleigh ), _constants._atmosphereRayleigh );
        outValues.setFloat4( names.get( EngineConstant::SkyAtmosphereMie ), _constants._atmosphereMie );
        outValues.setFloat4( names.get( EngineConstant::SkyAtmosphereGeometry ), _constants._atmosphereGeometry );
        outValues.setFloat4( names.get( EngineConstant::SkyCloudShape ), _constants._cloudShape );
        outValues.setFloat4( names.get( EngineConstant::SkyCloudWind ), _constants._cloudWind );
        outValues.setFloat4( names.get( EngineConstant::SkyCloudColor ), _constants._cloudColor );
        outValues.setFloat4( names.get( EngineConstant::SkyCloudVolume ), _constants._cloudVolume );
        outValues.setFloat4( names.get( EngineConstant::SkyCloudSun ), _constants._cloudSun );
        outValues.setFloat4( names.get( EngineConstant::SkyCloudAmbient ), _constants._cloudAmbient );
        outValues.setFloat4( names.get( EngineConstant::SkyCloudGround ), _constants._cloudGround );
        outValues.setFloat4( names.get( EngineConstant::SkyLight ), _constants._skyLight._location );
        for ( uint32 element = 0; element < shaderslot::kLightProbeFloat4Count; ++element )
        {
            outValues.setFloat4( names.get( EngineConstant::SkyLightAmbient0, element ), _constants._skyLight._arrAmbient[element] );
        }
    }

    void FrameSky::release()
    {
        _hdriLoad = TextureHandle{};
        _hdriPath = hashed_string{};
    }

    const Texture2D* FrameSky::findReadyHdri() const
    {
        const Texture2D* pHdri = _hdriLoad.isReady() ? _hdriLoad.getOperation()->getTexture() : nullptr;
        return pHdri != nullptr && pHdri->isRHIValid() ? pHdri : nullptr;
    }
} // namespace sw
