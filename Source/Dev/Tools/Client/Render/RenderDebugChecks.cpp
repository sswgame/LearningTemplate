/**
 * @file RenderDebugChecks.cpp
 * @brief 주 렌더러의 실행기가 드는 렌더 스레드 검사 셋(`IRenderFrameValidator`)입니다. 우편함(`RenderDebugRegistrySubsystem`) 요청을 렌더 스레드에서 처리한다.
 * @details 정점 대조 · RHI 계약 · 버퍼 보기 · NaN 감시 · 표면 변형 층 읽기 · 렌더 타깃 창 읽기 · `gpu.inspect` 첨부 값 덤프와 bindless 스트리밍 폭주 흉내(`-gv_stressTestBindlessChurn`)를 맡는다.
 *          명령 줄은 `GPUDiagnosticsDevCommands.cpp` 가 푼다. 배포 구성 · 전용 서버는 이 소스를 짓지 않아 실행기가 아무것도 부르지 않는다.
 */
#include "pch.h"

#include "Core/Algorithm/ContainerUtil.h"
#include "Core/Algorithm/VectorUtil.h"
#include "Core/Base/Constants.h"
#include "Core/Container/vector.h"
#include "Core/GlobalVariable/GlobalVariableManager.h"
#include "Core/Log/LogOnce.h"
#include "Core/Memory/Memory.h"
#include "Core/String/FormatString.h"
#include "Core/String/StringBuilder.h"

#include "Dev/Tools/Client/Render/GPUNanCheck.h"
#include "Dev/Tools/Client/Render/GPUPixelInspectorSubsystem.h"
#include "Dev/Tools/Client/Render/MeshVertexCheck.h"
#include "Dev/Tools/Client/Render/PassCapture.h"
#include "Dev/Tools/Client/Render/PendingTextureRead.h"
#include "Dev/Tools/Client/Render/RHIContractCheck.h"
#include "Dev/Tools/Client/Render/RenderBufferInspector.h"
#include "Dev/Tools/Client/Render/RenderDebugRegistrySubsystem.h"
#include "Dev/Tools/Client/Render/RenderTargetRegistrySubsystem.h"
#include "Dev/Tools/Client/Render/SurfaceDeformReadback.h"

#include "Engine/Base/Subsystem/EngineSubsystems.h"
#include "Engine/Diagnostics/Profiling/FrameProfilerSubsystem.h"
#include "Engine/Rendering/Graphics/RHI/Command/IRHICommandList.h"
#include "Engine/Rendering/Graphics/RHI/IRHIDevice.h"
#include "Engine/Rendering/Graphics/RHI/RHIFormatInfo.h"
#include "Engine/Rendering/Graphics/RHI/Resource/RHITextureDesc.h"
#include "Engine/Rendering/Graphics/RHI/Resource/RHITextureSlot.h"
#include "Engine/Rendering/Graphics/RHI/Transfer/RHITransferUtil.h"
#include "Engine/Rendering/Graphics/Shader/Binding/ComputeShaderParameters.h"
#include "Engine/Rendering/Graphics/Shader/Binding/ShaderBindingSlots.h"
#include "Engine/Rendering/Renderer/Diagnostics/IRenderFrameValidator.h"
#include "Engine/Rendering/Renderer/Frame/Resource/TransientAttachmentPool.h"
#include "Engine/Rendering/Renderer/Pipeline/RenderGraphPassDesc.h"

namespace sw
{
    /**
     * @brief `-gv_stressTestBindlessChurn=N`: 프레임마다 bindless 텍스처 번호 N 개를 놓고 N 개를 새로 등록합니다(스트리밍 폭주). 0 이면 끈다.
     * @details 번호는 GPU 펜스가 지난 뒤에야 다시 나가므로(Vulkan · DX12) 표는 대략 N × (앞서가는 프레임 수 + 1) 칸을 함께 쓴다. N 은 가장 작은 표(Vulkan 텍스처 4096, DX12 는 SRV · UAV 합 32768)를 보고 준다.
     *          예: N = 500 으로 스무 프레임이면 등록 · 해제가 각각 1 만이다. 상한은 가장 큰 표(DX12 힙)다 — 넘는 값은 표가 차서 멈추기 전에 번호 목록만 크게 잡는다.
     */
    SW_TEST_GLOBAL_VARIABLE_RANGE( int32, gv_stressTestBindlessChurn, 0, "프레임마다 bindless 텍스처 번호 N 개를 놓고 새로 등록한다 (0=끔, 스트리밍 폭주 S4)", 0,
                                   static_cast<int32>( shaderslot::bindless::kDx12DescriptorHeapSize ) );

    namespace
    {
        /** @class RenderDebugChecks @brief 실행기 하나(주 렌더러)가 드는 검사 셋입니다. 렌더 스레드에서만 쓴다. */
        class RenderDebugChecks final : public IRenderFrameValidator
        {
        public:
            static unique_ptr<IRenderFrameValidator> create() { return make_unique<RenderDebugChecks>(); }

            void recordAfterFrameUploads( IRHICommandList& cmd, IRHIDevice& device, const GPUScene& scene ) override
            {
                if ( RenderDebugRegistrySubsystem* const pRegistry = engine::EngineScopeUtil::findSubsystem<RenderDebugRegistrySubsystem>() )
                {
                    _meshVertexCheck.update( cmd, device, scene, *pRegistry );
                    _rhiContractCheck.update( cmd, device, *pRegistry );
                }
                updateBindlessChurnTest( device );
            }
            void recordAfterFrameGraph( IRHICommandList& cmd, IRHIDevice* pDevice, const RenderGraphImportedResourceTable& table, const RenderGraphExecutionContext& context, RenderPSOCache& psoCache ) override
            {
                RenderDebugRegistrySubsystem* const pRegistry = engine::EngineScopeUtil::findSubsystem<RenderDebugRegistrySubsystem>();
                if ( pRegistry == nullptr )
                    return;
                _bufferInspector.update( cmd, pDevice, table, context, psoCache, *pRegistry );
                pRegistry->publishNanCheck( _nanCheck.isActive(), _nanCheck.getBadTexelCount() );
            }
            bool initializeNanCheck( IRHIDevice* pDevice ) override { return _nanCheck.initialize( pDevice ); }
            bool isNanCheckActive() const override { return _nanCheck.isActive(); }
            void pollNanCheck() override { _nanCheck.poll(); }

            void recordNanCheck( IRHIDevice& device, const vector<RenderGraphPassDesc>& listPass, const TransientAttachmentPool& pool, const ComputePipeline& pipeline ) override
            {
                if ( pipeline.isValid() == false )
                {
                    SW_LOG_ERROR_ONCE_ID( "FrameGraphExecutor.GvNanCheckButNaN", "The NaN check is on but its PSO is missing (shader not cooked?) - no output is scanned" );
                    return;
                }
                if ( _nanCheckCommandList == nullptr )
                    _nanCheckCommandList = device.createCommandList();
                IRHICommandList* const pCmd = _nanCheckCommandList.get();
                if ( pCmd == nullptr )
                    return;

                pCmd->beginCommandList();
                _listScannedTexture.clear(); // 같은 텍스처를 가리키는 출력은 한 번만 훑는다
                for ( const RenderGraphPassDesc& pass : listPass )
                {
                    for ( const RenderGraphPassDesc::ResolvedAttachment& output : pass._listResolvedColorOutput )
                    {
                        const TransientAttachmentPool::Attachment& attachment = pool.find( output._attachment );
                        const bool                                 bScannable = attachment._texture != nullptr && attachment._srv != kInvalidDescriptorIndex && RHIFormatInfo::isFloatTexel( attachment._format );
                        if ( bScannable == false || VectorUtil::addUnique( _listScannedTexture, attachment._texture ) == false )
                            continue;

                        StringBuilder<constant::buffer::kMax64> name; // 슬롯을 이름으로 찾는다(GPUNanCheck::getOrCreateSlot)
                        name.appendFormat( "%#:%#", pass._name, output._attachment.view() );
                        // 컴퓨트가 엔진 텍스처로 읽도록 셰이더 읽기 상태로 옮기고, 다음 프레임의 패스가 쓰도록 렌더 타깃 상태로 돌려 둔다.
                        pCmd->transitionTextureToShaderRead( attachment._texture );
                        _nanCheck.scan( *pCmd, pipeline, name.view(), attachment._srv, attachment._width, attachment._height );
                        pCmd->transitionTextureToRenderTarget( attachment._texture );
                    }
                }
                _nanCheck.requestReadback( *pCmd );
                device.executeCommandList( pCmd->closeCommandList() );
            }

            void preparePassCapture( IRHIDevice& device, FramePSOManager& psoManager, const RenderGraphPassDesc* pPass, const TransientAttachmentPool& pool ) override
            {
                if ( RenderTargetRegistrySubsystem* const pRegistry = engine::EngineScopeUtil::findSubsystem<RenderTargetRegistrySubsystem>() )
                    _passCapture.prepare( device, psoManager, pPass, pool, *pRegistry );
            }
            void recordPassCapture( IRHICommandList& cmd ) const override { _passCapture.record( cmd ); }

            void publishRenderTargets( const TransientAttachmentPool& pool, const vector<RenderGraphPassDesc>& listPass, const vector<uint8>& listPassDisabled, const hashed_string& presented,
                                       vector<RenderTargetInfo> listExtraTarget ) override
            {
                RenderTargetRegistrySubsystem* const pRegistry = engine::EngineScopeUtil::findSubsystem<RenderTargetRegistrySubsystem>();
                if ( pRegistry == nullptr )
                    return;
                vector<RenderTargetInfo> listTarget;
                listTarget.reserve( pool.getAll().size() + listExtraTarget.size() );
                for ( const auto& [name, attachment] : pool.getAll() )
                {
                    if ( attachment._texture == nullptr || attachment.isShaderReadable() == false ) // 메모리 없는 첨부 · 멀티샘플 첨부는 셰이더로 읽을 수 없어 목록 창이 그리지 못한다
                        continue;
                    RenderTargetInfo info{};
                    info._name       = name.c_str();
                    info._bPresented = ( presented.empty() == false && name == presented ) ? SW_TRUE : SW_FALSE;
                    info._texture    = attachment._texture;
                    info._width      = attachment._width;
                    info._height     = attachment._height;
                    info._format     = attachment._format;
                    info._bDepth     = RHIFormatInfo::isDepth( info._format ) ? SW_TRUE : SW_FALSE;
                    listTarget.push_back( std::move( info ) );
                }

                // 생산자 · 소비자 · 수명 — 패스의 입출력 이름을 실제 첨부로 풀어(꺼진 효과의 출력은 원본으로) 붙인다. 순서는 파이프라인 선언 순서다.
                const auto link = [&]( const hashed_string& attachmentName, string_view label, vector<string> RenderTargetInfo::* pMemberList, int32 passIndex ) -> RenderTargetInfo*
                {
                    const hashed_string resolved = pool.resolveName( attachmentName );
                    if ( resolved.empty() )
                        return nullptr;
                    RenderTargetInfo* const pInfo = VectorUtil::findIf( listTarget, [&]( const RenderTargetInfo& info )
                    { return info._name == resolved.c_str(); } );
                    if ( pInfo == nullptr )
                        return nullptr;
                    ( pInfo->*pMemberList ).emplace_back( label );
                    pInfo->_firstPass = pInfo->_firstPass.has_value() ? *pInfo->_firstPass : passIndex;
                    pInfo->_lastPass  = passIndex;
                    return pInfo;
                };
                vector<string> listColorPass;
                for ( int32 passIndex = 0; passIndex < static_cast<int32>( listPass.size() ); ++passIndex )
                {
                    const RenderGraphPassDesc& pass      = listPass[static_cast<size_t>( passIndex )];
                    const bool                 bDisabled = static_cast<size_t>( passIndex ) < listPassDisabled.size() && listPassDisabled[static_cast<size_t>( passIndex )] != SW_FALSE;
                    const bool                 bHasColor = ContainerUtil::containsIf( pass._listResolvedColorOutput, [&]( const RenderGraphPassDesc::ResolvedAttachment& output )
                    { return pool.isForwarded( output._attachment ) == false && pool.findTexture( output._attachment ) != nullptr; } );
                    if ( bHasColor )
                        listColorPass.emplace_back( pass._name.view() );
                    for ( const hashed_string& input : pass._listInput )
                    {
                        link( input, pass._name.view(), &RenderTargetInfo::_listConsumer, passIndex );
                    }
                    for ( const hashed_string& output : pass._listOutput )
                    {
                        RenderTargetInfo* const pWritten = link( output, pass._name.view(), &RenderTargetInfo::_listProducer, passIndex );
                        if ( pWritten != nullptr && bDisabled == false )
                            pWritten->_lastWriterPass = string{ pass._name.view() };
                    }
                    if ( pass._depthAttachment.empty() == false )
                    {
                        StringBuilder<constant::buffer::kMax128> producer;
                        producer.appendFormat( "%#%#", pass._name, RenderTargetInfo::kDepthProducerSuffix );
                        link( pass._depthAttachment, producer.view(), &RenderTargetInfo::_listProducer, passIndex );
                    }
                }
                for ( RenderTargetInfo& extra : listExtraTarget )
                {
                    listTarget.push_back( std::move( extra ) );
                }

                // 이름순으로 정렬해 둔다. 해시맵 순서는 실행마다 달라서, 정렬하지 않으면 목록이 프레임마다 흔들리는 것처럼 보인다.
                VectorUtil::sort( listTarget, []( const RenderTargetInfo& lhs, const RenderTargetInfo& rhs )
                { return lhs._name < rhs._name; } );
                pRegistry->publish( std::move( listTarget ), std::move( listColorPass ) );
            }

            void clearRenderTargets() override
            {
                if ( RenderTargetRegistrySubsystem* const pRegistry = engine::EngineScopeUtil::findSubsystem<RenderTargetRegistrySubsystem>() )
                    pRegistry->clear();
            }

            void serviceAfterFrameEnd( IRHIDevice& device ) override
            {
                if ( RenderDebugRegistrySubsystem* const pDebugRegistry = engine::EngineScopeUtil::findSubsystem<RenderDebugRegistrySubsystem>() )
                    _surfaceDeformReadback.update( device, pDebugRegistry->getSurfaceDeformRequest() );
                RenderTargetRegistrySubsystem* const pRegistry = engine::EngineScopeUtil::findSubsystem<RenderTargetRegistrySubsystem>();
                if ( pRegistry == nullptr )
                    return;
                updateRenderTargetRead( device, *pRegistry );
                if ( GPUPixelInspectorSubsystem* const pInspector = engine::EngineScopeUtil::findSubsystem<GPUPixelInspectorSubsystem>() )
                    dumpPixelAttachments( device, *pInspector, *pRegistry );
            }

            void discardRenderTargetRead() override
            {
                _pPendingTargetRead.reset();
                _surfaceDeformReadback.release();
            }

            void release( IRHIDevice* pDevice ) override
            {
                _passCapture.release( pDevice, engine::EngineScopeUtil::findSubsystem<RenderTargetRegistrySubsystem>() );
                _bufferInspector.release();
                _meshVertexCheck.release( pDevice );
                _rhiContractCheck.release( pDevice );
                _surfaceDeformReadback.release();
                releaseBindlessChurnTest( pDevice );
                _nanCheckCommandList.reset();
                _nanCheck.shutdown();
            }

        private:
            /** @brief 받은 렌더 타깃 읽기 하나입니다. */
            struct PendingRenderTargetRead
            {
                PendingTextureRead   _read{};     ///< `Busy` 로 아직 못 냈으면 비어 있다
                RenderTargetReadback _readback{}; ///< 요청의 텍스처 · 번호와, 제출할 때 받은 행 배치
            };

            /** @brief 렌더 타깃 창의 CPU 읽기 요청을 처리합니다 — 기다리지 않는 전송이라 끝남은 이후 프레임이 폴링한다. 읽는 중이면 새 요청은 우편함에 둔 채 이 읽기부터 끝낸다. */
            void updateRenderTargetRead( IRHIDevice& device, RenderTargetRegistrySubsystem& registry )
            {
                if ( _pPendingTargetRead == nullptr )
                {
                    RHITextureHandle texture = nullptr;
                    uint32           mip     = 0;
                    uint32           serial  = 0;
                    if ( registry.takeReadbackRequest( texture, mip, serial ) == false )
                        return;
                    _pPendingTargetRead                     = make_unique<PendingRenderTargetRead>();
                    _pPendingTargetRead->_readback._texture = texture;
                    _pPendingTargetRead->_readback._mip     = mip;
                    _pPendingTargetRead->_readback._serial  = serial;
                }

                SW_PROFILE_SCOPE( "RT.ReadRenderTarget" );
                PendingRenderTargetRead& pending = *_pPendingTargetRead;
                // 실패는 조용히 돌려 UI 가 새 핸들로 다시 요청하게 한다.
                const auto publishFailure = [&]
                {
                    RenderTargetReadback readback = std::move( pending._readback );
                    readback._bytes.clear();
                    readback._bSucceeded = SW_FALSE;
                    _pPendingTargetRead.reset(); // 티켓이 남았으면 버린다
                    registry.publishReadback( std::move( readback ) );
                };

                if ( pending._read.isSubmitted() == false )
                {
                    // 요청한 뒤 트랜지언트가 다시 만들어졌으면(창 크기 변경) 핸들이 죽었다 — 읽지 않는다.
                    if ( registry.isPublished( pending._readback._texture ) == false )
                    {
                        publishFailure();
                        return;
                    }
                    // 스테이징이 찼으면(`Busy`) 같은 요청을 다음 프레임에 다시 낸다. 끝남은 이후 프레임이 폴링한다(요청한 프레임에는 기다리지 않는다).
                    if ( pending._read.submit( device, pending._readback._texture, pending._readback._mip ) == RHISubmitResult::Rejected )
                        publishFailure();
                    else
                        pending._readback._layout = pending._read.getLayout();
                    return;
                }

                const AsyncLoadState status = pending._read.poll( pending._readback._bytes );
                if ( status == AsyncLoadState::Pending )
                    return;
                if ( status != AsyncLoadState::Ready )
                {
                    publishFailure();
                    return;
                }
                RenderTargetReadback readback = std::move( pending._readback );
                readback._bSucceeded          = SW_TRUE;
                _pPendingTargetRead.reset();
                registry.publishReadback( std::move( readback ) );
            }

            /**
             * @brief `gpu.inspect` 의 첨부 값 읽기 요청이 있으면 공개된 첨부(이름이 맞는 것, 비면 모두)를 읽어 그 픽셀 값을 `GPUInspect.Pixel` 줄로 냅니다.
             * @details GPU 를 기다리는 읽기다(`RHITransferUtil::readbackTexture2DAndWait`) — 개발 명령 한 번에 한 번이라 프레임 경로의 멈춤을 감수한다(RenderDoc 픽셀 기록과 같은 일회성 조회).
             */
            static void dumpPixelAttachments( IRHIDevice& device, GPUPixelInspectorSubsystem& inspector, const RenderTargetRegistrySubsystem& registry )
            {
                uint32 x = 0;
                uint32 y = 0;
                string attachment;
                if ( inspector.takeAttachmentDump( x, y, attachment ) == false )
                    return;
                vector<RenderTargetInfo> listTarget;
                registry.snapshot( listTarget );
                uint32 reported = 0;
                for ( const RenderTargetInfo& target : listTarget )
                {
                    const bool bDepth   = target._bDepth != SW_FALSE;
                    const bool bSkipped = ( attachment.empty() == false && target._name != attachment ) || RenderTargetReadback::isDecodableFormat( target._format, bDepth ) == false;
                    const bool bOutside = x >= target._width || y >= target._height;
                    if ( bSkipped )
                        continue;
                    ++reported;
                    if ( bOutside )
                    {
                        SW_LOG_INFO_ID( "GPUInspect.PixelOutside", "pixel %#,%# is outside '%#' (%#x%#)", x, y, target._name.c_str(), target._width, target._height );
                        continue;
                    }
                    vector<uint8>     bytes;
                    RHITextureMipSpan layout{};
                    float4            value{};
                    const bool        bRead = RHITransferUtil::readbackTexture2DAndWait( device, target._texture, 0, 0, bytes, layout ) &&
                                              RenderTargetReadback::readPixel( bytes, layout, target._format, bDepth, x, y, value );
                    if ( bRead == false )
                    {
                        SW_LOG_WARNING_ID( "GPUInspect.ReadFailed", "pixel %#,%#: '%#' could not be read back", x, y, target._name.c_str() );
                        continue;
                    }
                    const uint32 channelCount = RenderTargetReadback::getChannelCount( target._format, bDepth );
                    SW_LOG_INFO_ID( "GPUInspect.Pixel", "pixel %#,%# '%#' (%# channels): %# %# %# %#", x, y, target._name.c_str(), channelCount, value._x, value._y, value._z, value._w );
                }
                if ( reported == 0 )
                    SW_LOG_WARNING_ID( "GPUInspect.NoAttachment", "pixel %#,%#: no readable attachment named '%#' is published", x, y, attachment.empty() ? "<any>" : attachment.c_str() );
            }

            /**
             * @brief 텍스처 스트리밍 폭주 흉내입니다. 앞 프레임에 등록한 번호를 놓고 `-gv_stressTestBindlessChurn` 개를 새로 등록한다. 0 이면 쥔 것만 놓는다.
             * @details 텍스처 캐시가 로드 · 내림마다 번호를 받고 놓는 길(`registerBindlessTexture` · `unregisterBindlessTexture`)을 같은 잠금 아래에서 돌려
             *          공간별 최고 생존 수(`RT.Bindless.peakTextures`)와 잠금 대기(`RT.Bindless.lockWait`)를 잰다. 프레임 업로드 단계 바로 뒤(병렬 기록 밖)에 부른다.
             */
            void updateBindlessChurnTest( IRHIDevice& device )
            {
                unregisterChurnTestIndices( &device );
                if ( gv_stressTestBindlessChurn <= 0 )
                {
                    _churnTestTexture.release( &device );
                    return;
                }
                RHITextureDesc desc{};
                desc._width             = 1;
                desc._height            = 1;
                desc._format            = RHIFormat::R8G8B8A8_UNORM;
                desc._bIsShaderResource = SW_TRUE;
                if ( _churnTestTexture.ensure( device, desc, "BindlessStreamingStorm" ) == RHITextureEnsureResult::Failed )
                {
                    SW_LOG_ERROR_ONCE_ID( "BindlessStreamingStorm.NoTexture", "-gv_stressTestBindlessChurn: the 1x1 texture could not be created - no indices are registered" );
                    return;
                }
                const uint32 count = static_cast<uint32>( gv_stressTestBindlessChurn );
                _listChurnTestIndex.reserve( count );
                for ( uint32 at = 0; at < count; ++at )
                {
                    const RHITextureSRVIndex index = device.registerBindlessTexture( _churnTestTexture._texture );
                    if ( index == kInvalidDescriptorIndex )
                        break; // 표가 찼다 — 공통 입구가 이유를 남겼다
                    _listChurnTestIndex.push_back( index );
                }
                SW_PROFILE_COUNT( "RT.Bindless.stormRegistered", _listChurnTestIndex.size() );
            }

            /** @brief 쥔 폭주 번호를 모두 놓고 목록을 비웁니다. @p pDevice 가 없으면 목록만 비운다. */
            void unregisterChurnTestIndices( IRHIDevice* pDevice )
            {
                if ( pDevice != nullptr )
                {
                    for ( const RHITextureSRVIndex index : _listChurnTestIndex )
                    {
                        pDevice->unregisterBindlessTexture( index );
                    }
                }
                _listChurnTestIndex.clear();
            }

            /** @brief 폭주 번호와 텍스처를 놓습니다. 여러 번 불러도 된다. */
            void releaseBindlessChurnTest( IRHIDevice* pDevice )
            {
                unregisterChurnTestIndices( pDevice );
                _churnTestTexture.release( pDevice ); // 텍스처 해제가 남은 번호도 모두 놓는다
            }

        private:
            MeshVertexCheck                     _meshVertexCheck;
            RHIContractCheck                    _rhiContractCheck;
            RenderBufferInspector               _bufferInspector;
            SurfaceDeformReadback               _surfaceDeformReadback;
            PassCapture                         _passCapture; ///< 창이 고른 패스의 직후 출력
            GPUNanCheck                         _nanCheck;
            unique_ptr<IRHICommandList>         _nanCheckCommandList;
            vector<RHITextureHandle>            _listScannedTexture;   ///< 이번 프레임에 훑은 텍스처(용량을 프레임 사이에 다시 쓴다)
            unique_ptr<PendingRenderTargetRead> _pPendingTargetRead;   ///< 요청을 받았고 읽기가 끝나지 않은 렌더 타깃 읽기(렌더 스레드만 쓴다)
            RHITextureSlot                      _churnTestTexture{};   ///< 폭주 번호가 가리킬 1x1 텍스처 하나(번호만 늘린다 — 텍스처를 만들고 부수는 비용은 재지 않는다)
            vector<RHITextureSRVIndex>          _listChurnTestIndex{}; ///< 앞 프레임에 폭주가 등록한 번호
        };

        const IRenderFrameValidator::AutoRegister s_renderDebugChecksAutoRegister{ &RenderDebugChecks::create };
    } // namespace
} // namespace sw
