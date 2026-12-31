/**
 * @file MeshAssetFormatTestAccess.h
 * @brief 테스트가 `MeshAssetFormat` 의 비공개 함수와 값을 보는 곳입니다. 테스트(`Test/`)만 include 한다.
 */
#pragma once
#include "Engine/Rendering/Graphics/Mesh/MeshAssetFormat.h"

#include "Unit/Foundation/Reflection/ReflectedMethod.h"

#if defined( SW_SHIPPING )
    #error "MeshAssetFormatTestAccess.h is test-only"
#endif

namespace sw
{
    /** @struct MeshAssetFormatTestAccess @brief `MeshAssetFormat` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct MeshAssetFormatTestAccess
    {
        static constexpr const utf8* kMakeBytes = "makeBytes";
        static constexpr const utf8* kReadFromBytes = "readFromBytes";

        static void makeBytes( const MeshAssetData& data, vector<uint8>& outBytes ) { test::ReflectedMethod<void( const MeshAssetData&, vector<uint8>& )>::callStatic<MeshAssetFormat>( kMakeBytes, data, outBytes ); }
        static bool readFromBytes( const uint8* pData, size_t size, MeshAssetData& outData ) { return test::ReflectedMethod<bool( const uint8*, size_t, MeshAssetData& )>::callStatic<MeshAssetFormat>( kReadFromBytes, pData, size, outData ); }

        /** @brief @p source 의 LOD 0(정점 · 인덱스 · 스킨 · 모프)을 `.mesh` 로 쓰고 읽은 메시입니다 — 스킨이 있으면 구운 용접 번호 표를 가진다. 읽지 못하면 nullptr 입니다. */
        static shared_ptr<Mesh> makeLoadedCopy( const Mesh& source )
        {
            MeshAssetData data{};
            data._listVertex      = source.getCPUView().getVertices();
            data._listIndex       = source.getIndices();
            data._listSkinVertex  = source.getSkinVertices();
            data._skinBinding     = source.getSkinBinding();
            data._listMorphTarget = source.getMorphTargets();
            vector<uint8> bytes;
            makeBytes( data, bytes );
            MeshAssetData          read{};
            const shared_ptr<Mesh> loaded  = Mesh::create( MeshCPUAccess::Keep );
            const bool             bLoaded = readFromBytes( bytes.data(), bytes.size(), read ) && loaded->replaceContent( std::move( read ) );
            return bLoaded ? loaded : nullptr;
        }
    };
} // namespace sw
