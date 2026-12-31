#include "pch.h"

#include "Game/Framework/Kits/Feature/World/Voxel/VoxelWorld.h"

#include "Core/Algorithm/ContainerUtil.h"
#include "Core/Algorithm/VectorUtil.h"
#include "Core/Base/Constants.h"
#include "Core/Log/LogOnce.h"
#include "Core/Math/MathUtil.h"
#include "Core/Task/TaskSubsystem.h"

#include "Engine/Data/Serialization/Format/FormatUpgradeStep.h"
#include "Engine/Data/Serialization/Serializer/Archive.h"
#include "Engine/Diagnostics/Profiling/FrameProfilerSubsystem.h"
#include "Engine/World/Object/GameObject/Tick/FrameJob.h"

#include "Game/Framework/Runtime/Base/Subsystem/GameInstanceSubsystem.h"

namespace sw
{
    namespace
    {
        struct VoxelWorldInternal
        {
            static constexpr int32 kNeighborReach = 1; ///< 메싱이 읽는 이웃의 거리(여덟 이웃). 광량은 15 칸까지 번져 청크 하나 안쪽이다

            /** @brief 블록을 같은 값이 이어지는 구간으로 줄입니다. */
            static void compressRuns( const vector<VoxelBlockIndex>& listBlock, vector<VoxelWorld::BlockRun>& outListRun )
            {
                outListRun.clear();
                for ( const VoxelBlockIndex block : listBlock )
                {
                    if ( outListRun.empty() == false && outListRun.back()._block == block )
                        ++outListRun.back()._count;
                    else
                        outListRun.push_back( VoxelWorld::BlockRun{ block, 1 } );
                }
            }

            /** @brief 구간을 블록으로 풉니다. 구간 합은 청크 부피다(읽을 때 · 줄일 때 지킨다). */
            static void expandRuns( const vector<VoxelWorld::BlockRun>& listRun, vector<VoxelBlockIndex>& outListBlock )
            {
                outListBlock.clear();
                outListBlock.reserve( static_cast<size_t>( kVoxelChunkVolume ) );
                for ( const VoxelWorld::BlockRun& run : listRun )
                {
                    outListBlock.insert( outListBlock.end(), run._count, run._block );
                }
            }

            /** @brief 구간 하나를 씁니다(팔레트 번호 uint16 + 길이 uint32 — 런타임 번호 폭을 넓혀도 형식은 그대로다). 길이 0 이 청크를 닫는다. */
            static void writeRun( StateIO& io, VoxelBlockIndex block, uint32 length )
            {
                uint16 paletteNumber = block;
                io.value( paletteNumber );
                io.value( length );
            }

            /** @brief 청크 좌표 → 사전 키입니다(x 가 높은 32비트). 게임이 청크마다 뷰를 둘 때도 같은 키를 쓴다. */
            static uint64 makeChunkKey( int32 chunkX, int32 chunkZ ) { return MathUtil::packInt32Pair( chunkX, chunkZ ); }
        };
    } // namespace

    /** @brief 백그라운드 워커가 채우는 청크 묶음입니다. 입력이 카탈로그 판과 생성 훅을 쥐므로 그 사이 월드가 바뀌어도 남의 것을 읽지 않는다. */
    struct VoxelWorld::ResidencyBuild
    {
        struct Input
        {
            int32                               _chunkCountX{ 0 };
            int32                               _chunkCountZ{ 0 };
            shared_ptr<const VoxelBlockCatalog> _pCatalog{};
            VoxelChunkGenerator                 _generator{};
            vector<ChunkLoad>                   _listMissing{}; ///< 채울 청크의 좌표(가까운 순서). 블록은 비어 있다
        };
        struct Output
        {
            shared_ptr<vector<ChunkLoad>> _pListLoad{}; ///< 채운 청크. 받는 쪽이 블록을 베끼지 않고 옮기게 포인터로 둔다
        };

        SnapshotFrameJob<Input, Output> _job{ "VoxelResidency", &ResidencyBuild::build };

        static void build( const Input& input, Output& output )
        {
            // 생성 훅은 월드의 크기와 카탈로그만 읽는다. 저장본은 올릴 때 게임 스레드가 본다.
            VoxelWorld source;
            source._chunkCountX = input._chunkCountX;
            source._chunkCountZ = input._chunkCountZ;
            source._pCatalog    = input._pCatalog.get();
            source._generator   = input._generator;
            output._pListLoad   = sw::make_shared<vector<ChunkLoad>>( input._listMissing );
            // 읽는 것: 이 함수의 `source`(아무도 쓰지 않는다). 쓰는 것: 제 칸의 블록.
            TaskSubsystem::parallelFor( GameInstanceSubsystem::findSubsystem<TaskSubsystem>(), span<ChunkLoad>( *output._pListLoad ), ParallelSchedule::byCost(), [&source]( uint32, ChunkLoad& load )
            { source.fillBlocks( load._chunkX, load._chunkZ, load._listBlock ); } );
        }
    };

    VoxelWorld::VoxelWorld()
        : _mapChunk{}
        , _mapStoredChunk{}
        , _generator{}
        , _pCatalog{ nullptr }
        , _land{}
        , _chunkCountX{ 0 }
        , _chunkCountZ{ 0 }
        , _lastRevision{ 0 }
        , _lastFullTarget{}
        , _pResidencyBuild{}
    {
    }

    VoxelWorld::~VoxelWorld() = default;

    void VoxelWorld::insertChunk( uint64 key, Chunk chunk )
    {
        _mapChunk[key] = std::move( chunk );
        _lastFullTarget.reset();
    }

    void VoxelWorld::removeChunk( uint64 key )
    {
        _mapChunk.erase( key );
        _lastFullTarget.reset();
    }

    void VoxelWorld::clearChunks()
    {
        _mapChunk.clear();
        _lastFullTarget.reset();
    }

    bool VoxelWorld::initialize( int32 chunkCountX, int32 chunkCountZ, const VoxelBlockCatalog& catalog )
    {
        if ( chunkCountX < 1 || chunkCountZ < 1 )
        {
            SW_LOG_ERROR_ID( "VoxelWorld.VoxelWorldRefusedChunkCounts", "VoxelWorld: refused chunk counts %# x %# - both must be at least 1", chunkCountX, chunkCountZ );
            return false;
        }
        _pResidencyBuild.reset(); // 앞 판의 청크다
        _pCatalog    = &catalog;
        _chunkCountX = chunkCountX;
        _chunkCountZ = chunkCountZ;
        clearChunks();
        _mapStoredChunk.clear();
        return true;
    }

    void VoxelWorld::setChunkGenerator( VoxelChunkGenerator generator )
    {
        _pResidencyBuild.reset(); // 앞 훅이 채우던 청크다
        _generator = std::move( generator );
        _lastFullTarget.reset(); // 생성 훅이 없어 못 올린 청크를 다시 시도한다
    }

    bool VoxelWorld::claimLand( LandRegistry& land, const int2& origin )
    {
        releaseLand(); // 다시 빌릴 때 앞 칸을 먼저 놓는다(같은 주인의 새 칸을 지우지 않게 빌리기 전에)
        return _land.tryClaimAll( land, origin, hashed_string( "Voxel" ), getSizeX(), getSizeZ(), LandTraversal::Blocking );
    }

    void VoxelWorld::releaseLand()
    {
        _land.releaseRect( 0, 0, getSizeX() - 1, getSizeZ() - 1 );
        _land = LandBinding{};
    }

    bool VoxelWorld::hasBlockSource( int32 chunkX, int32 chunkZ ) const
    {
        if ( _generator.isBound() || ContainerUtil::contains( _mapStoredChunk, VoxelWorldInternal::makeChunkKey( chunkX, chunkZ ) ) )
            return true;
        SW_LOG_ERROR_ONCE_ID( "VoxelWorld.NoChunkGenerator", "VoxelWorld: chunk (%#, %#) has no saved blocks and the world has no chunk generator", chunkX, chunkZ );
        return false;
    }

    void VoxelWorld::fillBlocks( int32 chunkX, int32 chunkZ, vector<VoxelBlockIndex>& outListBlock ) const
    {
        const auto storedIt = _mapStoredChunk.find( VoxelWorldInternal::makeChunkKey( chunkX, chunkZ ) );
        if ( storedIt != _mapStoredChunk.end() )
        {
            VoxelWorldInternal::expandRuns( storedIt->second, outListBlock ); // 저장본은 남겨 둔다 — 바뀌지 않은 채 내리면 다시 적지 않는다
            return;
        }
        outListBlock.assign( static_cast<size_t>( kVoxelChunkVolume ), kVoxelAirBlock );
        if ( _generator.isBound() )
            _generator( *this, chunkX, chunkZ, outListBlock );
    }

    void VoxelWorld::insertLoaded( ChunkLoad&& load )
    {
        Chunk chunk;
        chunk._listBlock = std::move( load._listBlock );
        chunk._revision  = ++_lastRevision;
        insertChunk( VoxelWorldInternal::makeChunkKey( load._chunkX, load._chunkZ ), std::move( chunk ) );
        advanceNeighborRevision( load._chunkX, load._chunkZ );
    }

    bool VoxelWorld::loadChunk( int32 chunkX, int32 chunkZ )
    {
        if ( isChunkInside( chunkX, chunkZ ) == false )
            return false;
        const uint64 key = VoxelWorldInternal::makeChunkKey( chunkX, chunkZ );
        if ( ContainerUtil::contains( _mapChunk, key ) )
            return true;
        if ( hasBlockSource( chunkX, chunkZ ) == false )
            return false;
        ChunkLoad load{ chunkX, chunkZ };
        fillBlocks( chunkX, chunkZ, load._listBlock );
        insertLoaded( std::move( load ) );
        return true;
    }

    void VoxelWorld::unloadChunk( int32 chunkX, int32 chunkZ )
    {
        const uint64 key     = VoxelWorldInternal::makeChunkKey( chunkX, chunkZ );
        const auto   chunkIt = _mapChunk.find( key );
        if ( chunkIt == _mapChunk.end() )
            return;
        if ( chunkIt->second._bModified != SW_FALSE )
            VoxelWorldInternal::compressRuns( chunkIt->second._listBlock, _mapStoredChunk[key] );
        removeChunk( key );
        advanceNeighborRevision( chunkX, chunkZ );
    }

    uint32 VoxelWorld::updateResidency( int32 centerChunkX, int32 centerChunkZ, int32 radius, int32 maxLoads )
    {
        SW_PROFILE_SCOPE( "GT.VoxelWorld.updateResidency" );
        // 같은 가운데 · 반경으로 이미 다 올려 두었고 그 뒤 올림 · 내림이 없으면 사전을 훑어도 바뀔 것이 없다.
        const ResidencyTarget target{ centerChunkX, centerChunkZ, radius };
        if ( _lastFullTarget == target )
            return 0;
        if ( _pResidencyBuild != nullptr && _pResidencyBuild->_job.isDone() == false )
            return 0; // 워커가 채우는 중인 청크를 여기서 또 채우지 않는다
        uint32 changedCount = _pResidencyBuild != nullptr ? insertBuiltChunks( target ) : 0;
        // 내리면 사전이 원소를 옮기므로 먼 청크의 키를 먼저 모은다. 멀어진 청크가 없는 프레임은 할당이 없다.
        vector<uint64> listFarKey;
        for ( const auto& entry : _mapChunk )
        {
            const int32 distance = MathUtil::max( MathUtil::abs( toChunkX( entry.first ) - centerChunkX ),
                                                  MathUtil::abs( toChunkZ( entry.first ) - centerChunkZ ) );
            if ( distance > radius )
                listFarKey.push_back( entry.first );
        }
        for ( const uint64 key : listFarKey )
        {
            unloadChunk( toChunkX( key ), toChunkZ( key ) );
            ++changedCount;
        }
        vector<ChunkLoad> listLoad;
        const bool        bAllHaveSource = collectMissingChunks( target, maxLoads, listLoad );
        // 읽는 것: 저장본 사전 · 생성 훅 · 카탈로그(이 구간에 아무도 쓰지 않는다). 쓰는 것: 제 칸의 블록. 사전과 판 번호는 끝난 뒤 이 스레드가 쓴다.
        TaskSubsystem::parallelFor( GameInstanceSubsystem::findSubsystem<TaskSubsystem>(), span<ChunkLoad>( listLoad ), ParallelSchedule::byCost(), [this]( uint32, ChunkLoad& load )
        { fillBlocks( load._chunkX, load._chunkZ, load._listBlock ); } );
        for ( ChunkLoad& load : listLoad )
        {
            insertLoaded( std::move( load ) );
        }
        changedCount += static_cast<uint32>( listLoad.size() );
        // 한도에 닿지 않았고 올리지 못한 청크도 없으면 이 인자 안은 다 올라와 있다. 올리면서 사전을 바꿀 때마다 비워졌으니 여기서 한 번에 적는다.
        const bool bAllLoaded = static_cast<int64>( listLoad.size() ) < maxLoads && bAllHaveSource;
        if ( bAllLoaded )
            _lastFullTarget = target;
        return changedCount;
    }

    void VoxelWorld::requestResidency( int32 centerChunkX, int32 centerChunkZ, int32 radius, const shared_ptr<const VoxelBlockCatalog>& catalog )
    {
        SW_ASSERT( catalog.get() == _pCatalog ); // 다른 판이면 워커가 채운 번호를 받을 때 모두 버린다
        _pResidencyBuild.reset();
        const int32 allChunkCount = _chunkCountX * _chunkCountZ;
        if ( FrameJob::isBackgroundAvailable() == false || _generator.isBound() == false )
        {
            (void)updateResidency( centerChunkX, centerChunkZ, radius, allChunkCount );
            return;
        }
        vector<ChunkLoad> listMissing;
        (void)collectMissingChunks( ResidencyTarget{ centerChunkX, centerChunkZ, radius }, allChunkCount, listMissing ); // 생성 훅이 있어 못 채우는 청크가 없다
        if ( listMissing.empty() )
            return;
        _pResidencyBuild = make_unique<ResidencyBuild>();
        _pResidencyBuild->_job.launchBackground( [this, &catalog, &listMissing]( ResidencyBuild::Input& input, ResidencyBuild::Output& )
        {
            input._chunkCountX = _chunkCountX;
            input._chunkCountZ = _chunkCountZ;
            input._pCatalog    = catalog;
            input._generator   = _generator;
            input._listMissing = std::move( listMissing );
            return true;
        } );
    }

    bool VoxelWorld::collectMissingChunks( const ResidencyTarget& target, int32 maxLoads, vector<ChunkLoad>& outListLoad ) const
    {
        bool       bAllHaveSource = true;
        const auto isBelowLimit   = [&outListLoad, maxLoads]()
        { return static_cast<int64>( outListLoad.size() ) < maxLoads; };
        for ( int32 ring = 0; ring <= target._radius && isBelowLimit(); ++ring )
        {
            forEachRingChunk( target._centerX, target._centerZ, ring, [&]( int32 chunkX, int32 chunkZ )
            {
                if ( isChunkInside( chunkX, chunkZ ) == false || findChunk( chunkX, chunkZ ) != nullptr )
                    return true;
                if ( hasBlockSource( chunkX, chunkZ ) == false )
                {
                    bAllHaveSource = false;
                    return true;
                }
                outListLoad.push_back( ChunkLoad{ chunkX, chunkZ } );
                return isBelowLimit();
            } );
        }
        return bAllHaveSource;
    }

    uint32 VoxelWorld::insertBuiltChunks( const ResidencyTarget& target )
    {
        const ResidencyBuild::Output* const pOutput       = _pResidencyBuild->_job.finish();
        const bool                          bSameCatalog  = _pResidencyBuild->_job.getInput()._pCatalog.get() == _pCatalog;
        uint32                              insertedCount = 0;
        if ( pOutput != nullptr && bSameCatalog )
        {
            for ( ChunkLoad& load : *pOutput->_pListLoad )
            {
                const int32 distance = MathUtil::max( MathUtil::abs( load._chunkX - target._centerX ), MathUtil::abs( load._chunkZ - target._centerZ ) );
                if ( distance > target._radius || findChunk( load._chunkX, load._chunkZ ) != nullptr )
                    continue;
                if ( ContainerUtil::contains( _mapStoredChunk, VoxelWorldInternal::makeChunkKey( load._chunkX, load._chunkZ ) ) )
                    fillBlocks( load._chunkX, load._chunkZ, load._listBlock ); // 저장본이 생성보다 앞선다(맡긴 뒤 세이브 · 섬을 읽었을 수 있다)
                insertLoaded( std::move( load ) );
                ++insertedCount;
            }
        }
        _pResidencyBuild.reset();
        return insertedCount;
    }

    bool VoxelWorld::isInside( int32 x, int32 y, int32 z ) const
    {
        return x >= 0 && y >= 0 && z >= 0 && x < getSizeX() && y < kVoxelChunkHeight && z < getSizeZ();
    }

    VoxelBlockIndex VoxelWorld::getBlock( int32 x, int32 y, int32 z ) const
    {
        if ( isInside( x, y, z ) == false )
            return kVoxelAirBlock;
        const Chunk* pChunk = findChunk( x / kVoxelChunkSize, z / kVoxelChunkSize );
        if ( pChunk == nullptr )
            return kVoxelAirBlock;
        return pChunk->_listBlock[Chunk::computeLocalIndex( x % kVoxelChunkSize, y, z % kVoxelChunkSize )];
    }

    bool VoxelWorld::setBlock( int32 x, int32 y, int32 z, VoxelBlockIndex block )
    {
        if ( isInside( x, y, z ) == false )
            return false;
        const int32 chunkX = x / kVoxelChunkSize;
        const int32 chunkZ = z / kVoxelChunkSize;
        const int32 localX = x % kVoxelChunkSize;
        const int32 localZ = z % kVoxelChunkSize;
        Chunk*      pChunk = findChunkMutable( chunkX, chunkZ );
        if ( pChunk == nullptr )
            return false;
        VoxelBlockIndex& slot = pChunk->_listBlock[Chunk::computeLocalIndex( localX, y, localZ )];
        if ( slot == block )
            return true;
        // 광량은 15칸(청크 하나 안쪽)까지 번지므로 가림 · 발광이 바뀐 편집은 둘레 여덟 청크의 메시도 낡는다.
        // 빛이 그대로인 편집(흐르는 물 · 켜지는 전선 · 같은 종류끼리 바꾸기)은 제 청크와, 가장자리 칸이면 맞닿은 이웃(모서리는 대각선까지)만 낡는다.
        const bool bLightChanged = hasLightChange( slot, block );
        slot                     = block;
        pChunk->_bModified       = SW_TRUE;
        const int32 firstOffsetX = bLightChanged || localX == 0 ? -1 : 0;
        const int32 lastOffsetX  = bLightChanged || localX == kVoxelChunkSize - 1 ? 1 : 0;
        const int32 firstOffsetZ = bLightChanged || localZ == 0 ? -1 : 0;
        const int32 lastOffsetZ  = bLightChanged || localZ == kVoxelChunkSize - 1 ? 1 : 0;
        for ( int32 offsetZ = firstOffsetZ; offsetZ <= lastOffsetZ; ++offsetZ )
        {
            for ( int32 offsetX = firstOffsetX; offsetX <= lastOffsetX; ++offsetX )
            {
                advanceChunkRevision( chunkX + offsetX, chunkZ + offsetZ );
            }
        }
        return true;
    }

    bool VoxelWorld::hasLightChange( VoxelBlockIndex previous, VoxelBlockIndex next ) const
    {
        if ( _pCatalog == nullptr )
            return true;
        const VoxelBlockDef* const pPrevious     = _pCatalog->findBlock( previous );
        const VoxelBlockDef* const pNext         = _pCatalog->findBlock( next );
        const int32                previousLight = pPrevious != nullptr ? pPrevious->_light : 0; // 공기는 정의가 없고 빛을 내지 않는다
        const int32                nextLight     = pNext != nullptr ? pNext->_light : 0;
        return previousLight != nextLight || _pCatalog->isOpaque( previous ) != _pCatalog->isOpaque( next );
    }

    uint32 VoxelWorld::dropFallingBlocks( int32 x, int32 y, int32 z )
    {
        const bool bColumnLoaded = isInside( x, 0, z ) && isChunkResident( toChunkCoord( x ), toChunkCoord( z ) );
        if ( _pCatalog == nullptr || bColumnLoaded == false )
            return 0;
        uint32 movedCount = 0;
        // 아래에서 위로 훑어 쌓인 모래가 차례로 내려앉는다.
        for ( int32 row = MathUtil::max( y, 1 ); row < getSizeY(); ++row )
        {
            const VoxelBlockIndex      block  = getBlock( x, row, z );
            const VoxelBlockDef* const pBlock = _pCatalog->findBlock( block );
            if ( pBlock == nullptr || pBlock->_bFalls == SW_FALSE )
                continue;
            int32 landing = row;
            while ( landing > 0 && isSolid( x, landing - 1, z ) == false )
            {
                --landing;
            }
            if ( landing == row )
                continue;
            const bool bMoved = setBlock( x, landing, z, block ) && setBlock( x, row, z, kVoxelAirBlock );
            SW_ASSERT( bMoved ); // 상주 청크의 같은 기둥이다
            movedCount += bMoved ? 1 : 0;
        }
        return movedCount;
    }

    bool VoxelWorld::isSolid( int32 x, int32 y, int32 z ) const
    {
        return _pCatalog != nullptr && _pCatalog->isSolid( getBlock( x, y, z ) );
    }

    optional<int32> VoxelWorld::findTopSolidY( int32 x, int32 z ) const
    {
        for ( int32 y = kVoxelChunkHeight - 1; y >= 0; --y )
        {
            if ( isSolid( x, y, z ) )
                return y;
        }
        return nullopt;
    }

    void VoxelWorld::serializeState( StateIO& io )
    {
        io.header( kStateFormat );
        // 청크 수(월드 크기)는 설정이 정한다 — 저장된 수로 읽어 같은 청크 좌표에 옮긴다. 줄어 밖에 블록이 남은 청크가 있으면 거절한다(감사 A-6).
        int32 savedCountX = _chunkCountX;
        int32 savedCountZ = _chunkCountZ;
        io.value( savedCountX );
        io.value( savedCountZ );
        if ( io.validate( 0 <= savedCountX && 0 <= savedCountZ ) == false )
            return;
        // 팔레트: 이 세이브의 번호 i(1 부터) → 블록 id. 마인크래프트 1.13+ 의 이름 팔레트와 같은 까닭으로, 카탈로그 순서가 바뀌어도 블록은 id 로 다시 짝지어진다.
        // 마인크래프트는 청크마다 쓰인 블록만 싣지만 여기는 세이브 하나에 카탈로그 전체를 한 번 싣는다 — 블록이 255 종 이하라 몇 KB 를 넘지 않는다.
        vector<hashed_string>          listPaletteID;
        const VoxelBlockCatalog* const pCatalog = _pCatalog;
        const bool                     bWriting = io.isWriting();
        if ( bWriting && pCatalog != nullptr )
        {
            listPaletteID.reserve( pCatalog->getBlocks().size() );
            for ( const VoxelBlockDef& block : pCatalog->getBlocks() )
            {
                listPaletteID.push_back( block._id ); // 카탈로그 번호 = 목록 자리 + 1 이므로 쓸 때는 번호를 그대로 쓴다
            }
        }
        if ( bWriting == false && pCatalog == nullptr )
        {
            io.fail();
            return;
        }
        io.nameList( listPaletteID, [pCatalog]( const hashed_string& blockID )
        { return pCatalog != nullptr && pCatalog->findBlockIndex( blockID ).has_value(); } ); // 지금 카탈로그에 없는 블록은 공기로 바꾸지 않고 거절한다
        if ( io.isOk() == false )
            return;
        // 청크 하나는 적어도 좌표(4 + 4)와 닫는 구간(번호 2 + 길이 4)이다.
        constexpr uint32 kMinChunkBytes = sizeof( int32 ) * 2 + sizeof( uint16 ) + sizeof( uint32 );
        if ( bWriting )
        {
            // 실을 청크: 저장본 + 올라와서 바뀐 청크. 좌표 순서로 써서 올라온 범위와 상관없이 같은 월드면 같은 바이트다.
            vector<uint64> listKey;
            listKey.reserve( _mapStoredChunk.size() + _mapChunk.size() );
            for ( const auto& entry : _mapStoredChunk )
            {
                listKey.push_back( entry.first );
            }
            for ( const auto& entry : _mapChunk )
            {
                if ( entry.second._bModified != SW_FALSE && ContainerUtil::contains( _mapStoredChunk, entry.first ) == false )
                    listKey.push_back( entry.first );
            }
            VectorUtil::sort( listKey );
            uint32 chunkCount = static_cast<uint32>( listKey.size() );
            io.serializeCount( kMinChunkBytes, chunkCount );
            vector<BlockRun> listScratchRun;
            for ( const uint64 key : listKey )
            {
                int32 chunkX = toChunkX( key );
                int32 chunkZ = toChunkZ( key );
                io.value( chunkX );
                io.value( chunkZ );
                const auto chunkIt   = _mapChunk.find( key );
                const bool bModified = chunkIt != _mapChunk.end() && chunkIt->second._bModified != SW_FALSE;
                if ( bModified )
                    VoxelWorldInternal::compressRuns( chunkIt->second._listBlock, listScratchRun );
                const vector<BlockRun>& listRun = bModified ? listScratchRun : _mapStoredChunk.find( key )->second;
                for ( const BlockRun& run : listRun )
                {
                    VoxelWorldInternal::writeRun( io, run._block, run._count );
                }
                VoxelWorldInternal::writeRun( io, kVoxelAirBlock, 0 );
            }
            return;
        }
        // 세이브 번호 → 지금 카탈로그 번호. 0 은 공기다.
        vector<VoxelBlockIndex> listRemap;
        listRemap.reserve( listPaletteID.size() + 1 );
        listRemap.push_back( kVoxelAirBlock );
        for ( const hashed_string& blockID : listPaletteID )
        {
            listRemap.push_back( pCatalog->findBlockIndex( blockID ).value() ); // 위 nameList 가 모르는 id 를 거절했다 — 없으면 멈춘다
        }
        uint32 chunkCount = 0;
        io.serializeCount( kMinChunkBytes, chunkCount ); // 남은 바이트로 담을 수 없는 청크 수를 거절한다
        if ( io.isOk() == false )
            return;
        unordered_map<uint64, vector<BlockRun>> mapStored; // 지역 사본에 읽는다 — 거절하면 상태는 그대로다
        for ( uint32 chunkIndex = 0; chunkIndex < chunkCount; ++chunkIndex )
        {
            int32 chunkX = 0;
            int32 chunkZ = 0;
            io.value( chunkX );
            io.value( chunkZ );
            const bool bChunkInRange = 0 <= chunkX && chunkX < savedCountX && 0 <= chunkZ && chunkZ < savedCountZ;
            if ( io.validate( bChunkInRange ) == false )
                return;
            const uint64 key = VoxelWorldInternal::makeChunkKey( chunkX, chunkZ );
            if ( io.validate( ContainerUtil::contains( mapStored, key ) == false ) == false )
                return; // 같은 청크가 두 번 실렸다
            vector<BlockRun> listRun;
            uint32           blockTotal = 0;
            while ( true )
            {
                uint16 paletteNumber = 0;
                uint32 length        = 0;
                io.value( paletteNumber );
                io.value( length );
                if ( io.validate( static_cast<size_t>( paletteNumber ) < listRemap.size() ) == false )
                    return;
                if ( length == 0 )
                    break;
                if ( io.validate( length <= static_cast<uint32>( kVoxelChunkVolume ) - blockTotal ) == false )
                    return;
                listRun.push_back( BlockRun{ listRemap[paletteNumber], static_cast<uint16>( length ) } );
                blockTotal += length;
            }
            if ( io.validate( blockTotal == static_cast<uint32>( kVoxelChunkVolume ) ) == false )
                return;
            if ( isChunkInside( chunkX, chunkZ ) )
            {
                mapStored[key] = std::move( listRun );
                continue;
            }
            const bool bAllAir = VectorUtil::allOf( listRun, []( const BlockRun& run )
            { return run._block == kVoxelAirBlock; } );
            if ( io.validate( bAllAir ) == false )
                return; // 줄어든 월드 밖에 블록이 남았다 — 버리지 않는다
        }
        io.end(); // 남이 만든 바이트(온라인 공유 섬)의 뒤에 붙은 바이트도 거절한다
        if ( io.isOk() == false )
            return;
        _mapStoredChunk = std::move( mapStored );
        // 올라와 있던 청크는 읽은 월드로 다시 채운다. 실리지 않은 청크는 바뀌지 않은 청크라 생성 훅이 같은 블록을 낸다.
        for ( auto& entry : _mapChunk )
        {
            Chunk&      chunk  = entry.second;
            const int32 chunkX = toChunkX( entry.first );
            const int32 chunkZ = toChunkZ( entry.first );
            (void)hasBlockSource( chunkX, chunkZ ); // 훅이 없으면 오류를 남기고 공기다
            fillBlocks( chunkX, chunkZ, chunk._listBlock );
            chunk._bModified = SW_FALSE;
            chunk._revision  = ++_lastRevision; // 이미 만든 메시가 오래된 것이 된다
        }
    }

    const VoxelWorld::Chunk* VoxelWorld::findChunk( int32 chunkX, int32 chunkZ ) const
    {
        if ( isChunkInside( chunkX, chunkZ ) == false )
            return nullptr;
        const auto chunkIt = _mapChunk.find( VoxelWorldInternal::makeChunkKey( chunkX, chunkZ ) );
        return chunkIt != _mapChunk.end() ? &chunkIt->second : nullptr;
    }

    void VoxelWorld::copyNeighborChunks( int32 chunkX, int32 chunkZ, VoxelWorld& outWorld ) const
    {
        SW_ASSERT( outWorld._mapChunk.empty() && outWorld._mapStoredChunk.empty() );
        outWorld._pCatalog    = _pCatalog;
        outWorld._chunkCountX = _chunkCountX;
        outWorld._chunkCountZ = _chunkCountZ;
        for ( int32 offsetZ = -VoxelWorldInternal::kNeighborReach; offsetZ <= VoxelWorldInternal::kNeighborReach; ++offsetZ )
        {
            for ( int32 offsetX = -VoxelWorldInternal::kNeighborReach; offsetX <= VoxelWorldInternal::kNeighborReach; ++offsetX )
            {
                const Chunk* const pChunk = findChunk( chunkX + offsetX, chunkZ + offsetZ );
                if ( pChunk != nullptr )
                    outWorld.insertChunk( VoxelWorldInternal::makeChunkKey( chunkX + offsetX, chunkZ + offsetZ ), *pChunk );
            }
        }
    }

    VoxelWorld::Chunk* VoxelWorld::findChunkMutable( int32 chunkX, int32 chunkZ )
    {
        return const_cast<Chunk*>( findChunk( chunkX, chunkZ ) ); // 조회는 한 곳 — 상수 · 비상수 두 벌을 두지 않는다
    }

    void VoxelWorld::advanceChunkRevision( int32 chunkX, int32 chunkZ )
    {
        Chunk* pChunk = findChunkMutable( chunkX, chunkZ );
        if ( pChunk != nullptr )
            pChunk->_revision = ++_lastRevision;
    }

    void VoxelWorld::advanceNeighborRevision( int32 chunkX, int32 chunkZ )
    {
        for ( int32 offsetZ = -VoxelWorldInternal::kNeighborReach; offsetZ <= VoxelWorldInternal::kNeighborReach; ++offsetZ )
        {
            for ( int32 offsetX = -VoxelWorldInternal::kNeighborReach; offsetX <= VoxelWorldInternal::kNeighborReach; ++offsetX )
            {
                if ( offsetX != 0 || offsetZ != 0 )
                    advanceChunkRevision( chunkX + offsetX, chunkZ + offsetZ );
            }
        }
    }
} // namespace sw
