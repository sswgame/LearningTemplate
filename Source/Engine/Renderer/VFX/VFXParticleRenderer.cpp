#include "pch.h"

#include "Engine/Renderer/VFX/VFXParticleRenderer.h"

#include "Core/Log/LogOnce.h"
#include "Core/Math/BitUtil.h"
#include "Core/Math/MathUtil.h"

#include "Engine/Config/EngineDefaultAssets.h"
#include "Engine/Foundation/EngineSubsystems.h"
#include "Engine/Graphics/RHI/IRHICommandList.h"
#include "Engine/Graphics/RHI/IRHIDevice.h"
#include "Engine/Graphics/RHI/RHIPipelineStateDesc.h"
#include "Engine/Graphics/RHI/RHIUploadPhase.h"
#include "Engine/Graphics/Shader/Binding/ShaderBindingSlots.h"
#include "Engine/Graphics/Shader/Compile/ShaderCompiler.h"
#include "Engine/Graphics/Texture/Texture2D.h"
#include "Engine/Profiling/FrameProfilerSubsystem.h"
#include "Engine/Renderer/Frame/Resource/FramePSOManager.h"
#include "Engine/Renderer/Scene/GPUScene.h"
#include "Engine/Renderer/Scene/GPUSceneSnapshot.h"

namespace sw
{
    namespace
    {
        struct VFXParticleRendererInternal
        {
            /** @brief 루트 상수 칸입니다. particle.hlsl 의 SwRootConstants 순서(그리기 기록 번호 · 텍스처 · 플래그 · 기록 수 · 방출기 행렬의 열 0..2)다. 크기 배율은 셰이더가 열에서 구한다. */
            static constexpr uint32 kRootDraw          = 0;
            static constexpr uint32 kRootTexture       = 1;
            static constexpr uint32 kRootFlags         = 2;
            static constexpr uint32 kRootDrawCount     = 3;
            static constexpr uint32 kRootColumn0       = 4;
            static constexpr uint32 kColumnCount       = 3;
            static constexpr uint32 kFloatsPerColumn   = 4;
            static constexpr uint32 kRootConstantCount = kRootColumn0 + kColumnCount * kFloatsPerColumn;
            static_assert( kRootConstantCount <= shaderslot::kRootConstantDwords, "particle root constants exceed the four-backend budget" );
            /** @brief 플래그 칸의 비트입니다(particle.hlsl 의 kParticleFlag* 와 같다). 비트 2 · 3 은 정렬, 위 비트는 순서 구간이다. */
            static constexpr uint32 kFlagAdditive  = 1u << 0;
            static constexpr uint32 kFlagRibbon    = 1u << 1;
            static constexpr uint32 kAlignmentMask = SW_PARTICLE_ALIGNMENT_MASK;
            static_assert( static_cast<uint32>( VFXSpriteAlignment::Horizontal ) <= kAlignmentMask, "sprite alignment does not fit its two flag bits" );
            static_assert( kFlagRibbon < ( 1u << VFXParticleRenderer::kRootFlagAlignmentShift ), "particle flags overlap the alignment bits" );
            static_assert( ( kAlignmentMask << VFXParticleRenderer::kRootFlagAlignmentShift ) < ( 1u << VFXParticleRenderer::kRootFlagOrderShift ),
                           "particle alignment bits overlap the order range bits" );

            /**
             * @brief 방출기 하나의 그리기 기록입니다(particle.hlsl `ParticleDrawData`, t5 — 입자 셰이더는 머티리얼 데이터 버퍼를 쓰지 않아 그 칸을 이 버퍼가 쓴다).
             * @details 루트 상수 16 칸이 다 차서 방출기마다의 값(입자 구간 · 스프라이트 값)은 기록으로 가고, 루트 상수에는 기록 번호만 싣는다.
             *          언리얼 Niagara 스프라이트 정점 팩토리의 유니폼 버퍼(SubImageSize · 정렬 모드)와 같은 자리다.
             */
            struct DrawData
            {
                uint32  _particleBase{ 0 };     ///< 이 방출기의 첫 입자(D3D 는 SV_InstanceID 에 시작 인스턴스를 더하지 않는다). GPU 방출기는 0
                uint32  _particleCount{ 0 };    ///< 구간의 입자 수. 셰이더가 그 밖을 읽지 않는다(loadParticle)
                uint32  _subImageColumns{ 1 };  ///< 플립북 열 수
                uint32  _subImageRows{ 1 };     ///< 플립북 행 수
                float32 _velocityStretch{ 0 };  ///< 속도 늘임(초) — 늘어나는 길이 = 속력 × 이 값
                float32 _softFadeDistance{ 0 }; ///< 소프트 파티클 거리(m). 0 이면 끈다
                uint32  _subImageBlend{ 0 };    ///< 1 이면 다음 프레임과 섞는다
                uint32  _pad0{ 0 };
            };
            static_assert( sizeof( DrawData ) % sizeof( float4 ) == 0, "DrawData must be whole float4 rows like particle.hlsl ParticleDrawData" );
            /** @brief 순서 구간의 첫 칸이 플래그 칸 위 비트에 들어가는 한계입니다(넘으면 순서 없이 그리고 오류를 한 번 남긴다). */
            static constexpr uint32 kMaxOrderFirst = ( 0xFFFFFFFFu >> VFXParticleRenderer::kRootFlagOrderShift ) - 1u;

            /** @brief GPU 방출기의 버퍼 안 시작 위치 자리표입니다 — 자기 렌더 입력 버퍼를 0 부터 읽는다. */
            static constexpr uint32 kNoSharedBase = constant::invalid_index::kUint32;

            /** @brief 입자 버퍼가 모자라면 이 배율로 키운다(입자 수가 프레임마다 조금씩 늘 때 다시 만들기를 줄인다). */
            static constexpr float32 kParticleBufferGrowth = 1.5f;

            /** @brief 프레임마다 통째로 올리는 구조 버퍼가 @p count 원소를 담게 합니다. 모자라면 `kParticleBufferGrowth` 배로 다시 만든다. 못 만들면 false 다. */
            static bool ensureUploadBuffer( IRHIDevice& device, RHIStructuredBuffer& buffer, uint32 stride, uint32 count )
            {
                if ( buffer._capacityElements >= count && buffer.isValid() )
                    return true;
                const uint32 capacity = MathUtil::max( count, static_cast<uint32>( static_cast<float32>( buffer._capacityElements ) * kParticleBufferGrowth ) );
                buffer.release( &device );
                return buffer.ensureCapacity( &device, stride, capacity, RHIBufferUsage::ShaderResource, true, false, nullptr );
            }

            /** @brief 방출기 하나의 그리기 기록입니다. 입자 구간은 부르는 쪽이 정했다. */
            static DrawData makeDrawData( const GPUParticleBatch& batch, uint32 particleBase, uint32 particleCount )
            {
                DrawData data{};
                data._particleBase     = particleBase;
                data._particleCount    = particleCount;
                data._subImageColumns  = batch._sprite._subImageColumns;
                data._subImageRows     = batch._sprite._subImageRows;
                data._velocityStretch  = batch._sprite._velocityStretch;
                data._softFadeDistance = batch._sprite._softFadeDistance;
                data._subImageBlend    = static_cast<uint32>( batch._sprite._bSubImageBlend );
                return data;
            }
        };
    } // namespace
} // namespace sw

namespace sw
{
    RHIPipelineStateDesc VFXParticleRenderer::makePSODesc( const RHIPipelineStateDesc& transparentDesc, const string& shaderPath )
    {
        RHIPipelineStateDesc desc = transparentDesc;
        desc._vertexShaderPath    = shaderPath;
        desc._pixelShaderPath     = shaderPath;
        desc._vertexEntryPoint    = string( ShaderStageInfo::resolveEntryPoint( string_view{}, ShaderStage::Vertex ) );
        desc._pixelEntryPoint     = string( ShaderStageInfo::resolveEntryPoint( string_view{}, ShaderStage::Pixel ) );
        desc._listShaderDefine.clear();
        desc._renderState._cullMode = CullMode::None;
        desc._renderState._fillMode = FillMode::Solid;
        desc._renderState.setAllBlendTargets( BlendTargetState::makePremultipliedAlpha() );
        desc._renderState._bEnableDepthWrite = SW_FALSE;
        return desc;
    }

    VFXParticleRenderer::VFXParticleRenderer()
        : _listUploadScratch{}
        , _listBatchBase{}
        , _listDrawScratch{}
        , _textures{}
        , _particleBuffer{}
        , _orderBuffer{}
        , _drawBuffer{}
        , _gpuSimulation{}
        , _uploadedParticleCount{ 0 }
    {
    }

    VFXParticleRenderer::~VFXParticleRenderer() = default;

    void VFXParticleRenderer::prepareFrame( const RHIUploadPhase& phase, const vector<GPUParticleBatch>& listBatch, vector_reference<const uint32> listParticleOrder,
                                            const vector<GPUVFXMeshEmitter>& listMeshEmitter, vector_reference<const VFXGPUParticleSortJob> listGPUSortJob, uint32 gpuOrderCount,
                                            const VFXSimulationFrameInput& input )
    {
        IRHIDevice& device = phase.getDevice();
        _listBatchBase.clear();
        _uploadedParticleCount = 0;
        // GPU 방출기의 상태는 배치가 없는 프레임에도 정리해야 한다(멈춘 효과의 버퍼를 놓는다) — 빈 목록이어도 부른다.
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

        // 2) 순서 목록 — 정렬 모드가 있는 방출기의 구간들(게임 스레드가 뷰마다 만들었다). 비어도 한 칸을 올려 슬롯을 늘 건다.
        using Internal          = VFXParticleRendererInternal;
        const uint32 orderCount = MathUtil::max( 1u, static_cast<uint32>( listParticleOrder.size() ) );
        if ( Internal::ensureUploadBuffer( device, _orderBuffer, sizeof( uint32 ), orderCount ) == false )
        {
            SW_LOG_ERROR_ID( "VFXParticleRenderer.FailedCreateOrderBuffer", "Failed to create the particle order buffer (%# entries) - particles are not drawn", orderCount );
            return;
        }
        const uint32 emptyOrder = 0;
        const void*  pOrderData = listParticleOrder.empty() ? static_cast<const void*>( &emptyOrder ) : static_cast<const void*>( listParticleOrder.data() );
        (void)_orderBuffer.upload( phase, pOrderData, orderCount * static_cast<uint32>( sizeof( uint32 ) ) ); // 프레임마다 통째로 올린다

        // 3) 입자 — CPU 방출기들을 이어 한 버퍼에 담는다(같은 프레임에 버퍼를 두 번 갱신하지 않는다). GPU 방출기는 자기 렌더 입력 버퍼를 읽는다.
        //    방출기마다의 그리기 기록(입자 구간 · 스프라이트 값)도 같은 차례로 쌓는다. 기록 번호가 방출기 번호다.
        constexpr uint32 kDrawWords = static_cast<uint32>( sizeof( Internal::DrawData ) / sizeof( uint32 ) );
        _listUploadScratch.clear();
        _listDrawScratch.resize( listBatch.size() * kDrawWords );
        for ( uint32 batchIndex = 0; batchIndex < static_cast<uint32>( listBatch.size() ); ++batchIndex )
        {
            const GPUParticleBatch&             batch         = listBatch[batchIndex];
            const vector<GPUParticle>*          pListParticle = batch.findCPUParticles();
            const VFXGPUSimulation::DrawSource* pGPUSource    = pListParticle == nullptr ? _gpuSimulation.findDrawSource( batchIndex ) : nullptr;
            const uint32                        base          = pListParticle != nullptr ? static_cast<uint32>( _listUploadScratch.size() ) : Internal::kNoSharedBase;
            const uint32                        count         = pListParticle != nullptr ? static_cast<uint32>( pListParticle->size() ) : ( pGPUSource != nullptr ? pGPUSource->_particleCount : 0u );
            const Internal::DrawData            data          = Internal::makeDrawData( batch, pListParticle != nullptr ? base : 0u, count );
            (void)Memory::copy( &_listDrawScratch[batchIndex * kDrawWords], &data, sizeof( data ) );
            _listBatchBase.push_back( base );
            if ( pListParticle != nullptr )
                _listUploadScratch.insert( _listUploadScratch.end(), pListParticle->begin(), pListParticle->end() );
        }
        const uint32 drawCount = static_cast<uint32>( listBatch.size() );
        if ( Internal::ensureUploadBuffer( device, _drawBuffer, sizeof( Internal::DrawData ), drawCount ) == false )
        {
            SW_LOG_ERROR_ID( "VFXParticleRenderer.FailedCreateDrawBuffer", "Failed to create the particle draw record buffer (%# emitters) - particles are not drawn", drawCount );
            return;
        }
        (void)_drawBuffer.upload( phase, _listDrawScratch.data(), drawCount * static_cast<uint32>( sizeof( Internal::DrawData ) ) );

        const uint32 particleCount = static_cast<uint32>( _listUploadScratch.size() );
        if ( particleCount == 0 )
            return;
        if ( Internal::ensureUploadBuffer( device, _particleBuffer, sizeof( GPUParticle ), particleCount ) == false )
        {
            SW_LOG_ERROR_ID( "VFXParticleRenderer.FailedCreateParticleBuffer", "Failed to create the particle buffer (%# particles) - particles are not drawn", particleCount );
            return;
        }
        // 프레임마다 통째로 올린다. 못 올렸으면 이번 프레임은 CPU 입자를 그리지 않는다.
        const bool bUploaded   = _particleBuffer.upload( phase, _listUploadScratch.data(), particleCount * static_cast<uint32>( sizeof( GPUParticle ) ) ) == RHISubmitResult::Accepted;
        _uploadedParticleCount = bUploaded ? particleCount : 0u;
    }

    uint32 VFXParticleRenderer::drawBatches( IRHIPassCommandList& cmd, const vector<GPUParticleBatch>& listBatch, vector_reference<const GPUTransparentParticleSlot> listSlot,
                                             const GPUCullSlotVisibility& visibility ) const
    {
        const bool bNothingToDraw = listSlot.empty() || _listBatchBase.size() != listBatch.size();
        if ( bNothingToDraw )
            return 0;
        SW_PROFILE_SCOPE( "RT.VFX.Draw" );

        // 바인딩은 PSO 뒤에 건다(setPipelineState 가 슬롯 상태를 비운다) — 부르는 쪽이 PSO 를 걸고 PassCB 를 바인딩한 뒤 여기로 온다.
        // t11 은 CPU 방출기의 공유 버퍼이거나 GPU 방출기 자기의 렌더 입력이다 — 바뀔 때만 다시 건다.
        const bool        bSharedReady    = _uploadedParticleCount > 0 && _particleBuffer.isValid();
        RHIBufferSRVIndex boundParticles  = kInvalidDescriptorIndex;
        uint32            drawnBatchCount = 0;
        if ( _orderBuffer.isValid() == false || _drawBuffer.isValid() == false )
            return 0; // prepareFrame 이 만들지 못했다(오류를 남겼다)
        cmd.bindStructuredBuffer( _drawBuffer._srv, shaderslot::kMaterialBuffer );
        // 순서 목록은 CPU 정렬 목록과 GPU 정렬 버퍼 둘이다 — 방출기마다의 구간은 플래그 칸 위 비트로 가고, 목록은 바뀔 때만 다시 건다.
        RHIBufferSRVIndex boundOrder = _orderBuffer._srv;
        cmd.bindStructuredBuffer( boundOrder, shaderslot::kParticleOrderBuffer );
        for ( const GPUTransparentParticleSlot& slot : listSlot )
        {
            using Root              = VFXParticleRendererInternal;
            const uint32 batchIndex = slot._particleBatchIndex;
            SW_ASSERT( batchIndex < listBatch.size() );
            const GPUParticleBatch& batch = listBatch[batchIndex];
            // 메시 인스턴스와 같은 판정으로 이 뷰의 패스(메인 · 캡처)와 레이어 밖 방출기를 건너뛴다. 시뮬레이션은 그대로 돈다.
            if ( visibility.isVisible( batch._instanceFlags ) == false )
                continue;
            const VFXGPUSimulation::DrawSource* pGPUSource  = _gpuSimulation.findDrawSource( batchIndex );
            const bool                          bGPUBatch   = batch.findGPURequest() != nullptr;
            const bool                          bSourceGone = bGPUBatch ? pGPUSource == nullptr : bSharedReady == false;
            const RHITextureSRVIndex            srv         = _textures.findReadySRV( batch._texturePath );
            if ( srv == kInvalidDescriptorIndex || bSourceGone )
                continue;
            const RHIBufferSRVIndex particleSRV = bGPUBatch ? pGPUSource->_particleSRV : _particleBuffer._srv;
            if ( particleSRV != boundParticles )
            {
                cmd.bindStructuredBuffer( particleSRV, shaderslot::kPassBuffer );
                boundParticles = particleSRV;
            }

            uint32 arrRoot[Root::kRootConstantCount]{};
            arrRoot[Root::kRootDraw]      = batchIndex;
            arrRoot[Root::kRootDrawCount] = static_cast<uint32>( listBatch.size() );
            arrRoot[Root::kRootFlags]     = ( batch._bAdditive == SW_TRUE ? Root::kFlagAdditive : 0u ) | ( batch._bRibbon == SW_TRUE ? Root::kFlagRibbon : 0u ) |
                                        ( static_cast<uint32>( batch._sprite._alignment ) << kRootFlagAlignmentShift );
            // 정렬하는 방출기는 이 뷰의 순서 구간을 싣는다(첫 칸 + 1, 0 = 순서 없음). CPU 방출기는 게임 스레드가 정렬한 목록, GPU 방출기는 컴퓨트가 이번 프레임에 쓴 버퍼다
            // (정렬 일이 기록되지 않은 GPU 방출기는 옛 칸을 읽지 않게 순서 없이 그린다).
            const bool              bHasOrder = slot._order._first != constant::invalid_index::kUint32;
            const bool              bOrdered  = bHasOrder && ( bGPUBatch == false || _gpuSimulation.isBatchSorted( batchIndex ) );
            const RHIBufferSRVIndex orderSRV  = bGPUBatch ? _gpuSimulation.getOrderSRV() : _orderBuffer._srv;
            if ( bOrdered && orderSRV != boundOrder )
            {
                cmd.bindStructuredBuffer( orderSRV, shaderslot::kParticleOrderBuffer );
                boundOrder = orderSRV;
            }
            if ( bOrdered && slot._order._first <= Root::kMaxOrderFirst )
                arrRoot[Root::kRootFlags] |= ( slot._order._first + 1u ) << kRootFlagOrderShift;
            else if ( bOrdered )
                SW_LOG_ERROR_ONCE_ID( "VFXParticleRenderer.OrderRangeTooFar", "Particle order list is too long for the root flags (%# entries) - an emitter draws unsorted", slot._order._first );
            // 입자 구간(시작 · 수)은 그리기 기록에 있다(prepareFrame). 셰이더가 그 밖의 입자를 읽지 않는다(particle.hlsl loadParticle).
            arrRoot[Root::kRootTexture] = Texture2D::bindMaterialTexture( cmd, srv, 0, _textures.findReady( batch._texturePath ) ); // 네이티브는 전역 번호, 에뮬은 머티리얼 칸 0 의 서수
            // 행벡터 규약의 열 c = (_1c, _2c, _3c, _4c) — 셰이더가 dot( float4( 로컬, 1 ), 열 ) 로 월드 좌표 c 를 얻는다.
            const float4x4& world                                                 = batch._world;
            const float32   arrColumn[Root::kColumnCount][Root::kFloatsPerColumn] = {
                {world._11, world._21, world._31, world._41},
                {world._12, world._22, world._32, world._42},
                {world._13, world._23, world._33, world._43}
            };
            for ( uint32 column = 0; column < Root::kColumnCount; ++column )
            {
                for ( uint32 row = 0; row < Root::kFloatsPerColumn; ++row )
                {
                    arrRoot[Root::kRootColumn0 + column * Root::kFloatsPerColumn + row] = BitUtil::floatToBits( arrColumn[column][row] );
                }
            }
            cmd.setGraphicsRootConstants( Root::kRootConstantCount, arrRoot );
            ++drawnBatchCount;
            if ( bGPUBatch )
            {
                // 정점 수 · 인스턴스 수(띠는 마디 수)는 컴퓨트가 썼다(vfx_simulate.hlsl). 시작 인스턴스는 0 이다.
                cmd.drawIndirect( pGPUSource->_argsBuffer, 0, 1 );
                SW_PROFILE_COUNT( "RT.Draw.particleIndirectDraws", 1 );
                continue;
            }
            // 시작 인스턴스는 0 — D3D 는 SV_InstanceID 에 시작 인스턴스를 더하지 않는다. 시작 입자는 루트 상수로 간다.
            // 띠는 이웃 입자 둘이 한 마디(사각형 하나)라 인스턴스가 입자 수보다 하나 적다(빌더가 입자 둘 이상만 싣는다).
            const uint32 particleCount = static_cast<uint32>( batch.findCPUParticles()->size() );
            const uint32 instanceCount = batch._bRibbon == SW_TRUE ? particleCount - 1u : particleCount;
            cmd.drawInstanced( SW_VFX_PARTICLE_VERTEX_COUNT, instanceCount, 0, 0 );
            SW_PROFILE_COUNT( "RT.Draw.particleCPUDraws", 1 ); // CPU 가 입자를 갱신 · 업로드한 방출기 — GPU 시뮬레이션으로 옮길 후보의 수
        }
        return drawnBatchCount;
    }

    void VFXParticleRenderer::ensurePSO( FramePSOManager& psoManager, bool bHasParticles )
    {
        const RHIPipelineStateHandle transparentPSO = psoManager.getEnginePSO( RenderPassKind::Transparent );
        if ( bHasParticles == false || transparentPSO == nullptr )
        {
            _psoSource   = nullptr;
            _psoDescHash = 0;
            return;
        }
        // 키는 서술체 지문이다(투명 패스의 렌더 상태 + 입자 셰이더). 투명 서술이 없던 투명 PSO 는 지문 0 으로 기억해 오류를 되풀이하지 않는다.
        if ( transparentPSO == _psoSource && ( _psoDescHash == 0 || psoManager.findGlobalPSO( _psoDescHash ) != nullptr ) )
            return;
        _psoSource   = transparentPSO;
        _psoDescHash = 0;
        RHIPipelineStateDesc transparentDesc{};
        if ( psoManager.findDesc( transparentPSO, transparentDesc ) == false )
        {
            SW_LOG_ERROR_ID( "FramePSOManager.TransparentPassPSONo", "Transparent pass PSO has no recorded desc - particles are not drawn" );
            return;
        }
        // 셰이더는 셋업이 데웠다(`FrameRenderer::createFeaturePSOs`) — 여기는 드라이버 생성만 남는다.
        const RHIPipelineStateDesc desc = makePSODesc( transparentDesc, engine::getSubsystem<EngineDefaultAssets>()._shaderParticle.get() );
        _psoDescHash                    = desc.computeHash();
        (void)psoManager.getOrCreateGlobalPSO( desc, "particle" ); // 못 만들면 이유를 남기고 0 을 적는다 — 입자를 그리지 않는다
    }

    RHIPipelineStateHandle VFXParticleRenderer::findPSO( const FramePSOManager& psoManager ) const
    {
        return _psoDescHash != 0 ? psoManager.findGlobalPSO( _psoDescHash ) : RHIPipelineStateHandle{ 0 };
    }

    void VFXParticleRenderer::release( IRHIDevice* pDevice )
    {
        _psoSource   = nullptr;
        _psoDescHash = 0;
        _textures.release(); // 입자 텍스처의 참조는 핸들이 쥐었다 — 놓으면 캐시에 돌려준다(`Material::releaseTextureAssets` 와 같다)
        _particleBuffer.release( pDevice );
        _orderBuffer.release( pDevice );
        _drawBuffer.release( pDevice );
        _gpuSimulation.release( pDevice );
        _listBatchBase.clear();
        _listDrawScratch.clear();
        _uploadedParticleCount = 0;
    }
} // namespace sw
