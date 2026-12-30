/**
 * @file RewindDestroyHold.h
 * @brief 되감기가 맡아 둔 파괴 하나입니다 — 요청, 꺼 둔 컴포넌트 · 자식, 꺼 둔 뒤 흐른 시간, 넘긴 내용을 도로 거두는 일.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Base/atomic.h"
#include "Core/Container/vector.h"
#include "Core/Time/Duration.h"

#include "Engine/World/Object/Component/IDestroyHandler.h"

namespace sw
{
    class Component;
    class GameObject;
    class GameObjectManager;
    class ObjectRemovalKey;

    /**
     * @class RewindDestroyHold
     * @brief 파괴를 맡아 꺼 둔 오브젝트의 상태입니다. 꺼 둔 채인지(`RewindComponent::_bRetired`)는 저장하는 칸이라 컴포넌트가 가진다.
     * @details `request` · `isRequested` 는 병렬 틱에서 불려도 됩니다. 나머지는 게임 스레드입니다.
     */
    class RewindDestroyHold
    {
    public:
        /** @brief 파괴를 맡았습니다. 다음 틱 뒤에 `takeRequest` 로 받아 꺼 둡니다. */
        void request() { _bRequested.store( true, std::memory_order_release ); }
        bool isRequested() const { return _bRequested.load( std::memory_order_acquire ); }
        /** @brief 요청이 있었으면 지우고 true 입니다. */
        [[nodiscard]] bool takeRequest() { return _bRequested.exchange( false, std::memory_order_acq_rel ); }
        /** @brief 맡은 파괴가 내용을 넘긴 것이면 도로 거두는 일을 쥡니다. */
        void setUndo( DestroyUndo undo ) { _undo = std::move( undo ); }

        /** @brief @p recorder 와 시계를 뺀 주인의 컴포넌트와 자식 오브젝트를 끕니다(파괴된 것처럼 보이게). 흐른 시간은 0 부터 잽니다. */
        void switchOff( const Component& recorder );
        /** @brief `switchOff` 가 끈 것을 다시 켭니다. */
        void switchOn( const GameObject& object, GameObjectManager& manager );

        /** @brief 앞으로 흐른 시간을 더하고 꺼 둔 뒤 흐른 시간을 돌려줍니다. */
        Duration advance( Duration delta );
        /** @brief 거슬러 갈 시간 @p inoutRewound 로 꺼 둔 시간을 되감고 쓴 만큼 뺍니다. 파괴한 순간까지 왔으면 true 입니다. */
        [[nodiscard]] bool rewind( Duration& inoutRewound );

        /**
         * @brief 넘긴 내용을 도로 거둘 수 있는지 묻습니다. 넘긴 것이 없으면 `Undone` 입니다.
         * @details `NotYet` 이면 되돌리는 일을 쥔 채 기다립니다(`isWaiting`). 그 밖의 답이면 놓습니다.
         */
        [[nodiscard]] DestroyUndoResult askUndo( GameObjectManager& manager, const ObjectRemovalKey& key );
        /** @brief 되돌림이 `NotYet` 이라 기다리는 중이면 true 입니다 — 되감기가 멎는 프레임에 한 번 더 묻습니다. */
        bool isWaiting() const { return _bWaiting; }
        void stopWaiting() { _bWaiting = false; }

        /** @brief 요청 · 흐른 시간 · 되돌리는 일을 비웁니다. 꺼 둔 목록은 남깁니다(기록을 비워도 껐던 것은 `switchOn` 이 켠다). */
        void clear();

    private:
        vector<uint64> _listComponentID{};   ///< 끈 컴포넌트
        vector<uint64> _listChildID{};       ///< 끈 자식 오브젝트
        DestroyUndo    _undo{};              ///< 넘긴 내용을 도로 거두는 일(없으면 묶이지 않았다)
        Duration       _elapsed{};           ///< 꺼 둔 뒤 앞으로 흐른 시간
        atomic<bool>   _bRequested{ false }; ///< 틱 뒤 작업 · 틱 밖이 세우고 병렬 틱의 `isDestroyed` 가 읽어 원자값이다
        bool           _bWaiting{ false };
    };
} // namespace sw
