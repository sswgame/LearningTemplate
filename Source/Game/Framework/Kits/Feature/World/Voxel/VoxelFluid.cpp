#include "pch.h"

#include "Game/Framework/Kits/Feature/World/Voxel/VoxelFluid.h"

#include "Core/Algorithm/VectorUtil.h"

#include "Engine/Data/Serialization/Serializer/Archive.h"

#include "Game/Framework/Kits/Feature/World/Voxel/VoxelWorld.h"

namespace sw
{
    namespace
    {
        struct VoxelFluidInternal
        {
            static VoxelCoord getNeighbor( const VoxelCoord& coord, int32 faceIndex ) { return coord + VoxelCoord::getFaceOffset( static_cast<VoxelFace>( faceIndex ) ); }
            /** @brief 옆 면(위 · 아래가 아닌 면)이면 true 입니다. */
            static bool isSideFace( int32 faceIndex ) { return static_cast<VoxelFace>( faceIndex ) != VoxelFace::PositiveY && static_cast<VoxelFace>( faceIndex ) != VoxelFace::NegativeY; }

            /**
             * @brief 칸이나 옆 칸의 청크가 내려가 있으면 true 입니다.
             * @details 내려간 청크는 공기로 읽히고 쓰기를 거절한다. 그대로 계산하면 가장자리의 흐른 칸이 받침을 못 찾아 마르거나, 번지지 못한 채 잊혀 이웃이 올라와도 이어 흐르지 않는다.
             */
            static bool isAwaitingAround( const VoxelWorld& world, const VoxelCoord& coord )
            {
                if ( world.isAwaitingChunk( coord._x, coord._z ) )
                    return true;
                for ( int32 faceIndex = 0; faceIndex < kVoxelFaceCount; ++faceIndex )
                {
                    const VoxelCoord side = getNeighbor( coord, faceIndex );
                    if ( isSideFace( faceIndex ) && world.isAwaitingChunk( side._x, side._z ) )
                        return true;
                }
                return false;
            }
        };
    } // namespace

    VoxelFluid::VoxelFluid()
        : _mapLevel{}
        , _setDirty{}
        , _listStepCell{}
        , _blocks{}
        , _stepCount{ 0 }
    {
    }

    void VoxelFluid::clear()
    {
        _mapLevel.clear();
        _setDirty.clear();
        _stepCount = 0;
    }

    uint64 VoxelFluid::makeKey( const VoxelCoord& coord )
    {
        // 월드는 음이 아닌 좌표뿐이다(x · z 24 비트, y 16 비트).
        return ( static_cast<uint64>( static_cast<uint32>( coord._x ) ) << 40 ) | ( static_cast<uint64>( static_cast<uint32>( coord._z ) ) << 16 ) |
               static_cast<uint64>( static_cast<uint32>( coord._y ) );
    }

    VoxelCoord VoxelFluid::toCoord( uint64 key )
    {
        return VoxelCoord{ static_cast<int32>( key >> 40 ), static_cast<int32>( key & 0xffffu ), static_cast<int32>( ( key >> 16 ) & 0xffffffu ) };
    }

    uint8 VoxelFluid::getLevel( const VoxelCoord& coord ) const
    {
        const auto levelIt = _mapLevel.find( makeKey( coord ) );
        return levelIt != _mapLevel.end() ? levelIt->second : uint8{ 0 };
    }

    void VoxelFluid::wake( const VoxelCoord& coord )
    {
        const bool bNegative = coord._x < 0 || coord._z < 0;
        if ( bNegative || coord._y < 0 )
            return;
        _setDirty.insert( makeKey( coord ) );
    }

    void VoxelFluid::wakeAround( const VoxelCoord& coord )
    {
        wake( coord );
        for ( int32 faceIndex = 0; faceIndex < kVoxelFaceCount; ++faceIndex )
        {
            wake( VoxelFluidInternal::getNeighbor( coord, faceIndex ) );
        }
    }

    void VoxelFluid::notifyEdit( const VoxelCoord& coord )
    {
        _mapLevel.erase( makeKey( coord ) );
        wakeAround( coord );
    }

    uint32 VoxelFluid::write( VoxelWorld& world, const VoxelCoord& coord, VoxelBlockIndex block, uint8 level )
    {
        if ( world.setBlock( coord, block ) == false )
            return 0;
        if ( level == 0 )
            _mapLevel.erase( makeKey( coord ) );
        else
            _mapLevel[makeKey( coord )] = level;
        wakeAround( coord );
        return 1;
    }

    uint32 VoxelFluid::stepCell( VoxelWorld& world, const VoxelCoord& coord, bool bLavaStep )
    {
        const VoxelBlockIndex block  = world.getBlock( coord );
        const bool            bWater = block == _blocks._water;
        const bool            bLava  = _blocks._lava != kVoxelAirBlock && block == _blocks._lava;
        if ( bWater == false && bLava == false )
            return 0;
        if ( bLava )
        {
            for ( int32 faceIndex = 0; faceIndex < kVoxelFaceCount; ++faceIndex )
            {
                if ( world.getBlock( VoxelFluidInternal::getNeighbor( coord, faceIndex ) ) == _blocks._water )
                    return write( world, coord, _blocks._lavaWaterResult, 0 );
            }
            if ( bLavaStep == false )
            {
                wake( coord );
                return 0;
            }
        }
        const uint8 level = getLevel( coord );
        if ( level > 0 )
        {
            // 흐른 칸은 위의 같은 유체나 원천에 더 가까운 옆 칸이 받친다. 받침이 없으면 마른다.
            bool bSupported = world.getBlock( coord + VoxelCoord{ 0, 1, 0 } ) == block;
            for ( int32 faceIndex = 0; faceIndex < kVoxelFaceCount; ++faceIndex )
            {
                const VoxelCoord side = VoxelFluidInternal::getNeighbor( coord, faceIndex );
                if ( VoxelFluidInternal::isSideFace( faceIndex ) == false )
                    continue;
                if ( world.getBlock( side ) == block && getLevel( side ) < level )
                    bSupported = true;
            }
            if ( bSupported == false )
                return write( world, coord, kVoxelAirBlock, 0 );
        }
        const VoxelCoord below = coord + VoxelCoord::getFaceOffset( VoxelFace::NegativeY );
        if ( coord._y > 0 && world.getBlock( below ) == kVoxelAirBlock )
            return write( world, below, block, 1 );
        const uint8 reach          = bWater ? kWaterReach : kLavaReach;
        const bool  bOverSameFluid = world.getBlock( below ) == block;
        const bool  bSpreadByFall  = bOverSameFluid && level > 0; // 떨어지는 기둥은 옆으로 번지지 않는다
        if ( level >= reach || bSpreadByFall )
            return 0;
        uint32      changedCount = 0;
        const uint8 nextLevel    = static_cast<uint8>( level + 1 );
        for ( int32 faceIndex = 0; faceIndex < kVoxelFaceCount; ++faceIndex )
        {
            if ( VoxelFluidInternal::isSideFace( faceIndex ) == false )
                continue;
            const VoxelCoord      side      = VoxelFluidInternal::getNeighbor( coord, faceIndex );
            const VoxelBlockIndex sideBlock = world.getBlock( side );
            const bool            bFarther  = sideBlock == block && getLevel( side ) > nextLevel;
            if ( sideBlock == kVoxelAirBlock || bFarther )
                changedCount += write( world, side, block, nextLevel );
        }
        return changedCount;
    }

    uint32 VoxelFluid::step( VoxelWorld& world )
    {
        const bool bLavaStep = _stepCount % kLavaStepPeriod == 0;
        ++_stepCount;
        _listStepCell.clear(); // 그릇은 멤버라 걸음마다 새로 잡지 않는다
        for ( const uint64 key : _setDirty )
        {
            _listStepCell.push_back( key );
        }
        _setDirty.clear();
        uint32 changedCount = 0;
        uint32 visitedCount = 0;
        for ( const uint64 key : _listStepCell )
        {
            const VoxelCoord coord = toCoord( key );
            const bool       bHeld = visitedCount >= kMaxCellsPerStep || VoxelFluidInternal::isAwaitingAround( world, coord );
            if ( bHeld )
            {
                _setDirty.insert( key );
                continue;
            }
            ++visitedCount;
            changedCount += stepCell( world, coord, bLavaStep );
        }
        return changedCount;
    }

    void VoxelFluid::serializeState( StateIO& io )
    {
        io.header( kStateFormat );
        constexpr uint32 kEntryBytes = sizeof( uint64 ) + sizeof( uint8 );
        vector<uint64>   listKey;
        vector<uint64>   listDirty;
        if ( io.isWriting() )
        {
            for ( const auto& entry : _mapLevel )
            {
                listKey.push_back( entry.first );
            }
            VectorUtil::sort( listKey ); // 같은 상태면 같은 바이트
            for ( const uint64 key : _setDirty )
            {
                listDirty.push_back( key );
            }
        }
        uint32 count = static_cast<uint32>( listKey.size() );
        io.serializeCount( kEntryBytes, count );
        unordered_map<uint64, uint8> mapRead;
        for ( uint32 index = 0; index < count && io.isOk(); ++index )
        {
            uint64 key   = io.isWriting() ? listKey[index] : 0;
            uint8  level = io.isWriting() ? _mapLevel[key] : uint8{ 0 };
            io.value( key );
            io.value( level );
            if ( io.isReading() )
                mapRead[key] = level;
        }
        uint32 dirtyCount = static_cast<uint32>( listDirty.size() );
        io.serializeCount( sizeof( uint64 ), dirtyCount );
        set<uint64> uniqueRead;
        for ( uint32 index = 0; index < dirtyCount && io.isOk(); ++index )
        {
            uint64 key = io.isWriting() ? listDirty[index] : 0;
            io.value( key );
            if ( io.isReading() )
                uniqueRead.insert( key );
        }
        io.value( _stepCount );
        if ( io.isReading() && io.isOk() )
        {
            _mapLevel = std::move( mapRead );
            _setDirty = std::move( uniqueRead );
        }
    }
} // namespace sw
