/**
 * @file Texture2DTestAccess.h
 * @brief 테스트가 `Texture2D` 의 비공개 함수와 값을 보는 곳입니다. 테스트(`Test/`)만 include 한다.
 */
#pragma once
#include "Engine/Data/Asset/Image/DDSLoader.h"
#include "Engine/Rendering/Graphics/Core/RHIFormat.h"
#include "Engine/Rendering/Graphics/RHI/IRHIDevice.h"
#include "Engine/Rendering/Graphics/Texture/Texture2D.h"

#include "Unit/Foundation/Reflection/ReflectedFieldRead.h"
#include "Unit/Foundation/Reflection/ReflectedMethod.h"

#if defined( SW_SHIPPING )
    #error "Texture2DTestAccess.h is test-only"
#endif

namespace sw
{
    /** @struct Texture2DTestAccess @brief `Texture2D` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct Texture2DTestAccess
    {
        static constexpr const utf8* kStreamedMipCountField = "_streamedMipCount";
        static constexpr const utf8* kLoadFromCPUBytes = "loadFromCPUBytes";
        static constexpr const utf8* kExpandToFourChannels = "expandToFourChannels";
        static constexpr const utf8* kComputeMipDrop = "computeMipDrop";

        static uint32           getPendingMipCount( const Texture2D& self ) { return test::ReflectedFieldRead::read<uint32>( self, kStreamedMipCountField ); }
        static bool             loadFromCPUBytes( Texture2D& self, IRHIDevice* pDevice ) { return test::ReflectedMethod<bool( IRHIDevice* )>::call( self, kLoadFromCPUBytes, pDevice ); }
        static bool             expandToFourChannels( const DDSImageData& image, DDSImageData& outImage ) { return test::ReflectedMethod<bool( const DDSImageData&, DDSImageData& )>::callStatic<Texture2D>( kExpandToFourChannels, image, outImage ); }
        static Texture2DMipDrop computeMipDrop( RHIFormat format, uint32 width, uint32 height, uint32 mipCount, int32 requestedDrop ) { return test::ReflectedMethod<Texture2DMipDrop( RHIFormat, uint32, uint32, uint32, int32 )>::callStatic<Texture2D>( kComputeMipDrop, format, width, height, mipCount, requestedDrop ); }
    };
} // namespace sw
