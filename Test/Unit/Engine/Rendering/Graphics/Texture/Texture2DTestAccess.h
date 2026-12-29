/**
 * @file Texture2DTestAccess.h
 * @brief 테스트가 `Texture2D` 의 비공개 함수와 값을 보는 곳입니다. 테스트(`Test/`)만 include 한다.
 */
#pragma once
#include "Engine/Data/Asset/Image/DDSLoader.h"
#include "Engine/Rendering/Graphics/Core/RHIFormat.h"
#include "Engine/Rendering/Graphics/RHI/IRHIDevice.h"
#include "Engine/Rendering/Graphics/Texture/Texture2D.h"

#if defined( SW_SHIPPING )
    #error "Texture2DTestAccess.h is test-only"
#endif

namespace sw
{
    /** @struct Texture2DTestAccess @brief `Texture2D` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct Texture2DTestAccess
    {
        static uint32           getPendingMipCount( const Texture2D& self ) { return self._streamedMipCount; }
        static bool             loadFromCPUBytes( Texture2D& self, IRHIDevice* pDevice ) { return self.loadFromCPUBytes( pDevice ); }
        static bool             expandToFourChannels( const DDSImageData& image, DDSImageData& outImage ) { return Texture2D::expandToFourChannels( image, outImage ); }
        static Texture2DMipDrop computeMipDrop( RHIFormat format, uint32 width, uint32 height, uint32 mipCount, int32 requestedDrop ) { return Texture2D::computeMipDrop( format, width, height, mipCount, requestedDrop ); }
    };
} // namespace sw
