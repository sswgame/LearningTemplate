/**
 * @file ILiveEventQuery.h
 * @brief 라이브 이벤트가 지금 열려 있는지 묻는 창구입니다. 라이브 운영 키트가 구현해 내놓고, 일정에 따라 열리는 기능(월드 보스 · 채널 경험치)을 가진 키트가 부릅니다.
 * @details 일정은 `LiveEventDef`(기간 · 매일 · 매주 회차) 한 벌이고 판정은 서버 시각으로 합니다. 서비스 스레드 하나에서만 씁니다.
 */
#pragma once
#include "Core/Base/TypeAliases.h"
#include "Core/Time/TimePoint.h"

#include "Game/Framework/Runtime/Online/Identity/AccountIdentity.h"
#include "Game/Framework/Runtime/Online/Service/OnlineServerKitName.h"

namespace sw
{
    /**
     * @class ILiveEventQuery
     * @brief 라이브 이벤트 조회 인터페이스입니다.
     */
    class ILiveEventQuery
    {
    public:
        static constexpr const utf8* kProviderKit = OnlineServerKitName::kLiveOps; ///< 이 인터페이스를 내는 키트다

        ILiveEventQuery()          = default;
        virtual ~ILiveEventQuery() = default;

        ILiveEventQuery( const ILiveEventQuery& )            = delete;
        ILiveEventQuery& operator=( const ILiveEventQuery& ) = delete;

        /** @brief 이벤트 @p eventID 가 @p now 에 @p accountID 에게 열려 있으면 true 입니다. 없는 이벤트 · 끄기 플래그는 false 입니다. */
        [[nodiscard]] virtual bool isLiveEventOpen( string_view eventID, AccountID accountID, UnixMilliseconds now ) const = 0;
    };
} // namespace sw
