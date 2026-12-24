#include "pch.h"

#include "Game/Framework/Kits/Feature/World/Voxel/VoxelHotbar.h"

#include "Core/Math/MathUtil.h"

#include "Engine/Data/Serialization/Serializer/Archive.h"

#include "Foundation/Reflection/TypeFqn.h"

namespace sw
{
    VoxelHotbar::VoxelHotbar()
        : _bar{}
        , _arrCount{}
        , _pCatalog{ nullptr }
    {
    }

    void VoxelHotbar::initialize( const VoxelBlockCatalog& catalog )
    {
        *this     = VoxelHotbar{};
        _pCatalog = &catalog;
    }

    void VoxelHotbar::serializeState( StateIO& io )
    {
        io.header( kStateFormat );
        if ( io.isReading() && io.check( _pCatalog != nullptr ) == false )
            return;
        io.reflected( *this ); // 고른 칸(아래 경계는 `PROPERTY( Min )`). 칸은 손 본문이다
        for ( int32 index = 0; index < kSlotCount; ++index )
        {
            // 세이브에는 번호가 아니라 id 를 적는다(`VoxelWorld` 팔레트와 같은 까닭 — 마인크래프트 인벤토리도 아이템 이름을 적는다).
            hashed_string blockID = _bar.getEntry( index )._entryID;
            int32&        count   = _arrCount[index];
            io.value( blockID );
            io.value( count );
            if ( io.isReading() )
            {
                const bool bKnown = blockID.empty() || _pCatalog->findBlockIndex( blockID ).has_value();
                if ( io.check( bKnown ) == false ) // 지금 카탈로그에 없는 블록은 비우지 않고 거절한다
                    return;
                io.check( blockID.empty() == false || count == 0 ); // 블록 없이 개수만 있는 칸은 손상이다
                (void)_bar.assign( index, QuickSlotEntry{ QuickSlotKind::Item, blockID } );
            }
            io.check( 0 <= count && count <= kMaxStack );
        }
        io.check( _selectedIndex < kSlotCount );
    }

    int32 VoxelHotbar::addBlock( VoxelBlockIndex block, int32 count )
    {
        if ( block == kVoxelAirBlock || count <= 0 )
            return 0;
        const hashed_string blockID = findBlockID( block );
        if ( blockID.empty() )
            return count;
        int32 remaining = count;
        for ( int32 index = 0; index < kSlotCount && remaining > 0; ++index )
        {
            if ( _arrCount[index] == 0 || _bar.getEntry( index )._entryID != blockID )
                continue;
            const int32 moved = MathUtil::min( remaining, kMaxStack - _arrCount[index] );
            _arrCount[index] += moved;
            remaining -= moved;
        }
        for ( int32 index = 0; index < kSlotCount && remaining > 0; ++index )
        {
            if ( _arrCount[index] != 0 )
                continue;
            const int32 moved = MathUtil::min( remaining, kMaxStack );
            (void)_bar.assign( index, QuickSlotEntry{ QuickSlotKind::Item, blockID } );
            _arrCount[index] = moved;
            remaining -= moved;
        }
        return remaining;
    }

    bool VoxelHotbar::consumeSelected( VoxelBlockIndex& outBlock )
    {
        const VoxelHotbarSlot slot = getSelectedSlot();
        if ( slot.isEmpty() )
            return false;
        outBlock = slot._block;
        if ( --_arrCount[_selectedIndex] == 0 )
            (void)_bar.assign( _selectedIndex, QuickSlotEntry{} );
        return true;
    }

    void VoxelHotbar::select( int32 slotIndex )
    {
        _selectedIndex = MathUtil::clamp( slotIndex, 0, kSlotCount - 1 );
    }

    void VoxelHotbar::selectRelative( int32 offset )
    {
        _selectedIndex = MathUtil::wrapIndex( _selectedIndex + offset, kSlotCount );
    }

    VoxelHotbarSlot VoxelHotbar::getSlot( int32 slotIndex ) const
    {
        const int32          index = MathUtil::clamp( slotIndex, 0, kSlotCount - 1 );
        const QuickSlotEntry entry = _bar.getEntry( index );
        if ( entry.isEmpty() || _pCatalog == nullptr )
            return VoxelHotbarSlot{};
        const optional<VoxelBlockIndex> block = _pCatalog->findBlockIndex( entry._entryID );
        if ( block.has_value() == false )
            return VoxelHotbarSlot{};
        return VoxelHotbarSlot{ *block, _arrCount[index] };
    }

    int32 VoxelHotbar::countBlock( VoxelBlockIndex block ) const
    {
        const hashed_string blockID = findBlockID( block );
        if ( blockID.empty() )
            return 0;
        int32 count = 0;
        for ( int32 index = 0; index < kSlotCount; ++index )
        {
            if ( _bar.getEntry( index )._entryID == blockID )
                count += _arrCount[index];
        }
        return count;
    }

    hashed_string VoxelHotbar::findBlockID( VoxelBlockIndex block ) const
    {
        const VoxelBlockDef* const pBlock = _pCatalog != nullptr ? _pCatalog->findBlock( block ) : nullptr;
        return pBlock != nullptr ? pBlock->_id : hashed_string{};
    }
} // namespace sw
