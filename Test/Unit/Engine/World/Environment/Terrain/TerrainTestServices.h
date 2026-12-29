/**
 * @file TerrainTestServices.h
 * @brief 지형 테스트의 씬 서비스입니다 — 엔진 설정(`_terrain`)을 씬 범위에 값으로 넘깁니다(지형은 전역 설정을 읽지 않는다).
 */
#pragma once
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/File/FileUtil.h"
#include "Core/Subsystem/SubsystemCollection.h"

#include "Engine/Base/Subsystem/EngineSubsystems.h"
#include "Engine/System/Config/EngineConfig.h"
#include "Engine/World/Environment/Terrain/HeightfieldAsset.h"
#include "Engine/World/Object/GameObject/Subsystem/SceneEngineSubsystems.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Engine/Data/Content/ScopedScratchDomain.h"

namespace sw::test
{
    struct TerrainTestUtil
    {
        /** @brief 높이가 모두 0 인 @p resolution x @p resolution 하이트필드를 @p domain 에 쓰고 그 에셋 id 를 돌려줍니다. */
        static string writeFlatHeightfield( const ScopedScratchDomain& domain, uint32 resolution, const utf8* pFileName = "flat.heightfield" )
        {
            HeightfieldAsset asset;
            asset._resolution = resolution;
            asset._listHeight.assign( static_cast<size_t>( resolution ) * resolution, uint16{ 0 } );
            vector<uint8> bytes;
            asset.saveToMemory( bytes );
            SW_EXPECT_TRUE( FileUtil::writeFile( domain.makeDiskPath( pFileName ), bytes.data(), static_cast<uint64>( bytes.size() ) ).has_value() );
            return ScopedScratchDomain::makeID( pFileName ).str();
        }
    };

    /** @brief 바인딩된 엔진 서비스 위에 청크 메시 한도를 적은 엔진 설정을 얹습니다. 매니저보다 오래 산다. */
    struct TerrainTestServices
    {
        EngineConfig        _config{};
        SubsystemCollection _scope{ engine::EngineScopeUtil::getEngineSubsystems() };

        explicit TerrainTestServices( uint32 chunkMeshRebuildCount = 4 )
        {
            _config._terrain._maxChunkMeshRebuildsPerFrame = chunkMeshRebuildCount;
            SW_REQUIRE_TRUE( _scope.registerBorrowed( &_config ) );
        }

        SceneEngineSubsystems makeServices() const
        {
            SceneEngineSubsystems services = SceneEngineSubsystems::makeFromBoundEngine();
            services._pEngineSubsystems    = &_scope;
            return services;
        }
    };
} // namespace sw::test
