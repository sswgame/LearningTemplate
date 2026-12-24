#include "pch.h"

#include "Core/Memory/PoolAllocator.h"

#include "Core/Concurrency/ScopedLock.h"
#include "Core/Memory/Memory.h"

#include <algorithm>
#include <functional>

namespace sw
{
#if defined( SW_DO_CHECKS )
    namespace
    {
        constexpr uint32 kInitialChunkTableCapacity = 16; ///< 검사 구성 청크 시작 표의 첫 칸 수. 차면 두 배로 키운다
    } // namespace
#endif

    PoolAllocator::PoolAllocator( size_t blockSize, uint32 blocksPerChunk, size_t alignment )
        : _alignment{ normalizeAlignment( alignment ) }
        , _blockSize{ roundUp( blockSize < sizeof( FreeNode ) ? sizeof( FreeNode ) : blockSize, normalizeAlignment( alignment ) ) }
        , _pChunkList{ nullptr }
        , _pFreeList{ nullptr }
#if defined( SW_DO_CHECKS )
        , _ppChunkStart{ nullptr }
        , _chunkCount{ 0 }
        , _chunkCapacity{ 0 }
        , _usedBlockCount{ 0 }
#endif
        , _spinLock{}
        , _blocksPerChunk{ blocksPerChunk }
    {
        SW_ASSERT( ( _alignment & ( _alignment - 1 ) ) == 0 && "PoolAllocator: alignment must be a power of two" );
    }

    PoolAllocator::~PoolAllocator()
    {
        clear();
#if defined( SW_DO_CHECKS )
        sw::Memory::free( _ppChunkStart );
#endif
    }

    void PoolAllocator::allocateChunk()
    {
        const size_t chunkHeaderSize = roundUp( sizeof( Chunk ), _alignment ); // 청크 머리(다음 청크 포인터). 블록이 정렬을 지키게 정렬 배수로 올린다
        const size_t allocSize       = chunkHeaderSize + ( _blockSize * _blocksPerChunk );
        void*        pRaw            = sw::Memory::allocateAligned( allocSize, _alignment );
        if ( pRaw == nullptr )
        {
            // 메모리 부족
            return;
        }

        Chunk* pNewChunk  = static_cast<Chunk*>( pRaw );
        pNewChunk->_pNext = _pChunkList;
        _pChunkList       = pNewChunk;

        uint8* pData = reinterpret_cast<uint8*>( pNewChunk ) + chunkHeaderSize;
#if defined( SW_DO_CHECKS )
        insertChunkStart( pData );
#endif
        // 뒤에서부터 끼워야 낮은 주소부터 내준다 — 만든 순서로 훑는 쪽이 메모리를 앞으로 읽는다.
        for ( uint32 index = _blocksPerChunk; index-- > 0; )
        {
            FreeNode* pNode = reinterpret_cast<FreeNode*>( pData + ( index * _blockSize ) );
            pNode->_pNext   = _pFreeList;
#if defined( SW_DO_CHECKS )
            pNode->_freeMagic = kFreeBlockMagic;
#endif
            _pFreeList = pNode;
        }
    }

    void* PoolAllocator::allocate()
    {
        const ScopedLock<SpinLock> lock{ _spinLock };

        if ( _pFreeList == nullptr )
            allocateChunk();

        if ( _pFreeList == nullptr )
            return nullptr;

        FreeNode* pNode = _pFreeList;
        _pFreeList      = pNode->_pNext;
#if defined( SW_DO_CHECKS )
        // 내주는 순간 표시를 지운다. 남겨 두면 다음 반납이 "이미 자유 목록에 있다" 로 잘못 읽는다.
        pNode->_freeMagic = 0;
        ++_usedBlockCount;
#endif
        return pNode;
    }

    void PoolAllocator::free( void* pBlock )
    {
        if ( pBlock == nullptr )
            return;

        const ScopedLock<SpinLock> lock{ _spinLock };

#if defined( SW_DO_CHECKS )
        // 청크 안이고 블록 경계에 선 주소여야 한다. 블록 가운데를 넣으면 자유 목록이 두 블록에 걸친 노드를 내준다.
        const bool bOwnedBlock = isOwnedBlockStart( pBlock );
        SW_ASSERT( bOwnedBlock && "PoolAllocator::free: Pointer is not a block start of any allocated chunk!" );
        if ( bOwnedBlock == false )
            return;

        // 이미 자유 목록에 있는 블록인가. 두 번 넣으면 `_pNext` 가 자기 자신을 가리켜 목록이 자기 자신으로 도는 고리가
        // 되고, 그 뒤 모든 할당이 같은 블록을 돌려준다. 여기서 멈추지 않으면 증상은 한참 뒤 엉뚱한 곳에서 터진다.
        if ( static_cast<const FreeNode*>( pBlock )->_freeMagic == kFreeBlockMagic )
        {
            SW_ASSERT( false && "PoolAllocator::free: block is already in the free list (double free)" );
            return;
        }
#endif

        FreeNode* pNode = static_cast<FreeNode*>( pBlock );
        pNode->_pNext   = _pFreeList;
#if defined( SW_DO_CHECKS )
        pNode->_freeMagic = kFreeBlockMagic;
        --_usedBlockCount;
#endif
        _pFreeList = pNode;
    }

#if defined( SW_DO_CHECKS )
    PoolAllocator::Usage PoolAllocator::getUsage() const
    {
        const ScopedLock<SpinLock> lock{ _spinLock };
        return Usage{ _usedBlockCount, _chunkCount * _blocksPerChunk, _blockSize };
    }
#endif

    void PoolAllocator::clear()
    {
        const ScopedLock<SpinLock> lock{ _spinLock };

        Chunk* pCurrent = _pChunkList;
        while ( pCurrent != nullptr )
        {
            Chunk* pNext = pCurrent->_pNext;
            sw::Memory::free( pCurrent );
            pCurrent = pNext;
        }

        _pChunkList = nullptr;
        _pFreeList  = nullptr;
#if defined( SW_DO_CHECKS )
        _chunkCount     = 0; // 표 자리는 남겨 다음 청크가 다시 쓴다
        _usedBlockCount = 0;
#endif
    }

#if defined( SW_DO_CHECKS )
    bool PoolAllocator::isOwnedBlockStart( const void* pBlock ) const
    {
        const uint8* const  pTarget = static_cast<const uint8*>( pBlock );
        uint8* const* const pBegin  = _ppChunkStart;
        uint8* const* const pEnd    = _ppChunkStart + _chunkCount;
        // 시작이 pTarget 보다 큰 첫 청크의 바로 앞 청크가 후보다
        uint8* const* const pAfter = std::upper_bound( pBegin, pEnd, pTarget, std::less<>{} ); // 다른 블록의 포인터끼리는 `std::less` 만 순서를 보장한다
        if ( pAfter == pBegin )
            return false;
        const uint8* const pStart  = *( pAfter - 1 );
        const size_t       offset  = static_cast<size_t>( pTarget - pStart );
        const bool         bInside = offset < _blockSize * _blocksPerChunk;
        return bInside && offset % _blockSize == 0;
    }

    void PoolAllocator::insertChunkStart( uint8* pStart )
    {
        if ( _chunkCount == _chunkCapacity )
        {
            const uint32 newCapacity = _chunkCapacity == 0 ? kInitialChunkTableCapacity : _chunkCapacity * 2u;
            uint8**      ppGrown     = static_cast<uint8**>( sw::Memory::allocate( sizeof( uint8* ) * newCapacity ) );
            SW_ASSERT( ppGrown != nullptr && "PoolAllocator: out of memory for the chunk table" );
            if ( ppGrown == nullptr )
                return; // 검사 표만 못 키웠다 - 이 청크의 반납은 단언으로 알린다
            sw::Memory::copy( ppGrown, _ppChunkStart, sizeof( uint8* ) * _chunkCount );
            sw::Memory::free( _ppChunkStart );
            _ppChunkStart  = ppGrown;
            _chunkCapacity = newCapacity;
        }
        uint8** const ppEnd = _ppChunkStart + _chunkCount;
        uint8** const ppAt  = std::upper_bound( _ppChunkStart, ppEnd, pStart, std::less<>{} );
        std::move_backward( ppAt, ppEnd, ppEnd + 1 );
        *ppAt = pStart;
        ++_chunkCount;
    }
#endif
} // namespace sw
