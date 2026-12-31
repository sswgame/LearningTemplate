/**
 * @file SimulationViewSync.h
 * @brief 규칙(시뮬레이션) 슬롯 → 뷰 오브젝트 동기화입니다. 틱(워커)이 슬롯마다 보일 id 를 알리고, 틱이 끝난 뒤(게임 스레드) 바뀐 슬롯만 지우고 다시 스폰합니다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/vector.h"

#include "Engine/Base/Frame/FrameTimeBudget.h"
#include "Engine/World/Object/GameObject/GameObjectHandle.h"

namespace sw
{
    /**
     * @class SimulationViewSync
     * @brief 슬롯 번호(유닛 · 건물 · 타일 · 배치 · 청크 번호)마다 지금 보이는 규칙 id @p TID 와 뷰 오브젝트 하나를 둡니다. `TID{}` 는 "보일 것 없음" 이다.
     * @details 규칙 → 뷰 오브젝트 동기화의 정본이다. 게임마다 따로 들던 "보일 것과 스폰한 것을 견줘 바뀐 슬롯만 지우고 다시 세우는" 코드(Nile 건물 · 도로, Skirmish 유닛,
     *          하우징 배치 뷰, 복셀 청크 뷰)를 이것 하나로 모은다(감사 K-10). 언리얼 Mass Representation 이 엔티티 → 액터를, Godot `MultiplayerSpawner` 가 안정 id → 노드를
     *          맞추듯 안정 번호로 견준다. 틱(워커)에서는 `beginCollect` · `show` · `endCollect` 만, 틱 뒤에는 `respawnMissing` · `flush` 만 부른다
     *          (구조 쓰기는 틱 밖, `scheduleFlush` 계약). 단계 · 색 같은 같은 오브젝트 안의 변화는 뷰 컴포넌트가 맞추고, 여기는 오브젝트를 바꿀 때만 쌓는다.
     *          shortcut: 슬롯은 가장 큰 번호까지 빽빽한 배열이고 보이던 슬롯이 사라졌을 때만 `endCollect` 가 모두 훑는다. 번호가 수만을 넘는 쓰는 쪽(큰 복셀 월드)이 생기면 정렬된 성긴 키로 바꾼다.
     *          끝없이 자라는 안정 id(하우징 배치 id — 세이브 · 서버가 적은 값이기도 하다)는 슬롯 번호로 쓰지 않고, 쓰는 쪽이 다시 쓰는 슬롯에 짝지어 넘긴다(`HousingPlotComponent::assignViewSlots`).
     */
    template <typename TID>
    class SimulationViewSync
    {
    public:
        /** @brief 슬롯 하나입니다. */
        struct Slot
        {
            TID              _shown{};  ///< 스폰했거나 스폰할 규칙 id(`TID{}` 면 없다). 틱이 쓴다
            GameObjectHandle _object{}; ///< 틱 뒤에만 바뀐다
            uint32           _generation{ 0 };
        };

        /** @brief 틱: 이번 수집을 시작합니다. 이번에 `show` 하지 않은 슬롯은 `endCollect` 가 비운다. */
        void beginCollect()
        {
            ++_generation;
            _visitedLiveCount = 0;
        }

        /** @brief 틱: 슬롯 @p index 가 이번에 @p id 로 보여야 합니다. 지금 모습과 다르면 맞출 목록에 쌓는다. */
        void show( size_t index, const TID& id )
        {
            if ( _listSlot.size() <= index )
                _listSlot.resize( index + 1 );
            Slot&      slot     = _listSlot[index];
            const bool bWasLive = ( slot._shown == TID{} ) == false;
            const bool bWasSeen = bWasLive && slot._generation == _generation;
            const bool bIsLive  = ( id == TID{} ) == false;
            slot._generation    = _generation;
            if ( bWasSeen && bIsLive == false )
                --_visitedLiveCount;
            else if ( bWasSeen == false && bIsLive )
                ++_visitedLiveCount;
            if ( bWasLive && bIsLive == false )
                --_liveCount;
            else if ( bWasLive == false && bIsLive )
                ++_liveCount;
            if ( slot._shown == id )
                return;
            slot._shown = id;
            _listPending.push_back( index );
        }

        /** @brief 틱: 이번 수집에서 보이지 않은 슬롯(죽음 · 안개 · 허물림)을 비웁니다. 모든 슬롯을 매번 `show` 하는 쓰는 쪽은 부르지 않아도 된다. */
        void endCollect()
        {
            if ( _liveCount == _visitedLiveCount )
                return; // 보이던 슬롯이 모두 이번에 다시 보였다 — 비울 것이 없어 훑지 않는다
            for ( size_t index = 0; index < _listSlot.size(); ++index )
            {
                Slot& slot = _listSlot[index];
                if ( slot._generation == _generation || slot._shown == TID{} )
                    continue;
                slot._shown = TID{};
                _listPending.push_back( index );
            }
            _liveCount = _visitedLiveCount;
        }

        /**
         * @brief 틱 뒤(게임 스레드): 보일 id 가 있는데 오브젝트가 없는 슬롯(스폰이 실패했거나 다른 쪽이 지웠다)을 다시 세울 목록에 쌓습니다.
         * @details @p manager 는 `GameObjectManager` 다(`destroyAll` 과 같은 까닭으로 템플릿). 매 프레임 부르지 않고 쓰는 쪽이 다시 맞출 때만 부른다.
         */
        template <typename TManager>
        void respawnMissing( const TManager& manager )
        {
            for ( size_t index = 0; index < _listSlot.size(); ++index )
            {
                const Slot& slot = _listSlot[index];
                if ( ( slot._shown == TID{} ) == false && manager.resolveGameObject( slot._object ) == nullptr )
                    _listPending.push_back( index );
            }
        }

        /**
         * @brief 틱 뒤(게임 스레드): 바뀐 슬롯마다 옛 오브젝트를 @p destroy( GameObjectHandle& ) 로 지우고, 보일 id 가 있으면 @p spawn( index, id ) 가 낸 핸들을 둡니다.
         * @details 스폰은 @p budget 이 닳을 때까지만 하고 남은 슬롯은 빈 채로 다음 `flush` 를 기다린다(언리얼 Mass Representation 의 프레임당 액터 스폰 상한). 지우기는 늘 이번에 다 한다 — 사라진 규칙의 모습이 남지 않는다.
         *          새로 채운 예산이면 하나는 늘 세운다. 뷰는 `GameModeViewComponent::getSpawnBudget` 을 넘긴다.
         *          같은 슬롯이 두 번 쌓였어도(플러시 전에 틱이 여럿) 지우고 다시 스폰하므로 오브젝트는 하나다.
         * @return 다 맞췄으면 true. 세우지 못한 슬롯이 남았으면 false — 다음 프레임에 다시 부른다.
         */
        template <typename TDestroy, typename TSpawn SW_REQUIRES( std::is_invocable_v<TDestroy&, GameObjectHandle&> )>
        bool flush( FrameTimeBudget& budget, TDestroy&& destroy, TSpawn&& spawn )
        {
            size_t waitingCount = 0;
            for ( const size_t index : _listPending )
            {
                Slot& slot = _listSlot[index];
                destroy( slot._object );
                if ( slot._shown == TID{} )
                    continue;
                if ( budget.isExhausted() )
                {
                    _listPending[waitingCount++] = index; // 이미 지나온 칸에만 쓴다
                    continue;
                }
                budget.start();
                slot._object = spawn( index, slot._shown );
            }
            _listPending.resize( waitingCount );
            return waitingCount == 0;
        }
        /** @brief 지우기가 @p manager(`GameObjectManager`)의 `destroyGameObject` 뿐인 쓰는 쪽의 `flush` 입니다. 지운 슬롯의 핸들은 비운다. */
        template <typename TManager, typename TSpawn SW_REQUIRES( std::is_invocable_v<TManager&, GameObjectHandle&> == false )>
        bool flush( FrameTimeBudget& budget, TManager& manager, TSpawn&& spawn )
        {
            return flush(
                budget, [&manager]( GameObjectHandle& inoutHandle )
            {
                manager.destroyGameObject( inoutHandle );
                inoutHandle = GameObjectHandle{};
            }, spawn );
        }

        /** @brief 뷰 오브젝트를 모두 정리한 뒤(핸들이 이미 무효) 슬롯과 쌓인 목록을 비웁니다. 다음 수집이 보일 것을 모두 다시 쌓는다. */
        void clear()
        {
            _listSlot.clear();
            _listPending.clear();
            _liveCount        = 0;
            _visitedLiveCount = 0;
        }

        /**
         * @brief 틱 뒤(게임 스레드): 슬롯의 뷰 오브젝트를 모두 지우고 `clear` 합니다(플레이 끝 · 다시 세울 때).
         * @details @p manager 는 `GameObjectManager` 다. 형을 템플릿 인자로 받는 까닭은 이 헤더가 매니저 헤더를 끌어오지 않게 하려는 것이다(부르는 .cpp 는 이미 포함한다).
         */
        template <typename TManager>
        void destroyAll( TManager& manager )
        {
            for ( const Slot& slot : _listSlot )
            {
                manager.destroyGameObject( slot._object );
            }
            clear();
        }

        const vector<Slot>& getSlots() const { return _listSlot; }

    private:
        vector<Slot>   _listSlot;
        vector<size_t> _listPending; ///< 틱 뒤에 맞출 슬롯(틱이 쌓는다)
        uint32         _generation{ 0 };
        uint32         _liveCount{ 0 };        ///< 보일 id 가 있는 슬롯 수(`_shown` 이 `TID{}` 가 아닌 것)
        uint32         _visitedLiveCount{ 0 }; ///< 그 가운데 이번 수집에서 `show` 한 슬롯 수. 둘이 같으면 `endCollect` 가 비울 슬롯이 없다
    };
} // namespace sw
