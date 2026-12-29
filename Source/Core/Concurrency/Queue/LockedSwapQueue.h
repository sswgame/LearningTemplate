/**
 * @file LockedSwapQueue.h
 * @brief 여러 스레드가 쌓고 한 스레드가 통째로 가져가는 잠금 큐입니다(명령 큐 · 완료 큐의 몸통). 용량 인자를 주면 상한 큐입니다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Concurrency/ThreadRole.h"
#include "Core/Concurrency/mutex.h"
#include "Core/Concurrency/scoped_lock.h"
#include "Core/Container/vector.h"

namespace sw
{
    /** @brief `LockedSwapQueue` 의 용량 인자에서 "상한 없음" 입니다. */
    inline constexpr size_t kUnboundedQueueCapacity = 0;

    /**
     * @class LockedSwapQueue
     * @brief 쌓기는 어느 스레드에서나 하고, 가져가기(`takeAll`)는 한 스레드가 합니다.
     * @details 가져가기는 빈 목록과 저장소를 맞바꿔 잠금을 짧게 쥔다. 가져가는 쪽이 같은 목록을 비워 다시 쓰면 두 저장소가 번갈아 돌아 프레임마다 할당하지 않는다
     *          (언리얼 렌더 명령 큐의 이중 버퍼와 같은 모양). 잠금과 목록을 한 곳에 묶어, 목록을 잠금 없이 만지는 모양을 쓸 수 없게 한다.
     *
     *          @p kCapacity 를 주지 않으면 상한이 없고 `push` · `pushRange` 로 쌓는다. 쌓는 쪽이 엔진 안(렌더 명령 · 지연 콜백 · 편집기 · OS 입력)이라 개수가 그 프레임의 일로
     *          정해지는 큐가 쓴다. 네트워크 · 파일처럼 믿을 수 없는 쪽이 쌓으면 @p kCapacity 를 준다: 쌓기는 `tryPush` 하나이고 용량만큼 쌓였으면 거절(false)한다.
     *          가져가면 다시 받는다. 용량 검사와 쌓기가 한 잠금 안이고 상한 큐의 `push` 는 컴파일되지 않아, 쌓는 길이 여럿이어도 형식이 상한을 지킨다.
     *          언리얼 `TCircularQueue` · `TBoundedQueue` 처럼 꽉 차면 넣기가 실패를 돌려주고 오래된 것을 밀어내지 않는다(어느 것을 버릴지는 부른 쪽이 정한다).
     * @tparam kCapacity 한 번에 쌓아 둘 수 있는 항목 수입니다.
     */
    template <typename T, size_t kCapacity = kUnboundedQueueCapacity>
    class LockedSwapQueue final
    {
    public:
        void push( const T& item )
        {
            static_assert( kCapacity == kUnboundedQueueCapacity, "상한 큐는 tryPush 로 쌓는다" );
            scoped_lock<mutex> lock{ _lock };
            _listPending.push_back( item );
        }
        void push( T&& item )
        {
            static_assert( kCapacity == kUnboundedQueueCapacity, "상한 큐는 tryPush 로 쌓는다" );
            scoped_lock<mutex> lock{ _lock };
            _listPending.push_back( std::move( item ) );
        }
        /** @brief 여럿을 한 번의 잠금으로 쌓습니다(복사). */
        void pushRange( const vector<T>& listItem )
        {
            static_assert( kCapacity == kUnboundedQueueCapacity, "상한 큐는 tryPush 로 쌓는다" );
            scoped_lock<mutex> lock{ _lock };
            _listPending.insert( _listPending.end(), listItem.begin(), listItem.end() );
        }
        /** @brief 용량이 남았으면 쌓고 true, 찼으면 쌓지 않고 false 입니다. */
        [[nodiscard]] bool tryPush( T&& item )
        {
            static_assert( kCapacity != kUnboundedQueueCapacity, "상한 없는 큐는 push 로 쌓는다" );
            scoped_lock<mutex> lock{ _lock };
            if ( _listPending.size() >= kCapacity )
                return false;
            _listPending.push_back( std::move( item ) );
            return true;
        }
        /** @brief 쌓는 쪽 저장소를 미리 잡습니다(프레임마다 할당하지 않게). */
        void reserve( size_t count )
        {
            scoped_lock<mutex> lock{ _lock };
            _listPending.reserve( count );
        }
        /**
         * @brief 쌓인 것을 @p outList 와 맞바꿉니다. 받은 것이 있으면 true 입니다.
         * @details @p outList 에 남은 지난 묶음은 맞바꾸기 전에 비운다. 비우지 않으면 그 항목이 큐 저장소로 들어가 다음 `takeAll` 에서 다시 나온다(같은 명령을 두 번 처리).
         */
        bool takeAll( vector<T>& outList )
        {
            outList.clear();
            scoped_lock<mutex> lock{ _lock };
            outList.swap( _listPending );
            return outList.empty() == false;
        }
        bool isEmpty() const
        {
            scoped_lock<mutex> lock{ _lock };
            return _listPending.empty();
        }
        void clear()
        {
            scoped_lock<mutex> lock{ _lock };
            _listPending.clear();
        }

    private:
        vector<T> _listPending SW_GUARDED_BY( _lock );
        mutable mutex          _lock;
    };
} // namespace sw
