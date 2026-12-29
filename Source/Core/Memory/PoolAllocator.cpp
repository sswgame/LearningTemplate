#include "pch.h"

#include "Core/Memory/PoolAllocator.h"

#include "Core/Base/Constants.h"
#include "Core/Concurrency/scoped_lock.h"
#include "Core/Math/MathUtil.h"
#include "Core/Memory/Memory.h"

#include <algorithm>
#include <functional>

namespace sw
{
    /** @brief 청크 머리입니다. 뒤에 빈 블록 비트맵(1 = 빔)이 오고, `_chunkHeaderSize` 부터 블록입니다. */
    struct alignas( uint64 ) PoolAllocator::Chunk
    {
        uint32 _index;     ///< 만든 순서
        uint32 _freeCount; ///< 빈 블록 수
    };

    namespace
    {
        constexpr uint32 kInitialChunkTableCapacity = 16; ///< 청크 표의 첫 칸 수. 차면 두 배로 키운다
        constexpr uint32 kBitsPerWord               = 64;
    } // namespace

    PoolAllocator::PoolAllocator( size_t blockSize, MemoryTag memoryTag, uint32 blocksPerChunk, size_t alignment )
        : _alignment{ normalizeAlignment( alignment ) }
        , _blockSize{ alignUp( blockSize == 0 ? 1 : blockSize, normalizeAlignment( alignment ) ) }
        , _chunkHeaderSize{ alignUp( sizeof( Chunk ) + ( ( blocksPerChunk + kBitsPerWord - 1 ) / kBitsPerWord ) * sizeof( uint64 ), normalizeAlignment( alignment ) ) }
        , _ppChunk{ nullptr }
        , _ppChunkByAddress{ nullptr }
        , _chunkCount{ 0 }
        , _chunkCapacity{ 0 }
        , _firstOpenChunk{ 0 }
        , _usedBlockCount{ 0 }
        , _spinLock{}
        , _blocksPerChunk{ blocksPerChunk }
        , _memoryTag{ memoryTag }
    {
        SW_ASSERT( ( _alignment & ( _alignment - 1 ) ) == 0 && "PoolAllocator: alignment must be a power of two" );
    }

    PoolAllocator::~PoolAllocator()
    {
        clear();
        sw::Memory::free( static_cast<void*>( _ppChunk ) );
        sw::Memory::free( static_cast<void*>( _ppChunkByAddress ) );
    }

    uint64* PoolAllocator::getFreeWords( Chunk* pChunk )
    {
        return reinterpret_cast<uint64*>( pChunk + 1 );
    }

    bool PoolAllocator::allocateChunk()
    {
        if ( _chunkCount == _chunkCapacity && growChunkTable() == false )
            return false;
        void* const pRaw = sw::Memory::allocateAligned( _chunkHeaderSize + ( _blockSize * _blocksPerChunk ), _alignment, _memoryTag );
        if ( pRaw == nullptr )
            return false; // 메모리 부족

        Chunk* const pChunk = static_cast<Chunk*>( pRaw );
        pChunk->_index      = _chunkCount;
        pChunk->_freeCount  = _blocksPerChunk;
        uint64* const pWord = getFreeWords( pChunk );
        for ( uint32 first = 0; first < _blocksPerChunk; first += kBitsPerWord )
        {
            const uint32 remaining      = _blocksPerChunk - first;
            pWord[first / kBitsPerWord] = remaining >= kBitsPerWord ? ~uint64{ 0 } : ( uint64{ 1 } << remaining ) - 1;
        }

        _ppChunk[_chunkCount] = pChunk;
        Chunk** const ppEnd   = _ppChunkByAddress + _chunkCount;
        Chunk** const ppAt    = std::upper_bound( _ppChunkByAddress, ppEnd, pChunk, std::less<>{} ); // 다른 블록의 포인터끼리는 `std::less` 만 순서를 보장한다
        std::move_backward( ppAt, ppEnd, ppEnd + 1 );
        *ppAt = pChunk;
        ++_chunkCount;
        return true;
    }

    bool PoolAllocator::growChunkTable()
    {
        const uint32 newCapacity = _chunkCapacity == 0 ? kInitialChunkTableCapacity : _chunkCapacity * 2u;
        Chunk**      ppGrown     = static_cast<Chunk**>( sw::Memory::allocate( sizeof( Chunk* ) * newCapacity, _memoryTag ) );
        Chunk**      ppByAddress = static_cast<Chunk**>( sw::Memory::allocate( sizeof( Chunk* ) * newCapacity, _memoryTag ) );
        if ( ppGrown == nullptr || ppByAddress == nullptr )
        {
            sw::Memory::free( static_cast<void*>( ppGrown ) );
            sw::Memory::free( static_cast<void*>( ppByAddress ) );
            return false;
        }
        sw::Memory::copy( static_cast<void*>( ppGrown ), static_cast<const void*>( _ppChunk ), sizeof( Chunk* ) * _chunkCount );
        sw::Memory::copy( static_cast<void*>( ppByAddress ), static_cast<const void*>( _ppChunkByAddress ), sizeof( Chunk* ) * _chunkCount );
        sw::Memory::free( static_cast<void*>( _ppChunk ) );
        sw::Memory::free( static_cast<void*>( _ppChunkByAddress ) );
        _ppChunk          = ppGrown;
        _ppChunkByAddress = ppByAddress;
        _chunkCapacity    = newCapacity;
        return true;
    }

    void* PoolAllocator::allocate()
    {
        const scoped_lock<spin_lock> lock{ _spinLock };

        // shortcut: 빈 블록이 있는 첫 청크를 차례로 찾는다(앞은 모두 차 있다). 청크가 수천 개가 되면 청크 비트맵으로 바꾼다.
        while ( _firstOpenChunk < _chunkCount && _ppChunk[_firstOpenChunk]->_freeCount == 0 )
        {
            ++_firstOpenChunk;
        }
        if ( _firstOpenChunk == _chunkCount && allocateChunk() == false )
            return nullptr;

        Chunk* const  pChunk = _ppChunk[_firstOpenChunk];
        uint64* const pWord  = getFreeWords( pChunk );
        uint32        word   = 0;
        while ( pWord[word] == 0 )
        {
            ++word;
        }
        const uint32 bit = MathUtil::countTrailingZeros( pWord[word] );
        pWord[word] &= pWord[word] - 1;
        --pChunk->_freeCount;
        ++_usedBlockCount;
        return reinterpret_cast<uint8*>( pChunk ) + _chunkHeaderSize + ( word * kBitsPerWord + bit ) * _blockSize;
    }

    void PoolAllocator::free( void* pBlock )
    {
        if ( pBlock == nullptr )
            return;

        const scoped_lock<spin_lock> lock{ _spinLock };

        // 청크 안이고 블록 경계에 선 주소여야 한다. 블록 가운데를 받으면 내주지 않은 블록이 빈 칸이 된다.
        uint32       blockIndex  = 0;
        Chunk* const pChunk      = findChunk( pBlock, blockIndex );
        const bool   bOwnedBlock = pChunk != nullptr;
        SW_ASSERT( bOwnedBlock && "PoolAllocator::free: Pointer is not a block start of any allocated chunk!" );
        if ( bOwnedBlock == false )
            return;

        // 두 번 반납을 받으면 사용 수가 어긋나고, 다시 내준 블록이 빈 칸이 되어 두 객체가 같은 주소를 쓴다.
        uint64&      word      = getFreeWords( pChunk )[blockIndex / kBitsPerWord];
        const uint64 mask      = uint64{ 1 } << ( blockIndex % kBitsPerWord );
        const bool   bWasInUse = ( word & mask ) == 0;
        SW_ASSERT( bWasInUse && "PoolAllocator::free: block is already free (double free)" );
        if ( bWasInUse == false )
            return;

        word |= mask;
        ++pChunk->_freeCount;
        --_usedBlockCount;
        _firstOpenChunk = MathUtil::min( _firstOpenChunk, pChunk->_index );
    }

    uint32 PoolAllocator::getBlockIndex( const void* pBlock ) const
    {
        const scoped_lock<spin_lock> lock{ _spinLock };

        uint32             blockIndex = 0;
        const Chunk* const pChunk     = findChunk( pBlock, blockIndex );
        SW_ASSERT( pChunk != nullptr && "PoolAllocator::getBlockIndex: Pointer is not a block of this pool" );
        return pChunk != nullptr ? pChunk->_index * _blocksPerChunk + blockIndex : constant::invalid_index::kUint32;
    }

#if defined( SW_DO_CHECKS )
    PoolAllocator::Usage PoolAllocator::getUsage() const
    {
        const scoped_lock<spin_lock> lock{ _spinLock };
        return Usage{ _usedBlockCount, _chunkCount * _blocksPerChunk, _blockSize };
    }
#endif

    void PoolAllocator::clear()
    {
        const scoped_lock<spin_lock> lock{ _spinLock };

        for ( uint32 index = 0; index < _chunkCount; ++index )
        {
            sw::Memory::free( _ppChunk[index] );
        }
        _chunkCount     = 0; // 표 자리는 남겨 다음 청크가 다시 쓴다
        _firstOpenChunk = 0;
        _usedBlockCount = 0;
    }

    PoolAllocator::Chunk* PoolAllocator::findChunk( const void* pBlock, uint32& outBlockIndex ) const
    {
        const uint8* const  pTarget = static_cast<const uint8*>( pBlock );
        Chunk* const* const pBegin  = _ppChunkByAddress;
        Chunk* const* const pEnd    = _ppChunkByAddress + _chunkCount;
        // 시작이 pTarget 보다 큰 첫 청크의 바로 앞 청크가 후보다
        Chunk* const* const pAfter = std::upper_bound( pBegin, pEnd, pTarget, []( const uint8* pValue, const Chunk* pChunk )
        { return std::less<>{}( pValue, reinterpret_cast<const uint8*>( pChunk ) ); } );
        if ( pAfter == pBegin )
            return nullptr;
        Chunk* const       pChunk = *( pAfter - 1 );
        const uint8* const pStart = reinterpret_cast<const uint8*>( pChunk ) + _chunkHeaderSize;
        if ( std::less<>{}( pTarget, pStart ) )
            return nullptr;
        const size_t offset = static_cast<size_t>( pTarget - pStart );
        if ( offset >= _blockSize * _blocksPerChunk || offset % _blockSize != 0 )
            return nullptr;
        outBlockIndex = static_cast<uint32>( offset / _blockSize );
        return pChunk;
    }
} // namespace sw
