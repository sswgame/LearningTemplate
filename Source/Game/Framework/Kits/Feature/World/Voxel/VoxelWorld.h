/**
 * @file VoxelWorld.h
 * @brief 청크로 나눈 유한한 복셀 월드입니다. 보이는 범위의 청크만 사전에 올려 두고, 블록을 읽고 쓰며, 다시 메싱할 청크의 판 번호를 올립니다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Base/expected.h"
#include "Core/Container/unordered_map.h"
#include "Core/Container/vector.h"
#include "Core/Delegate/Delegate.h"
#include "Core/Math/MathUtil.h"
#include "Core/Memory/Memory.h"

#include "Engine/Base/FormatDesc.h"
#include "Engine/Data/Serialization/Serializer/StateIO.h"

#include "Game/Framework/Kits/Feature/World/Voxel/VoxelBlockCatalog.h"
#include "Game/Framework/Runtime/World/Land/LandRegistry.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class Archive;
    class VoxelWorld;

    /** @brief 청크 한 변(X, Z)의 블록 수입니다. */
    constexpr int32 kVoxelChunkSize = 16;
    /** @brief 월드(청크)의 높이(Y)입니다. 청크는 세로로 나누지 않습니다. */
    constexpr int32 kVoxelChunkHeight = 64;
    /** @brief 청크 하나의 블록 수입니다. */
    constexpr int32 kVoxelChunkVolume = kVoxelChunkSize * kVoxelChunkSize * kVoxelChunkHeight;

    /** @brief 저장본이 없는 청크의 블록을 채우는 생성 훅입니다. @p outListBlock 는 `kVoxelChunkVolume` 칸 공기로 받아 채웁니다. 같은 입력이면 같은 블록이어야 합니다. 여러 워커가 서로 다른 청크로 동시에 부르므로 @p world 의 크기와 카탈로그만 읽고, 공유하는 값을 쓰지 않습니다. */
    SW_DECLARE_DELEGATE( void, VoxelChunkGenerator, const VoxelWorld& world, int32 chunkX, int32 chunkZ, vector<VoxelBlockIndex>& outListBlock );

    /**
     * @class VoxelWorld
     * @brief `chunkCountX × chunkCountZ` 청크(높이 `kVoxelChunkHeight`)로 이루어진 월드입니다. 좌표 (0,0,0) 은 첫 청크의 아래쪽 모서리입니다.
     * @details 월드 밖은 공기로 읽히고 쓰기는 거절한다. 올라온(상주) 청크만 블록을 가진다 — "청크 좌표 → 청크" 사전이다.
     *          올라오지 않은 청크는 공기로 읽히고 쓰기를 거절하므로, 몸 · 광선이 닿는 범위는 상주 반경 안이어야 한다(`updateResidency`).
     *          청크를 올릴 때 저장본이 있으면 그것을, 없으면 생성 훅(`setChunkGenerator`)이 채운다. 내릴 때는 바뀐 청크만 저장본(구간 압축)에 적고
     *          바뀌지 않은 청크는 버린다 — 생성이 결정적이라 다시 올리면 같다. Minecraft 류 청크 스트리밍(보이는 거리의 청크만 메모리, 바뀐 청크만 저장)과 같은 자리.
     *          블록이 바뀌면 그 청크의 판 번호(`VoxelWorld::Chunk::_revision`)를 올린다. 청크 경계의 블록이면 이웃 청크도 올리는데, 이웃의 가려져 있던 면이 드러나기 때문이다.
     *          월드는 누가 그렸는지 모른다 — 뷰가 지은 때의 번호를 들고 견준다(전용 서버는 뷰가 없다).
     *          카탈로그는 빌려 쓴다.
     */
    REFLECT( DevReflect )
    class SW_KIT_API VoxelWorld
    {
    public:
        /** @brief 올라온 청크 하나입니다. 블록은 `computeLocalIndex` 자리에 저장합니다. */
        struct Chunk
        {
            /** @brief 청크 안 블록 (@p localX, @p y, @p localZ) 의 인덱스 `(y × size + z) × size + x` 입니다. 생성 · 메싱 · 월드가 같은 식을 쓴다. */
            static constexpr size_t computeLocalIndex( int32 localX, int32 y, int32 localZ )
            {
                return ( static_cast<size_t>( y ) * kVoxelChunkSize + static_cast<size_t>( localZ ) ) * kVoxelChunkSize + static_cast<size_t>( localX );
            }

            vector<VoxelBlockIndex> _listBlock{};
            uint32                  _revision{ 0 };         ///< 블록이나 이웃 면이 바뀔 때마다 새 번호다(월드 하나에서 되풀이하지 않는다). 뷰가 지은 때의 번호와 견주어 메시를 다시 만든다
            uint8                   _bModified{ SW_FALSE }; ///< 생성하거나 저장본에서 올린 뒤 블록이 바뀌었다 — 내릴 때 저장본에 적는다
        };

        /** @brief 저장본 청크의 같은 블록 구간입니다(지금 카탈로그 번호). 청크 부피가 uint16 안이다. */
        struct BlockRun
        {
            VoxelBlockIndex _block{ kVoxelAirBlock };
            uint16          _count{ 0 };
        };

        REFLECT_BODY( DevReflect );
        static constexpr StateFormatDesc kStateFormat{ "VXWL" };

        VoxelWorld();
        /** @brief 맡긴 청크 채우기(`requestResidency`)를 기다립니다. */
        ~VoxelWorld();

        /** @brief 크기를 정하고 올라온 청크 · 저장본을 비웁니다. 청크 수가 1 미만이면 오류를 남기고 false 입니다(조용히 1 로 맞추지 않습니다). */
        [[nodiscard]] bool initialize( int32 chunkCountX, int32 chunkCountZ, const VoxelBlockCatalog& catalog );
        /** @brief 빌린 카탈로그만 @p catalog 로 바꿉니다. 블록 번호는 이어 읽는 `readState` 가 id 로 다시 짝짓는다 — 읽기 앞에서만 부르고, 읽기가 거절하면 앞 카탈로그로 되돌린다. */
        void relinkCatalog( const VoxelBlockCatalog& catalog ) { _pCatalog = &catalog; }
        /** @brief 저장본이 없는 청크를 채울 생성 훅을 정합니다. 훅 없이 저장본도 없는 청크는 올리지 않습니다(`loadChunk` 가 오류). */
        void setChunkGenerator( VoxelChunkGenerator generator );
        /**
         * @brief 공유 땅을 빌립니다. 복셀 땅은 이 키트의 것이므로 월드 발자국(X × Z 블록, 막힘) 전체를 한 번에 얻습니다. 블록 (0, 0) 이 땅의 @p origin 셀에 해당합니다.
         * @return 그 위치에 다른 키트의 땅이 있으면 false 를 반환하고 아무것도 얻지 않습니다. `initialize` 뒤에 호출합니다.
         */
        [[nodiscard]] bool claimLand( LandRegistry& land, const int2& origin );
        /** @brief 빌린 땅의 칸을 놓습니다. 빌리지 않았으면 할 일이 없습니다. 놓지 않으면 땅 칸이 다음 판까지 막혀 남는다(바인딩은 소멸로 놓이지 않는다). */
        void releaseLand();

        /**
         * @brief 가운데 청크에서 체비쇼프 거리 @p radius 안만 올라오게 합니다. 밖의 청크를 내리고, 안의 빠진 청크를 가까운 것부터 @p maxLoads 개까지 올립니다.
         * @details 블록 채우기(저장본 풀기 · 생성 훅)는 워커가 나누고, 사전에 넣기와 판 번호는 호출 스레드가 가까운 순서로 한다 — 결과는 하나씩 올린 것과 같다.
         * @return 이번에 올리거나 내린 청크 수입니다(0 이면 바뀐 것이 없다).
         */
        uint32 updateResidency( int32 centerChunkX, int32 centerChunkZ, int32 radius, int32 maxLoads );
        /**
         * @brief 가운데 청크에서 거리 @p radius 안의 빠진 청크를 모두 백그라운드 워커에 맡깁니다. 다 채워지면 그 뒤의 `updateResidency` 가 한 번에 올리고, 그때까지 `updateResidency` 는 아무것도 하지 않습니다.
         * @details 판을 열 때처럼 많은 청크를 한꺼번에 올리는 자리가 부른다(언리얼 레벨 스트리밍 · 마인크래프트의 청크 워커). 맡긴 청크가 올라오기 전의 몸은 `isAwaitingChunk` 가 멈춘다.
         *          워커는 월드를 읽지 않고 크기 · 카탈로그 판 · 생성 훅의 사본만 읽는다. 백그라운드 워커가 없거나 결정적 실행이면 이 자리에서 모두 올린다.
         * @param catalog 월드가 빌린 카탈로그의 판입니다. 일이 도는 동안 붙든다.
         */
        void requestResidency( int32 centerChunkX, int32 centerChunkZ, int32 radius, const shared_ptr<const VoxelBlockCatalog>& catalog );
        /**
         * @brief 블록 기둥 (@p x, @p z) 가 월드 안인데 그 청크가 올라오지 않았으면 true 입니다. 그 자리의 몸은 걸음을 멈춘다.
         * @details 올라오지 않은 청크는 공기로 읽혀(`getBlock`) 몸이 떨어진다. 마인크래프트도 올라오지 않은 청크의 엔티티를 움직이지 않는다. 월드 밖은 떨어지는 자리라 false 다(`isSolid`).
         */
        bool   isAwaitingChunk( int32 x, int32 z ) const { return isInside( x, 0, z ) && isChunkResident( toChunkCoord( x ), toChunkCoord( z ) ) == false; }
        uint32 getResidentChunkCount() const { return static_cast<uint32>( _mapChunk.size() ); }
        /** @brief 저장본(내린 뒤에도 남는 바뀐 청크)의 수입니다. */
        uint32 getStoredChunkCount() const { return static_cast<uint32>( _mapStoredChunk.size() ); }
        /**
         * @brief 가운데 (@p centerX, @p centerZ) 에서 청크 거리(체비쇼프)가 @p ring 인 칸만 z 오름차순 → x 오름차순으로 훑습니다(위 · 아래 줄은 전부, 가운데 줄은 양 끝). 월드 경계는 보지 않는다.
         * @details 올리기(`updateResidency`)와 청크 뷰(가까운 청크부터 다시 메싱)가 같은 순서로 도는 정본이다. @p visit 은 ( chunkX, chunkZ ) 를 받아 계속하면 true, 멈추려면 false 를 돌려준다.
         */
        template <typename TVisit>
        static void forEachRingChunk( int32 centerX, int32 centerZ, int32 ring, const TVisit& visit )
        {
            for ( int32 chunkZ = centerZ - ring; chunkZ <= centerZ + ring; ++chunkZ )
            {
                const int32 stepX = MathUtil::abs( chunkZ - centerZ ) == ring ? 1 : 2 * ring;
                for ( int32 chunkX = centerX - ring; chunkX <= centerX + ring; chunkX += stepX )
                {
                    if ( visit( chunkX, chunkZ ) == false )
                        return;
                }
            }
        }
        /**
         * @brief 저장본(바뀐 청크)의 공기가 아닌 블록마다 @p visit( 좌표, 블록 번호 ) 를 부릅니다. 청크가 올라와 있지 않아도 봅니다. 청크의 차례는 정해져 있지 않습니다.
         * @details `readState` 바로 뒤에는 읽은 월드의 바뀐 청크가 모두 저장본에 있다 — 블록에서 다시 세우는 상태(회로 칸)가 여기서 모은다.
         */
        template <typename TVisit>
        void forEachStoredBlock( const TVisit& visit ) const
        {
            constexpr int32 kLayerCount = kVoxelChunkSize * kVoxelChunkSize;
            for ( const auto& [key, listRun] : _mapStoredChunk )
            {
                const int32 baseX = toChunkX( key ) * kVoxelChunkSize;
                const int32 baseZ = toChunkZ( key ) * kVoxelChunkSize;
                int32       index = 0; // `Chunk::computeLocalIndex` 의 차례
                for ( const BlockRun& run : listRun )
                {
                    const int32 end = index + run._count;
                    for ( ; run._block != kVoxelAirBlock && index < end; ++index )
                    {
                        visit( VoxelCoord{ baseX + index % kVoxelChunkSize, index / kLayerCount, baseZ + ( index % kLayerCount ) / kVoxelChunkSize }, run._block );
                    }
                    index = end;
                }
            }
        }
        /** @brief 블록 좌표 → 그 블록이 든 청크 좌표(내림 나눗셈 — 음수도 바르다)입니다. */
        static constexpr int32 toChunkCoord( int32 blockCoord ) { return static_cast<int32>( MathUtil::floorDivide( blockCoord, kVoxelChunkSize ) ); }

        /** @brief 블록 번호를 반환합니다. 월드 밖 · 올라오지 않은 청크는 공기입니다. */
        VoxelBlockIndex    getBlock( int32 x, int32 y, int32 z ) const;
        VoxelBlockIndex    getBlock( const VoxelCoord& coord ) const { return getBlock( coord._x, coord._y, coord._z ); }
        [[nodiscard]] bool setBlock( const VoxelCoord& coord, VoxelBlockIndex block ) { return setBlock( coord._x, coord._y, coord._z, block ); }
        /**
         * @brief 기둥 (@p x, @p z) 의 @p y 부터 위로, 떨어지는 블록(`VoxelBlockDef::_bFalls`) 가운데 아래가 비거나 물인 것을 내려앉힙니다.
         * @details 블록을 바꾼 자리에서 부릅니다. 마인크래프트의 모래 · 자갈과 같고, 떨어지는 과정(낙하 개체)은 두지 않고 그 자리에서 옮깁니다.
         * @return 옮긴 블록 수입니다.
         */
        uint32 dropFallingBlocks( int32 x, int32 y, int32 z );
        /**
         * @brief 몸이 통과하지 못하는 블록이면 true 입니다. 월드 밖은 어느 쪽이든 비어 있습니다(`getBlock` 과 같은 규칙).
         * @details 가장자리를 넘은 몸은 떨어져 디렉터의 되돌림 높이에 닿는다(마인크래프트의 공허와 같다). 아래만 막으면 몸이 y = 0 의 보이지 않는 바닥에 선다.
         */
        bool isSolid( int32 x, int32 y, int32 z ) const;
        bool isInside( int32 x, int32 y, int32 z ) const;
        /** @brief 그 기둥에서 가장 높은 단단한 블록의 y 를 반환합니다. 없으면 비어 있습니다. */
        optional<int32> findTopSolidY( int32 x, int32 z ) const;

        /** @brief 올라온 청크 하나입니다. 월드 밖 · 올라오지 않았으면 nullptr 입니다. 청크를 올리거나 내리면 주소가 바뀔 수 있습니다. */
        const Chunk* findChunk( int32 chunkX, int32 chunkZ ) const;
        /**
         * @brief 청크 하나와 여덟 이웃만 든 사본을 빈 월드 @p outWorld 에 만듭니다. 메싱과 광량 계산은 이 범위만 읽으므로 사본에서 지은 메시는 원본과 같다.
         * @details 프레임을 넘겨 짓는 메싱이 씁니다. 그 사이 원본의 블록이 바뀌거나 청크가 내려가도 사본은 그대로다. 카탈로그는 빌리므로 부르는 쪽이 그 판을 함께 쥔다.
         *          블록은 베낀다(청크마다 16 KB). 블록 배열을 쓸 때 복사하는 공유 포인터로 두면 블록 쓰기마다 공유 여부를 묻는다.
         */
        void copyNeighborChunks( int32 chunkX, int32 chunkZ, VoxelWorld& outWorld ) const;

        const VoxelBlockCatalog* getCatalog() const { return _pCatalog; }
        int32                    getChunkCountX() const { return _chunkCountX; }
        int32                    getChunkCountZ() const { return _chunkCountZ; }
        int32                    getSizeX() const { return _chunkCountX * kVoxelChunkSize; }
        int32                    getSizeY() const { return kVoxelChunkHeight; }
        int32                    getSizeZ() const { return _chunkCountZ * kVoxelChunkSize; }

        /**
         * @brief 블록 id 팔레트(세이브 번호 → id)를 한 번 쓰고, 바뀐 청크(저장본 + 올라와서 바뀐 청크)마다 청크 좌표와 같은 블록이 이어지는 구간(팔레트 번호와 길이)을 씁니다.
         *        바뀌지 않은 청크는 싣지 않는다 — 읽는 쪽이 같은 생성 훅으로 다시 만든다. 핫 리로드와 세이브에 씁니다. 청크는 좌표 순서로 써서 같은 월드면 같은 바이트다.
         *        읽으면 실린 청크가 저장본이 되고, 올라와 있던 청크는 저장본(없으면 생성 훅)으로 다시 채워 판 번호를 올립니다. 같은 청크 수로 `initialize` 한 뒤에 부릅니다.
         *        블록은 id 로 지금 카탈로그 번호에 다시 짝지어지므로 `*.voxelblocks.xml` 순서가 바뀌어도 같은 블록이 나옵니다.
         *        @return 옛 판을 올릴 수 없거나, 줄어든 월드 밖에 블록이 남은 청크가 있거나, 지금 카탈로그에 없는 블록 id 나 팔레트 밖 번호가 있거나, 바이트가 손상됐으면 false 를 반환하고 상태는 그대로 둡니다.
         */
        SW_DECLARE_STATE_IO( StateReadMode::InPlace );

    private:
        bool   isChunkInside( int32 chunkX, int32 chunkZ ) const { return chunkX >= 0 && chunkZ >= 0 && chunkX < _chunkCountX && chunkZ < _chunkCountZ; }
        Chunk* findChunkMutable( int32 chunkX, int32 chunkZ );
        /** @brief 올라온 청크에 새 판 번호를 줍니다(올라오지 않았으면 할 일이 없다). */
        void advanceChunkRevision( int32 chunkX, int32 chunkZ );
        /** @brief 청크를 올리거나 내릴 때 여덟 이웃의 판 번호를 올립니다. 이웃의 경계 면과 꼭짓점 그늘이 바뀐다. */
        void advanceNeighborRevision( int32 chunkX, int32 chunkZ );
        /** @brief 블록 @p previous 를 @p next 로 바꾸면 광량(`VoxelLight` 가 읽는 가림 · 발광)이 달라질 수 있으면 true 입니다. 카탈로그가 없으면 모른다고 보고 true 입니다. */
        bool hasLightChange( VoxelBlockIndex previous, VoxelBlockIndex next ) const;
        /** @brief `updateResidency` 의 인자 묶음입니다 — 같은 묶음으로 다 올렸는지를 `_lastFullTarget` 이 든다. */
        struct ResidencyTarget
        {
            int32 _centerX{ 0 };
            int32 _centerZ{ 0 };
            int32 _radius{ 0 };

            friend bool operator==( const ResidencyTarget& lhs, const ResidencyTarget& rhs ) { return lhs._centerX == rhs._centerX && lhs._centerZ == rhs._centerZ && lhs._radius == rhs._radius; }
        };
        /**
         * @brief 올라온 청크 사전(`_mapChunk`)을 바꾸는 길은 이 셋뿐이다 — 모두 `_lastFullTarget` 을 비워 거주 계산이 다음 호출에서 다시 돈다. 사전을 직접 바꾸지 않는다.
         */
        void insertChunk( uint64 key, Chunk chunk );
        void removeChunk( uint64 key );
        void clearChunks();
        /** @brief 올릴 청크 하나입니다. 워커가 제 칸의 블록을 채우고 호출 스레드가 사전에 넣는다. */
        struct ChunkLoad
        {
            int32                   _chunkX{ 0 };
            int32                   _chunkZ{ 0 };
            vector<VoxelBlockIndex> _listBlock{};
        };
        struct ResidencyBuild; ///< `requestResidency` 가 워커에 맡긴 일. 정의는 VoxelWorld.cpp
        /** @brief 올라오지 않은 청크 가운데 채울 수 있는 것을 가까운 순서로 @p maxLoads 개까지 모읍니다. 채울 수 없는 청크가 있었으면 false 입니다. */
        [[nodiscard]] bool collectMissingChunks( const ResidencyTarget& target, int32 maxLoads, vector<ChunkLoad>& outListLoad ) const;
        /** @brief 워커가 채운 청크 가운데 @p target 안의 빠진 것을 맡긴 순서로 올리고 그 수를 돌려줍니다. 맡긴 뒤 카탈로그가 바뀌었으면 번호가 낡아 모두 버린다. */
        uint32 insertBuiltChunks( const ResidencyTarget& target );
        /** @brief 청크를 채울 저장본이나 생성 훅이 있으면 true 입니다. 둘 다 없으면 오류를 남깁니다. */
        [[nodiscard]] bool hasBlockSource( int32 chunkX, int32 chunkZ ) const;
        /** @brief 저장본이 있으면 풀고, 없으면 생성 훅으로 채웁니다. 둘 다 없으면 공기입니다(`hasBlockSource` 가 오류를 남긴다). 월드를 읽기만 하므로 청크마다 다른 스레드가 불러도 된다. */
        void fillBlocks( int32 chunkX, int32 chunkZ, vector<VoxelBlockIndex>& outListBlock ) const;
        /** @brief 올릴 청크마다 `fillBlocks` 를 워커에 나눠 부릅니다. */
        void fillLoads( vector<ChunkLoad>& inoutListLoad ) const;
        /** @brief 채운 청크를 사전에 넣고 제 판 번호와 여덟 이웃의 판 번호를 올립니다. */
        void insertLoaded( ChunkLoad&& load );
        /** @brief `makeChunkKey` 의 거꿀입니다. */
        static constexpr int32 toChunkX( uint64 key ) { return MathUtil::unpackHighInt32( key ); }
        static constexpr int32 toChunkZ( uint64 key ) { return MathUtil::unpackLowInt32( key ); }
        /**
         * @brief 청크 하나를 올립니다. 저장본이 있으면 풀고, 없으면 생성 훅으로 채웁니다. 이웃 여덟 청크의 판 번호도 올립니다(경계 면 · 꼭짓점 그늘).
         * @return 이미 올라왔으면 true. 월드 밖이거나 저장본 · 생성 훅이 둘 다 없으면 false(뒤의 것은 오류를 남긴다).
         */
        [[nodiscard]] FUNCTION( TestCallable )
        bool loadChunk( int32 chunkX, int32 chunkZ );
        /** @brief 청크 하나를 내립니다. 바뀐 청크이면 저장본에 적습니다. 올라오지 않았으면 아무것도 하지 않습니다. */
        FUNCTION( TestCallable )
        void unloadChunk( int32 chunkX, int32 chunkZ );
        FUNCTION( TestCallable )
        bool isChunkResident( int32 chunkX, int32 chunkZ ) const { return findChunk( chunkX, chunkZ ) != nullptr; }
        /** @brief 블록을 씁니다. 월드 밖이거나 청크가 올라오지 않았으면 false 를 반환합니다. 같은 값이면 판 번호를 올리지 않고 true 를 반환합니다. */
        [[nodiscard]] bool setBlock( int32 x, int32 y, int32 z, VoxelBlockIndex block );

    private:
        unordered_map<uint64, Chunk>            _mapChunk;       ///< 올라온 청크 — 키는 `makeChunkKey`
        unordered_map<uint64, vector<BlockRun>> _mapStoredChunk; ///< 바뀐 청크의 저장본(구간 압축) — 내린 뒤에도 남고 세이브에 실린다
        VoxelChunkGenerator                     _generator;
        const VoxelBlockCatalog*                _pCatalog;
        LandBinding                             _land; ///< 빌린 공유 땅이다. 없으면 단독으로 쓴다
        int32                                   _chunkCountX;
        int32                                   _chunkCountZ;
        uint32                                  _lastRevision;    ///< 마지막으로 준 청크 판 번호. 월드를 다시 열어도(`initialize`) 이어 센다 — 앞 판에서 지은 뷰가 새 청크를 같은 판으로 보지 않게
        optional<ResidencyTarget>               _lastFullTarget;  ///< 마지막 `updateResidency` 가 안을 모두 올려 둔 (가운데, 반경). 그 뒤 올림 · 내림 · 생성 훅 변경이 있으면 비운다 — 같은 인자의 다음 호출은 할 일이 없다
        unique_ptr<ResidencyBuild>              _pResidencyBuild; ///< 백그라운드에서 채우는 중인 청크. 없으면 nullptr 이다
    };
} // namespace sw
