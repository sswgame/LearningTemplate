/**
 * @file MeshAssetFormatTestAccess.h
 * @brief 테스트가 `MeshAssetFormat` 의 비공개 함수와 값을 보는 곳입니다. 테스트(`Test/`)만 include 한다.
 */
#pragma once
#include "Engine/Rendering/Graphics/Mesh/MeshAssetFormat.h"

#if defined( SW_SHIPPING )
    #error "MeshAssetFormatTestAccess.h is test-only"
#endif

namespace sw
{
    /** @struct MeshAssetFormatTestAccess @brief `MeshAssetFormat` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct MeshAssetFormatTestAccess
    {
        static void makeBytes( const MeshAssetData& data, vector<uint8>& outBytes ) { MeshAssetFormat::makeBytes( data, outBytes ); }
        static bool readFromBytes( const uint8* pData, size_t size, MeshAssetData& outData ) { return MeshAssetFormat::readFromBytes( pData, size, outData ); }
    };
} // namespace sw
