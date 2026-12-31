#include "pch.h"

#include "Engine/Rendering/Renderer/Frame/Resource/FrameRainOcclusion.h"

#include "Core/Log/LogOnce.h"

#include "Engine/Rendering/Graphics/RHI/IRHIDevice.h"
#include "Engine/Rendering/Graphics/RHI/Resource/RHITextureDesc.h"
#include "Engine/Rendering/Renderer/Frame/Resource/FramePSOManager.h"
#include "Engine/Rendering/Renderer/Pipeline/RenderPassTypeInfo.h"
#include "Engine/Rendering/Renderer/Pipeline/RenderPipelineAsset.h"
#include "Engine/Rendering/Renderer/VFX/VFXGPUSimulation.h"
#include "Engine/World/Environment/Rain/RainOcclusionSettings.h"

namespace sw
{
    RHIPipelineStateHandle FrameRainOcclusion::findShadowPSO( const FramePSOManager& psoManager, const RenderPipelineAsset& pipeline, const RenderGraphPassDesc*& pOutPass )
    {
        pOutPass = pipeline.findShadowPassByDepthRole( EngineTextureRole::ShadowMap );
        return pOutPass != nullptr ? psoManager.getPassPSO( *pOutPass ) : RHIPipelineStateHandle{ 0 };
    }

    FrameRainOcclusion::FrameRainOcclusion()
        : _depth{}
        , _particleDepth{}
        , _cullInput{}
        , _contentViewProj{}
        , _contentEye{}
        , _shaderParams{}
        , _cullSlot{ kMainCullSlot }
        , _bActive{ SW_FALSE }
        , _bDrawn{ SW_FALSE }
        , _bContentValid{ SW_FALSE }
    {
    }

    void FrameRainOcclusion::beginFrame( IRHIDevice* pDevice, const RainOcclusionSettings& settings, const float3& viewPosition, RHIFormat depthFormat, bool bNeeded, bool bParticles )
    {
        // 지난 프레임에 그린 맵이 이번 프레임 강수의 입력이다(그리지 않은 프레임이 끼면 낡은 맵이라 버린다).
        _bContentValid     = _bDrawn;
        _contentViewProj   = _cullInput._viewProj;
        _contentEye        = _cullInput._position;
        _bDrawn            = SW_FALSE;
        _bActive           = SW_FALSE;
        _shaderParams      = float4{};
        const bool bUnused = bNeeded == false && settings._bCoverSurfaces == SW_FALSE; // 강수도 없고 씬이 표면용으로 켜지도 않았다
        const bool bOff    = settings.isEnabled() == false || bUnused;
        if ( pDevice == nullptr || bOff )
        {
            release( pDevice ); // 메모리도 없다
            return;
        }
        if ( bNeeded == false || depthFormat == RHIFormat::Unknown )
            return;

        RHITextureDesc depthDesc{};
        depthDesc._width             = settings._resolution;
        depthDesc._height            = settings._resolution;
        depthDesc._format            = depthFormat;
        depthDesc._bIsDepthStencil   = SW_TRUE;
        depthDesc._bIsShaderResource = SW_TRUE;
        depthDesc._clearDepth        = 1.0f;

        const RHITextureEnsureResult depthResult = _depth.ensure( *pDevice, depthDesc, "RainOcclusion" );
        if ( depthResult != RHITextureEnsureResult::Kept )
            _bContentValid = SW_FALSE; // 새 텍스처에는 아직 맵이 없다
        const bool bCullReady = _cullInput._cullCb.isValid() || _cullInput._cullCb.create( pDevice, sizeof( shadermath::GPUCullParams ) );
        if ( depthResult == RHITextureEnsureResult::Failed || bCullReady == false )
        {
            SW_LOG_ERROR_ONCE_ID( "FrameRainOcclusion.FailedCreate", "Failed to create the rain occlusion map (%#x%#) - covered surfaces get wet and GPU rain is not occluded", settings._resolution, settings._resolution );
            return;
        }
        if ( bParticles )
        {
            // 복사 PSO 와 같은 포맷 한 곳
            RHITextureDesc particleDesc      = RHITextureDesc::makeColorTarget( settings._resolution, settings._resolution, RenderPassTypeInfo::find( "DepthHistory" ).getColorFormats()[0] );
            particleDesc._bIsUnorderedAccess = SW_TRUE;
            if ( _particleDepth.ensure( *pDevice, particleDesc, "RainOcclusionParticles" ) == RHITextureEnsureResult::Failed )
                SW_LOG_ERROR_ONCE_ID( "FrameRainOcclusion.FailedCreateParticleDepth", "Failed to create the rain occlusion copy (R32 float RT + UAV) - GPU rain is not occluded" );
        }
        else
        {
            _particleDepth.release( pDevice );
        }

        const float3 eye     = settings.computeEye( viewPosition );
        _cullInput._position = eye;
        _cullInput.setViewProjection( settings.computeViewProjection( eye ) );
        _shaderParams = settings.makeShaderParams();
        _bActive      = SW_TRUE;
    }

    void FrameRainOcclusion::release( IRHIDevice* pDevice )
    {
        _depth.release( pDevice );
        _particleDepth.release( pDevice );
        _cullInput._cullCb.release( pDevice );
        _bActive       = SW_FALSE;
        _bDrawn        = SW_FALSE;
        _bContentValid = SW_FALSE;
    }

    VFXDepthHistoryInput FrameRainOcclusion::makeParticleInput() const
    {
        VFXDepthHistoryInput input{};
        input._texture  = _particleDepth._texture;
        input._uav      = _particleDepth._uav;
        input._width    = _particleDepth._desc._width;
        input._height   = _particleDepth._desc._height;
        input._viewProj = _contentViewProj;
        input._eye      = _contentEye;
        return input;
    }
} // namespace sw
