#include "pch.h"

#include "Engine/Renderer/Scene/MaterialFallbackBufferSet.h"

#include "Core/Log/Logger.h"

#include "Engine/Graphics/Material/MaterialPacking.h"
#include "Engine/Graphics/RHI/IRHIDevice.h"
#include "Engine/Graphics/Shader/Binding/ShaderBindingLayout.h"
#include "Engine/Renderer/Frame/AttachmentNames.h"
#include "Engine/Renderer/Frame/Resource/RenderPSOCache.h"

namespace sw
{
    void MaterialFallbackBufferSet::ensure( IRHIDevice* pDevice, const RenderPSOCache& cache )
    {
        if ( pDevice == nullptr || pDevice->getResourceFactory() == nullptr )
            return;

        // 등록된 PSO 레이아웃마다 머티리얼 폴백 원소를 만든다. stride 와 텍스처 인덱스 필드 위치는 셰이더 타입마다 다를 수 있고, 레이아웃은
        // 이 디바이스의 백엔드로 빌드된 것이다(SPIR-V 도 지금은 `-fvk-use-dx-layout` 으로 DX 규칙을 따른다). 내용이 같은 원소는 버퍼 하나를 나눠 쓴다.
        _layoutSerial = cache.getLayoutSerial();
        vector<RenderPSOCache::RegisteredLayout> listLayout;
        cache.collectLayouts( listLayout );
        for ( const RenderPSOCache::RegisteredLayout& registered : listLayout )
        {
            const RHIPipelineStateHandle     pso     = registered._pso;
            const ShaderBindingLayout* const pLayout = registered._pLayout;
            if ( pLayout == nullptr || _mapLayoutFallback.find( pLayout->getIdentity() ) != _mapLayoutFallback.end() )
                continue;
            const ShaderBindingSlot* pSlot = pLayout->find( passConstantNames()._swMaterials );
            if ( pSlot == nullptr )
                continue; // 이 셰이더는 머티리얼 버퍼를 선언하지 않는다(풀스크린 등). 걸 것이 없다.
            if ( pSlot->_elementStride == 0 )
            {
                // 선언은 있는데 원소 레이아웃이 없다 = 리플렉션 공백. 그대로 두면 머티리얼 없는 배치가 슬롯을 비운 채
                // 그리게 되고(Vulkan 은 partially-bound 슬롯을 읽으면 정의되지 않는다) 원인을 찾기 어렵다.
                SW_LOG_ERROR_ID( "FramePSOManager.MaterialBufferElementStride", "The material buffer element stride of PSO %# is 0 - reflection did not provide the g_SwMaterials element layout.", pso.getPacked() );
                continue;
            }

            vector<uint8> bytes         = MaterialPacking::makeFallbackElement( pSlot->_listElementMember, pSlot->_elementStride );
            uint32        fallbackIndex = static_cast<uint32>( _listFallback.size() );
            for ( uint32 index = 0; index < static_cast<uint32>( _listFallback.size() ); ++index )
            {
                if ( _listFallback[index]._bytes == bytes )
                {
                    fallbackIndex = index;
                    break;
                }
            }
            if ( fallbackIndex == _listFallback.size() )
            {
                const uint32        stride = pSlot->_elementStride;
                RHIStructuredBuffer buffer{};
                if ( buffer.ensureCapacity( pDevice, stride, 1, RHIBufferUsage::Structured | RHIBufferUsage::ShaderResource, true, false, bytes.data() ) == false )
                {
                    SW_LOG_ERROR_ID( "FramePSOManager.FailedCreateMaterialFallback", "Failed to create the material fallback buffer (stride %#).", stride );
                    continue;
                }
                if ( buffer.upload( pDevice, bytes.data(), stride ) != RHISubmitResult::Accepted )
                {
                    SW_LOG_ERROR_ID( "FramePSOManager.FailedUploadMaterialFallback", "Failed to upload the material fallback buffer (stride %#).", stride );
                    buffer.release( pDevice );
                    continue;
                }
                MaterialFallback& fallback = _listFallback.emplace_back();
                fallback._bytes            = std::move( bytes );
                fallback._buffer           = std::move( buffer );
            }
            _mapLayoutFallback.insert_or_assign( pLayout->getIdentity(), fallbackIndex );
        }
    }

    bool MaterialFallbackBufferSet::isStale( const RenderPSOCache& cache ) const
    {
        return _layoutSerial != cache.getLayoutSerial();
    }

    const RHIStructuredBuffer* MaterialFallbackBufferSet::find( const ShaderBindingLayout* pLayout ) const
    {
        if ( pLayout == nullptr )
            return nullptr;
        const auto it = _mapLayoutFallback.find( pLayout->getIdentity() );
        return ( it != _mapLayoutFallback.end() ) ? &_listFallback[it->second]._buffer : nullptr;
    }

    void MaterialFallbackBufferSet::release( IRHIDevice* pDevice )
    {
        for ( MaterialFallback& fallback : _listFallback )
        {
            fallback._buffer.release( pDevice );
        }
        _listFallback.clear();
        _mapLayoutFallback.clear();
        _layoutSerial = 0;
    }
} // namespace sw
