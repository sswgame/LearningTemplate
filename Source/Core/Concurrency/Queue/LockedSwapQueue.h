/**
 * @file LockedSwapQueue.h
 * @brief 여러 스레드가 쌓고 한 스레드가 통째로 가져가는 잠금 큐입니다(명령 큐 · 완료 큐의 몸통). 상한 없는 `LockedSwapQueue` 와 용량을 든 `BoundedLockedSwapQueue` 가 있습니다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Concurrency/ScopedLock.h"
#include "Core/Concurrency/ThreadRole.h"
#include "Core/Concurrency/mutex.h"
#include "Core/Container/vector.h"

namespace sw
{
    /**
     * @class LockedSwapQueueStorage
     * @brief 두 큐가 함께 쓰는 잠금 · 목록과 가져가기입니다. 쌓기는 파생이 정합니다(상한이 있는 쪽은 쌓기마다 용량을 본다).
     * @details 가져가기(`takeAll`)는 빈 목록과 저장소를 맞바꿔 잠금을 짧게 쥔다. 가져가는 쪽이 같은 목록을 비워 다시 쓰면 두 저장소가 번갈아 돌아 프레임마다 할당하지 않는다
     *          (언리얼 렌더 명령 큐의 이중 버퍼와 같은 모양). 잠금과 목록을 한 곳에 묶어, 목록을 잠금 없이 만지는 모양을 쓸 수 없게 한다.
     * @tparam TLock 잠금 타입. 기본은 교착 검출 · 잠금 추적이 걸리는 `mutex` 이고, 잎 잠금으로만 쓰는 짧은 구간은 `SpinLock` 을 줄 수 있다.
     */
    template <typename T, typename TLock>
    class LockedSwapQueueStorage
    {
    public:
        /** @brief 쌓는 쪽 저장소를 미리 잡습니다(프레임마다 할당하지 않게). */
        void reserve( size_t count )
        {
            ScopedLock<TLock> lock{ _lock };
            _listPending.reserve( count );
        }
        /**
         * @brief 쌓인 것을 @p outList 와 맞바꿉니다. 받은 것이 있으면 true 입니다.
         * @details @p outList 에 남은 지난 묶음은 맞바꾸기 전에 비운다. 비우지 않으면 그 항목이 큐 저장소로 들어가 다음 `takeAll` 에서 다시 나온다(같은 명령을 두 번 처리).
         */
        bool takeAll( vector<T>& outList )
        {
            outList.clear();
            ScopedLock<TLock> lock{ _lock };
            outList.swap( _listPending );
            return outList.empty() == false;
        }
        bool isEmpty() const
        {
            ScopedLock<TLock> lock{ _lock };
            return _listPending.empty();
        }
        /** @brief 아직 가져가지 않은 항목 수입니다(쌓는 쪽이 끝난 일을 세며 기다릴 때 쓴다). */
        size_t getCount() const
        {
            ScopedLock<TLock> lock{ _lock };
            return _listPending.size();
        }
        void clear()
        {
            ScopedLock<TLock> lock{ _lock };
            _listPending.clear();
        }

    protected:
        /** @brief 쌓인 것 가운데 @p isSame( 쌓인 것 ) 이 참인 첫 항목을 @p item 으로 바꿨으면 true 입니다. 잠금을 쥔 채 부릅니다. */
        template <typename TMatch>
        bool assignMatching( const T& item, TMatch& isSame ) SW_REQUIRES_LOCK( _lock )
        {
            for ( T& pending : _listPending )
            {
                if ( isSame( pending ) )
                {
                    pending = item;
                    return true;
                }
            }
            return false;
        }

    protected:
        vector<T> _listPending SW_GUARDED_BY( _lock );
        mutable TLock          _lock;
    };

    /**
     * @class LockedSwapQueue
     * @brief 쌓기(`push`)는 어느 스레드에서나 하고, 가져가기(`takeAll`)는 한 스레드가 합니다. 상한이 없습니다.
     * @details 쌓는 쪽이 엔진 안(렌더 명령 · 지연 콜백 · 편집기 · OS 입력)이라 개수가 그 프레임의 일로 정해지는 큐가 쓴다. 네트워크 · 파일처럼 믿을 수 없는 쪽이 쌓으면
     *          `BoundedLockedSwapQueue` 다.
     */
    template <typename T, typename TLock = mutex>
    class LockedSwapQueue final : public LockedSwapQueueStorage<T, TLock>
    {
        using Base = LockedSwapQueueStorage<T, TLock>;

    public:
        void push( const T& item )
        {
            ScopedLock<TLock> lock{ Base::_lock };
            Base::_listPending.push_back( item );
        }
        void push( T&& item )
        {
            ScopedLock<TLock> lock{ Base::_lock };
            Base::_listPending.push_back( std::move( item ) );
        }
        /**
         * @brief 잠금 안에서 @p fill( item ) 을 부르고 쌓은 뒤 그 반환값을 돌려줍니다.
         * @details 순번처럼 큐 순서와 같아야 하는 값을 매길 때 쓴다. 잠금 밖에서 매기면 두 스레드의 순번과 큐 순서가 엇갈린다.
         */
        template <typename TFill>
        auto pushFilled( T&& item, TFill&& fill )
        {
            ScopedLock<TLock> lock{ Base::_lock };
            auto              result = fill( item );
            Base::_listPending.push_back( std::move( item ) );
            return result;
        }
        /** @brief 쌓인 것 가운데 @p isSame( 쌓인 것 ) 이 참인 첫 항목을 @p item 으로 바꾸고, 없으면 뒤에 쌓습니다(같은 대상의 갱신은 마지막 것만 남긴다). */
        template <typename TMatch>
        void pushOrAssign( const T& item, TMatch&& isSame )
        {
            ScopedLock<TLock> lock{ Base::_lock };
            if ( Base::assignMatching( item, isSame ) == false )
                Base::_listPending.push_back( item );
        }
        /** @brief 여럿을 한 번의 잠금으로 쌓습니다(복사). */
        void pushRange( const vector<T>& listItem )
        {
            ScopedLock<TLock> lock{ Base::_lock };
            Base::_listPending.insert( Base::_listPending.end(), listItem.begin(), listItem.end() );
        }
    };

    /**
     * @class BoundedLockedSwapQueue
     * @brief 용량을 든 `LockedSwapQueue` 입니다. 쌓인 것이 용량만큼이면 쌓기가 거절(false)을 돌려줍니다. 가져가면 다시 받습니다.
     * @details 네트워크 · 파일처럼 믿을 수 없는 쪽이 쌓는 큐가 쓴다. 용량 검사와 쌓기가 한 잠금 안이라 쌓는 길이 여럿이어도 형식이 상한을 지킨다.
     *          언리얼 `TCircularQueue` · `TBoundedQueue` 처럼 꽉 차면 넣기가 실패를 돌려주고 오래된 것을 밀어내지 않는다(어느 것을 버릴지는 부른 쪽이 정한다).
     */
    template <typename T, typename TLock = mutex>
    class BoundedLockedSwapQueue final : public LockedSwapQueueStorage<T, TLock>
    {
        using Base = LockedSwapQueueStorage<T, TLock>;

    public:
        /** @param capacity 한 번에 쌓아 둘 수 있는 항목 수입니다(0 보다 커야 한다). */
        explicit BoundedLockedSwapQueue( size_t capacity )
            : _capacity{ capacity }
        {
            SW_ASSERT( capacity > 0 && "a bounded queue needs room for one item" );
        }

        size_t getCapacity() const { return _capacity; }

        /** @brief 용량이 남았으면 쌓고 true, 찼으면 쌓지 않고 false 입니다. */
        [[nodiscard]] bool push( T&& item )
        {
            ScopedLock<TLock> lock{ Base::_lock };
            if ( Base::_listPending.size() >= _capacity )
                return false;
            Base::_listPending.push_back( std::move( item ) );
            return true;
        }
        [[nodiscard]] bool push( const T& item )
        {
            T copy( item );
            return push( std::move( copy ) );
        }
        /** @brief 같은 대상(@p isSame)이 쌓여 있으면 바꾸고 true 입니다(용량을 쓰지 않는다). 없으면 `push` 와 같습니다. */
        template <typename TMatch>
        [[nodiscard]] bool pushOrAssign( const T& item, TMatch&& isSame )
        {
            ScopedLock<TLock> lock{ Base::_lock };
            if ( Base::assignMatching( item, isSame ) )
                return true;
            if ( Base::_listPending.size() >= _capacity )
                return false;
            Base::_listPending.push_back( item );
            return true;
        }

    private:
        const size_t _capacity;
    };
} // namespace sw
