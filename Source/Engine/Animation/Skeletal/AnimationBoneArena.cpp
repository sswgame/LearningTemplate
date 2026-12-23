#include "pch.h"

#include "Engine/Animation/Skeletal/AnimationBoneArena.h"

#include "Core/Concurrency/ScopedLock.h"
#include "Core/Log/FatalFormat.h"
#include "Core/Math/MathUtil.h"
#include "Core/Memory/PoolAllocator.h"

namespace sw
{
    static_assert( alignof( float4x4 ) <= AnimationBoneArena::kAlignment, "블록 정렬이 float4x4 정렬보다 작습니다" );

    AnimationBoneArena::AnimationBoneArena()
        : _mutex{}
        , _listSizeClass{}
    {
    }

    AnimationBoneArena::~AnimationBoneArena() = default;

    PoolAllocator& AnimationBoneArena::getOrCreatePool( size_t byteSize )
    {
        const size_t      blockBytes = MathUtil::align( byteSize, kAlignment );
        ScopedLock<mutex> lock{ _mutex };
        for ( SizeClass& sizeClass : _listSizeClass )
        {
            if ( sizeClass._blockBytes == blockBytes )
                return *sizeClass._pPool;
        }
        const uint32 blocksPerPage = MathUtil::max( static_cast<uint32>( kPageBytes / blockBytes ), kMinBlocksPerPage );
        _listSizeClass.push_back( SizeClass{ blockBytes, sw::make_unique<PoolAllocator>( blockBytes, blocksPerPage, kAlignment ) } );
        return *_listSizeClass.back()._pPool;
    }

    void* AnimationBoneArena::allocate( size_t byteSize )
    {
        void* pBlock = getOrCreatePool( byteSize ).allocate();
        if ( pBlock == nullptr )
            reportFatalError( "AnimationBoneArena: out of memory (%# bytes)", byteSize );
        return pBlock;
    }

    void AnimationBoneArena::free( void* pBlock, size_t byteSize )
    {
        getOrCreatePool( byteSize ).free( pBlock );
    }

    AnimationBoneBlock::AnimationBoneBlock( const shared_ptr<AnimationBoneArena>& pArena, size_t byteSize )
        : _pArena{ pArena }
        , _pData{ nullptr }
        , _byteSize{ byteSize }
    {
        if ( byteSize == 0 )
            return;
        void* pData = _pArena != nullptr ? _pArena->allocate( byteSize ) : Memory::allocateAligned( byteSize, AnimationBoneArena::kAlignment );
        if ( pData == nullptr )
            reportFatalError( "AnimationBoneBlock: out of memory (%# bytes)", byteSize );
        _pData = static_cast<uint8*>( pData );
    }

    void AnimationBoneBlock::swap( AnimationBoneBlock& other ) noexcept
    {
        _pArena.swap( other._pArena );
        std::swap( _pData, other._pData );
        std::swap( _byteSize, other._byteSize );
    }

    void AnimationBoneBlock::release() noexcept
    {
        if ( _pData == nullptr )
            return;
        if ( _pArena != nullptr )
            _pArena->free( _pData, _byteSize );
        else
            Memory::free( _pData );
        _pData = nullptr;
    }

    void AnimationMatrixArray::setArena( const shared_ptr<AnimationBoneArena>& pArena )
    {
        if ( _block.getArena() != pArena )
            reallocate( pArena, _count );
    }

    void AnimationMatrixArray::resize( size_t count )
    {
        if ( count * sizeof( float4x4 ) > _block.size() )
            reallocate( _block.getArena(), count );
        for ( size_t index = _count; index < count; ++index )
        {
            sw_placement_new( data() + index ) float4x4{};
        }
        _count = count;
    }

    void AnimationMatrixArray::reallocate( const shared_ptr<AnimationBoneArena>& pArena, size_t capacity )
    {
        AnimationBoneBlock block{ pArena, capacity * sizeof( float4x4 ) };
        Memory::copy( block.data(), _block.data(), _count * sizeof( float4x4 ) );
        _block.swap( block );
    }
} // namespace sw
