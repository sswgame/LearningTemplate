#include "pch.h"

#include "Engine/World/Physics/Collision/PhysicsMeshShapeCache.h"

#include "Core/Concurrency/mutex.h"
#include "Core/Container/string.h"
#include "Core/Container/unordered_map.h"
#include "Core/Diagnostics/CacheStats.h"
#include "Core/File/FileUtil.h"
#include "Core/Spatial/PositionWelder.h"
#include "Core/String/StringBuilder.h"
#include "Core/Subsystem/Subsystem.h"

#include "Engine/Base/Subsystem/EngineSubsystemRegistration.h"
#include "Engine/Base/Subsystem/EngineSubsystems.h"
#include "Engine/Data/Content/AssetIndex.h"
#include "Engine/Rendering/Graphics/Mesh/IMeshDerivedCache.h"
#include "Engine/Rendering/Graphics/Mesh/MeshAssetFormat.h"
#include "Engine/World/Physics/Collision/PhysicsShapeDesc3D.h"

namespace sw
{
    /**
     * @class PhysicsMeshShapeCacheSubsystem
     * @brief 경로 → 메시 셰이프 기하 표와 읽지 못한 경로 기억입니다(서비스 범위의 서브시스템). `PhysicsMeshShapeCache` 창구만 부릅니다.
     * @details 상한은 두지 않습니다. 표의 크기는 경로 수이고, 경로는 물리 셰이프 서술자가 적은 `.mesh` 에셋 경로뿐이라 콘텐츠에 있는 메시 파일 수가 위쪽 한계입니다
     *          (런타임에 만들어지는 경로 · 키가 없고, 같은 경로는 한 항목). 씬을 바꿔도 같은 메시를 다시 읽지 않으려고 남깁니다. 비우는 때는 메시가 다시 읽힐 때와
     *          메시 캐시를 비울 때(`IMeshDerivedCache`)뿐이다. 크기는 `[CacheStats] PhysicsMeshShape` 줄의 항목 수로 본다.
     *          읽지 못한 경로는 영원히 믿지 않는다. 기억한 때의 `FileUtil::getCreationEpoch` 가 지금과 같은 동안만 믿고, 바뀌었으면 다시 읽어 본다.
     *          언리얼 `UBodySetup` 의 쿠킹된 충돌 데이터를 물리 쪽이 갖는 자리.
     */
    class PhysicsMeshShapeCacheSubsystem final : public Subsystem
    {
    public:
        /** @brief 서브시스템 이름입니다. */
        SW_SUBSYSTEM_NAME( "PhysicsMeshShapeCacheSubsystem", MemoryTag::Physics );

        ~PhysicsMeshShapeCacheSubsystem() override;

        // Subsystem — 세울 것이 없다(처음 요청한 경로부터 채운다).

        /** @brief 메시 캐시가 찾는 자리(`IMeshDerivedCache`)입니다. 기동이 이 멤버를 그 타입으로 건다(`SubsystemCollection::exposeMember`). */
        IMeshDerivedCache& getMeshDerivedCache() { return _meshDerivedCache; }

        /** @brief `PhysicsMeshShapeCache::load` 의 본문입니다. */
        shared_ptr<const PhysicsMeshShapeCache::ShapeGeometry::MeshData> load( string_view path, const hashed_string& section ) SW_EXCLUDES_LOCK( _mutex );

    private:
        /** @brief 표와 실패 기억을 비웁니다. 다음 요청은 파일을 새로 읽습니다(이미 만든 바디는 옛 기하 그대로). */
        void clear() SW_EXCLUDES_LOCK( _mutex );

    private:
        /**
         * @class MeshDerivedCache
         * @brief 메시가 다시 읽히거나 비워지면 표와 실패 기억을 비우는 `IMeshDerivedCache` 입니다. 표가 그 인터페이스를 상속하지 않고 이 멤버를 건다(수명은 표와 같다).
         */
        class MeshDerivedCache final : public IMeshDerivedCache
        {
        public:
            explicit MeshDerivedCache( PhysicsMeshShapeCacheSubsystem& owner )
                : _owner{ owner }
            {
            }

            void onMeshesInvalidated() override { _owner.clear(); }

        private:
            PhysicsMeshShapeCacheSubsystem& _owner;
        };

    private:
        MeshDerivedCache                                                                                       _meshDerivedCache{ *this };
        mutex                                                                                                  _mutex;
        unordered_map<string, shared_ptr<const PhysicsMeshShapeCache::ShapeGeometry::MeshData>> _mapPathToData SW_GUARDED_BY( _mutex );
        unordered_map<string, uint64> _mapFailedPathToEpoch                                                    SW_GUARDED_BY( _mutex ); ///< 읽지 못한 경로 → 그때의 만든 횟수

        SW_SUBSYSTEM_SLOT( PhysicsMeshShapeCacheSubsystem, Optional, HostOnly );
    };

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
            [[nodiscard]] static bool loadPositionsAndIndices( const AssetID& assetID, const hashed_string& section, vector<float3>& outListPosition, vector<uint32>& outListIndex )
            {
                MeshAssetData data{};
                if ( MeshAssetFormat::loadFromAsset( assetID, data ) == false )
                    return false;
                outListPosition.clear();
                outListPosition.reserve( data._listVertex.size() );
                for ( const MeshVertex& vertex : data._listVertex )
                {
                    outListPosition.push_back( vertex.getPosition() );
                }
                if ( section.empty() )
                {
                    outListIndex = std::move( data._listIndex );
                    return true;
                }
                for ( const MeshSection& meshSection : data._listSection )
                {
                    const bool bInRange = meshSection._firstIndex <= data._listIndex.size() && meshSection._indexCount <= data._listIndex.size() - meshSection._firstIndex;
                    if ( meshSection._name != section || bInRange == false )
                        continue;
                    outListIndex.assign( data._listIndex.begin() + meshSection._firstIndex, data._listIndex.begin() + meshSection._firstIndex + meshSection._indexCount );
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
            static shared_ptr<const PhysicsMeshShapeCache::ShapeGeometry::MeshData> load( string_view path, const hashed_string& section )
            {
                if ( path.empty() )
                    return nullptr;
                // 칸이 비면 셰이프를 만들 엔진이 없다(엔진 없는 도구 · 테스트, 엔진이 내려간 뒤).
                PhysicsMeshShapeCacheSubsystem* const pTable = engine::EngineScopeUtil::findSubsystem<PhysicsMeshShapeCacheSubsystem>();
                if ( pTable == nullptr )
                    return nullptr;
                return pTable->load( path, section );
            }

            /** @brief 메시 정점 위치(@p listPosition)와 인덱스(셋씩)에서 허용 오차 안 위치를 합쳐(`PositionWelder`) 점과 인덱스로 만듭니다. 셋으로 나누어떨어지지 않는 끝 · 퇴화 삼각형은 버립니다. */
            static void makeShapeData( span<const float3> listPosition, span<const uint32> listIndex, PhysicsMeshShapeCache::ShapeGeometry::MeshData& outData )
            {
                outData._listPoint.clear();
                outData._listIndex.clear();
                const size_t indexCount = listIndex.size() - listIndex.size() % 3;
                if ( indexCount == 0 )
                    return;

                // 허용 오차 안의 위치를 한 점으로 합친다(UV · 노멀만 다른 렌더 정점도 물리에서는 한 점이다). 점 순서는 처음 본 순서라 같은 입력이면 같은 점 · 인덱스가 나온다(`PositionWelder`).
                PositionWelder welder;
                vector<uint32> listRemap;
                welder.weldAll( listPosition, listRemap );
                outData._listPoint = welder.getPoints();

                outData._listIndex.reserve( indexCount );
                for ( size_t triangleStart = 0; triangleStart < indexCount; triangleStart += 3 )
                {
                    const bool bInRange = listIndex[triangleStart] < listRemap.size() && listIndex[triangleStart + 1] < listRemap.size() && listIndex[triangleStart + 2] < listRemap.size();
                    if ( bInRange == false )
                        continue; // 메시가 범위를 보았다 — 여기서는 읽지 않기만 한다
                    const uint32 indexA      = listRemap[listIndex[triangleStart]];
                    const uint32 indexB      = listRemap[listIndex[triangleStart + 1]];
                    const uint32 indexC      = listRemap[listIndex[triangleStart + 2]];
                    const bool   bDegenerate = indexA == indexB || indexB == indexC || indexA == indexC;
                    if ( bDegenerate )
                        continue;
                    outData._listIndex.push_back( indexA );
                    outData._listIndex.push_back( indexB );
                    outData._listIndex.push_back( indexC );
                }
            }
        };
    } // namespace

    shared_ptr<const PhysicsMeshShapeCache::ShapeGeometry::MeshData> PhysicsMeshShapeCacheSubsystem::load( string_view path, const hashed_string& section )
    {
        shared_ptr<const PhysicsMeshShapeCache::ShapeGeometry::MeshData> result;
        const string                                                     key = PhysicsMeshShapeCacheInternal::makeKey( path, section );
        // 만든 횟수는 읽기 전에 잡는다 — 읽는 동안 파일이 만들어졌으면 이 결과로 남기는 "읽지 못함" 은 다음 조회에서 낡은 것으로 버려진다.
        const uint64            creationEpoch = FileUtil::getCreationEpoch();
        const CacheStatsHandle& stats         = PhysicsMeshShapeCacheInternal::getStats(); // 처음 부르면 로그를 쓸 수 있다 — 잠그기 전에 받는다
        {
            scoped_lock<mutex>                                                                                            lock{ _mutex };
            const unordered_map<string, shared_ptr<const PhysicsMeshShapeCache::ShapeGeometry::MeshData>>::const_iterator found = _mapPathToData.find( key );
            if ( found != _mapPathToData.end() )
            {
                stats.recordHit();
                return found->second;
            }
            const unordered_map<string, uint64>::const_iterator failed = _mapFailedPathToEpoch.find( key );
            if ( failed != _mapFailedPathToEpoch.end() && failed->second == creationEpoch )
            {
                stats.recordHit(); // 읽지 못한 경로를 기억한 답도 적중이다(파일이 만들어지지 않은 동안 같은 파일을 다시 읽지 않는다)
                return result;
            }
        }
        stats.recordMiss();
        const ScopedMemoryTag memoryScope{ kSubsystemMemoryTag }; // 셰이프 기하는 처음 놓친 쪽(씬 로드 · 게임 스폰)이 아니라 이 표의 용도로 센다

        // 읽기와 합치기는 잠금 밖에서 한다(파일 IO). 둘이 같은 경로를 동시에 읽으면 먼저 넣은 쪽이 남고 다른 쪽은 그것을 받는다.
        vector<float3> listPosition;
        vector<uint32> listIndex;
        const bool     bLoaded = PhysicsMeshShapeCacheInternal::loadPositionsAndIndices( PhysicsMeshShapeCacheInternal::toAssetID( path ), section, listPosition, listIndex ) && listIndex.size() >= 3;
        if ( bLoaded == false )
        {
            bool bFirstFailure = false;
            {
                // 잠금 안에서는 기록만 하고 오류는 놓은 뒤에 남긴다(잠금은 잎 잠금, 결정 5-3).
                scoped_lock<mutex> lock{ _mutex };
                const auto         failedInserted = _mapFailedPathToEpoch.try_emplace( key, creationEpoch );
                failedInserted.first->second      = creationEpoch; // 다시 읽어도 못 읽었다 — 새 횟수로 기억한다(오류는 처음 한 번만 남긴다)
                bFirstFailure                     = failedInserted.second;
            }
            if ( bFirstFailure )
                SW_LOG_ERROR_ID( "PhysicsMeshShapeCache.PhysicsShapeMeshCould", "Physics shape mesh '%#' (section '%#') could not be loaded or has no triangle - the shape is not created", path, section.c_str() );
            return result;
        }

        shared_ptr<PhysicsMeshShapeCache::ShapeGeometry::MeshData> loaded = make_shared<PhysicsMeshShapeCache::ShapeGeometry::MeshData>();
        PhysicsMeshShapeCacheInternal::makeShapeData( span<const float3>{ listPosition.data(), listPosition.size() }, span<const uint32>{ listIndex.data(), listIndex.size() }, *loaded );

        scoped_lock<mutex> lock{ _mutex };
        (void)_mapFailedPathToEpoch.erase( key ); // 이제 읽혔다 — 앞서 못 읽은 기억은 버린다
        shared_ptr<const PhysicsMeshShapeCache::ShapeGeometry::MeshData>& slot = _mapPathToData[key];
        if ( slot == nullptr )
        {
            slot = std::move( loaded );
            stats.addItemCount( 1 );
        }
        result = slot;
        return result;
    }

    PhysicsMeshShapeCache::ShapeGeometry PhysicsMeshShapeCache::loadGeometry( const PhysicsShapeDesc3D& shape )
    {
        ShapeGeometry geometry;
        const bool    bFromMesh = shape._meshPath.empty() == false && shape._listPoint.empty();
        if ( bFromMesh == false )
        {
            geometry._listPoint = span<const float3>{ shape._listPoint.data(), shape._listPoint.size() };
            geometry._listIndex = span<const uint32>{ shape._listIndex.data(), shape._listIndex.size() };
            return geometry;
        }
        geometry._pMeshData = PhysicsMeshShapeCacheInternal::load( shape._meshPath, shape._meshSection );
        if ( geometry._pMeshData == nullptr )
            return geometry;
        geometry._listPoint = span<const float3>{ geometry._pMeshData->_listPoint.data(), geometry._pMeshData->_listPoint.size() };
        geometry._listIndex = span<const uint32>{ geometry._pMeshData->_listIndex.data(), geometry._pMeshData->_listIndex.size() };
        return geometry;
    }

    PhysicsMeshShapeCacheSubsystem::~PhysicsMeshShapeCacheSubsystem()
    {
        // 표가 사라지면(서비스 범위가 닫힘) 계측의 항목 수에서 자기 몫을 뺀다 — 칸은 프로세스 끝까지 산다.
        const CacheStatsHandle& stats = PhysicsMeshShapeCacheInternal::getStats();
        scoped_lock<mutex>      lock{ _mutex };
        stats.addItemCount( -static_cast<int64>( _mapPathToData.size() ) );
    }

    void PhysicsMeshShapeCacheSubsystem::clear()
    {
        // 메시가 다시 읽히면 기하를 버린다.
        const CacheStatsHandle& stats = PhysicsMeshShapeCacheInternal::getStats();
        scoped_lock<mutex>      lock{ _mutex };
        stats.addItemCount( -static_cast<int64>( _mapPathToData.size() ) );
        _mapPathToData        = unordered_map<string, shared_ptr<const PhysicsMeshShapeCache::ShapeGeometry::MeshData>>{};
        _mapFailedPathToEpoch = unordered_map<string, uint64>{};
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
