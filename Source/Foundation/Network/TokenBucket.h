/**
 * @file TokenBucket.h
 * @brief 토큰 버킷입니다. 보충 간격마다 하나씩 차고 @p capacity 까지 쌓이며, 쓸 때 꺼냅니다. 연결 하나에만 붙는 셈(원격 호출 · WebSocket 핑)과
 *        한 프로세스의 자원만 지키는 셈(UDP 접속의 주소별 인증 실패)이 씁니다. 전송 층(Foundation)도 쓰므로 Core 에 둔다.
 *          계정 · 주소처럼 서버 여럿이 함께 보는 키는 서버마다 세면 한도가 서버 수만큼 늘어나므로 `SharedWindowCounter` 로 센다.
 * @details 시각은 단조 시각(`MonotonicNanoseconds`)이다. 쓰는 곳이 모두 단조 시계라 시계를 형식 인자로 두지 않는다(벽시계 시각은 형식이 달라 컴파일되지 않는다).
 *          시각이 되돌아가면 채우지 않는다. 정수만 쓴다.
 *          처음에는 가득 차 있다. 그래서 처음 몇 번은 몰아 쓸 수 있고(버스트) 그 뒤로는 간격마다 하나다. Envoy 와 nginx `limit_req` 와 같은 구조다.
 */
#pragma once
#include "Core/Base/TypeAliases.h"
#include "Core/Base/expected.h"
#include "Core/Time/Duration.h"
#include "Core/Time/TimePoint.h"

namespace sw
{
    /**
     * @class TokenBucket
     * @brief 버킷 하나입니다(연결마다 하나). 생성자가 없어 헤더 기본값이 유일한 초기값이다.
     */
    class TokenBucket
    {
    public:
        void initialize( int32 capacity, Duration refillInterval, MonotonicNanoseconds now )
        {
            _capacity       = capacity > 0 ? capacity : 1;
            _refillInterval = refillInterval > Duration::zero() ? refillInterval : Duration::fromNanoseconds( 1 );
            _tokenCount     = _capacity;
            _lastRefill     = now;
        }

        /** @brief @p count 개가 있으면 꺼내고 true, 없으면 꺼내지 않고 false 입니다. */
        [[nodiscard]] bool tryConsume( MonotonicNanoseconds now, int32 count = 1 )
        {
            refill( now );
            if ( _tokenCount < count )
                return false;
            _tokenCount -= count;
            return true;
        }

        /**
         * @brief @p count 개가 찰 때까지 남은 길이입니다(지금 있으면 0). 거절 응답의 "다시 해도 되는 때" 입니다.
         * @return 용량보다 큰 @p count 는 아무리 기다려도 차지 않으므로 비어 있습니다(`tryConsume` 도 늘 false 다).
         */
        [[nodiscard]] optional<Duration> computeWait( MonotonicNanoseconds now, int32 count = 1 ) const
        {
            if ( count > _capacity )
                return nullopt;
            const int32 tokenCount = computeTokenCount( now );
            if ( tokenCount >= count )
                return Duration::zero();
            const Duration missing = _refillInterval * static_cast<int64>( count - tokenCount );
            if ( now <= _lastRefill ) // 기준보다 앞선 시각이다. 다음 토큰은 기준에서 한 간격 뒤에 찬다
                return ( _lastRefill - now ) + missing;
            return missing - Duration::fromNanoseconds( ( now - _lastRefill ).toNanoseconds() % _refillInterval.toNanoseconds() );
        }

        /** @brief 지금 쓸 수 있는 수입니다(버킷은 바꾸지 않는다). */
        int32 computeTokenCount( MonotonicNanoseconds now ) const
        {
            if ( now <= _lastRefill )
                return _tokenCount;
            const int64 tokenCount = static_cast<int64>( _tokenCount ) + computeAddedCount( now );
            return tokenCount < _capacity ? static_cast<int32>( tokenCount ) : _capacity;
        }

        /** @brief 가득 찼는지입니다. 오래 안 쓴 버킷을 지울 때 봅니다(가득 찬 버킷은 새로 만든 것과 같다). */
        bool isFull( MonotonicNanoseconds now ) const { return computeTokenCount( now ) >= _capacity; }

    private:
        friend struct TokenBucketTestAccess; ///< 테스트만 비공개 멤버를 본다

        int64 computeAddedCount( MonotonicNanoseconds now ) const { return ( now - _lastRefill ).toNanoseconds() / _refillInterval.toNanoseconds(); }

        void refill( MonotonicNanoseconds now )
        {
            // 부르는 쪽이 먼저 잰 시각을 늦게 넘기면 기준보다 앞설 수 있다. 그때는 채우지 않고 기준도 그대로 둔다.
            // 기준을 따라 내리면 이미 채운 구간을 다음 호출이 한 번 더 채운다(단조 시각이라 기준이 앞서 있는 길이는 그 늦은 만큼뿐이다).
            if ( now <= _lastRefill )
                return;
            const int64 addedCount = computeAddedCount( now );
            if ( addedCount <= 0 )
                return;
            const int64 tokenCount = static_cast<int64>( _tokenCount ) + addedCount;
            if ( tokenCount >= _capacity )
            {
                _tokenCount = _capacity;
                _lastRefill = now;
                return;
            }
            _tokenCount = static_cast<int32>( tokenCount );
            _lastRefill += _refillInterval * addedCount; // 남은 조각 시간은 다음 채우기로 넘긴다
        }

    private:
        MonotonicNanoseconds _lastRefill{};
        Duration             _refillInterval{ Duration::fromSeconds( 1 ) };
        int32                _capacity{ 1 };
        int32                _tokenCount{ 1 };
    };
} // namespace sw
