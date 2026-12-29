/**
 * @file VoxelBlockCatalogTestAccess.h
 * @brief 테스트가 `VoxelBlockCatalog` 의 비공개 함수와 값을 보는 곳입니다. 테스트(`Test/`)만 include 한다.
 */
#pragma once
#include "Game/Framework/Kits/Feature/World/Voxel/VoxelBlockCatalog.h"

#include "Unit/Foundation/Reflection/ReflectedMethod.h"

#if defined( SW_SHIPPING )
    #error "VoxelBlockCatalogTestAccess.h is test-only"
#endif

namespace sw
{
    /** @struct VoxelBlockCatalogTestAccess @brief `VoxelBlockCatalog` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct VoxelBlockCatalogTestAccess
    {
        static constexpr const utf8* kAddBlock = "addBlock";

        static expected<VoxelBlockIndex> addBlock( VoxelBlockCatalog& self, const VoxelBlockDef& block ) { return test::ReflectedMethod<expected<VoxelBlockIndex>( const VoxelBlockDef& )>::call( self, kAddBlock, block ); }
    };
} // namespace sw
