#include "pch.h"

#include "Dev/Tools/Client/Render/RHIContractCheck.h"

#include "Core/Log/Logger.h"
#include "Core/Math/MathUtil.h"

#include "Engine/Rendering/Graphics/RHI/Command/IRHICommandList.h"
#include "Engine/Rendering/Graphics/RHI/Command/RHITextureParameter.h"
#include "Engine/Rendering/Graphics/RHI/Diagnostics/RHIMemoryTracker.h"
#include "Engine/Rendering/Graphics/RHI/IRHIDevice.h"
#include "Engine/Rendering/Graphics/RHI/Pipeline/RHICompiledGraphicsStages.h"
#include "Engine/Rendering/Graphics/RHI/Pipeline/RHIPipelineStateDesc.h"
#include "Engine/Rendering/Graphics/RHI/Resource/RHIBufferSlice.h"
#include "Engine/Rendering/Graphics/RHI/Resource/RHIConstantBuffer.h"
#include "Engine/Rendering/Graphics/RHI/Resource/RHIGeometryBuffer.h"
#include "Engine/Rendering/Graphics/Shader/Binding/ShaderBindingSlots.h"
#include "Engine/Rendering/Renderer/Diagnostics/RenderDebugRegistrySubsystem.h"

namespace sw
{
    namespace
    {
        struct RHIContractCheckInternal
        {
            static constexpr const utf8* kShaderPath     = "engine/shaders/common/rhi_contract.hlsl";
            static constexpr uint32      kTargetWidth    = 6;
            static constexpr uint32      kBytesPerPixel  = 4;
            static constexpr uint32      kConstantDwords = sizeof( shadermath::RHIContractRootConstants ) / sizeof( uint32 );
            static constexpr uint32      kConstantBytes  = 256;
            static constexpr uint32      kPastThePage    = 1u << 20; ///< 어느 백엔드의 상수 버퍼 하나보다도 뒤
            static constexpr int32       kPixelTolerance = 1;        ///< 8 비트 반올림

            static constexpr uint8   kFullByte = 255;
            static constexpr uint8   kPartByte = 64;
            static constexpr float32 kFull     = 1.0f;
            static constexpr float32 kPart     = static_cast<float32>( kPartByte ) / static_cast<float32>( kFullByte ); ///< 8 비트로 정확히 떨어지는 값

            // 칸마다의 그리기 — 첫 그리기는 칸 0 부터 끝까지 덮는다.
            static constexpr uint32 kFirstColumn    = 0;
            static constexpr uint32 kOverflowColumn = 1;
            static constexpr uint32 kRebindColumn   = 2;
            static constexpr uint32 kReturnColumn   = 3;
            static constexpr uint32 kScissorColumn  = 4; ///< 첫 그리기만 덮는다
            static constexpr uint32 kRoleColumn     = 5; ///< 엔진 텍스처 칸을 읽는다
            static constexpr uint32 kVertexCount    = 3; ///< 풀스크린 삼각형

            static constexpr uint32 kColorChannels               = 3;
            static constexpr uint8  kFirstPixel[kColorChannels]  = { kFullByte, 0, kPartByte };
            static constexpr uint8  kRebindPixel[kColorChannels] = { 0, kFullByte, kPartByte };
            static constexpr uint8  kReturnPixel[kColorChannels] = { 0, kFullByte, kFullByte };
            static constexpr uint8  kRolePixel[kColorChannels]   = { kFullByte, kFullByte, kFullByte };

            /// @brief 폭 64 를 넘는 칸이다 — 칸 표 · 백엔드의 네이티브 그림자가 정수 하나에 묶여 있으면 걸리지 않는다.
            static constexpr EngineTextureRole kRole = EngineTextureRole::WaterRipple;
            static_assert( RHITextureParameter( kRole ).getEmulatedRegister() >= std::numeric_limits<uint64>::digits, "검사할 역할은 64 번째 뒤의 칸이어야 한다" );

            /** @brief 폭 @p width 인 한 줄 렌더 타깃의 서술입니다(RGBA8). */
            static RHITextureDesc makeTargetDesc( uint32 width = kTargetWidth )
            {
                return RHITextureDesc::makeColorTarget( width, 1, RHIFormat::R8G8B8A8_UNORM );
            }

            /** @brief 검사 셰이더의 PSO 하나를 만듭니다(둘을 만들어 서로 다른 파이프라인으로 쓴다). */
            static bool createPipeline( IRHIDevice& device, const RHICompiledGraphicsStages& stages, RHIPipelineState& outPipeline )
            {
                return outPipeline.isValid() || outPipeline.createGraphics( device, stages );
            }

            /** @brief 그리기 하나의 루트 상수입니다. @p textureIndex 는 엔진 텍스처 칸의 번호다(걸지 않으면 무효). */
            static void setConstants( IRHICommandList& cmd, const float4& color, uint32 textureIndex = constant::InvalidIndex::kUint32 )
            {
                shadermath::RHIContractRootConstants constants;
                constants._color        = color;
                constants._textureIndex = textureIndex;
                cmd.setGraphicsRootConstants( kConstantDwords, &constants, 0 );
            }

            static bool createValues( IRHIDevice& device, const float4& value, RHIStructuredBuffer& outBuffer )
            {
                return outBuffer.ensureCapacity( &device, sizeof( float4 ), 1, kRHIStructuredReadUsage, true, false, &value );
            }

            /** @brief 한 픽셀 @p column 만 덮는 뷰포트입니다. */
            static RHIViewport makeColumnViewport( uint32 column )
            {
                return RHIViewport{ static_cast<float32>( column ), 0.0f, 1.0f, 1.0f };
            }

            static bool isPixel( const vector<uint8>& listByte, uint32 column, const uint8 ( &arrExpected )[kColorChannels] )
            {
                const uint8* const pPixel = listByte.data() + static_cast<size_t>( column ) * kBytesPerPixel;
                for ( uint32 channel = 0; channel < kColorChannels; ++channel )
                {
                    if ( MathUtil::abs( static_cast<int32>( pPixel[channel] ) - static_cast<int32>( arrExpected[channel] ) ) > kPixelTolerance )
                        return false;
                }
                return true;
            }
        };
    } // namespace

    void RHIContractCheck::expect( bool bPassed, const utf8* pWhat )
    {
        ++_expectCount;
        if ( bPassed )
            return;
        ++_failureCount;
        SW_LOG_ERROR_ID( "RHIContractCheck.Failed", "RHI contract: %#", pWhat );
    }

    bool RHIContractCheck::request( const IRHIDevice& device, RenderDebugRegistrySubsystem& registry )
    {
        unique_ptr<RHICompiledGraphicsStages> stages = make_unique<RHICompiledGraphicsStages>();
        if ( device.compilePipelineStages( RHIPipelineStateDesc::makeFullScreen( RHIContractCheckInternal::kShaderPath, RHIFormat::R8G8B8A8_UNORM, 1 ), *stages ) == false )
            return false;
        registry.getRHIContractCheckRequest().request( std::move( stages ) );
        return true;
    }

    bool RHIContractCheck::ensureResources( IRHIDevice& device, const RHICompiledGraphicsStages& stages )
    {
        using Internal = RHIContractCheckInternal;
        return _target.ensure( device, Internal::makeTargetDesc(), "RHIContractCheck" ) != RHITextureEnsureResult::Failed &&
               _roleTexture.ensure( device, Internal::makeTargetDesc( 1 ), "RHIContractCheckRole" ) != RHITextureEnsureResult::Failed && Internal::createValues( device, float4{ 0.0f, 0.0f, Internal::kPart, Internal::kFull }, _firstValues ) &&
               Internal::createValues( device, float4{ 0.0f, 0.0f, Internal::kFull, Internal::kFull }, _secondValues ) && Internal::createPipeline( device, stages, _firstPipeline ) &&
               Internal::createPipeline( device, stages, _secondPipeline );
    }

    void RHIContractCheck::expectRejections( IRHIDevice& device )
    {
        using Internal = RHIContractCheckInternal;

        RHITextureSlot rejected;
        RHITextureDesc withoutMips = Internal::makeTargetDesc();
        withoutMips._mipLevels     = 0;
        expect( rejected.ensure( device, withoutMips, "RHIContractCheck" ) == RHITextureEnsureResult::Failed, "a texture with zero mips was created (RHI.TextureShapeInvalid)" );
        rejected.release( &device );

        RHITextureDesc sliced   = Internal::makeTargetDesc();
        sliced._bIsRenderTarget = SW_FALSE;
        sliced._arraySize       = 2;
        sliced._dimension       = RHITextureDimension::Texture2DArray;
        expect( rejected.ensure( device, sliced, "RHIContractCheck" ) == RHITextureEnsureResult::Failed, "an array texture was registered as a Texture2D (RHI.BindlessTextureNotTexture2D)" );
        rejected.release( &device );

        expect( device.registerBindlessTextureUAV( _target._texture ) == kInvalidDescriptorIndex, "a texture without unordered access was registered as a UAV (RHI.BindlessTextureNotUnorderedAccess)" );

        RHIConstantBuffer constants;
        const bool        bConstants = constants.create( &device, Internal::kConstantBytes );
        expect( bConstants, "the constant buffer could not be created" );
        if ( bConstants )
        {
            expect( device.registerBindlessBufferSRV( RHIBufferSlice{ constants._buffer, Internal::kPastThePage, Internal::kConstantBytes } ) == kInvalidDescriptorIndex,
                    "a constant buffer slice past the page was registered (RHI.BadConstantBufferSlice)" );
        }
        constants.release( &device );

        RHIGeometryBuffer empty;
        expect( empty.createVertex( device, nullptr, sizeof( float4 ) ) == false, "a vertex buffer without content was created (RHI.BufferContentMissing)" );
        empty.release( &device );

        const RHIBufferSRVIndex index = device.registerBindlessBufferSRV( _firstValues._buffer );
        expect( index != kInvalidDescriptorIndex, "a live structured buffer could not be registered twice" );
        device.unregisterBindlessResource( index );
        device.unregisterBindlessResource( index ); // 두 번째 해제는 알린다(RHI.BindlessIndexNotOwned)

        // 메모리 추적: 방금 만든 대상이 이름 · 크기와 함께 올라 있다.
        vector<RHIMemoryTracker::ResourceEntry> listEntry;
        device.getMemoryTracker().collectResources( listEntry );
        const RHIMemoryKey key      = RHIMemoryKey::makeTexture( _target._texture );
        bool               bTracked = false;
        for ( const RHIMemoryTracker::ResourceEntry& entry : listEntry )
        {
            bTracked = bTracked || ( entry._key._space == key._space && entry._key._id == key._id && entry._bytes != kRHIMemoryUnknownBytes && entry._label == "RHIContractCheck" );
        }
        expect( bTracked, "the render target is not in the GPU memory tracker" );
    }

    void RHIContractCheck::recordDraws( IRHICommandList& cmd ) const
    {
        using Internal = RHIContractCheckInternal;
        const float4 firstColor{ Internal::kFull, 0.0f, 0.0f, 0.0f };
        const float4 secondColor{ 0.0f, Internal::kFull, 0.0f, 0.0f };

        cmd.beginRenderPass( RHIRenderPassBeginInfo::color( _roleTexture._texture, RHIRenderPassLoadOp::Clear, float4{ Internal::kFull, 0.0f, 0.0f, Internal::kFull } ).setExtent( RHIPhysicalExtent{ 1, 1 } ) );
        cmd.endRenderPass();
        cmd.transitionTextureToShaderRead( _roleTexture._texture );
        cmd.beginRenderPass( RHIRenderPassBeginInfo::color( _target._texture, RHIRenderPassLoadOp::Clear, float4{ 0.0f, 0.0f, 0.0f, 0.0f } ).setExtent( RHIPhysicalExtent{ Internal::kTargetWidth, 1 } ) );

        // 칸 0 과 4: 가위를 좁힌 뒤의 뷰포트는 가위를 되돌린다 — 끝 칸(4)까지 칠해진다(다른 그리기는 그 칸을 건드리지 않는다).
        cmd.setPipelineState( _firstPipeline._handle );
        cmd.bindStructuredBuffer( _firstValues._srv, shaderslot::kPassBuffer );
        Internal::setConstants( cmd, firstColor );
        RHIScissorRect corner{};
        corner._x      = 0;
        corner._y      = 0;
        corner._width  = 1;
        corner._height = 1;
        cmd.setScissorRect( corner );
        RHIViewport full = Internal::makeColumnViewport( Internal::kFirstColumn );
        full._width      = static_cast<float32>( Internal::kTargetWidth );
        cmd.setViewport( full );
        cmd.draw( Internal::kVertexCount, 0 );

        // 칸 1: 블록을 넘는 쓰기는 통째로 버린다 — 앞 색 그대로다(들어가는 만큼만 쓰면 파랑이 찬다).
        const float32 arrOverflow[shaderslot::kRootConstantDwords]{ 0.0f, Internal::kFull };
        cmd.setGraphicsRootConstants( shaderslot::kRootConstantDwords, arrOverflow, 1 );
        cmd.setViewport( Internal::makeColumnViewport( Internal::kOverflowColumn ) );
        cmd.draw( Internal::kVertexCount, 0 );

        // 칸 2: 다른 파이프라인을 걸면 슬롯이 빈다 — 같은 번호를 다시 걸면 걸린다(같은 번호라고 건너뛰면 빈 칸을 읽는다).
        cmd.setPipelineState( _secondPipeline._handle );
        cmd.bindStructuredBuffer( _firstValues._srv, shaderslot::kPassBuffer );
        Internal::setConstants( cmd, secondColor );
        cmd.setViewport( Internal::makeColumnViewport( Internal::kRebindColumn ) );
        cmd.draw( Internal::kVertexCount, 0 );

        // 칸 3: 되돌아온 파이프라인이 앞 바인딩이 아니라 지금 건 것을 읽는다. 루트 상수는 PSO 를 건 뒤에 다시 쓴다(RHI.RootConstantsMismatch 의 계약).
        cmd.setPipelineState( _firstPipeline._handle );
        cmd.bindStructuredBuffer( _secondValues._srv, shaderslot::kPassBuffer );
        Internal::setConstants( cmd, secondColor );
        cmd.setViewport( Internal::makeColumnViewport( Internal::kReturnColumn ) );
        cmd.draw( Internal::kVertexCount, 0 );

        // 칸 5: 엔진 텍스처 칸 64 의 빨강이 더해진다.
        Internal::setConstants( cmd, secondColor, cmd.bindTextureParameter( Internal::kRole, _roleTexture._srv ) );
        cmd.setViewport( Internal::makeColumnViewport( Internal::kRoleColumn ) );
        cmd.draw( Internal::kVertexCount, 0 );
        cmd.endRenderPass();
        cmd.transitionTextureToShaderRead( _target._texture );
    }

    void RHIContractCheck::comparePixels( const vector<uint8>& listByte )
    {
        using Internal = RHIContractCheckInternal;
        if ( listByte.size() < static_cast<size_t>( Internal::kTargetWidth ) * Internal::kBytesPerPixel )
        {
            expect( false, "the target readback is too short" );
            return;
        }
        expect( Internal::isPixel( listByte, Internal::kScissorColumn, Internal::kFirstPixel ), "scissor column: a viewport set after a scissor did not reset the scissor" );
        expect( Internal::isPixel( listByte, Internal::kFirstColumn, Internal::kFirstPixel ), "first column: the first draw did not read its root constants and buffer" );
        expect( Internal::isPixel( listByte, Internal::kOverflowColumn, Internal::kFirstPixel ), "overflow column: a root constant write past the block changed the constants" );
        expect( Internal::isPixel( listByte, Internal::kRebindColumn, Internal::kRebindPixel ), "rebind column: binding the same buffer after a pipeline change did not take effect" );
        expect( Internal::isPixel( listByte, Internal::kReturnColumn, Internal::kReturnPixel ), "return column: the draw read a stale buffer or stale root constants" );
        expect( Internal::isPixel( listByte, Internal::kRoleColumn, Internal::kRolePixel ), "role column: 64 번째 뒤의 엔진 텍스처 칸이 걸리지 않았다" );
    }

    void RHIContractCheck::update( IRHICommandList& cmd, IRHIDevice& device, RenderDebugRegistrySubsystem& registry )
    {
        if ( _step == Step::Recorded && device.getFrameNumber() > _recordedFrame )
        {
            RHITextureMipSpan       layout{};
            const RHITransferSubmit submit = device.submitTextureReadback( _target._texture, 0, 0, layout );
            if ( submit._result == RHISubmitResult::Busy )
                return;
            expect( submit.isAccepted(), "the target readback was rejected" );
            _readback = RHITransferUtil::PendingReadback{ device, submit._ticket };
            _step     = Step::Reading;
        }
        if ( _step == Step::Reading )
        {
            const AsyncLoadState status = _readback.poll();
            if ( status == AsyncLoadState::Pending )
                return;
            vector<uint8> listByte;
            if ( status == AsyncLoadState::Ready && _readback.take( listByte ) )
                comparePixels( listByte );
            else
                expect( false, "the target readback failed" );
            SW_LOG_INFO_ID( "RHIContractCheck.Done", "RHI contract on %#: %# of %# expectations failed", device.getBackendName(), _failureCount, _expectCount );
            release( &device );
        }
        if ( _step != Step::Idle )
            return;
        const unique_ptr<RHICompiledGraphicsStages> stages = registry.getRHIContractCheckRequest().take();
        if ( stages == nullptr )
            return;
        _expectCount  = 0;
        _failureCount = 0;
        if ( ensureResources( device, *stages ) == false )
        {
            expect( false, "the check could not create its target, buffers or pipelines" );
            release( &device );
            return;
        }
        expectRejections( device );
        recordDraws( cmd );
        _recordedFrame = device.getFrameNumber();
        _step          = Step::Recorded;
    }

    void RHIContractCheck::release( IRHIDevice* pDevice )
    {
        _readback = RHITransferUtil::PendingReadback{};
        _target.release( pDevice );
        _roleTexture.release( pDevice );
        _firstValues.release( pDevice );
        _secondValues.release( pDevice );
        _firstPipeline.release( pDevice );
        _secondPipeline.release( pDevice );
        _step = Step::Idle;
    }
} // namespace sw
