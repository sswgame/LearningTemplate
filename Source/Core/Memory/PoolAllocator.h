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
    /**
     * @class PoolAllocator
     * @brief 같은 크기의 메모리 블록을 빠르게 할당 · 해제하는 풀 할당자입니다.
     * @details 청크 단위로 메모리를 확보하고, 해제된 블록은 자유 목록(free list)으로 관리합니다.
     */
    class SW_API PoolAllocator
    {
    public:
        /** @brief 블록 정렬의 하한입니다(SSE 타입을 담아도 된다). 더 큰 정렬은 생성자가 받는다. */
        static constexpr size_t kMinAlignment = 16;

        /**
         * @brief 풀을 준비합니다.
         * @param blockSize 블록 하나의 크기. 블록 정렬의 배수로 올림하며, 최소 자유 목록 노드 크기입니다.
         * @param blocksPerChunk 한 번에 OS 에서 할당받을 청크 안의 블록 수
         * @param alignment 블록 정렬(2 의 거듭제곱). `kMinAlignment` 보다 작으면 그 값이다. 청크 헤더와 기반 할당도 이 정렬로 맞춘다(`alignas( 32 )` 컴포넌트 · AVX 타입).
         * @details 늘 잠근다. 잠그지 않는 선택은 테스트만 썼고, 다툼 없는 스핀 잠금은 원자 연산 하나라 따로 둘 까닭이 없다.
         */
        PoolAllocator( size_t blockSize, uint32 blocksPerChunk = 1024, size_t alignment = kMinAlignment );
        /** @brief 소유한 청크를 모두 해제합니다. */
        ~PoolAllocator();

        /** @brief 복사를 금지합니다. */
        PoolAllocator( const PoolAllocator& ) = delete;
        /** @brief 복사 대입을 금지합니다. */
        PoolAllocator& operator=( const PoolAllocator& ) = delete;

        /** @brief 풀에서 블록 하나를 할당받습니다. 바닥났거나 메모리가 부족하면 nullptr 입니다. */
        void* allocate();

        /** @brief 블록을 풀에 돌려줍니다. nullptr 이면 무시합니다. */
        void free( void* pBlock );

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
        struct Chunk
        {
            Chunk* _pNext;
        };

        struct FreeNode
        {
            FreeNode* _pNext;
#if defined( SW_DO_CHECKS )
            /**
             * @brief 이 블록이 지금 자유 목록에 있는지 나타내는 표시입니다.
             * @details 같은 블록을 두 번 반납하면 `_pNext` 가 자기 자신을 가리켜 목록이 자기 자신으로 도는 고리가 됩니다. 그 뒤로는
             *          모든 할당이 같은 블록을 돌려주고, 서로 다른 두 객체가 같은 주소를 쓰게 됩니다. 증상은 한참 뒤 엉뚱한 곳에서
             *          터지므로, 두 번째 반납 바로 그 자리에서 멈추는 것이 큰 도움이 됩니다(check-then-set 경쟁 같은 이중 반납을 잡습니다).
             *
             *          목록을 훑으면 해제가 O(n) 이 되므로 표시 하나로 O(1) 에 확인합니다. `sizeof( FreeNode )` 가 8 에서 16 으로
             *          늘지만, 블록 크기는 어차피 16 의 배수로 올림하므로 실제 블록 크기는 달라지지 않습니다.
             */
            uint64 _freeMagic;
#endif
        };

#if defined( SW_DO_CHECKS )
        /** @brief 자유 목록에 든 블록의 표시 값입니다. 임의의 값이라 객체의 잔해와 우연히 같을 확률은 2^-64 입니다. */
        static constexpr uint64 kFreeBlockMagic = 0xF2EE'B10C'F2EE'B10Cull;
#endif

        /** @brief 정렬을 `kMinAlignment` 이상으로 올립니다. */
        static size_t normalizeAlignment( size_t alignment ) { return alignment < kMinAlignment ? kMinAlignment : alignment; }
        /** @brief @p size 를 @p alignment(2 의 거듭제곱)의 배수로 올립니다. */
        static size_t roundUp( size_t size, size_t alignment ) { return ( size + alignment - 1 ) & ~( alignment - 1 ); }
        /** @brief 청크를 하나 더 잡아 자유 목록에 붙입니다. 잠금을 잡은 채로 부릅니다. */
        void allocateChunk() SW_REQUIRES_LOCK( _spinLock );
#if defined( SW_DO_CHECKS )
        /** @brief @p pBlock 이 어느 청크의 블록 시작인지 봅니다. 청크 시작 표를 이분 탐색한다(대량 반납이 청크 수에 비례해 잠금을 쥐지 않게). */
        bool isOwnedBlockStart( const void* pBlock ) const SW_REQUIRES_LOCK( _spinLock );
        /** @brief 새 청크의 블록 시작 주소를 정렬된 표에 넣습니다. 표가 차면 두 배로 키운다. */
        void insertChunkStart( uint8* pStart ) SW_REQUIRES_LOCK( _spinLock );
#endif

    private:
        // 크기는 생성 뒤 바뀌지 않는다(const — 잠금 없이 읽는다).
        const size_t         _alignment;
        const size_t         _blockSize;
        Chunk* _pChunkList   SW_GUARDED_BY( _spinLock );
        FreeNode* _pFreeList SW_GUARDED_BY( _spinLock );
#if defined( SW_DO_CHECKS )
        /** @brief 청크마다 블록 구역의 시작 주소를 오름차순으로 둔 표입니다(`isOwnedBlockStart`). Memory 층은 Container 아래라 vector 대신 손으로 키운다. */
        uint8** _ppChunkStart  SW_GUARDED_BY( _spinLock );
        uint32 _chunkCount     SW_GUARDED_BY( _spinLock );
        uint32 _chunkCapacity  SW_GUARDED_BY( _spinLock );
        uint32 _usedBlockCount SW_GUARDED_BY( _spinLock );
#endif
        mutable SpinLock _spinLock; ///< 자유 목록 넣기 · 빼기가 포인터 교체라 스핀(청크 할당은 드물고 잠금이 그때 잠든다, 교착 검출 밖)
        const uint32     _blocksPerChunk;
    };
} // namespace sw

namespace sw
{
    /**
     * @brief 타입을 지정하는 풀 할당자 래퍼입니다.
     */
    template <typename T>
    class TypedPoolAllocator
    {
    public:
        explicit TypedPoolAllocator( uint32 blocksPerChunk = 1024 )
            : _pool{ sizeof( T ), blocksPerChunk, alignof( T ) }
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
