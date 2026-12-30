/**
 * @file ISquadGuildEntryStore.h
 * @brief 길드 협동 보스의 하루 입장 횟수를 저장소에 남기는 창구입니다. 서버를 다시 띄우거나 다른 서버에 붙어도 쓴 횟수가 다시 차지 않는다.
 * @details - 횟수의 정본은 저장소다. 입장 하나는 저장소 일 하나가 읽고 · 쓰고 · 커밋한 뒤에만 열린다(로스트아크 · 원신의 계정 진행처럼 서버 메모리에 세지 않는다).
 *            상한 · 주기 · 초기화 시각은 씬 데이터(`PeriodicProgressRules`)다.
 *          - 구현은 서버 전용 폴더(`Server/SquadGuildEntryStore`)에 있고 모듈 부분으로만 닿는다 — 클라이언트 구성에는 서버 코드가 없다(`IHubServerFactory` 와 같은 갈림).
 *          - 답은 일과 함께 드는 받은 편지함(`SquadGuildEntryInbox`)에 둔다. 부른 쪽이 먼저 사라져도 일이 매달리지 않는다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Concurrency/mutex.h"
#include "Core/Concurrency/scoped_lock.h"
#include "Core/Container/vector.h"
#include "Core/Memory/Memory.h"
#include "Core/String/Name/hashed_string.h"

#include "Game/Framework/Runtime/Gameplay/Progression/PeriodicProgress.h"

namespace sw
{
    /** @brief 끝난 입장 일 하나입니다. */
    struct SquadGuildEntryResult
    {
        PeriodicProgress _progress{}; ///< 저장소의 진행(읽었거나 쓴 뒤)
        uint64           _accountID{ 0 };
        uint8            _bOk{ SW_FALSE };      ///< 저장소가 답했다. 거짓이면 진행을 바꾸지 않는다
        uint8            _bSpend{ SW_FALSE };   ///< 입장 청의 답(거짓이면 읽기)
        uint8            _bGranted{ SW_FALSE }; ///< 입장 하나를 써 저장했다
    };

    /** @brief 저장소 일이 답을 두고 판정이 꺼내 가는 곳입니다. */
    struct SquadGuildEntryInbox
    {
        mutex                                     _mutex{};
        vector<SquadGuildEntryResult> _listResult SW_GUARDED_BY( _mutex ){};

        void push( SquadGuildEntryResult result )
        {
            scoped_lock<mutex> lock{ _mutex };
            _listResult.push_back( std::move( result ) );
        }

        /** @brief 지난 호출 뒤에 온 답을 온 차례로 꺼냅니다. */
        vector<SquadGuildEntryResult> take()
        {
            scoped_lock<mutex>            lock{ _mutex };
            vector<SquadGuildEntryResult> listResult = std::move( _listResult );
            _listResult.clear();
            return listResult;
        }
    };

    /**
     * @class ISquadGuildEntryStore
     * @brief 계정의 길드 보스 입장 기록을 읽고 쓰는 창구입니다. 게임 스레드(서버 루프)에서 부릅니다.
     */
    class ISquadGuildEntryStore
    {
    public:
        virtual ~ISquadGuildEntryStore() = default;
        /** @brief 계정의 기록 읽기를 맡깁니다(화면의 남은 횟수). 저장소가 없으면 오류를 남기고 `_bOk` 가 거짓인 답을 둡니다. */
        virtual void requestLoad( const shared_ptr<SquadGuildEntryInbox>& pInbox, uint64 accountID ) = 0;
        /** @brief @p day 의 입장 하나를 쓰는 일을 맡깁니다. 남은 것이 없으면 `_bGranted` 가 거짓입니다. 저장소가 없으면 `requestLoad` 와 같다. */
        virtual void requestSpend( const shared_ptr<SquadGuildEntryInbox>& pInbox, uint64 accountID, const PeriodicProgressRules& rules, const hashed_string& allowanceID, int64 day ) = 0;
    };
} // namespace sw
