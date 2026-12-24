/**
 * @file FakeLiveEventQuery.h
 * @brief 온라인 서버 테스트가 이벤트 하나를 손으로 여닫는 일정 조회입니다(Tests 폴더라 배포에 없다).
 */
#pragma once
#include "Core/Container/string.h"

#include "Game/Framework/Kits/Feature/Online/OnlineCore/Server/ILiveEventQuery.h"

namespace sw::test
{
    class FakeLiveEventQuery final : public ILiveEventQuery
    {
    public:
        string _openEvent{}; ///< 열린 이벤트 id. 비면 모두 닫혀 있다

        bool isLiveEventOpen( string_view eventID, AccountID /*accountID*/, UnixMilliseconds /*now*/ ) const override { return _openEvent.empty() == false && eventID == string_view( _openEvent ); }
    };
} // namespace sw::test
