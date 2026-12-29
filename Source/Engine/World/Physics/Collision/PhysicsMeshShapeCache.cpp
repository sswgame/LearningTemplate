#include "pch.h"

#include "Engine/World/Physics/Collision/PhysicsMeshShapeCache.h"

#include "Core/Diagnostics/CacheStats.h"
#include "Core/File/FileUtil.h"
#include "Core/Spatial/PositionWelder.h"
#include "Core/String/StringBuilder.h"

#include "Engine/Base/Subsystem/EngineSubsystemRegistration.h"
#include "Engine/Base/Subsystem/EngineSubsystems.h"
#include "Engine/Data/Content/AssetIndex.h"
#include "Engine/Rendering/Graphics/Mesh/MeshAssetFormat.h"
#include "Engine/World/Physics/Collision/PhysicsShapeDesc3D.h"

namespace sw
{
    namespace
    {
        struct PhysicsMeshShapeCacheInternal
        {
            /** @brief 물리 셰이프 캐시의 계측 칸 이름입니다(`CacheStats`). `AssetCacheBase` 가 아니라 레지스트리에 종류 이름이 없어 이 이름으로 올린다. */
            static constexpr const utf8* kStatsName = "PhysicsMeshShape";

            /** @brief 셰이프 캐시 키(메시 에셋 id 의 글)를 읽기 함수에 넘길 에셋 id 로 바꾸는 한 곳입니다. 이 캐시의 키는 에셋 id 만 담는다. */
            [[nodiscard]] static AssetID toAssetID( string_view path ) { return AssetID{ path }; }

            /** @brief 물리 셰이프 캐시의 계측 칸입니다. 표는 엔진을 다시 세우면 새로 서도 칸은 프로세스 끝까지 살아 이어 센다. */
            static const CacheStatsHandle& getStats()
            {
                static const CacheStatsHandle s_stats = CacheStats::getOrCreate( kStatsName );
                return s_stats;
            }

            /** @brief `.mesh` 의 정점 위치와 인덱스(LOD 0, @p section 이 있으면 그 구간만)를 꺼냅니다. 읽지 못했거나 구간이 없으면 false 입니다. */
            [[nodiscard]] static bool loadPositionsAndIndices( const AssetID& assetID, const hashed_string& section, vector<float3>& outPositions, vector<uint32>& outIndices )
            {
                MeshAssetData data{};
                if ( MeshAssetFormat::loadFromAsset( assetID, data ) == false )
                    return false;
                outPositions.clear();
                outPositions.reserve( data._vertices.size() );
                for ( const MeshVertex& vertex : data._vertices )
                {
                    outPositions.push_back( vertex.getPosition() );
                }
                if ( section.empty() )
                {
                    outIndices = std::move( data._indices );
                    return true;
                }
                for ( const MeshSection& meshSection : data._sections )
                {
                    const bool bInRange = meshSection._firstIndex <= data._indices.size() && meshSection._indexCount <= data._indices.size() - meshSection._firstIndex;
                    if ( meshSection._name != section || bInRange == false )
                        continue;
                    outIndices.assign( data._indices.begin() + meshSection._firstIndex, data._indices.begin() + meshSection._firstIndex + meshSection._indexCount );
                    return true;
                }
                return false;
            }

            /** @brief 표의 키입니다 — 소문자로 접은 지금 경로라 다른 철자 · GUID 참조 글도 같은 칸에 닿습니다(`AssetIndex::toCacheKey`). 구간이 있으면 `|<구간>` 을 붙인다(에셋 id 에 없는 글자). */
            static string makeKey( string_view path, const hashed_string& section )
            {
                string key = AssetIndex::toCacheKey( path );
                if ( section.empty() )
                    return key;
                StringBuilder<constant::buffer::kMax512> builder;
                builder.appendFormat( "%#|%#", key, section.c_str() );
                return builder.toString();
            }

            /**
             * @brief 경로의 기하를 나눠 받습니다. @p section 이 있으면 그 구간의 삼각형만입니다. 처음이면 읽어 합치고, 읽을 수 없거나 구간이 없으면 nullptr 입니다(경로 · 구간마다 오류 한 번).
             * @details 표는 강한 참조라 `clear` 전까지 남는다(셰이프는 메시가 바뀔 때까지 같은 기하를 쓴다). 둘이 같은 경로를 동시에 읽으면 먼저 넣은 쪽이 남는다.
             */
            static shared_ptr<const PhysicsMeshShapeData> load( string_view path, const hashed_string& section )
            {
                if ( path.empty() )
                    return nullptr;
                // 칸이 비면 셰이프를 만들 엔진이 없다(엔진 없는 도구 · 테스트, 엔진이 내려간 뒤).
                PhysicsMeshShapeCacheSubsystem* const pTable = engine::EngineScopeUtil::findSubsystem<PhysicsMeshShapeCacheSubsystem>();
                if ( pTable == nullptr )
                    return nullptr;
                return pTable->load( path, section );
            }

            /** @brief 메시 정점 위치(@p positions)와 인덱스(셋씩)에서 허용 오차 안 위치를 합쳐(`PositionWelder`) 점과 인덱스로 만듭니다. 셋으로 나누어떨어지지 않는 끝 · 퇴화 삼각형은 버립니다. */
            static void makeShapeData( span<const float3> positions, span<const uint32> indices, PhysicsMeshShapeData& outData )
            {
                outData._points.clear();
                outData._indices.clear();
                const size_t indexCount = indices.size() - indices.size() % 3;
                if ( indexCount == 0 )
                    return;

                // 허용 오차 안의 위치를 한 점으로 합친다(UV · 노멀만 다른 렌더 정점도 물리에서는 한 점이다). 점 순서는 처음 본 순서라 같은 입력이면 같은 점 · 인덱스가 나온다(`PositionWelder`).
                PositionWelder welder;
                vector<uint32> remaps;
                welder.weldAll( positions, remaps );
                outData._points = welder.getPoints();

                outData._indices.reserve( indexCount );
                for ( size_t triangleStart = 0; triangleStart < indexCount; triangleStart += 3 )
                {
                    const bool bInRange = indices[triangleStart] < remaps.size() && indices[triangleStart + 1] < remaps.size() && indices[triangleStart + 2] < remaps.size();
                    if ( bInRange == false )
                        continue; // 메시가 범위를 보았다 — 여기서는 읽지 않기만 한다
                    const uint32 indexA      = remaps[indices[triangleStart]];
                    const uint32 indexB      = remaps[indices[triangleStart + 1]];
                    const uint32 indexC      = remaps[indices[triangleStart + 2]];
                    const bool   bDegenerate = indexA == indexB || indexB == indexC || indexA == indexC;
                    if ( bDegenerate )
                        continue;
                    outData._indices.push_back( indexA );
                    outData._indices.push_back( indexB );
                    outData._indices.push_back( indexC );
                }
            }
        };
    } // namespace

    shared_ptr<const PhysicsMeshShapeData> PhysicsMeshShapeCacheSubsystem::load( string_view path, const hashed_string& section )
    {
        shared_ptr<const PhysicsMeshShapeData> result;
        const string                           key = PhysicsMeshShapeCacheInternal::makeKey( path, section );
        // 만든 횟수는 읽기 전에 잡는다 — 읽는 동안 파일이 만들어졌으면 이 결과로 남기는 "읽지 못함" 은 다음 조회에서 낡은 것으로 버려진다.
        const uint64            creationEpoch = FileUtil::getCreationEpoch();
        const CacheStatsHandle& stats         = PhysicsMeshShapeCacheInternal::getStats(); // 처음 부르면 로그를 쓸 수 있다 — 잠그기 전에 받는다
        {
            ScopedLock<mutex>                                                                   lock{ _mutex };
            const unordered_map<string, shared_ptr<const PhysicsMeshShapeData>>::const_iterator found = _pathToData.find( key );
            if ( found != _pathToData.end() )
            {
                stats.recordHit();
                return found->second;
            }
            const unordered_map<string, uint64>::const_iterator failed = _failedPathToEpoch.find( key );
            if ( failed != _failedPathToEpoch.end() && failed->second == creationEpoch )
            {
                stats.recordHit(); // 읽지 못한 경로를 기억한 답도 적중이다(파일이 만들어지지 않은 동안 같은 파일을 다시 읽지 않는다)
                return result;
            }
        }
        stats.recordMiss();
        const ScopedMemoryTag memoryScope{ kSubsystemMemoryTag }; // 셰이프 기하는 처음 놓친 쪽(씬 로드 · 게임 스폰)이 아니라 이 표의 용도로 센다

        // 읽기와 합치기는 잠금 밖에서 한다(파일 IO). 둘이 같은 경로를 동시에 읽으면 먼저 넣은 쪽이 남고 다른 쪽은 그것을 받는다.
        vector<float3> positions;
        vector<uint32> indices;
        const bool     bLoaded = PhysicsMeshShapeCacheInternal::loadPositionsAndIndices( PhysicsMeshShapeCacheInternal::toAssetID( path ), section, positions, indices ) && indices.size() >= 3;
        if ( bLoaded == false )
        {
            bool bFirstFailure = false;
            {
                // 잠금 안에서는 기록만 하고 오류는 놓은 뒤에 남긴다(잠금은 잎 잠금, 결정 5-3).
                ScopedLock<mutex> lock{ _mutex };
                const auto        failedInserted = _failedPathToEpoch.try_emplace( key, creationEpoch );
                failedInserted.first->second     = creationEpoch; // 다시 읽어도 못 읽었다 — 새 횟수로 기억한다(오류는 처음 한 번만 남긴다)
                bFirstFailure                    = failedInserted.second;
            }
            if ( bFirstFailure )
                SW_LOG_ERROR_ID( "PhysicsMeshShapeCache.PhysicsShapeMeshCould", "Physics shape mesh '%#' (section '%#') could not be loaded or has no triangle - the shape is not created", path, section.c_str() );
            return result;
        }

        shared_ptr<PhysicsMeshShapeData> loaded = make_shared<PhysicsMeshShapeData>();
        PhysicsMeshShapeCacheInternal::makeShapeData( span<const float3>{ positions.data(), positions.size() }, span<const uint32>{ indices.data(), indices.size() }, *loaded );

        ScopedLock<mutex> lock{ _mutex };
        (void)_failedPathToEpoch.erase( key ); // 이제 읽혔다 — 앞서 못 읽은 기억은 버린다
        shared_ptr<const PhysicsMeshShapeData>& slot = _pathToData[key];
        if ( slot == nullptr )
        {
            slot = std::move( loaded );
            stats.addItemCount( 1 );
        }
        result = slot;
        return result;
    }

    PhysicsShapeGeometry PhysicsMeshShapeCache::loadGeometry( const PhysicsShapeDesc3D& shape )
    {
        PhysicsShapeGeometry geometry;
        const bool           bFromMesh = shape._meshPath.empty() == false && shape._points.empty();
        if ( bFromMesh == false )
        {
            geometry._points  = span<const float3>{ shape._points.data(), shape._points.size() };
            geometry._indices = span<const uint32>{ shape._indices.data(), shape._indices.size() };
            return geometry;
        }
        geometry._pMeshData = PhysicsMeshShapeCacheInternal::load( shape._meshPath, shape._meshSection );
        if ( geometry._pMeshData == nullptr )
            return geometry;
        geometry._points  = span<const float3>{ geometry._pMeshData->_points.data(), geometry._pMeshData->_points.size() };
        geometry._indices = span<const uint32>{ geometry._pMeshData->_indices.data(), geometry._pMeshData->_indices.size() };
        return geometry;
    }

    PhysicsMeshShapeCacheSubsystem::~PhysicsMeshShapeCacheSubsystem()
    {
        // 표가 사라지면(서비스 범위가 닫힘) 계측의 항목 수에서 자기 몫을 뺀다 — 칸은 프로세스 끝까지 산다.
        const CacheStatsHandle& stats = PhysicsMeshShapeCacheInternal::getStats();
        ScopedLock<mutex>       lock{ _mutex };
        stats.addItemCount( -static_cast<int64>( _pathToData.size() ) );
    }

    void PhysicsMeshShapeCacheSubsystem::clear()
    {
        // 메시가 다시 읽히면 기하를 버린다.
        const CacheStatsHandle& stats = PhysicsMeshShapeCacheInternal::getStats();
        ScopedLock<mutex>       lock{ _mutex };
        stats.addItemCount( -static_cast<int64>( _pathToData.size() ) );
        _pathToData        = unordered_map<string, shared_ptr<const PhysicsMeshShapeData>>{};
        _failedPathToEpoch = unordered_map<string, uint64>{};
        stats.recordClear();
    }

    // 메시 셰이프 기하 표 — 메시 캐시(기동 단계의 에셋 매니저)가 비울 때 부르므로 그보다 오래 산다. 표의 멤버를 메시 캐시가 찾는 타입(`IMeshDerivedCache`)으로도 건다.
    SW_ENGINE_SUBSYSTEM_SLOT( PhysicsMeshShapeCacheSubsystem );
    SW_ENGINE_SUBSYSTEM( PhysicsMeshShapeCacheSubsystem, Shared, []( engine::ScopedEngineSubsystemFactory& scope, engine::EngineSubsystemFactoryContext& /*build*/ )
    {
        PhysicsMeshShapeCacheSubsystem& meshShapeTable = scope.emplaceSubsystem<PhysicsMeshShapeCacheSubsystem>();
        [[maybe_unused]] const bool     bExposed       = scope.exposeMember<IMeshDerivedCache>( meshShapeTable, meshShapeTable.getMeshDerivedCache() );
        SW_ASSERT( bExposed ); // 받는 쪽이 둘이면 등록의 잘못이다(`IMeshDerivedCache`)
    } );
} // namespace sw
