/**
 * @file IMatchBackfillSink.h
 * @brief 전용 게임 서버가 경기 중 빈 슬롯(백필)을 맡기는 창구입니다. 게임 모듈이 include 하므로 공유 키트(Runtime)에 둡니다 — 구현은 서버 키트(`MatchBackfillSink`)입니다.
 * @details - 게임 서버 코드는 `IServerKitLocator`(`Engine/Base/Module`)로 이 인터페이스를 찾는다(`ServerKitDependencies<…, ServerKitOptional<IMatchBackfillSink>>`). 매칭 키트가 `gameServer` 로 조립된 전용 서버에만 있다.
 *          - 게임이 아는 것은 "누가 나갔다" 뿐이다 — 경기 id · 모드 · 팀은 게임 서버가 읽은 명단 기록(`MatchServerAgent`)이 안다(`submitPlayerLeft`). 게임이 팀 · 경기를 적어 다른 경기를 채우지 못한다.
 *          PlayFab Matchmaking 의 `CreateServerBackfillTicket`, GameLift FlexMatch 의 `StartMatchBackfill` 에 해당한다.
 */
#pragma once
#include "Core/Base/TypeAliases.h"
#include "Core/Base/expected.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/Time/TimePoint.h"

#include "Game/Framework/Kits/Feature/Online/Matchmaking/Runtime/MatchmakingTypes.h"
#include "Game/Framework/Runtime/Online/Service/OnlineServerKitName.h"

namespace sw
{
    /** @brief 게임 서버가 채울 빈 슬롯입니다. 서버 정보는 담지 않습니다. */
    struct MatchBackfillSlots
    {
        vector<int32> _listOpenSlot{}; ///< 팀마다 빈 슬롯 수이다. 모드의 팀 수와 같아야 한다
        string        _modeID{};
        uint64        _matchID{ 0 };
        int32         _averageRating{ 0 }; ///< 남은 사람들의 평균 실력이다
    };
} // namespace sw

namespace sw
{
    /**
     * @class IMatchBackfillSink
     * @brief 경기 중 빈 슬롯을 맡기는 인터페이스입니다. 서비스 스레드(서버 루프)에서 부릅니다.
     */
    class IMatchBackfillSink
    {
    public:
        static constexpr const utf8* kProviderKit = OnlineServerKitName::kMatchmaking; ///< 이 인터페이스를 내는 키트다. 받는 쪽의 의존 이름이 여기서 나온다

        IMatchBackfillSink()          = default;
        virtual ~IMatchBackfillSink() = default;

        IMatchBackfillSink( const IMatchBackfillSink& )            = delete;
        IMatchBackfillSink& operator=( const IMatchBackfillSink& ) = delete;

        /** @brief 모르는 모드는 UnknownMode, 모드의 모양에 맞지 않으면 kInvalidRequest 입니다. Ok 이면 권한 매처가 채운 사람에게 Found 를 보내고 이 서버가 명단 기록으로 받아들입니다. */
        [[nodiscard]] virtual MatchmakingServiceResult submitBackfill( const MatchBackfillSlots& slots, UnixMilliseconds now ) = 0;
        /**
         * @brief 경기에서 나간 계정 @p leftAccountID 의 자리 하나를 채워 달라고 맡깁니다. 경기 · 모드 · 팀 · 남은 사람의 평균 실력은 이 서버가 읽은 명단에서 찾습니다.
         * @return 이 서버의 명단에 없는 계정(배정 없이 들어온 개발 접속, 이미 맡긴 자리)이거나 마지막 사람이 나가 경기가 빈 것이면 NotQueued 이고 아무것도 맡기지 않습니다(빈 서버는 다음 경기가 통째로 받는다). 같은 계정의 자리는 한 번만 맡깁니다.
         */
        [[nodiscard]] virtual MatchmakingServiceResult submitPlayerLeft( AccountID leftAccountID, UnixMilliseconds now ) = 0;
        /**
         * @brief 이 서버가 한 번에 받을 수 있는 사람 수(1 이상)를 정합니다 — 맵이 세우는 몸 수다. 부르기 전에는 온라인 설정의 정원(`OnlineServerConfig::_capacity`)이다.
         * @details 매칭은 접속 · 예약한 사람이 정원에 찬 서버에 배정하지 않고, 이 서버는 정원을 넘는 명단 가운데 오래된 경기부터 접속을 받지 않는다.
         *          몸 수를 아는 쪽이 정한다 — 설정에 손으로 적으면 맵과 어긋난 서버가 몸 없는 사람을 배정받는다(Agones SDK `SetPlayerCapacity`).
         */
        virtual void setSeatCapacity( int32 seatCount ) = 0;
        /** @brief 이 서버의 명단으로 @p callerID 가 @p targetID 가 든 경기(로비)의 방장이면 true 입니다. 게임 서버의 방장 추방이 묻습니다. */
        virtual bool isMatchOwner( AccountID callerID, AccountID targetID ) const = 0;
        /**
         * @brief 계정 @p accountID 가 배정받은 경기의 방 설정입니다(매치 서버가 검사한 값, 설정 없는 경기면 빈 목록). 명단에 없는 계정(개발 접속)이면 비어 있습니다.
         * @details 게임 서버가 첫 사람이 앉을 때 이 값을 콘텐츠 규칙에 적용한다 — 클라이언트가 게임 서버에 보낸 값은 쓰지 않는다.
         */
        [[nodiscard]] virtual optional<vector<LobbySetting>> findSeatSettings( AccountID accountID ) const = 0;
    };
} // namespace sw
