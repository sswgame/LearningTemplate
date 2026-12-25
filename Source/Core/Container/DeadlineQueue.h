/**
 * @file DeadlineQueue.h
 * @brief 열쇠마다 벽시계 기한 하나를 들고, 기한이 된 열쇠를 이른 차례로 내주는 큐입니다. 틱은 기한이 된 것만 보고 열쇠 전부를 훑지 않는다.
 * @details 서비스마다 "열쇠 → 기한" 맵에 가장 이른 기한 칸이나 쓴 순서 줄을 손으로 붙여 썼다(거래 시한 · 재접속 유예 · 매칭 티켓 · 접속 상태 연장).
 *          칸 하나를 빠뜨리면 기한을 놓치거나 틱마다 전원을 다시 훑었다. 언리얼 `FTimerManager` 의 타이머 힙, Java `DelayQueue` 와 같은 자리다.
 *          - 기한을 다시 적거나 지우면 힙의 옛 줄은 남고, 꺼낼 때 순번이 달라 버린다(지연 삭제). 옛 줄이 산 줄의 두 배를 넘으면 한 번에 걷어 낸다.
 *          - 기한이 같으면 먼저 적은 열쇠가 먼저 나온다.
 *          - 벽시계는 NTP 가 계단으로 되돌릴 수 있다. `takeDue` 가 앞선 호출보다 이른 시각을 받으면 줄마다 자기 대기보다 멀리 남은 기한을 `now + 대기` 로 당긴다.
 *            두면 되돌린 시간만큼 기한이 선다. 바로 내주는 `ServicePeriodicJob::isPeriodDue` 와 달리 대기를 처음부터 다시 센다(시한이 일찍 끝나면 안 되는 자리에 쓴다).
 *          - 기한을 다른 쪽(저장소 레코드)이 판정하면 `setDeadline` 으로 적는다. 여기서 당겨도 그쪽이 아직이라고 답해 헛일이 된다.
 *          한 스레드(서비스 틱)에서만 쓴다.
 */
#pragma once
#include "Core/Algorithm/VectorUtil.h"
#include "Core/Base/Duration.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/unordered_map.h"
#include "Core/Container/vector.h"
#include "Core/Math/MathUtil.h"
#include "Core/Time/TimePoint.h"

#include <algorithm>
#include <limits>

namespace sw
{
    /**
     * @class DeadlineQueue
     * @brief 열쇠 @p TKey 마다 기한 하나입니다. 적기 · 지우기 · 꺼내기가 열쇠 수의 로그다.
     */
    template <typename TKey>
    class DeadlineQueue
    {
    public:
        static constexpr size_t kNoLimit = std::numeric_limits<size_t>::max(); ///< `takeDue` 가 기한이 된 것을 모두 꺼낸다

        DeadlineQueue()
            : _mapKeyToSequence{}
            , _listItem{}
            , _lastNow{ UnixMilliseconds::min() }
            , _nextSequence{ 0 }
        {
        }

        /** @brief 열쇠의 기한을 @p now 에서 @p wait 뒤로 적습니다. 이미 있으면 새 기한으로 바꿉니다. */
        void set( const TKey& key, UnixMilliseconds now, Duration wait )
        {
            _lastNow = MathUtil::max( _lastNow, now ); // 시계가 되돌아간 뒤에 옛 시각으로 적은 줄(늦게 온 비동기 답)도 다음 `takeDue` 가 당긴다
            pushItem( key, now + wait, wait );
        }

        /** @brief 열쇠의 기한을 다른 쪽이 정한 시각 @p deadline 으로 적습니다. 시계가 되돌아가도 당기지 않습니다(머리말). */
        void setDeadline( const TKey& key, UnixMilliseconds deadline ) { pushItem( key, deadline, kNoWait ); }

        /** @brief 열쇠의 기한을 지웁니다. 없으면 아무 일도 없습니다. */
        void erase( const TKey& key ) { _mapKeyToSequence.erase( key ); }

        bool   contains( const TKey& key ) const { return _mapKeyToSequence.find( key ) != _mapKeyToSequence.end(); }
        bool   empty() const { return _mapKeyToSequence.empty(); }
        size_t size() const { return _mapKeyToSequence.size(); }

        void clear()
        {
            _mapKeyToSequence.clear();
            _listItem.clear();
        }

        /**
         * @brief 기한이 된(`기한 <= now`) 열쇠를 이른 차례로 @p outListDue 에 덧붙이고 큐에서 뺍니다. @p maxCount 를 채우면 남은 것은 다음 호출에 나옵니다.
         */
        void takeDue( UnixMilliseconds now, vector<TKey>& outListDue, size_t maxCount = kNoLimit )
        {
            if ( now < _lastNow )
                restartWait( now );
            _lastNow = now;
            for ( size_t count = 0; count < maxCount; )
            {
                const bool bDue = _listItem.empty() == false && _listItem.front()._deadline <= now;
                if ( bDue == false )
                    return;
                std::pop_heap( _listItem.begin(), _listItem.end(), &Item::isLater );
                const Item item = std::move( _listItem.back() );
                _listItem.pop_back();
                if ( isLive( item ) == false )
                    continue; // 그 뒤에 다시 적었거나 지운 열쇠의 옛 줄이다
                _mapKeyToSequence.erase( item._key );
                outListDue.push_back( item._key );
                ++count;
            }
        }

        /** @brief 남은 열쇠를 기한과 무관하게 모두 @p outListKey 에 덧붙이고 비웁니다(차례는 정해져 있지 않다). 내려가는 주인이 남은 것을 정리할 때 씁니다. */
        void takeAll( vector<TKey>& outListKey )
        {
            for ( const auto& entry : _mapKeyToSequence )
            {
                outListKey.push_back( entry.first );
            }
            clear();
        }

    private:
        static constexpr size_t   kStaleSlack = 16;                              ///< 옛 줄이 이만큼은 넘어야 걷어 낸다(작은 큐가 적을 때마다 걷지 않게)
        static constexpr Duration kNoWait     = Duration::fromNanoseconds( -1 ); ///< `setDeadline` 으로 적은 줄의 대기다(대기는 0 이상이라 겹치지 않는다)

        /** @brief 힙의 줄 하나입니다. 기한이 이르고, 같으면 먼저 적은 줄이 위다(`std::push_heap` · `std::pop_heap` 에 `isLater` 를 넘긴다). */
        struct Item
        {
            UnixMilliseconds _deadline{};
            Duration         _wait{};        ///< 적은 때에서 기한까지의 길이. `kNoWait` 면 시계가 되돌아가도 당기지 않는다
            uint64           _sequence{ 0 }; ///< 적은 순번. 열쇠의 지금 순번(`_mapKeyToSequence`)과 다르면 옛 줄이다
            TKey             _key{};

            static bool isLater( const Item& left, const Item& right )
            {
                if ( left._deadline != right._deadline )
                    return left._deadline > right._deadline;
                return left._sequence > right._sequence;
            }
        };

        void pushItem( const TKey& key, UnixMilliseconds deadline, Duration wait )
        {
            const uint64 sequence  = _nextSequence++;
            _mapKeyToSequence[key] = sequence;
            _listItem.push_back( Item{ deadline, wait, sequence, key } );
            std::push_heap( _listItem.begin(), _listItem.end(), &Item::isLater );
            if ( _listItem.size() > _mapKeyToSequence.size() * 2 + kStaleSlack )
                removeStaleItems();
        }

        bool isLive( const Item& item ) const
        {
            const auto sequenceIt = _mapKeyToSequence.find( item._key );
            return sequenceIt != _mapKeyToSequence.end() && sequenceIt->second == item._sequence;
        }

        void removeStaleItems()
        {
            VectorUtil::removeIf( _listItem, [this]( const Item& item )
            { return isLive( item ) == false; } );
            std::make_heap( _listItem.begin(), _listItem.end(), &Item::isLater );
        }

        /** @brief 자기 대기보다 멀리 남은 줄을 @p now 에서 그 대기만큼 다시 기다리게 하고 힙을 다시 짓습니다(시계가 되돌아간 드문 호출이라 줄 수에 비례해도 된다). */
        void restartWait( UnixMilliseconds now )
        {
            for ( Item& item : _listItem )
            {
                if ( item._wait != kNoWait )
                    item._deadline = MathUtil::min( item._deadline, now + item._wait );
            }
            std::make_heap( _listItem.begin(), _listItem.end(), &Item::isLater );
        }

    private:
        unordered_map<TKey, uint64> _mapKeyToSequence; ///< 열쇠 → 그 열쇠의 산 줄 순번
        vector<Item>                _listItem;         ///< 기한 순 최소 힙. 옛 줄이 섞여 있다
        UnixMilliseconds            _lastNow;          ///< 마지막 `takeDue` 의 시각(그 뒤의 `set` 이 더 늦으면 그 시각). 이보다 이른 시각이 오면 시계가 되돌아간 것이다
        uint64                      _nextSequence;
    };
} // namespace sw
