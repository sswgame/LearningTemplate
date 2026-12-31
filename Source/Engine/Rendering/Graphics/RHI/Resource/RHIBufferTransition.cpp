#include "pch.h"

#include "Engine/Rendering/Graphics/RHI/Resource/RHIBufferTransition.h"

#include "Core/Hash/Hash.h"
#include "Core/Math/MathUtil.h"

#include "Engine/Rendering/Graphics/RHI/Command/IRHICommandList.h"

namespace sw
{
    namespace
    {
        struct RHIBufferTransitionInternal
        {
            static constexpr size_t kMinSlotCount = 16; ///< 첫 칸 수. 버퍼 여덟까지 다시 짓지 않는다
        };
    } // namespace

    RHIBufferTransitionBatch::RHIBufferTransitionBatch( LinearAllocator& frameArena )
        : _listPending{ FrameAllocator<RHIBufferTransition>{ frameArena } }
        , _listSlot{ FrameAllocator<uint32>{ frameArena } }
    {
    }

    void RHIBufferTransitionBatch::add( RHIBufferHandle buffer, RHIBufferState state )
    {
        if ( buffer == nullptr )
            return;
        if ( ( _listPending.size() + 1 ) * 2 > _listSlot.size() )
            growSlots();
        uint32& slot = _listSlot[findSlot( buffer )];
        if ( slot != 0 )
        {
            _listPending[slot - 1]._state = state;
            return;
        }
        _listPending.push_back( RHIBufferTransition{ buffer, state } );
        slot = static_cast<uint32>( _listPending.size() );
    }

    void RHIBufferTransitionBatch::flush( IRHICommandList& commands )
    {
        if ( _listPending.empty() )
            return;
        commands.transitionBuffers( _listPending.data(), static_cast<uint32>( _listPending.size() ) );
        _listPending.clear();
        _listSlot.clear();
    }

    size_t RHIBufferTransitionBatch::findSlot( RHIBufferHandle buffer ) const
    {
        const size_t mask  = _listSlot.size() - 1;
        size_t       index = static_cast<size_t>( Hash::compute<HashAlgorithm::Local>( buffer.getPacked() ) ) & mask;
        while ( _listSlot[index] != 0 && _listPending[_listSlot[index] - 1]._buffer != buffer )
        {
            index = ( index + 1 ) & mask;
        }
        return index;
    }

    void RHIBufferTransitionBatch::growSlots()
    {
        const size_t slotCount = MathUtil::max( RHIBufferTransitionInternal::kMinSlotCount, MathUtil::roundUpToPowerOfTwo( ( _listPending.size() + 1 ) * 4 ) );
        _listSlot.assign( slotCount, 0u );
        for ( size_t index = 0; index < _listPending.size(); ++index )
        {
            _listSlot[findSlot( _listPending[index]._buffer )] = static_cast<uint32>( index + 1 );
        }
    }
} // namespace sw
