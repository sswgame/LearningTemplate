/**
 * @file FrameScreenRotation.cpp
 * @brief 화면 회전 출력입니다 — 논리 크기 대기 텍스처의 수명과 스왑체인 이미지로 돌려 그리는 패스(screen_rotation.hlsl).
 */
#include "pch.h"

#include "Engine/Renderer/Frame/Screen/FrameScreenRotation.h"

#include "Engine/Graphics/RHI/IRHICommandList.h"
#include "Engine/Graphics/RHI/IRHIDevice.h"
#include "Engine/Graphics/RHI/IRHIResourceFactory.h"
#include "Engine/Graphics/RHI/RHISurfaceTransform.h"
#include "Engine/Graphics/Shader/Binding/ShaderBindingSlots.h"
#include "Engine/Renderer/Frame/Resource/FramePSOManager.h"

namespace sw
{
    namespace
    {
        struct FrameScreenRotationInternal
        {
            /// screen_rotation.hlsl 의 루트 상수입니다 — `SwRootConstants` 와 같은 순서 · 크기다.
            struct RootConstants
            {
                uint32  _source{ 0 };
                float32 _logicalWidth{ 0.0f };
                float32 _logicalHeight{ 0.0f };
                float32 _m00{ 1.0f };
                float32 _m01{ 0.0f };
                float32 _m10{ 0.0f };
                float32 _m11{ 1.0f };
                float32 _offsetU{ 0.0f };
                float32 _offsetV{ 0.0f };
            };
            static_assert( sizeof( RootConstants ) == 9 * sizeof( uint32 ), "screen_rotation.hlsl 의 루트 상수와 크기가 같아야 한다" );
        };
    } // namespace

    FrameScreenRotation::FrameScreenRotation( IRHIDevice* const& pDevice, const FramePSOManager& psoManager )
        : _pDevice{ pDevice }
        , _psoManager{ psoManager }
        , _target{}
        , _bClearPending{ SW_FALSE }
    {
    }

    void FrameScreenRotation::release()
    {
        _target.release( _pDevice );
        _bClearPending = SW_FALSE;
    }

    void FrameScreenRotation::prepare( RHILogicalExtent logicalExtent )
    {
        // 데스크톱은 늘 Identity 라 여기서 물러난다(대기 텍스처도 회전 패스도 없다).
        const bool bRotates = _pDevice != nullptr && _pDevice->getSurfaceTransform() != RHISurfaceTransform::Identity && logicalExtent.isEmpty() == false;
        if ( bRotates == false )
        {
            release();
            return;
        }
        const RHIFormat format = _pDevice->getUITargetFormat(); // 회전하는 기기는 SDR 만이라 백버퍼 포맷과 같다
        // 백버퍼 형식이다 — 화면에 쓰는 PSO(Present · Canvas · 개발 겹치기 · UI)가 모두 그 형식으로 만들어져 있다.
        RHITextureDesc desc{};
        desc._width             = logicalExtent._width;
        desc._height            = logicalExtent._height;
        desc._format            = format;
        desc._bIsRenderTarget   = SW_TRUE;
        desc._bIsShaderResource = SW_TRUE;

        const RHITextureEnsureResult result = _target.ensure( *_pDevice, desc, "ScreenRotationTarget" );
        if ( result == RHITextureEnsureResult::Failed )
            reportFatalError( "Failed to create the screen rotation target (%#x%#, format %#) - the rotated screen cannot be presented", logicalExtent._width, logicalExtent._height,
                              static_cast<uint32>( format ) );
        if ( result == RHITextureEnsureResult::Created )
            _bClearPending = SW_TRUE;
    }

    void FrameScreenRotation::recordPendingClear( IRHICommandList& cmd )
    {
        if ( _bClearPending == SW_FALSE )
            return;
        _bClearPending = SW_FALSE;
        cmd.prepareTextureForRenderTarget( _target._texture );
        cmd.clearRenderTargets( RHIRenderPassBeginInfo::color( _target._texture, RHIRenderPassLoadOp::Clear, float4{ 0.0f, 0.0f, 0.0f, 1.0f } ).setExtent( _target._width, _target._height ) );
    }

    void FrameScreenRotation::recordToSwapchain( IRHICommandList& cmd ) const
    {
        if ( _target.isValid() == false )
            return;
        // 장치가 이번 프레임에 알린 회전으로 돌린다. 대기 텍스처 크기가 장치의 논리 크기와 잠깐 어긋나도(크기 바뀜 직후) UV 로 읽으므로 화면 전체를 덮는다.
        const RHISurfaceRotation     rotation = _pDevice->getSurfaceRotation();
        const RHIPipelineStateHandle pso      = _psoManager.findOutputPSO( RenderPassKind::ScreenRotation, _pDevice->getBackBufferFormat() ); // 셋업에 없으면 멈춘다
        const RHIPhysicalExtent      physical = rotation.getPhysicalExtent();
        const RHIPhysicalRect        viewRect = rotation.mapLogicalRect( RHILogicalRect{ 0, 0, rotation._logicalExtent._width, rotation._logicalExtent._height } );

        cmd.prepareTextureForShaderRead( _target._texture );
        // 스왑체인 이미지(실제 크기). 이 프레임에 아무도 쓰지 않은 스왑체인 이미지(Vulkan 레이아웃 UNDEFINED)는 Load 로 열 수 없다. 타일 GPU 에서 클리어는 거의 공짜다
        cmd.beginRenderPass( RHIRenderPassBeginInfo::backBuffer( nullptr, RHIRenderPassLoadOp::Clear, float4{ 0.0f, 0.0f, 0.0f, 1.0f } ).setExtent( physical._width, physical._height ) );
        cmd.setPipelineState( pso );
        RHIViewport viewport{};
        viewport._x      = static_cast<float32>( viewRect._x );
        viewport._y      = static_cast<float32>( viewRect._y );
        viewport._width  = static_cast<float32>( viewRect._width );
        viewport._height = static_cast<float32>( viewRect._height );
        cmd.setViewport( viewport );

        const RHISurfaceUVMapping                  mapping = rotation.computeLogicalUVMapping();
        FrameScreenRotationInternal::RootConstants constants{};
        constants._source        = cmd.bindTextureParameter( EngineTextureRole::SourceColor, _target._srv );
        constants._logicalWidth  = static_cast<float32>( _target._width );
        constants._logicalHeight = static_cast<float32>( _target._height );
        constants._m00           = mapping._m00;
        constants._m01           = mapping._m01;
        constants._m10           = mapping._m10;
        constants._m11           = mapping._m11;
        constants._offsetU       = mapping._offsetU;
        constants._offsetV       = mapping._offsetV;
        cmd.setGraphicsRootConstants( sizeof( constants ) / sizeof( uint32 ), &constants );
        cmd.draw( 3, 0 );
        cmd.endRenderPass();
        cmd.prepareTextureForRenderTarget( _target._texture );
    }
} // namespace sw
