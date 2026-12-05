/**
 * @file LockedSwapQueue.h
 * @brief 여러 스레드가 쌓고 한 스레드가 통째로 가져가는 잠금 큐입니다(명령 큐 · 완료 큐의 몸통).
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
     * @class LockedSwapQueue
     * @brief 쌓기(`push`)는 어느 스레드에서나 하고, 가져가기(`takeAll`)는 빈 목록과 저장소를 맞바꿔 잠금을 짧게 쥡니다.
     * @details 가져가는 쪽이 같은 목록을 비워 다시 쓰면 두 저장소가 번갈아 돌아 프레임마다 할당하지 않는다(언리얼 렌더 명령 큐의 이중 버퍼와 같은 모양).
     *          잠금과 목록을 한 곳에 묶어, 목록을 잠금 없이 만지는 모양을 쓸 수 없게 한다. 쓰는 쪽마다 `mutex` 와 `vector` 를 따로 들지 않는다.
     * @tparam TLock 잠금 타입. 기본은 교착 검출 · 잠금 추적이 걸리는 `mutex` 이고, 잎 잠금으로만 쓰는 짧은 구간은 `SpinLock` 을 줄 수 있다.
     */
    template <typename T, typename TLock = mutex>
    class LockedSwapQueue
    {
    public:
        /** @brief 쌓는 쪽 저장소를 미리 잡습니다(프레임마다 할당하지 않게). */
        void reserve( size_t count )
        {
            ScopedLock<TLock> lock{ _lock };
            _listPending.reserve( count );
        }
        void push( const T& item )
        {
            ScopedLock<TLock> lock{ _lock };
            _listPending.push_back( item );
        }
        void push( T&& item )
        {
            ScopedLock<TLock> lock{ _lock };
            _listPending.push_back( std::move( item ) );
        }
        /** @brief 쌓인 것이 @p maxCount 보다 적을 때만 쌓습니다. 쌓았으면 true 입니다. 쌓는 쪽(네트워크)을 믿을 수 없는 큐가 쓴다. 개수 검사와 쌓기가 한 잠금 안이다. */
        [[nodiscard]] bool pushBounded( T&& item, size_t maxCount )
        {
            ScopedLock<TLock> lock{ _lock };
            if ( _listPending.size() >= maxCount )
                return false;
            _listPending.push_back( std::move( item ) );
            return true;
        }
        /**
         * @brief 잠금 안에서 @p fill( item ) 을 부르고 쌓은 뒤 그 반환값을 돌려줍니다.
         * @details 순번처럼 큐 순서와 같아야 하는 값을 매길 때 쓴다 — 잠금 밖에서 매기면 두 스레드의 순번과 큐 순서가 엇갈린다.
         */
        template <typename TFill>
        auto pushFilled( T&& item, TFill&& fill )
        {
            ScopedLock<TLock> lock{ _lock };
            auto              result = fill( item );
            _listPending.push_back( std::move( item ) );
            return result;
        }
        /** @brief 쌓인 것 가운데 @p isSame( 쌓인 것 ) 이 참인 첫 항목을 @p item 으로 바꾸고, 없으면 뒤에 쌓습니다(같은 대상의 갱신은 마지막 것만 남긴다). */
        template <typename TMatch>
        void pushOrAssign( const T& item, TMatch&& isSame )
        {
            ScopedLock<TLock> lock{ _lock };
            for ( T& pending : _listPending )
            {
                if ( isSame( pending ) )
                {
                    pending = item;
                    return;
                }
            }
            _listPending.push_back( item );
        }
        /** @brief 여럿을 한 번의 잠금으로 쌓습니다(복사). */
        void pushRange( const vector<T>& listItem )
        {
            ScopedLock<TLock> lock{ _lock };
            _listPending.insert( _listPending.end(), listItem.begin(), listItem.end() );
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
        void clear()
        {
            ScopedLock<TLock> lock{ _lock };
            _listPending.clear();
        }

    private:
        vector<T> _listPending SW_GUARDED_BY( _lock );
        mutable TLock          _lock;
    };
} // namespace sw
