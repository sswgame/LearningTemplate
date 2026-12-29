/**
 * @file ComponentDataPool.h
 * @brief 컴포넌트 핫 데이터를 종류마다 연속 배열(SoA 페이지)로 두는 칸 저장소 틀입니다. 컴포넌트는 칸 번호와 페이지 포인터만 가집니다.
 */
#pragma once
#include "Core/Base/Constants.h"
#include "Core/Base/Macros.h"
#include "Core/Base/StdHeaders.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Concurrency/mutex.h"
#include "Core/Container/PagedArray.h"
#include "Core/Container/vector.h"
#include "Core/Log/Logger.h"
#include "Core/Memory/Memory.h"

#include <algorithm>
#include <functional>

namespace sw
{
    /**
     * @class ComponentDataPool
     * @brief 페이지 @p TPage 를 칸 번호로 나눠 주는 저장소입니다(트랜스폼 · 물리 바디 자세 · 명령이 같은 틀을 쓴다).
     * @details 페이지 계약. `TPage` 는 다음을 가진다:
     *          - `kSlotShift` · `kSlotCount`(= 1 << kSlotShift) · `kSlotMask` — 페이지 안 칸 수.
     *          - `using Owner = ...;` — 칸을 받는 컴포넌트 형식.
     *          - `void initializeSlot( uint32 pageIndex, Owner* pOwner )` — 받은 칸을 기본값으로(칸을 받은 호출자 스레드에서, 잠금 밖).
     *          - `void releaseSlot( uint32 pageIndex )` — 놓은 칸이 누구의 것으로도 읽히지 않게(놓는 호출자 스레드에서, 잠금 밖).
     *          - `Owner* _arrOwner[kSlotCount]` — 칸 주인. `initializeSlot` 이 채우고 `releaseSlot` 이 nullptr 로 비운다(`freeSlot` 이 두 번 놓기를 이것으로 거른다).
     *          - `static constexpr MemoryTag kMemoryTag` — 페이지 · 빈 칸 목록을 세는 용도(`Unknown` 은 컴파일 오류). 페이지는 칸을 받는 여러 쪽이 함께 쓰므로
     *            새 페이지를 부른 컴포넌트의 스레드 태그가 아니라 이 태그로 센다.
     *
     *          페이지는 한 번 만들면 옮기지도 해제하지도 않는다(저장소가 소멸할 때까지) — 컴포넌트는 자기 페이지 포인터를 들고 표 없이 찾는다.
     *          칸 받기 · 놓기는 뮤텍스 안이고(씬 로드 워커와 게임 스레드가 함께 만든다), 페이지 표는 고정 크기 + release 발행이라 `findPage` 는 잠금이 없다.
     *          칸 내용의 동기화는 쓰는 쪽(씬의 틱 · 물리 단계)이 맡는다.
     *
     *          유니티 `TransformHierarchy` · Entities 청크와 언리얼 Mass 프래그먼트 배열 자리다 — 오브젝트 모델(GameObject · 컴포넌트)은 그대로 두고
     *          프레임마다 도는 값만 종류별 배열로 옮긴다(5-3 하이브리드). 칸 번호가 컴포넌트 수명 동안 바뀌지 않아야 대기 목록 · 레지스트리가 번호만 들 수 있어
     *          씬마다가 아니라 서비스 하나에 둔다.
     */
    template <typename TPage, uint32 TMaxPageCount>
    class ComponentDataPool
    {
    public:
        using Page  = TPage;
        using Owner = typename TPage::Owner;
        static_assert( TPage::kMemoryTag != MemoryTag::Unknown, "a component data page names the memory tag of its storage (kMemoryTag)" );

        /** @brief 칸이 없음을 나타냅니다. */
        static constexpr uint32 kInvalidSlot = constant::invalid_index::kUint32;
        /** @brief 페이지 표의 칸 수입니다. 칸 상한은 이 수 × `TPage::kSlotCount` 입니다. */
        static constexpr uint32 kMaxPageCount = TMaxPageCount;

        /** @brief 페이지는 `_pageTable` 이 소멸 때 모두 해제합니다. 남은 칸 경고는 쓰는 쪽(서비스)이 자기 이름으로 낸다(`getLiveSlotCount`). */
        ComponentDataPool()
            : _pageTable{}
            , _listFreeSlot{}
            , _nextSlot{ 0 }
            , _liveSlotCount{ 0 }
            , _mutex{}
        {
        }

        ComponentDataPool( const ComponentDataPool& )            = delete;
        ComponentDataPool& operator=( const ComponentDataPool& ) = delete;

        /**
         * @brief 번호가 가장 낮은 빈 칸을 받아 페이지의 기본값으로 채웁니다. 어느 스레드에서 불러도 됩니다. 파괴 · 재생성 뒤에도 살아 있는 칸이 앞 페이지에 모인다.
         * @param pOwner   칸을 쓸 컴포넌트
         * @param pOutPage 칸이 들어 있는 페이지. 컴포넌트가 들고 있다가 표 없이 찾습니다
         * @return 칸 번호
         */
        uint32 allocateSlot( Owner* pOwner, TPage*& pOutPage )
        {
            uint32 slot  = kInvalidSlot;
            TPage* pPage = nullptr;
            {
                const ScopedMemoryTag memoryScope{ TPage::kMemoryTag }; // 새 페이지는 저장소의 것이다(칸 채우기는 구간 밖 — 받은 쪽의 일)
                scoped_lock<mutex>    lock{ _mutex };
                if ( _listFreeSlot.empty() == false )
                {
                    std::pop_heap( _listFreeSlot.begin(), _listFreeSlot.end(), std::greater<>{} );
                    slot = _listFreeSlot.back();
                    _listFreeSlot.pop_back();
                }
                else
                {
                    // 닿지 않는 한계다(`kMaxPageCount`). 닿았다면 칸 없이 컴포넌트를 만들 방법이 없다 — 알리고 멈춘다.
                    if ( _nextSlot >= kMaxPageCount * TPage::kSlotCount )
                        FatalFormat::reportFatalError( "Component data store is full (%# slots). Too many components are alive.", _nextSlot );
                    slot = _nextSlot++;
                }

                // 페이지는 처음 닿을 때 만들어 release 로 발행한다. 칸 번호는 이 락을 나간 뒤에야 바깥에 알려지므로, 번호를 받은 쪽은 페이지를 본다.
                pPage = _pageTable.getOrCreate( slot >> TPage::kSlotShift );
                ++_liveSlotCount;
            }

            // 칸은 이제 이 호출자 것이다. 채우는 데 락이 필요 없다.
            pPage->initializeSlot( slot & TPage::kSlotMask, pOwner );
            pOutPage = pPage;
            return slot;
        }

        /**
         * @brief 칸을 반환합니다. 어느 스레드에서 불러도 됩니다. `kInvalidSlot` 이면 아무것도 하지 않습니다.
         * @details 이미 놓은 칸(주인이 nullptr)은 단언하고 무시한다. 받아 주면 빈 칸 힙에 같은 번호가 둘 올라 다음 두 컴포넌트가 한 칸을 나눠 쓴다.
         */
        void freeSlot( uint32 slot )
        {
            if ( slot == kInvalidSlot )
                return;
            TPage* pPage = findPage( slot );
            if ( pPage == nullptr )
                return;
            const uint32 pageIndex = slot & TPage::kSlotMask;
            const bool   bLive     = pPage->_arrOwner[pageIndex] != nullptr;
            SW_ASSERT( bLive && "ComponentDataPool::freeSlot: 이미 놓은 칸을 다시 놓는다(두 번 놓기)" );
            if ( bLive == false )
                return;
            pPage->releaseSlot( pageIndex );

            const ScopedMemoryTag memoryScope{ TPage::kMemoryTag }; // 빈 칸 목록이 자란다
            scoped_lock<mutex>    lock{ _mutex };
            _listFreeSlot.push_back( slot );
            std::push_heap( _listFreeSlot.begin(), _listFreeSlot.end(), std::greater<>{} );
            --_liveSlotCount;
        }

        /** @brief 칸이 들어 있는 페이지를 반환합니다. 잠금이 없습니다. 받은 적 없는 번호면 nullptr 일 수 있습니다. */
        TPage* findPage( uint32 slot ) const
        {
            return _pageTable.find( slot >> TPage::kSlotShift );
        }

        /** @brief 지금 쓰이는 칸 수입니다(테스트와 진단, 소멸 때 샌 칸 경고). */
        uint32 getLiveSlotCount() const
        {
            scoped_lock<mutex> lock{ _mutex };
            return _liveSlotCount;
        }

    private:
        /** @brief 페이지 표입니다(청크 하나가 페이지 하나). 한 번 발행한 페이지는 저장소가 소멸할 때까지 그 위치에 있고, 읽기는 락이 없습니다. `findPage` 가 const 이면서 페이지를 비const 로 내주므로 mutable 입니다(페이지는 이 저장소가 아니라 칸 주인이 쓴다). */
        mutable PagedArray<TPage, PagedArrayIndexed<1, kMaxPageCount>> _pageTable;
        /** @brief 반환된 칸의 최소 힙입니다. 가장 낮은 번호부터 다시 씁니다. */
        vector<uint32> _listFreeSlot SW_GUARDED_BY( _mutex );
        /** @brief 한 번도 쓰지 않은 칸의 첫 번호입니다. */
        uint32 _nextSlot SW_GUARDED_BY( _mutex );
        /** @brief 지금 쓰이는 칸 수입니다. */
        uint32 _liveSlotCount SW_GUARDED_BY( _mutex );
        /** @brief 칸 받기, 반환, 페이지 만들기를 보호합니다. */
        mutable mutex _mutex;
    };
} // namespace sw
