/**
 * @file MemoryCacheFixture.h
 * @brief 테스트가 쓰는 로컬 메모리 캐시입니다. 손으로 미는 시계 · 데이터 하나와, 그 위의 앞(저장소) · 라우터 하나입니다(Tests 폴더라 배포에 없다).
 * @details 시계를 밀지 않으면 캐시 창(한도 셈 · TTL)은 테스트 동안 닫히지 않는다. 서버 여럿이 데이터를 나누는 테스트는 `MemoryCacheData` 만 두고 서버마다 앞을 만든다.
 */
#pragma once
#include "Core/Time/IClock.h"

#include "Game/Framework/Runtime/Online/Cache/Server/CacheStoreRouter.h"
#include "Game/Framework/Runtime/Online/Cache/Server/MemoryCacheStore.h"

namespace sw::test
{
    /** @brief 손으로 미는 시계와 그 시계를 보는 캐시 데이터입니다. 시각은 @p start(기본 1000 ms)에서 시작한다. */
    struct MemoryCacheData
    {
        ManualClock         _clock;
        MemoryCacheDatabase _database;

        explicit MemoryCacheData( MonotonicMilliseconds start = MonotonicMilliseconds{ 1000 } )
            : _clock{ start }
            , _database{ _clock }
        {
        }
    };

    /** @brief 데이터 하나 위의 앞 하나와 그 앞을 쓰는 라우터입니다. */
    struct MemoryCacheFixture : MemoryCacheData
    {
        MemoryCacheStore _store;
        CacheStoreRouter _router;

        explicit MemoryCacheFixture( MonotonicMilliseconds start = MonotonicMilliseconds{ 1000 } )
            : MemoryCacheData{ start }
            , _store{ &_database }
            , _router{}
        {
            _router.initialize( _store );
        }

        /** @brief 라우터가 넘길 답이 없을 때까지 돌립니다(답 델리게이트가 낸 다음 요청의 답까지). */
        void pollUntilIdle()
        {
            while ( _router.poll() > 0 )
            {
            }
        }
    };
} // namespace sw::test
