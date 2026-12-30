#include "pch.h"

#include "Engine/Rendering/Renderer/Frame/Resource/FrameVirtualShadow.h"

#include "Core/Log/LogOnce.h"

#include "Engine/Rendering/Graphics/RHI/IRHIDevice.h"
#include "Engine/Rendering/Graphics/RHI/Resource/RHITextureDesc.h"
#include "Engine/Rendering/Graphics/Shader/Binding/GPULight.h"
#include "Engine/Rendering/Graphics/Shader/Binding/ShaderBindingValidator.h"
#include "Engine/Rendering/Renderer/Frame/FrameRendererUtil.h"

namespace sw
{
    FrameVirtualShadow::FrameVirtualShadow()
        : _clipmap{}
        , _pool{}
        , _arrCullInput{}
        , _cullSlotBase{ kMainCullSlot }
        , _elementIndex{ 0 }
        , _drawnLevelMask{ 0 }
        , _bDrawPending{ SW_FALSE }
    {
    }

    bool FrameVirtualShadow::isSupported( RHIBackend backend )
    {
        const optional<uint32> textureLimit = ShaderBindingValidator::findStageTextureUnitLimit( backend );
        return textureLimit.has_value() == false || *textureLimit >= SW_VIRTUAL_SHADOW_MIN_STAGE_TEXTURES;
    }

    void FrameVirtualShadow::beginFrame( IRHIDevice* pDevice, bool bEnabled, const VirtualShadowInput* pInput, RHIFormat depthFormat, vector<GPULight>& inoutListElement )
    {
        _elementIndex   = 0;
        _drawnLevelMask = 0;
        if ( pDevice == nullptr || bEnabled == false )
        {
            release( pDevice );
            return;
        }
        if ( pInput == nullptr || depthFormat == RHIFormat::Unknown )
        {
            _clipmap.invalidate();
            return;
        }

        RHITextureDesc poolDesc{};
        poolDesc._width             = VirtualShadowClipmap::kPoolResolution;
        poolDesc._height            = VirtualShadowClipmap::kPoolResolution;
        poolDesc._format            = depthFormat;
        poolDesc._bIsDepthStencil   = SW_TRUE;
        poolDesc._bIsShaderResource = SW_TRUE;
        poolDesc._clearDepth        = 1.0f;

        const RHITextureEnsureResult result = _pool.ensure( *pDevice, poolDesc, "VirtualShadowPool" );
        if ( result == RHITextureEnsureResult::Failed )
        {
            SW_LOG_ERROR_ONCE_ID( "FrameVirtualShadow.FailedCreate", "가상 그림자 페이지 풀(%#x%#)을 만들지 못했습니다. 방향광 그림자는 캐스케이드만 그립니다", poolDesc._width, poolDesc._height );
            _clipmap.invalidate();
            return;
        }
        if ( result == RHITextureEnsureResult::Created )
            _clipmap.invalidate(); // 새 풀에는 페이지가 없다

        // 지난 프레임이 그리기 전에 끝났으면 그 페이지는 상주가 아니다.
        if ( _bDrawPending == SW_TRUE )
            _clipmap.markIncomplete();
        _clipmap.update( *pInput );
        _bDrawPending = _clipmap.getPageDraws().empty() ? SW_FALSE : SW_TRUE;
        for ( uint32 level = 0; level < VirtualShadowClipmap::kLevelCount; ++level )
        {
            float4x4 cullViewProj{};
            if ( _clipmap.tryMakeLevelCullViewProj( level, cullViewProj ) == false )
                continue;
            RenderView& input = _arrCullInput[level];
            if ( input._cullCb.isValid() == false && input._cullCb.create( pDevice, sizeof( GPUCullParams ) ) == false )
            {
                SW_LOG_ERROR_ONCE_ID( "FrameVirtualShadow.FailedCreateCullConstant", "가상 그림자 컬링 상수 버퍼를 만들지 못했습니다. 방향광 그림자는 캐스케이드만 그립니다" );
                _clipmap.invalidate();
                _drawnLevelMask = 0; // 앞 레벨이 남으면 슬롯을 받지 못한 레벨을 거르려 한다
                return;
            }
            input._position = pInput->_cameraPosition;
            input.setViewProjection( cullViewProj );
            _drawnLevelMask |= 1u << level;
        }

        if ( _clipmap.isActive() )
        {
            _elementIndex = static_cast<uint32>( inoutListElement.size() ) + 1u;
            _clipmap.appendElements( inoutListElement );
        }
    }

    void FrameVirtualShadow::release( IRHIDevice* pDevice )
    {
        _pool.release( pDevice );
        for ( RenderView& input : _arrCullInput )
        {
            input._cullCb.release( pDevice );
        }
        _clipmap.invalidate();
        _elementIndex   = 0;
        _drawnLevelMask = 0;
        _bDrawPending   = SW_FALSE;
    }
} // namespace sw
