#include "pch.h"

#include "Engine/Rendering/Renderer/VFX/VFXParticleRenderer.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Log/LogOnce.h"

#include "Engine/Base/Subsystem/EngineSubsystems.h"
#include "Engine/Diagnostics/Profiling/FrameProfilerSubsystem.h"
#include "Engine/Rendering/Graphics/RHI/Command/IRHICommandList.h"
#include "Engine/Rendering/Graphics/RHI/IRHIDevice.h"
#include "Engine/Rendering/Graphics/RHI/Pipeline/RHIPipelineStateDesc.h"
#include "Engine/Rendering/Graphics/RHI/Transfer/RHIUploadPhase.h"
#include "Engine/Rendering/Graphics/Shader/Binding/ShaderBindingSlots.h"
#include "Engine/Rendering/Graphics/Texture/Texture2D.h"
#include "Engine/Rendering/Renderer/Frame/Resource/FramePSOManager.h"
#include "Engine/Rendering/Renderer/Pipeline/RenderPassTypeInfo.h"
#include "Engine/Rendering/Renderer/Scene/GPUScene.h"
#include "Engine/Rendering/Renderer/Scene/GPUSceneSnapshot.h"
#include "Engine/Rendering/VFX/GPUParticle.h"
#include "Engine/System/Config/EngineDefaultAssets.h"

namespace sw
{
    namespace
    {
        static_assert( sizeof( shadermath::ParticleRootConstants::_worldColumn ) == VFXGPUSimulation::kWorldColumnWordCount * sizeof( uint32 ),
                       "루트 상수의 열 칸이 writeWorldColumns 가 쓰는 단어 수와 같아야 한다" );

        static_assert( static_cast<uint32>( VFXSpriteAlignment::Horizontal ) <= SW_PARTICLE_ALIGNMENT_MASK, "sprite alignment does not fit its two flag bits" );
        static_assert( SW_PARTICLE_FLAG_RIBBON < ( 1u << SW_PARTICLE_ALIGNMENT_SHIFT ), "particle flags overlap the alignment bits" );
        static_assert( ( SW_PARTICLE_ALIGNMENT_MASK << SW_PARTICLE_ALIGNMENT_SHIFT ) < ( 1u << SW_PARTICLE_ORDER_SHIFT ), "particle alignment bits overlap the order range bits" );

        /**
         * @brief 방출기 하나의 그리기 기록입니다(vfx_simulate.h `ParticleDrawData`, t5 — 입자 셰이더는 머티리얼 데이터 버퍼를 쓰지 않아 그 칸을 이 버퍼가 쓴다).
         * @details 루트 상수 16 칸이 다 차서 방출기마다의 값(입자 수 · 스프라이트 값)은 기록으로 가고, 루트 상수에는 기록 번호만 싣는다.
         *          언리얼 Niagara 스프라이트 정점 팩토리의 유니폼 버퍼(SubImageSize · 정렬 모드)와 같은 자리다. 셰이더와 같은 선언이라 굽기 크기 표가 이 sizeof 를 읽는다.
         */
        using VFXDrawData = shadermath::ParticleDrawData;

        static_assert( sizeof( VFXDrawData ) % sizeof( uint32 ) == 0, "DrawData is staged as whole uint32 words" );

        /** @brief 방출기 하나의 그리기 기록입니다. @p source 는 렌더 입력의 자리다(그리지 못하는 방출기는 빈 값 — 입자 수 0). */
        VFXDrawData makeDrawData( const GPUParticleBatch& batch, const VFXGPUSimulation::DrawSource& source )
        {
            VFXDrawData data{};
            data._particleFirst    = source._particleFirst;
            data._particleCount    = source._particleCount;
            data._subImageColumns  = batch._sprite._subImageColumns;
            data._subImageRows     = batch._sprite._subImageRows;
            data._velocityStretch  = batch._sprite._velocityStretch;
            data._softFadeDistance = batch._sprite._softFadeDistance;
            data._subImageBlend    = static_cast<uint32>( batch._sprite._bSubImageBlend );
            data._advancedSeconds  = source._advancedTime.toSecondsFloat32();
            return data;
        }
    } // namespace

    RHIPipelineStateDesc VFXParticleRenderer::makePSODesc( const RHIPipelineStateDesc& transparentDesc, const string& shaderPath )
    {
        RHIPipelineStateDesc desc = transparentDesc;
        desc.setVertexPixelShader( shaderPath );
        desc._listShaderDefine.clear();
        // 속도 · 반응 마스크는 패스가 선언했을 때만 쓴다(없는 타깃에 쓰지 않는다). 차례는 쿠커(collectEngineShaderRequests)와 같다.
        for ( const utf8* pHistoryDefine : { kPassVelocityDefine, kPassReactiveDefine } )
        {
            const string historyDefine{ pHistoryDefine };
            if ( VectorUtil::contains( transparentDesc._listShaderDefine, historyDefine ) )
                desc._listShaderDefine.push_back( historyDefine );
        }
        desc._renderState._cullMode = CullMode::None;
        desc._renderState._fillMode = FillMode::Solid;
        desc._renderState.setAllBlendTargets( BlendTargetState::makePremultipliedAlpha() );
        desc._renderState._bEnableDepthWrite = SW_FALSE;
        return desc;
    }

    VFXParticleRenderer::VFXParticleRenderer()
        : _listDrawScratch{}
        , _textures{}
        , _emptyOrderBuffer{}
        , _drawBuffer{}
        , _gpuSimulation{}
        , _preparedBatchCount{ 0 }
    {
    }

    VFXParticleRenderer::~VFXParticleRenderer() = default;

    void VFXParticleRenderer::prepareFrame( const RHIUploadPhase& phase, const vector<GPUParticleBatch>& listBatch, const vector<GPUVFXMeshEmitter>& listMeshEmitter,
                                            vector_reference<const VFXGPUParticleSortJob> listGPUSortJob, uint32 gpuOrderCount, const VFXSimulationFrameInput& input )
    {
        IRHIDevice& device  = phase.getDevice();
        _preparedBatchCount = 0;
        // 방출기의 상태는 배치가 없는 프레임에도 정리해야 한다(멈춘 효과의 버퍼를 놓는다) — 빈 목록이어도 부른다.
        _gpuSimulation.prepareFrame( phase, listBatch, listMeshEmitter, listGPUSortJob, gpuOrderCount, input );
        if ( listBatch.empty() )
            return;
        SW_PROFILE_SCOPE( "RT.VFX.Upload" );

        // 1) 텍스처 — 게임 스레드는 디바이스가 없어 경로만 실었다. 머티리얼 텍스처와 같은 캐시에서 빌린다(기록 전이라 만들 수 있다).
        for ( const GPUParticleBatch& batch : listBatch )
        {
            // 다 읽기 전 프레임은 그 방출기를 그리지 않는다(`drawBatches` 는 텍스처 없는 방출기를 건너뛴다).
            _textures.request( batch._texturePath );
        }

        // 2) 빈 순서 버퍼 — 내용이 바뀌지 않아 만들 때 한 번만 채운다.
        constexpr uint32 kEmptyOrder = 0;
        if ( _emptyOrderBuffer.ensureCapacity( &device, sizeof( uint32 ), 1, RHIBufferUsage::ShaderResource, true, false, &kEmptyOrder ) == false )
        {
            SW_LOG_ERROR_ID( "VFXParticleRenderer.FailedCreateOrderBuffer", "Failed to create the empty particle order buffer - particles are not drawn" );
            return;
        }

        // 3) 방출기마다의 그리기 기록(입자 수 · 스프라이트 값). 기록 번호가 방출기 번호다.
        constexpr uint32 kDrawWords = static_cast<uint32>( sizeof( VFXDrawData ) / sizeof( uint32 ) );
        const uint32     drawCount  = static_cast<uint32>( listBatch.size() );
        _listDrawScratch.resize( listBatch.size() * kDrawWords );
        for ( uint32 batchIndex = 0; batchIndex < drawCount; ++batchIndex )
        {
            const VFXGPUSimulation::DrawSource* pSource = _gpuSimulation.findDrawSource( batchIndex );
            const VFXDrawData                   data    = makeDrawData( listBatch[batchIndex], pSource != nullptr ? *pSource : VFXGPUSimulation::DrawSource{} );
            (void)Memory::copy( &_listDrawScratch[static_cast<size_t>( batchIndex ) * kDrawWords], &data, sizeof( data ) );
        }
        if ( _drawBuffer.ensureCapacity( &device, sizeof( VFXDrawData ), drawCount, RHIBufferUsage::ShaderResource, true, false, nullptr ) == false )
        {
            SW_LOG_ERROR_ID( "VFXParticleRenderer.FailedCreateDrawBuffer", "Failed to create the particle draw record buffer (%# emitters) - particles are not drawn", drawCount );
            return;
        }
        // 그리기 기록이 낡으면 입자 수가 지난 프레임 것이라 버퍼 밖을 읽는다. 못 올리면 이번 프레임은 그리지 않는다.
        if ( _drawBuffer.upload( phase, _listDrawScratch.data(), drawCount * static_cast<uint32>( sizeof( VFXDrawData ) ) ) == RHISubmitResult::Accepted )
            _preparedBatchCount = drawCount;
    }

    uint32 VFXParticleRenderer::drawBatches( IRHIPassCommandList& cmd, const vector<GPUParticleBatch>& listBatch, vector_reference<const GPUTransparentParticleSlot> listSlot,
                                             const GPUCullSlotVisibility& visibility ) const
    {
        const bool bNothingToDraw = listSlot.empty() || _preparedBatchCount != listBatch.size();
        if ( bNothingToDraw )
            return 0; // prepareFrame 이 버퍼를 갖추지 못했으면 오류를 남겼다
        SW_PROFILE_SCOPE( "RT.VFX.Draw" );

        // 바인딩은 PSO 뒤에 건다(setPipelineState 가 슬롯 상태를 비운다) — 부르는 쪽이 PSO 를 걸고 PassCB 를 바인딩한 뒤 여기로 온다.
        uint32 drawnBatchCount = 0;
        cmd.bindStructuredBuffer( _drawBuffer._srv, shaderslot::kMaterialBuffer );
        // 순서 버퍼는 정렬하는 방출기가 처음 나올 때 정렬 결과로 바꿔 건다 — 방출기마다의 구간은 플래그 칸 위 비트로 간다.
        RHIBufferSRVIndex boundOrder = _emptyOrderBuffer._srv;
        cmd.bindStructuredBuffer( boundOrder, shaderslot::kParticleOrderBuffer );
        RHIBufferSRVIndex boundParticles    = kInvalidDescriptorIndex;
        const Texture2D*  pBoundImage       = nullptr;
        uint32            boundTextureIndex = 0;
        for ( const GPUTransparentParticleSlot& slot : listSlot )
        {
            const uint32 batchIndex = slot._particleBatchIndex;
            SW_ASSERT( batchIndex < listBatch.size() );
            const GPUParticleBatch& batch = listBatch[batchIndex];
            // 메시 인스턴스와 같은 판정으로 이 뷰의 패스(메인 · 캡처)와 레이어 밖 방출기를 건너뛴다. 시뮬레이션은 그대로 돈다.
            if ( visibility.isVisible( batch._instanceFlags ) == false )
                continue;
            const VFXGPUSimulation::DrawSource* pSource     = _gpuSimulation.findDrawSource( batchIndex );
            const Texture2D* const              pImage      = _textures.findReady( batch._texturePath ); // 경로 찾기는 방출기마다 한 번이다(아래 머티리얼 칸 묶기도 이 텍스처를 쓴다)
            const bool                          bImageReady = pImage != nullptr && pImage->isRHIValid();
            if ( bImageReady == false || pSource == nullptr )
                continue;
            // 방출기들은 페이지의 버퍼를 나눠 쓴다 — 바뀔 때만 다시 건다(방출기마다의 시작은 그리기 기록에 있다).
            if ( pSource->_particleSRV != boundParticles )
            {
                cmd.bindStructuredBuffer( pSource->_particleSRV, shaderslot::kPassBuffer );
                boundParticles = pSource->_particleSRV;
            }

            shadermath::ParticleRootConstants root{};
            root._draw      = batchIndex;
            root._drawCount = static_cast<uint32>( listBatch.size() );
            // 정렬하는 방출기는 이 뷰의 순서 구간을 싣는다(첫 칸 + 1, 0 = 순서 없음). 정렬 일이 기록되지 않은 방출기는 옛 칸을 읽지 않게 순서 없이 그린다.
            const bool              bOrdered = slot._order._first != constant::InvalidIndex::kUint32 && _gpuSimulation.isBatchSorted( batchIndex );
            const RHIBufferSRVIndex orderSRV = _gpuSimulation.getOrderSRV();
            if ( bOrdered && orderSRV != boundOrder )
            {
                cmd.bindStructuredBuffer( orderSRV, shaderslot::kParticleOrderBuffer );
                boundOrder = orderSRV;
            }
            uint32 orderStart = bOrdered ? slot._order._first + 1u : 0u;
            if ( shadermath::ParticleFlagPacking::canPackOrderStart( orderStart ) == false )
            {
                orderStart = 0u;
                SW_LOG_ERROR_ONCE_ID( "VFXParticleRenderer.OrderRangeTooFar", "Particle order list is too long for the root flags (%# entries) - an emitter draws unsorted", slot._order._first );
            }
            const uint32 styleFlags = ( batch._bAdditive == SW_TRUE ? SW_PARTICLE_FLAG_ADDITIVE : 0u ) | ( batch._bRibbon == SW_TRUE ? SW_PARTICLE_FLAG_RIBBON : 0u );
            root._flags             = shadermath::ParticleFlagPacking::pack( styleFlags, static_cast<uint32>( batch._sprite._alignment ), orderStart );
            // 입자 수는 그리기 기록에 있다(prepareFrame). 셰이더가 그 밖의 입자를 읽지 않는다(particle.hlsl loadParticle).
            if ( pImage != pBoundImage )
            {
                boundTextureIndex = Texture2D::bindMaterialTexture( cmd, pImage->getSRV(), 0, pImage ); // 네이티브는 전역 번호, 에뮬은 머티리얼 칸 0 의 서수
                pBoundImage       = pImage;
            }
            root._texture = boundTextureIndex;
            VFXGPUSimulation::writeWorldColumns( batch._world, &root._worldColumn[0][0] );
            cmd.setGraphicsRootConstants( sizeof( root ) / sizeof( uint32 ), &root, 0 );
            // 정점 수 · 인스턴스 수(띠는 마디 수)는 컴퓨트가 썼다(vfx_simulate.hlsl). 시작 인스턴스는 0 이다.
            cmd.drawIndirect( pSource->_argsBuffer, pSource->_argsOffset, 1, nullptr, 0 );
            ++drawnBatchCount;
            SW_PROFILE_COUNT( "RT.Draw.particleIndirectDraws", 1 );
        }
        return drawnBatchCount;
    }

    void VFXParticleRenderer::ensurePSO( FramePSOManager& psoManager, bool bHasParticles )
    {
        const RHIPipelineStateHandle transparentPSO = psoManager.getEnginePSO( "Transparent" );
        if ( bHasParticles == false || transparentPSO == nullptr )
        {
            _psoSource   = nullptr;
            _psoDescHash = 0;
            return;
        }
        // 키는 서술체 지문이다(투명 패스의 렌더 상태 + 입자 셰이더). 투명 서술이 없던 투명 PSO 는 지문 0 으로 기억해 오류를 되풀이하지 않는다.
        const bool bPSOCurrent = transparentPSO == _psoSource && ( _psoDescHash == 0 || psoManager.findGlobalPSO( _psoDescHash ).isFinished() );
        if ( bPSOCurrent )
            return;
        _psoSource   = transparentPSO;
        _psoDescHash = 0;
        RHIPipelineStateDesc transparentDesc{};
        if ( psoManager.getCache().tryGetDesc( transparentPSO, transparentDesc ) == false )
        {
            SW_LOG_ERROR_ID( "FramePSOManager.TransparentPassPSONo", "Transparent pass PSO has no recorded desc - particles are not drawn" );
            return;
        }
        // 셋업이 같은 서술을 미리 맡겼다(`FrameRenderer::createFeaturePSOs`) — 보통은 이미 만들어져 있다.
        const RHIPipelineStateDesc desc = makePSODesc( transparentDesc, engine::EngineScopeUtil::getSubsystem<EngineDefaultAssets>()._shaderParticle.get() );
        _psoDescHash                    = desc.computeHash();
        (void)psoManager.requestGlobalPSO( desc, "particle" ); // 끝날 때까지 프레임마다 다시 청한다. 그동안, 또는 못 만들면(이유는 로그) 입자를 그리지 않는다
    }

    RHIPipelineStateHandle VFXParticleRenderer::findPSO( const FramePSOManager& psoManager ) const
    {
        return psoManager.findGlobalPSO( _psoDescHash )._pso; // 지문 0 은 저장소에 없다
    }

    void VFXParticleRenderer::release( IRHIDevice* pDevice )
    {
        _psoSource   = nullptr;
        _psoDescHash = 0;
        _textures.release(); // 입자 텍스처의 참조는 핸들이 쥐었다 — 놓으면 캐시에 돌려준다(`Material::releaseTextureAssets` 와 같다)
        _emptyOrderBuffer.release( pDevice );
        _drawBuffer.release( pDevice );
        _gpuSimulation.release( pDevice );
        _listDrawScratch.clear();
        _preparedBatchCount = 0;
    }
} // namespace sw
