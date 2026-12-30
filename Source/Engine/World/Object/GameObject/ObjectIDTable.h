/**
 * @file ObjectIDTable.h
 * @brief 씬 하나의 오브젝트 id → `GameObject*` 표입니다(`GameObjectManager` 가 하나 든다).
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Base/atomic.h"
#include "Core/Container/PagedArray.h"
#include "Core/Container/unordered_map.h"

#include "Engine/World/Object/GameObject/GameObject.h"

namespace sw
{
    /**
     * @class ObjectIDTable
     * @brief 오브젝트 id → `GameObject*` 표입니다. 칸은 id 의 아래 비트이고, 칸을 다른 살아 있는 오브젝트가 쓰고 있을 때만 넘침 맵에 둡니다.
     * @details 핸들 해석(`resolveComponent`)이 프레임당 오브젝트 수만큼 일어난다. 매번 `_mutex` 를 공유 잠금하고 해시 맵을 찾으면
     *          큐브 20,000 개 벤치에서 호출당 110 ns, 프레임당 2.2 ms 가 들어 잠금 없는 칸 표에 둔다.
     *          id 는 세이브 · 씬 이동 · 편집 → 플레이 복사를 넘어 같아야 해서 표가 칸 번호를 내는 `SlotHandleTable` 을 쓸 수 없다. 칸 번호를 따로 내면
     *          id → 칸 맵이 하나 더 들어 찾기가 해시가 된다. 언리얼 `FUObjectArray` 는 칸을 재사용하고 약한 포인터가 일련번호를 견주는데, 여기서는 id 가 일련번호다.
     *
     *          잠금: 고치기(`insert` · `erase` · `clear`)와 넘침까지 보는 찾기(`find`)는 매니저의 오브젝트 잠금(`State::_mutex`) 아래에서 부른다.
     *          칸만 보는 찾기(`findInSlot`)와 넘침 수(`getOverflowCount`)는 잠금 없이 어느 스레드에서나 부른다. 칸은 원자 포인터 하나(8 바이트)이고,
     *          칸 배열은 늘어나도 주소가 옮겨지지 않는 청크(`PagedArray`)라 읽는 쪽과 부딪히지 않는다. 청크는 `kMaxChunk` 개(32 MB)를 넘지 않는다.
     *
     *          id 를 그대로 칸 번호로 쓰지 않는 까닭: 칸 수를 넘는 id 가 모두 넘침 맵(잠금과 해시)으로 가서, 스폰이 잦은 게임은 몇 시간 뒤 모든 찾기가 그 길을 탄다.
     *          id 범위를 넓히면(2 단 디렉터리) 지나간 id 범위마다 청크가 남아 메모리가 스폰 수에 비례해 늘어난다.
     *          아래 비트로 고르면 칸 수만큼 떨어진 id 둘이 함께 살아 있을 때만 나중 것이 맵으로 간다(보통 비어 있다).
     *          칸의 오브젝트가 다른 id 일 수 있으므로 찾기가 오브젝트의 id 를 견준다. 다만 칸 수를 넘는 id 가 한 번도 들어오지 않았으면 칸 번호가 곧 id 라 견주지 않는다
     *          (늘 견주면 id 를 한 번 더 읽어 Release 찾기가 5.6 ns 에서 6.4 ns 로 느려졌다).
     *          테스트가 표를 직접 짓고 칸 수를 손으로 적지 않게 공개다.
     */
    class SW_API ObjectIDTable
    {
        static constexpr uint32 kChunkSize = 4096;
        static constexpr uint32 kMaxChunk  = 1024;

    public:
        /** @brief 칸 수(2^22)입니다. 이만큼 떨어진 id 둘이 함께 살아 있을 때만 나중 것이 넘침 맵으로 갑니다. */
        static constexpr uint64 kSlotCount = static_cast<uint64>( kChunkSize ) * kMaxChunk;
        static_assert( ( kSlotCount & ( kSlotCount - 1 ) ) == 0, "ObjectIDTable needs a power-of-two slot count" );

        ObjectIDTable()                                  = default;
        ObjectIDTable( const ObjectIDTable& )            = delete;
        ObjectIDTable& operator=( const ObjectIDTable& ) = delete;

        /** @brief @p pObject 를 id @p objectID 로 넣습니다. 칸이 비었거나 같은 오브젝트면 칸에, 다른 오브젝트가 쓰고 있으면 넘침 맵에 넣습니다. */
        void insert( uint64 objectID, GameObject* pObject );
        /** @brief id @p objectID 의 @p pObject 를 뺍니다. 칸에 있으면 칸을 비우고, 아니면 넘침 맵에서 뺍니다. */
        void erase( uint64 objectID, const GameObject* pObject );
        /** @brief 칸이 id @p objectID 의 오브젝트를 들고 있으면 반환합니다. 비었거나 다른 id 면 nullptr 입니다(넘침 맵은 보지 않는다). */
        GameObject* findInSlot( uint64 objectID ) const;
        /** @brief id @p objectID 의 오브젝트를 칸과 넘침 맵에서 찾습니다. 없으면 nullptr 입니다. */
        GameObject* find( uint64 objectID ) const;
        /** @brief 넘침 맵에 든 오브젝트 수입니다. 0 이면 칸에서 못 찾은 id 를 넘침 맵에서 찾지 않아도 됩니다(잠금을 잡지 않는다). */
        uint32 getOverflowCount() const { return _overflowCount.load( std::memory_order_acquire ); }
        /** @brief 모든 칸과 넘침 맵을 비웁니다. 잠금 없이 읽는 쪽이 있을 수 있어 청크는 남깁니다. */
        void clear();

    private:
        PagedArray<atomic<GameObject*>, PagedArrayIndexed<kChunkSize, kMaxChunk>> _listSlot;
        atomic<uint64>                                                            _compareFromKey{ kSlotCount }; ///< 이 값 이상의 id 를 물으면 오브젝트의 id 와 견준다. 칸 수를 넘은 id 가 들어오면 0 이 되고 `clear` 가 되돌린다
        unordered_map<uint64, GameObject*>                                        _mapOverflow;                  ///< 칸을 다른 살아 있는 오브젝트가 쓰는 id 만 둔다(보통 비어 있다). 모두 넣지 않는다 — 스폰마다 노드 할당이 붙는다
        atomic<uint32>                                                            _overflowCount{ 0 };           ///< `_mapOverflow` 의 크기다
    };

    // 핸들 해석이 프레임당 오브젝트 수만큼 부르는 길이라 부르는 TU 안에서 인라인되게 헤더에 둔다.
    inline GameObject* ObjectIDTable::findInSlot( uint64 objectID ) const
    {
        const atomic<GameObject*>* pSlot = _listSlot.find( objectID & ( kSlotCount - 1 ) );
        if ( pSlot == nullptr )
            return nullptr;
        GameObject* pObject = pSlot->load( std::memory_order_acquire );
        if ( pObject == nullptr )
            return nullptr;
        // 묻는 id 가 감긴 것이거나 감긴 id 가 들어온 적이 있을 때(`_compareFromKey` 가 0)만 오브젝트의 id 를 견준다.
        if ( objectID >= _compareFromKey.load( std::memory_order_relaxed ) && pObject->getObjectID() != objectID )
            return nullptr;
        return pObject;
    }
} // namespace sw
