/**
 * @file RetireList.h
 * @brief GPU 자원 지연 해제(프레임 은퇴)의 목록입니다. 항목을 은퇴 키(GPU 펜스 값 · 렌더 스레드 프레임 수 · draw 스냅샷 번호)와 함께 들고 있다가, 기준값이 그 키에 닿으면 넣은 순서대로 내줍니다.
 * @details 언리얼 RHI 의 지연 삭제(펜스 · 프레임이 지난 뒤 자원을 놓는 줄), Godot `RenderingDevice` 의 프레임별 dispose 목록 자리다. 렌더 층 밖의 `SpanAllocator` 도 써서
 *          Core 에 둔다. 쓰는 곳은 모두 "기준값에 닿으면 놓는다" 는 은퇴 규칙이다:
 *          `RHIReleaseQueue`(GPU 펜스), `IRHIDevice` 의 미룬 핸들(렌더 스레드가 끝낸 프레임 수), 에디터 draw 해제 큐(UI 스냅샷 번호), `SpanAllocator` 의 미룬 구간 반납(GPU 펜스).
 */
#pragma once
#include "Core/Algorithm/ContainerUtil.h"
#include "Core/Base/StdHeaders.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Concurrency/mutex.h"
#include "Core/Container/vector.h"

namespace sw
{
    /**
     * @class RetireList
     * @brief 은퇴 목록입니다. "키 <= 기준값" 인 항목을 넣은 순서를 지켜 꺼냅니다.
     * @details 잠금은 갖지 않는다. 쓰는 쪽이 자기 잠금(스핀락 · 뮤텍스) 아래에서 부르고, 꺼낸 항목의 실행(해제 콜백 · 디바이스로 넘기기)은 잠금 밖에서 한다.
     *          잠금 안에서 할당하지 않으려면 `extractReadyReserving` 을 쓴다. 키의 뜻(어느 프레임 · 펜스 · 스냅샷부터 안전한가)은 쓰는 쪽이 정한다.
     * @code
     *     _list.push( releaseDelegate, currentFrame + latency );
     *     _list.takeReady( currentFrame, listReady ); // 잠금 아래
     * @endcode
     */
    template <typename TItem>
    class RetireList
    {
    public:
        /**
         * @brief @p item 을 키 @p readyKey 와 함께 넣습니다. 기준값이 @p readyKey 이상이 되면 꺼낼 수 있습니다.
         * @details 넣고 꺼낼 때 항목을 옮긴다(복사하지 않는다) — 항목은 대개 해제 델리게이트라, 캡처가 인라인 버퍼를 넘으면 복사마다 힙을 잡는다.
         */
        void push( TItem item, uint64 readyKey ) { _listEntry.push_back( Entry{ std::move( item ), readyKey } ); }

        /** @brief 기준값 @p threshold 에서 꺼낼 수 있는 항목 수입니다. */
        size_t countReady( uint64 threshold ) const
        {
            return static_cast<size_t>( ContainerUtil::countIf( _listEntry, [threshold]( const Entry& entry )
            { return entry._readyKey <= threshold; } ) );
        }

        /** @brief 키가 @p threshold 이하인 항목을 넣은 순서대로 @p outListItem 뒤에 붙이고 목록에서 뺍니다. 남는 항목의 순서도 그대로입니다. */
        void takeReady( uint64 threshold, vector<TItem>& outListItem )
        {
            // 한 번 훑으며 남는 것을 앞으로 당긴다. `std::stable_partition` 은 임시 버퍼를 힙에 잡아 잠금 아래에서 할당한다.
            size_t keptCount = 0;
            for ( size_t index = 0; index < _listEntry.size(); ++index )
            {
                Entry& entry = _listEntry[index];
                if ( entry._readyKey <= threshold )
                {
                    outListItem.push_back( std::move( entry._item ) );
                    continue;
                }
                if ( keptCount != index )
                    _listEntry[keptCount] = std::move( entry );
                ++keptCount;
            }
            _listEntry.erase( _listEntry.begin() + static_cast<ptrdiff_t>( keptCount ), _listEntry.end() );
        }

        /**
         * @brief `takeReady` 를 잠금 아래에서 할당하지 않고 합니다.
         * @details 꺼낼 개수를 먼저 세고, @p outListItem 의 용량이 모자라면 잠금을 놓고 늘린 뒤 다시 센다(그사이 항목이 늘 수 있다).
         * @param lock 이 목록을 지키는 잠금입니다. 이미 잠겨 있어야 하며, 돌아올 때도 잠겨 있습니다.
         */
        template <typename TLock>
        void extractReadyReserving( unique_lock<TLock>& lock, uint64 threshold, vector<TItem>& outListItem ) SW_REQUIRES_LOCK( lock )
        {
            for ( ;; )
            {
                const size_t neededCapacity = outListItem.size() + countReady( threshold );
                if ( neededCapacity <= outListItem.capacity() )
                    break;
                lock.unlock();
                outListItem.reserve( neededCapacity );
                lock.lock();
            }
            takeReady( threshold, outListItem );
        }

        /**
         * @brief 이 목록과 @p other 를 한 잠금 구간에서 함께 꺼냅니다. 두 출력의 용량을 먼저 모두 확보하고, 꺼내는 사이에는 잠금을 놓지 않는다.
         * @details 두 목록의 실행 순서가 뜻인 쪽(`RHIReleaseQueue` 의 통지 → 해제)이 쓴다. 목록마다 `extractReadyReserving` 을 부르면 둘째 목록의 용량을 늘리는 동안
         *          다른 스레드가 둘째 목록만 꺼내 먼저 실행할 수 있다(첫째를 이 스레드가 이미 가져간 뒤에).
         */
        template <typename TLock, typename TOtherItem>
        void extractReadyTogetherReserving( unique_lock<TLock>& lock, uint64 threshold, vector<TItem>& outListItem, RetireList<TOtherItem>& other,
                                            vector<TOtherItem>& outListOther ) SW_REQUIRES_LOCK( lock )
        {
            for ( ;; )
            {
                const size_t neededCapacity      = outListItem.size() + countReady( threshold );
                const size_t neededOtherCapacity = outListOther.size() + other.countReady( threshold );
                if ( neededCapacity <= outListItem.capacity() && neededOtherCapacity <= outListOther.capacity() )
                    break;
                lock.unlock();
                outListItem.reserve( neededCapacity );
                outListOther.reserve( neededOtherCapacity );
                lock.lock();
            }
            takeReady( threshold, outListItem );
            other.takeReady( threshold, outListOther );
        }

        /** @brief 키와 상관없이 모든 항목을 넣은 순서대로 @p outListItem 뒤에 붙이고 비웁니다(종료 · GPU 유휴 뒤 남은 해제를 모두 실행할 때). */
        void takeAll( vector<TItem>& outListItem )
        {
            for ( Entry& entry : _listEntry )
            {
                outListItem.push_back( std::move( entry._item ) );
            }
            _listEntry.clear();
        }

        /** @brief 두 목록을 맞바꿉니다(할당 없음). 잠금 아래에서 통째로 넘겨받고, 실행은 잠금 밖에서 할 때 씁니다. */
        void swap( RetireList& other ) noexcept { _listEntry.swap( other._listEntry ); }

        /** @brief 아직 꺼내지 않은 항목 수입니다. */
        size_t size() const { return _listEntry.size(); }
        /** @brief 항목이 없는지 봅니다. */
        bool isEmpty() const { return _listEntry.empty(); }

    private:
        struct Entry
        {
            TItem  _item;
            uint64 _readyKey{ 0 };
        };

        vector<Entry> _listEntry;
    };
} // namespace sw
