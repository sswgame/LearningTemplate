#include "pch.h"

#include "DevTools/Client/Render/BindlessStreamingStorm.h"

#include "Core/GlobalVariable/GlobalVariableManager.h"
#include "Core/Log/LogOnce.h"

#include "Engine/Graphics/RHI/IRHIDevice.h"
#include "Engine/Graphics/RHI/IRHIResourceFactory.h"
#include "Engine/Graphics/RHI/RHITextureDesc.h"
#include "Engine/Profiling/FrameProfilerSubsystem.h"

namespace sw
{
    /**
     * @brief `-gv_stressTestBindlessChurn=N`: 프레임마다 bindless 텍스처 번호 N 개를 놓고 N 개를 새로 등록합니다(장면 S4, 스트리밍 폭주). 0 이면 끈다.
     * @details 번호는 GPU 펜스가 지난 뒤에야 다시 나가므로(Vulkan · DX12) 표는 대략 N × (앞서가는 프레임 수 + 1) 칸을 함께 쓴다. N 은 가장 작은 표(Vulkan 텍스처 4096, DX12 는 SRV · UAV 합 32768)를 보고 준다.
     *          예: N = 500 으로 스무 프레임이면 등록 · 해제가 각각 1 만이다.
     */
    SW_TEST_GLOBAL_VARIABLE( int32, gv_stressTestBindlessChurn, 0, "프레임마다 bindless 텍스처 번호 N 개를 놓고 새로 등록한다 (0=끔, 스트리밍 폭주 S4)" );

    void BindlessStreamingStorm::service( IRHIDevice& device )
    {
        IRHIResourceFactory* const pFactory = device.getResourceFactory();
        if ( pFactory == nullptr )
            return;
        for ( const RHITextureSRVIndex index : _listIndex )
        {
            pFactory->unregisterBindlessTexture( index );
        }
        _listIndex.clear();
        if ( gv_stressTestBindlessChurn <= 0 )
        {
            _texture.release( &device );
            return;
        }
        RHITextureDesc desc{};
        desc._width             = 1;
        desc._height            = 1;
        desc._format            = RHIFormat::R8G8B8A8_UNORM;
        desc._bIsShaderResource = SW_TRUE;
        if ( _texture.ensure( device, desc, "BindlessStreamingStorm" ) == RHITextureEnsureResult::Failed )
        {
            SW_LOG_ERROR_ONCE_ID( "BindlessStreamingStorm.NoTexture", "-gv_stressTestBindlessChurn: the 1x1 texture could not be created - no indices are registered" );
            return;
        }
        const uint32 count = static_cast<uint32>( gv_stressTestBindlessChurn );
        _listIndex.reserve( count );
        for ( uint32 at = 0; at < count; ++at )
        {
            const RHITextureSRVIndex index = pFactory->registerBindlessTexture( _texture._texture );
            if ( index == kInvalidDescriptorIndex )
                break; // 표가 찼다 — 공통 입구가 이유를 남겼다
            _listIndex.push_back( index );
        }
        SW_PROFILE_COUNT( "RT.Bindless.stormRegistered", _listIndex.size() );
    }

    void BindlessStreamingStorm::release( IRHIDevice* pDevice )
    {
        IRHIResourceFactory* const pFactory = pDevice != nullptr ? pDevice->getResourceFactory() : nullptr;
        if ( pFactory != nullptr )
        {
            for ( const RHITextureSRVIndex index : _listIndex )
            {
                pFactory->unregisterBindlessTexture( index );
            }
        }
        _listIndex.clear();
        _texture.release( pDevice ); // 텍스처 해제가 남은 번호도 모두 놓는다
    }
} // namespace sw
