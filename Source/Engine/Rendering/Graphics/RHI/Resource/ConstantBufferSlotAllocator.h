/**
 * @file ConstantBufferSlotAllocator.h
 * @brief 작은 상수 버퍼(머티리얼 인스턴스)를 큰 페이지의 고정 크기 칸으로 모으는 할당기의 CPU 쪽입니다(감사 R-4).
 * @details 백엔드를 모른다 — 칸은 (페이지 번호, 오프셋, 등급)이고 부르는 쪽이 페이지 번호마다 RHI 버퍼(`createBuffer(ConstantPage)`)를 하나 갖는다.
 *          등급은 256 · 512 · 1024 · 2048 · 4096 B(256 B 는 DX12 CBV · WebGPU 동적 오프셋의 정렬이라 모든 칸이 정렬된다), 페이지 하나는 한 등급만 담는다(빈 칸 목록이 단순하다).
 *          등급보다 큰 요청은 칸이 없다 — 부르는 쪽이 전용 버퍼를 만든다. 언리얼 `FD3D12PoolAllocator` 의 크기 등급 풀 · Vulkan `FVulkanResourceHeap` 페이지와 같은 자리다.
 *          한 스레드(렌더 스레드)에서만 부른다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/IDAllocator.h"
#include "Core/Container/vector.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    /** @brief 할당한 칸 하나입니다. `_pageIndex` 가 무효면 칸이 없다(등급보다 크다). */
    struct ConstantBufferSlot
    {
        static constexpr uint32 kInvalidPage = ~uint32{ 0 };

        uint32 _pageIndex{ kInvalidPage };
        uint32 _offset{ 0 };    ///< 페이지 안 바이트 오프셋(등급 크기의 배수 — 256 B 정렬)
        uint32 _sizeBytes{ 0 }; ///< 칸 크기(등급)

        bool isValid() const { return _pageIndex != kInvalidPage; }
    };

    /**
     * @class ConstantBufferSlotAllocator
     * @brief 크기 등급별 페이지와 빈 칸 목록입니다. 파일 머리말 참고.
     */
    REFLECT( DevReflect )
    class SW_API ConstantBufferSlotAllocator
    {
    public:
        REFLECT_BODY( DevReflect );
        /** @brief 페이지 하나의 바이트입니다. */
        static constexpr uint32 kPageBytes = 64u * 1024u;
        /** @brief 가장 작은 · 큰 등급입니다(2 의 거듭제곱). */
        static constexpr uint32 kMinSlotBytes = 256u;
        static constexpr uint32 kMaxSlotBytes = 4096u;

        /**
         * @brief @p sizeBytes 를 담는 가장 작은 등급의 칸을 줍니다. 빈 칸이 없으면 새 페이지를 연다(@p outbNewPage 가 켜지고 부르는 쪽이 그 번호의 RHI 버퍼를 만든다).
         * @return 등급보다 크거나 0 이면 무효 칸입니다.
         */
        [[nodiscard]] ConstantBufferSlot allocate( uint32 sizeBytes, bool& outbNewPage );
        /**
         * @brief 칸을 돌려줍니다. 그 페이지의 칸이 모두 비면 페이지를 닫고 true 입니다(부르는 쪽이 그 번호의 RHI 버퍼를 놓는다 — 번호는 다음 새 페이지가 다시 쓴다).
         * @details 이미 빈 칸 · 등급 경계에 맞지 않는 오프셋은 단언하고 false 다. 받아 주면 빈 칸 목록에 같은 오프셋이 둘 올라 두 할당이 한 칸을 나눠 쓴다.
         */
        [[nodiscard]] bool release( const ConstantBufferSlot& slot );
        /** @brief 열린 페이지 수입니다(백엔드 할당 수 — 측정 · 테스트). */
        uint32 getOpenPageCount() const;

    private:
        /** @brief @p sizeBytes 를 담는 등급의 칸 크기입니다. 등급보다 크면 0 입니다. */
        FUNCTION( TestCallable )
        static uint32 findSlotBytes( uint32 sizeBytes );

    private:
        /** @brief 페이지 하나의 가장 많은 칸 수(가장 작은 등급)입니다. */
        static constexpr uint32 kMaxSlotsPerPage = kPageBytes / kMinSlotBytes;
        /** @brief 쓰임 비트 낱말 하나의 비트 수입니다. */
        static constexpr uint32 kBitsPerMask = sizeof( uint64 ) * 8u;

        /** @brief 페이지 하나입니다. 닫힌 페이지는 `_slotBytes` 0 이다. */
        struct Page
        {
            IDAllocator<uint32, IDPolicy::Reuse> _freeSlot;                                       ///< 빈 칸 번호(오프셋 / 등급). 낮은 번호가 먼저 나간다
            uint64                               _arrUsedMask[kMaxSlotsPerPage / kBitsPerMask]{}; ///< 칸 번호(오프셋 / 등급)마다 나가 있으면 켜진다. 두 번 돌려주기를 거른다(헤더 fan-in 상한 때문에 DynamicBitset 대신 고정 배열)
            uint32                               _slotBytes{ 0 };
            uint32                               _usedCount{ 0 };

            bool isUsed( const uint32 slotIndex ) const { return ( _arrUsedMask[slotIndex / kBitsPerMask] & ( uint64{ 1 } << ( slotIndex % kBitsPerMask ) ) ) != 0; }
            void markUsed( const uint32 slotIndex, const bool bUsed )
            {
                uint64&      word = _arrUsedMask[slotIndex / kBitsPerMask];
                const uint64 bit  = uint64{ 1 } << ( slotIndex % kBitsPerMask );
                word              = bUsed ? ( word | bit ) : ( word & ~bit );
            }
        };

        /** @brief 등급 수입니다(256 · 512 · 1024 · 2048 · 4096). */
        static constexpr uint32 kClassCount = 5;
        static_assert( ( kMinSlotBytes << ( kClassCount - 1 ) ) == kMaxSlotBytes, "kClassCount 가 최소 · 최대 등급과 다르다" );

    private:
        vector<Page> _listPage;
        /// 등급마다 "빈 칸이 있는 그 등급 페이지는 모두 이 번호 이상이다" 의 하한. 같은 등급 페이지를 매번 처음부터 훑지 않게 한다.
        uint32 _arrFreeHint[kClassCount]{};
    };
} // namespace sw
