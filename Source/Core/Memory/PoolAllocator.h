/**
 * @file PoolAllocator.h
 * @brief O(1) 고정 크기 블록 할당자입니다(스레드 안전).
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Concurrency/SpinLock.h"
#include "Core/Memory/Memory.h"

namespace sw
{
    inline constexpr uint32 kPoolAllocatorDefaultBlocksPerChunk = 1024;
    /**
     * @class PoolAllocator
     * @brief 같은 크기의 메모리 블록을 빠르게 할당 · 해제하는 풀 할당자입니다.
     * @details 청크 단위로 메모리를 확보하고, 빈 블록은 청크마다의 비트맵으로 관리합니다. 내주는 것은 늘 블록 번호(청크를 만든 순서 × 청크 블록 수 +
     *          청크 안 자리)가 가장 낮은 빈 블록입니다 — 지우고 다시 만들기를 거듭해도 살아 있는 객체가 앞 청크에 모인다. 반납 순서를 따르는 LIFO
     *          자유 목록은 파괴 · 재생성 뒤 이웃이 흩어진다.
     */
    class SW_API PoolAllocator
    {
    public:
        /** @brief 블록 정렬의 하한입니다(SSE 타입을 담아도 된다). 더 큰 정렬은 생성자가 받는다. */
        static constexpr size_t kMinAlignment = 16;

        /**
         * @brief 풀을 준비합니다.
         * @param blockSize 블록 하나의 크기. 블록 정렬의 배수로 올림합니다.
         * @param memoryTag 청크와 청크 표를 세는 용도입니다. 청크는 여러 호출자의 블록이 함께 드는 저장소라, 청크를 늘린 호출의 스레드 태그로 세면 먼저 부른 쪽 용도에 잡힌다
         *                  (`Memory::allocate( size, tag )` — 태그 스코프를 보지 않는다). 기본값이 없어 용도 없는 풀은 지을 수 없다.
         * @param blocksPerChunk 한 번에 OS 에서 할당받을 청크 안의 블록 수
         * @param alignment 블록 정렬(2 의 거듭제곱). `kMinAlignment` 보다 작으면 그 값이다. 청크 헤더와 기반 할당도 이 정렬로 맞춘다(`alignas( 32 )` 컴포넌트 · AVX 타입).
         * @details 늘 잠근다. 잠그지 않는 선택은 테스트만 썼고, 다툼 없는 스핀 잠금은 원자 연산 하나라 따로 둘 까닭이 없다.
         */
        PoolAllocator( size_t blockSize, MemoryTag memoryTag, uint32 blocksPerChunk = kPoolAllocatorDefaultBlocksPerChunk, size_t alignment = kMinAlignment );
        /** @brief 소유한 청크를 모두 해제합니다. */
        ~PoolAllocator();

        /** @brief 복사를 금지합니다. */
        PoolAllocator( const PoolAllocator& ) = delete;
        /** @brief 복사 대입을 금지합니다. */
        PoolAllocator& operator=( const PoolAllocator& ) = delete;

        /** @brief 번호가 가장 낮은 빈 블록을 할당받습니다. 바닥났거나 메모리가 부족하면 nullptr 입니다. */
        void* allocate();

        /** @brief 블록을 풀에 돌려줍니다. nullptr 이면 무시합니다. 이 풀의 블록이 아니거나 이미 빈 블록이면 단언하고 무시합니다. */
        void free( void* pBlock );

        /** @brief 내준 블록의 번호입니다. 같은 순서로 할당 · 반납하면 주소와 달리 실행마다 같다(틱 일괄 목록의 정렬 키). 이 풀의 블록이 아니면 단언합니다. */
        uint32 getBlockIndex( const void* pBlock ) const;

        /**
         * @brief 모든 메모리를 해제합니다.
         * @warning 내준 블록이 남아 있으면 그 포인터는 모두 무효가 됩니다. 호출하는 쪽이 책임집니다.
         */
        void clear();

#if defined( SW_DO_CHECKS )
        /** @brief 지금 블록 사용량입니다(디버그 통계). */
        struct Usage
        {
            uint32 _usedBlockCount;
            uint32 _capacityBlockCount;
            size_t _blockSize;
        };
        Usage getUsage() const;
#endif

    private:
        /** @brief 청크 머리입니다. 뒤에 빈 블록 비트맵(1 = 빔)이 오고, `_chunkHeaderSize` 부터 블록입니다. */
        struct alignas( uint64 ) Chunk
        {
            uint32 _index;     ///< 만든 순서
            uint32 _freeCount; ///< 빈 블록 수
        };

        static uint64* getFreeWords( Chunk* pChunk ) { return reinterpret_cast<uint64*>( pChunk + 1 ); }
        /** @brief 정렬을 `kMinAlignment` 이상으로 올립니다. */
        static size_t normalizeAlignment( size_t alignment ) { return alignment < kMinAlignment ? kMinAlignment : alignment; }
        /** @brief @p size 를 @p alignment(2 의 거듭제곱)의 배수로 올립니다. */
        static size_t alignUp( size_t size, size_t alignment ) { return ( size + alignment - 1 ) & ~( alignment - 1 ); }
        /** @brief 청크를 하나 더 잡아 두 표에 넣습니다. 메모리가 부족하면 false 입니다. 잠금을 잡은 채로 부릅니다. */
        bool allocateChunk() SW_REQUIRES_LOCK( _spinLock );
        /** @brief 두 청크 표를 두 배로 키웁니다. */
        bool growChunkTable() SW_REQUIRES_LOCK( _spinLock );
        /** @brief @p pBlock 이 블록 시작인 청크와 청크 안 자리입니다. 아니면 nullptr. 주소 순 표를 이분 탐색한다(대량 반납이 청크 수에 비례해 잠금을 쥐지 않게). */
        Chunk* findChunk( const void* pBlock, uint32& outBlockIndex ) const SW_REQUIRES_LOCK( _spinLock );

    private:
        // 크기는 생성 뒤 바뀌지 않는다(const — 잠금 없이 읽는다).
        const size_t _alignment;
        const size_t _blockSize;
        const size_t _chunkHeaderSize;
        /** @brief 만든 순서의 청크 표입니다. Memory 층은 Container 아래라 vector 대신 손으로 키운다. */
        Chunk** _ppChunk          SW_GUARDED_BY( _spinLock );
        Chunk** _ppChunkByAddress SW_GUARDED_BY( _spinLock ); ///< 같은 청크를 주소 순으로 둔 표
        uint32 _chunkCount        SW_GUARDED_BY( _spinLock );
        uint32 _chunkCapacity     SW_GUARDED_BY( _spinLock );
        uint32 _firstOpenChunk    SW_GUARDED_BY( _spinLock ); ///< 이 번호 앞의 청크는 모두 찼다
        uint32 _usedBlockCount    SW_GUARDED_BY( _spinLock );
        mutable SpinLock          _spinLock; ///< 비트 하나를 켜고 끄는 짧은 구간이라 스핀(청크 할당은 드물고 잠금이 그때 잠든다, 교착 검출 밖)
        const uint32              _blocksPerChunk;
        const MemoryTag           _memoryTag; ///< 청크 · 청크 표의 용도(생성자 인자)
    };

    /**
     * @brief 타입을 지정하는 풀 할당자 래퍼입니다.
     */
    template <typename T>
    class TypedPoolAllocator
    {
    public:
        /** @param memoryTag 청크를 세는 용도입니다(`PoolAllocator` 생성자와 같다). */
        explicit TypedPoolAllocator( MemoryTag memoryTag, uint32 blocksPerChunk = kPoolAllocatorDefaultBlocksPerChunk )
            : _pool{ sizeof( T ), memoryTag, blocksPerChunk, alignof( T ) }
        {
        }

        template <typename... Args>
        T* create( Args&&... args )
        {
            void* pMemory = _pool.allocate();
            if ( pMemory == nullptr )
                return nullptr;
            return sw_placement_new( pMemory ) T( std::forward<Args>( args )... );
        }

        void destroy( T* pObject )
        {
            if ( pObject )
            {
                pObject->~T();
                _pool.free( pObject );
            }
        }

        void clear()
        {
            _pool.clear();
        }

#if defined( SW_DO_CHECKS )
        PoolAllocator::Usage getUsage() const { return _pool.getUsage(); }
#endif

    private:
        PoolAllocator _pool;
    };

} // namespace sw
