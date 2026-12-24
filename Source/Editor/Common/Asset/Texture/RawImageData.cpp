#include "pch.h"

#include "Editor/Common/Asset/Texture/RawImageData.h"

#include "Core/Base/Constants.h"
#include "Core/Base/StdHeaders.h"
#include "Core/File/FileUtil.h"
#include "Core/Log/Logger.h"
#include "Core/Math/MathUtil.h"
#include "Core/Memory/Memory.h"

#include "Editor/Common/Asset/AssetSourceLocator.h"

namespace sw::editor
{
    namespace
    {
        /** @brief stb_image 의 재할당 훅(`STBI_REALLOC_SIZED`)과 색 팽창 표입니다. 할당 훅은 `Memory` 를 바로 가리켜 디코드 버퍼가 sw 할당자를 지나 메모리 태그에 세입니다. */
        struct RawImageDataInternal
        {
            /** @brief 새 블록을 잡아 앞쪽 `min( oldSize, newSize )` 바이트를 옮기고 옛 블록을 풉니다. 실패하면 옛 블록을 그대로 두고 nullptr 입니다. */
            static void* reallocate( void* pOld, size_t oldSize, size_t newSize )
            {
                void* pNew = Memory::allocate( newSize );
                if ( pNew == nullptr )
                    return nullptr;
                if ( pOld != nullptr )
                {
                    Memory::copy( pNew, pOld, oldSize < newSize ? oldSize : newSize );
                    Memory::free( pOld );
                }
                return pNew;
            }

            /** @brief 색 팽창이 보는 8 이웃의 (x, y) 차이입니다. */
            static constexpr int32 kArrNeighborOffset[8][2] = {
                {-1, -1},
                { 0, -1},
                { 1, -1},
                {-1,  0},
                { 1,  0},
                {-1,  1},
                { 0,  1},
                { 1,  1},
            };
        };
    } // namespace
} // namespace sw::editor

#define STBI_MALLOC( size )                          sw::Memory::allocate( size )
#define STBI_REALLOC_SIZED( pOld, oldSize, newSize ) sw::editor::RawImageDataInternal::reallocate( pOld, oldSize, newSize )
#define STBI_FREE( pAddress )                        sw::Memory::free( pAddress )
#define STB_IMAGE_IMPLEMENTATION
#include <stb_image.h>

namespace sw::editor
{
    bool RawImageData::tryReadImageSize( const uint8* pBuffer, size_t bufferSize, int32& outWidth, int32& outHeight )
    {
        const bool bReadable = pBuffer != nullptr && 0 < bufferSize && bufferSize <= static_cast<size_t>( MathUtil::kMaxInt32 ); // stb 는 길이를 int 로 받는다
        int32      width     = 0;
        int32      height    = 0;
        int32      channels  = 0;
        if ( bReadable == false || stbi_info_from_memory( pBuffer, static_cast<int32>( bufferSize ), &width, &height, &channels ) == 0 )
        {
            SW_LOG_ERROR_ID( "RawImageData.ImageHeaderUnreadable", "이미지 머리를 읽지 못했습니다(%# 바이트): %#", static_cast<uint64>( bufferSize ), bReadable ? stbi_failure_reason() : "empty or too large" );
            return false;
        }
        const int32 maxSide = static_cast<int32>( constant::texture::kMaxDimension2D );
        const bool  bInSize = 0 < width && width <= maxSide && 0 < height && height <= maxSide;
        if ( bInSize == false )
        {
            SW_LOG_ERROR_ID( "RawImageData.ImageTooLarge", "이미지가 %#x%# 입니다 - 한 변은 1..%# 이어야 합니다", width, height, maxSide );
            return false;
        }
        outWidth  = width;
        outHeight = height;
        return true;
    }

    bool RawImageData::loadImage( const DiskPath& filePath, RawImageData& outImage )
    {
        vector<uint8> bytes;
        if ( AssetSourceLocator::readBytes( filePath, bytes ) == false )
        {
            SW_LOG_ERROR_ID( "RawImageData.FailedReadImageFile", "Failed to read image file: %#", filePath.str() );
            return false;
        }

        return loadImageFromMemory( bytes.data(), bytes.size(), outImage );
    }

    bool RawImageData::loadImageFromMemory( const uint8* pBuffer, size_t bufferSize, RawImageData& outImage )
    {
        // 실패하면 출력에 아무것도 남기지 않는다. `DDSLoader::loadFromMemory` 와 같은 약속이다.
        outImage = RawImageData{};

        // 빈 버퍼 · stb 가 `int` 로 받지 못하는 길이는 `tryReadImageSize` 가 거절하고 남긴다.
        int32 width    = 0;
        int32 height   = 0;
        int32 channels = 0;
        if ( tryReadImageSize( pBuffer, bufferSize, width, height ) == false )
            return false;

        uint8* pDecoded = stbi_load_from_memory(
            pBuffer,
            static_cast<int32>( bufferSize ),
            &width,
            &height,
            &channels,
            RawImageData::kChannelCount );

        if ( pDecoded == nullptr )
        {
            SW_LOG_ERROR_ID( "RawImageData.StbiLoadMemoryFailed", "stbi_load_from_memory failed: %#", stbi_failure_reason() );
            return false;
        }

        // stb 는 요청한 채널 수로 펼쳐 주고 `channels` 에는 원본 파일의 채널 수를 돌려준다. 범위 밖이면 원본을 알 수 없으므로 실패로 멈춘다.
        if ( channels < 1 || RawImageData::kChannelCount < channels )
        {
            SW_LOG_ERROR_ID( "RawImageData.StbiLoadMemoryReported", "stbi_load_from_memory reported %# source channels (expected 1..%#).", channels, RawImageData::kChannelCount );
            stbi_image_free( pDecoded );
            return false;
        }

        const size_t totalBytes = static_cast<size_t>( width ) * static_cast<size_t>( height ) * RawImageData::kChannelCount;
        outImage._bytes.resize( totalBytes );
        Memory::copy( outImage._bytes.data(), pDecoded, totalBytes );
        outImage._width              = width;
        outImage._height             = height;
        outImage._sourceChannelCount = channels;

        stbi_image_free( pDecoded );
        return true;
    }

    bool RawImageData::loadGray16FromMemory( const uint8* pBuffer, size_t bufferSize, vector<uint16>& outListSample, int32& outWidth, int32& outHeight )
    {
        outListSample.clear();
        outWidth       = 0;
        outHeight      = 0;
        int32 width    = 0;
        int32 height   = 0;
        int32 channels = 0;
        if ( tryReadImageSize( pBuffer, bufferSize, width, height ) == false )
            return false;
        uint16* pDecoded = stbi_load_16_from_memory( pBuffer, static_cast<int32>( bufferSize ), &width, &height, &channels, 1 );
        if ( pDecoded == nullptr )
        {
            SW_LOG_ERROR_ID( "RawImageData.StbiLoadMemoryFailed2", "stbi_load_16_from_memory failed: %#", stbi_failure_reason() );
            return false;
        }
        outListSample.assign( pDecoded, pDecoded + static_cast<size_t>( width ) * static_cast<size_t>( height ) );
        outWidth  = width;
        outHeight = height;
        stbi_image_free( pDecoded );
        return true;
    }

    bool RawImageData::loadFloat4FromMemory( const uint8* pBuffer, size_t bufferSize, vector<float4>& outListTexel, int32& outWidth, int32& outHeight )
    {
        outListTexel.clear();
        outWidth       = 0;
        outHeight      = 0;
        int32 width    = 0;
        int32 height   = 0;
        int32 channels = 0;
        if ( tryReadImageSize( pBuffer, bufferSize, width, height ) == false )
            return false;
        const int32 byteCount = static_cast<int32>( bufferSize ); // `tryReadImageSize` 가 int 범위를 확인했다
        if ( stbi_is_hdr_from_memory( pBuffer, byteCount ) != 0 )
        {
            float32* pDecoded = stbi_loadf_from_memory( pBuffer, byteCount, &width, &height, &channels, 4 );
            if ( pDecoded == nullptr )
            {
                SW_LOG_ERROR_ID( "RawImageData.StbiLoadfMemoryFailed", "stbi_loadf_from_memory failed: %#", stbi_failure_reason() );
                return false;
            }
            const size_t texelCount = static_cast<size_t>( width ) * static_cast<size_t>( height );
            outListTexel.resize( texelCount );
            for ( size_t texelIndex = 0; texelIndex < texelCount; ++texelIndex )
            {
                outListTexel[texelIndex] = float4{ pDecoded[texelIndex * 4 + 0], pDecoded[texelIndex * 4 + 1], pDecoded[texelIndex * 4 + 2], pDecoded[texelIndex * 4 + 3] };
            }
            stbi_image_free( pDecoded );
        }
        else
        {
            uint8* pDecoded = stbi_load_from_memory( pBuffer, byteCount, &width, &height, &channels, 4 );
            if ( pDecoded == nullptr )
            {
                SW_LOG_ERROR_ID( "RawImageData.StbiLoadMemoryFailed", "stbi_load_from_memory failed: %#", stbi_failure_reason() );
                return false;
            }
            constexpr float32 kByteToUnit = 1.0f / 255.0f;
            const size_t      texelCount  = static_cast<size_t>( width ) * static_cast<size_t>( height );
            outListTexel.resize( texelCount );
            for ( size_t texelIndex = 0; texelIndex < texelCount; ++texelIndex )
            {
                outListTexel[texelIndex] = float4{ static_cast<float32>( pDecoded[texelIndex * 4 + 0] ) * kByteToUnit,
                                                   static_cast<float32>( pDecoded[texelIndex * 4 + 1] ) * kByteToUnit,
                                                   static_cast<float32>( pDecoded[texelIndex * 4 + 2] ) * kByteToUnit,
                                                   static_cast<float32>( pDecoded[texelIndex * 4 + 3] ) * kByteToUnit };
            }
            stbi_image_free( pDecoded );
        }
        outWidth  = width;
        outHeight = height;
        return true;
    }

    void RawImageData::dilateTransparentColor()
    {
        const int32  width      = _width;
        const int32  height     = _height;
        const size_t pixelCount = static_cast<size_t>( width ) * static_cast<size_t>( height );
        if ( _bytes.size() < pixelCount * kChannelCount )
            return;
        enum : uint8
        {
            kEmpty = 0,
            kFilled,
            kQueued,
        };
        vector<uint8>  listState( pixelCount, kEmpty );
        vector<uint32> listRing;
        vector<uint32> listNextRing;
        for ( size_t index = 0; index < pixelCount; ++index )
        {
            if ( _bytes[index * kChannelCount + 3] != 0 )
                listState[index] = kFilled;
        }
        const auto forEachNeighbor = [width, height]( uint32 index, auto&& function )
        {
            const int32 x = static_cast<int32>( index ) % width;
            const int32 y = static_cast<int32>( index ) / width;
            for ( const auto& offset : RawImageDataInternal::kArrNeighborOffset )
            {
                const int32 nx      = x + offset[0];
                const int32 ny      = y + offset[1];
                const bool  bInside = 0 <= nx && nx < width && 0 <= ny && ny < height;
                if ( bInside == false )
                    continue;
                function( static_cast<uint32>( ny * width + nx ) );
            }
        };
        const auto queueEmptyNeighbors = [&]( uint32 index )
        {
            forEachNeighbor( index, [&]( uint32 neighbor )
            {
                if ( listState[neighbor] != kEmpty )
                    return;
                listState[neighbor] = kQueued;
                listNextRing.push_back( neighbor );
            } );
        };
        for ( uint32 index = 0; index < static_cast<uint32>( pixelCount ); ++index )
        {
            if ( listState[index] == kFilled )
                queueEmptyNeighbors( index );
        }
        while ( listNextRing.empty() == false )
        {
            listRing.swap( listNextRing );
            listNextRing.clear();
            for ( const uint32 index : listRing )
            {
                uint32 arrSum[3] = { 0, 0, 0 };
                uint32 count     = 0;
                forEachNeighbor( index, [&]( uint32 neighbor )
                {
                    if ( listState[neighbor] != kFilled )
                        return;
                    for ( size_t channel = 0; channel < 3; ++channel )
                    {
                        arrSum[channel] += _bytes[static_cast<size_t>( neighbor ) * kChannelCount + channel];
                    }
                    ++count;
                } );
                for ( size_t channel = 0; channel < 3; ++channel )
                {
                    _bytes[static_cast<size_t>( index ) * kChannelCount + channel] = static_cast<uint8>( ( arrSum[channel] + count / 2 ) / count ); // 겹의 칸은 앞 겹 이웃이 늘 하나 이상이다
                }
            }
            for ( const uint32 index : listRing )
            {
                listState[index] = kFilled;
            }
            for ( const uint32 index : listRing )
            {
                queueEmptyNeighbors( index );
            }
        }
    }

    bool RawImageData::copyChannelFrom( const RawImageData& source, uint32 sourceChannel, uint32 targetChannel )
    {
        const size_t pixelCount = static_cast<size_t>( _width ) * static_cast<size_t>( _height );
        const bool   bSameSize  = source._width == _width && source._height == _height;
        const bool   bHasPixels = source._bytes.size() >= pixelCount * kChannelCount && _bytes.size() >= pixelCount * kChannelCount;
        const bool   bChannels  = sourceChannel < static_cast<uint32>( kChannelCount ) && targetChannel < static_cast<uint32>( kChannelCount );
        const bool   bCanCopy   = bChannels && bSameSize && bHasPixels;
        if ( bCanCopy == false )
            return false;
        for ( size_t index = 0; index < pixelCount; ++index )
        {
            _bytes[index * kChannelCount + targetChannel] = source._bytes[index * kChannelCount + sourceChannel];
        }
        return true;
    }

    RawImageData RawImageData::makeResized( int32 width, int32 height ) const
    {
        const bool bSameSize  = width == _width && height == _height;
        const bool bEmptySize = width <= 0 || height <= 0;
        SW_ASSERT( bEmptySize == false );
        const bool bNothingToResize = bSameSize || bEmptySize;
        if ( isValid() == false || bNothingToResize )
            return *this;
        constexpr int32 kMaxChannelValue = 255;
        RawImageData    resized;
        resized._width              = width;
        resized._height             = height;
        resized._sourceChannelCount = _sourceChannelCount;
        resized._bytes.resize( static_cast<size_t>( width ) * static_cast<size_t>( height ) * kChannelCount );
        size_t writeIndex = 0;
        for ( int32 row = 0; row < height; ++row )
        {
            // 텍셀 중심끼리 맞춘다 — (row + 0.5) / height 가 원본의 같은 비율 자리다.
            const float32 sourceRow = ( static_cast<float32>( row ) + 0.5f ) * static_cast<float32>( _height ) / static_cast<float32>( height ) - 0.5f;
            const int32   top       = MathUtil::floorToIntClamped<int32>( sourceRow, 0, _height - 1 );
            const int32   bottom    = MathUtil::min( top + 1, _height - 1 );
            const float32 rowBlend  = MathUtil::clamp( sourceRow - static_cast<float32>( top ), 0.0f, 1.0f );
            for ( int32 column = 0; column < width; ++column )
            {
                const float32 sourceColumn = ( static_cast<float32>( column ) + 0.5f ) * static_cast<float32>( _width ) / static_cast<float32>( width ) - 0.5f;
                const int32   left         = MathUtil::floorToIntClamped<int32>( sourceColumn, 0, _width - 1 );
                const int32   right        = MathUtil::min( left + 1, _width - 1 );
                const float32 columnBlend  = MathUtil::clamp( sourceColumn - static_cast<float32>( left ), 0.0f, 1.0f );
                const size_t  topOffset    = static_cast<size_t>( top ) * static_cast<size_t>( _width );
                const size_t  bottomOffset = static_cast<size_t>( bottom ) * static_cast<size_t>( _width );
                for ( int32 channel = 0; channel < kChannelCount; ++channel )
                {
                    const auto readTexel = [this, channel]( size_t rowOffset, int32 texelColumn )
                    { return static_cast<float32>( _bytes[( rowOffset + static_cast<size_t>( texelColumn ) ) * kChannelCount + static_cast<size_t>( channel )] ); };
                    const float32 topValue       = MathUtil::lerp( readTexel( topOffset, left ), readTexel( topOffset, right ), columnBlend );
                    const float32 bottomValue    = MathUtil::lerp( readTexel( bottomOffset, left ), readTexel( bottomOffset, right ), columnBlend );
                    resized._bytes[writeIndex++] = static_cast<uint8>( MathUtil::roundToIntClamped<int32>( MathUtil::lerp( topValue, bottomValue, rowBlend ), 0, kMaxChannelValue ) );
                }
            }
        }
        return resized;
    }
} // namespace sw::editor
