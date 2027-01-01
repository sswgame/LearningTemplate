/**
 * @file MatchmakingTypes.h
 * @brief 매칭 키트의 타입입니다. 결과, 모드 정의, 대기열 티켓, 만들어진 경기, 파티, 로비, 배정 결과를 정의합니다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/Serialization/ReadLimits.h"
#include "Core/Time/TimePoint.h"

#include "Engine/Data/Asset/AssetRef.h"

#include "Game/Framework/Runtime/Base/ContentRule/ContentRuleCatalog.h"
#include "Game/Framework/Runtime/Online/Directory/ServerRecord.h"
#include "Game/Framework/Runtime/Online/Identity/AccountIdentity.h"
#include "Game/Framework/Runtime/Online/Moderation/VoteKickState.h"
#include "Game/Framework/Runtime/Online/Service/OnlineMethodDesc.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    /** @brief 매칭 요청의 결과입니다. 키트 오류 코드는 `MatchmakingProtocol::kMethodRange` 에 값을 더한 것이며 0은 성공입니다. 와이어 형식입니다. */
    ENUM()
    enum class MatchmakingResult : uint8
    {
        Ok = 0,
        UnknownMode,
        AlreadyQueued,
        NotQueued,
        PartyTooLarge, ///< 티켓의 인원이 0이거나 팀 인원을 넘는다
        NotPartyLeader,
        // 파티와 로비
        PartyFull,
        NotInParty,
        AlreadyInParty,
        LobbyFull,
        NotInLobby,
        NotLobbyOwner,
        LobbyNotReady,
        InviteMissing,
        RatingUnavailable, ///< 실력 모드인데 이 서버가 아직 멤버의 통계를 읽지 않았다. 잠시 뒤 다시 줄을 선다
        BannedFromLobby,   ///< 그 로비에서 내보내져 다시 들어갈 수 없다
        MatchBanned,       ///< 나나 파티원에게 매칭 제한(`ServiceSanctionType::MatchBan`)이 걸려 있다
        ModeClosed,        ///< 일정 모드(`MatchModeDef::_liveEvent`)인데 그 이벤트가 지금 닫혀 있다
        Count,
    };

    /**
     * @brief 매칭 결과입니다. 업무 결과(`MatchmakingResult`) 또는 공통 범주(`OnlineError`)입니다.
     * @details 규칙 밖 값은 `kInvalidRequest`, 저장소 · 캐시 장애는 `kUnavailable`, 다시 해도 경합이면 `kBusy` 이다. 전용 서버 배정 결과는 `MatchQueueResult` 가 따로 든다(옛 `NoServer` 는 쓰는 곳이 없어 지웠다).
     */
    using MatchmakingServiceResult = OnlineServiceResult<MatchmakingResult>;

    /** @brief 매칭의 상한 값들입니다. */
    struct MatchmakingLimit
    {
        static constexpr int32 kMaxTeamCount   = 16;
        static constexpr int32 kMaxTeamSize    = 16;
        static constexpr int32 kMaxIDSize      = 32;
        static constexpr int32 kMaxMemberCount = kMaxTeamCount * kMaxTeamSize; ///< 경기 하나의 인원 상한이며 경기에 든 티켓 수의 상한이다

        /** @brief 모드 id 규칙(`[0-9a-z_]`, 1~32바이트)에 맞으면 true 입니다. 캐시 키와 버스 주제에 그대로 들어가기 때문입니다. */
        SW_KIT_API static bool isValidMatchModeID( string_view modeID );
    };

    /** @brief 파티와 로비의 상한 값들입니다. */
    struct PartyLobbyLimit
    {
        static constexpr int32 kMaxPartySize        = 8;
        static constexpr int32 kMinPartySize        = 2; ///< 서버 설정 파티 최대 인원(`PartyLobbyLogic::initialize`)의 하한
        static constexpr int32 kMaxLobbySize        = 32;
        static constexpr int32 kMinLobbySize        = 2;
        static constexpr int32 kLobbyTeamCount      = 2; ///< 로비는 두 팀이며, 들어오면 인원이 적은 팀에 들어간다
        static constexpr int32 kMaxSettingKeySize   = 16;
        static constexpr int32 kMaxSettingValueSize = 64;
        static constexpr int32 kMaxLobbyNameSize    = 48;
        static constexpr int32 kMaxLobbyList        = 50;
    };

    /**
     * @brief 모드 하나의 규칙입니다. 게임이 등록하는 데이터입니다. 범위는 칸의 `PROPERTY( Min · Max )` 이고, 벗어난 모드는 데이터 읽기와 `Matchmaker::initialize` 가 오류로 거절합니다(`describeRuleErrors`).
     * @details 예전에는 팀 수와 팀 인원을 조용히 1 ~ 16 으로 맞췄다(폴백 금지 원칙). `Max` 는 `MatchmakingLimit` 상수 이름이라 상한과 어긋나지 않는다.
     */
    REFLECT()
    struct SW_KIT_API MatchModeDef
    {
        REFLECT_BODY();
        PROPERTY( Name = "id" )
        string _modeID{}; ///< `[0-9a-z_]` 형식이며 32바이트 이하이다. 버스 주제와 캐시 키에 들어간다
        PROPERTY()
        string _liveEvent{}; ///< 라이브 이벤트 id. 적으면 그 이벤트가 열린 동안에만 줄을 받는다(월드 보스 · 기간 한정 던전). 로비 경기는 받지 않는다
        PROPERTY( DefaultName )
        string _serverType{ "game" }; ///< 전용 서버 종류이다. 기반 계층의 서버 선택에 쓴다
        PROPERTY( Min = 0, Max = 3600000, Units = ms )
        Duration _regionRelax{ Duration::fromMilliseconds( 30000 ) }; ///< 앵커나 후보가 이만큼 기다렸으면 지역을 따지지 않는다
        PROPERTY( Min = 1000, Max = 3600000, Units = ms )
        Duration _maxWait{ Duration::fromMilliseconds( 120000 ) }; ///< 넘으면 티켓을 뺀다. 매칭에 실패한 것이며 다시 줄을 서야 한다. 0 이면 줄을 서자마자 시간 초과다
        PROPERTY( Min = 1, Units = ms )
        Duration _matchTimeLimit{}; ///< 경기 한 판의 시한이다. 게임 서버가 읽는 명단 기록(`mm/match/<서버>/<경기>`)의 수명이며 이 동안 경기 중 재접속을 받는다. 기본값이 없어 모드마다 적어야 한다(빠지면 범위 오류로 모드를 거절한다)
        PROPERTY( Min = 1, Max = MatchmakingLimit::kMaxTeamCount )
        int32 _teamCount{ 2 }; ///< 1 ~ `MatchmakingLimit::kMaxTeamCount`
        PROPERTY( Min = 1, Max = MatchmakingLimit::kMaxTeamSize )
        int32 _teamSize{ 3 }; ///< 1 ~ `MatchmakingLimit::kMaxTeamSize`
        PROPERTY( Min = 1, Max = PartyLobbyLimit::kMaxLobbySize )
        int32 _minStartMemberCount{ PartyLobbyLimit::kMinLobbySize }; ///< 로비 경기를 시작하는 최소 인원이다. 혼자 여는 방 전용 모드는 1 이다
        // 실력 칸의 상한은 넓힘 × 최대 대기 초(3600)가 int32 안에 들게 둔다. 음수 넓힘은 창을 좁혀 매칭이 끝내 안 된다.
        PROPERTY( Min = 0, Max = 100000 )
        int32 _baseRatingWindow{ 100 }; ///< 실력 허용 범위는 기본값에 초당 넓힘을 기다린 초만큼 곱해 더한 값이며 상한이 있다
        PROPERTY( Min = 0, Max = 100000 )
        int32 _ratingWindowPerSecond{ 25 };
        PROPERTY( Min = 0, Max = 100000 )
        int32 _maxRatingWindow{ 1000 };
        PROPERTY()
        uint32 _buildVersion{ 0 }; ///< 전용 서버 빌드 버전이다. 0이면 상관없다
        PROPERTY( Min = 0, Max = 100000 )
        int32 _initialRating{ 1500 }; ///< 통계가 한 번도 바뀌지 않은 계정의 실력이고, 실력을 보지 않는 모드와 로비 경기의 실력이다
        PROPERTY()
        string _ratingStat{}; ///< 실력으로 쓰는 계정 통계 이름(순위표 키트 통계)이다. 비우면 실력을 보지 않는 모드이고 모두 `_initialRating` 이다
        PROPERTY()
        AssetRef<ContentRuleCatalog> _roomRules;         ///< 방 설정으로 받을 규칙 선언이다. 없으면 설정을 가진 로비를 거절한다
        vector<ContentRuleDef>       _listRoomRuleDef{}; ///< `_roomRules` 의 선언이다. 모드 표를 읽을 때 채우고 로비 설정 검사가 읽는다

        /**
         * @brief 모드가 어긴 규칙(id 형식, 선언된 범위, 정원을 넘는 시작 인원)을 "; " 로 이어 반환합니다. 모두 지키면 빈 문자열입니다.
         * @details 데이터 읽기(`MatchModeCatalog`)와 대기열(`Matchmaker::initialize`)이 함께 부른다. 에디터 창은 데이터 읽기를 거쳐 같은 까닭을 보인다.
         */
        [[nodiscard]] string describeRuleErrors() const;
        /** @brief 경기 하나의 정원(팀 수 × 팀 인원)입니다. */
        int32 computeMatchCapacity() const { return _teamCount * _teamSize; }
        /** @brief @p waited 만큼 기다린 티켓의 실력 허용 범위입니다. 온전한 초마다 넓어지고 `_maxRatingWindow` 에서 멈춥니다. */
        int32 computeRatingWindow( Duration waited ) const;
    };

    /** @brief 티켓에 포함된 한 사람입니다. */
    REFLECT()
    struct MatchMember
    {
        REFLECT_BODY();
        PROPERTY()
        AccountID _accountID{ kInvalidAccountID };
        PROPERTY()
        int32 _rating{ 1500 };
    };

    /** @brief 대기열 티켓 하나입니다. 혼자이거나 파티이며, 파티는 같은 팀에 함께 배정합니다. 서버 버스(대기열 주제)의 본문입니다. */
    REFLECT()
    struct SW_KIT_API MatchTicket
    {
        REFLECT_BODY();
        static constexpr uint32 kBusVersion = 0; ///< 서버 버스의 의미 버전. 새 필드는 옛 빌드 매처를 지나면 기본값이 된다(3.6)
        PROPERTY( MaxCount = MatchmakingLimit::kMaxMemberCount )
        vector<MatchMember> _listMember{}; ///< 상한은 팀 수 상한 곱하기 팀 인원 상한(`MatchmakingLimit`)이다
        PROPERTY( MaxCount = ServerRecord::kMaxNameSize )
        string _region{}; ///< 상한은 `ServerRecord::kMaxNameSize` 와 같다
        PROPERTY()
        uint64 _ticketID{ 0 };
        PROPERTY()
        uint64 _partyID{ 0 }; ///< 0이면 혼자이다
        PROPERTY()
        uint64 _originServerID{ 0 }; ///< 티켓을 낸 서버이다. 결과를 그 서버로 돌려보낸다
        PROPERTY( Name = "enqueuedMs" )
        UnixMilliseconds _enqueued{};

        /** @brief 대표 계정(첫 멤버)입니다. 배정할 서버의 샤드를 정합니다. 멤버가 없으면 `kInvalidAccountID` 입니다. */
        AccountID getLeaderID() const { return _listMember.empty() ? kInvalidAccountID : _listMember.front()._accountID; }
        /** @brief 멤버 실력의 평균입니다. 멤버가 없으면 0입니다. */
        int32 computeAverageRating() const;
    };

    /** @brief 로비 설정 한 줄입니다. 맵이나 규칙을 담습니다. 상한은 `PartyLobbyLimit` 와 같은 값입니다. */
    REFLECT()
    struct LobbySetting
    {
        REFLECT_BODY();
        PROPERTY( MaxCount = PartyLobbyLimit::kMaxSettingKeySize )
        string _key{}; ///< `[0-9a-z_.]` 형식이며 16바이트 이하이다
        PROPERTY( MaxCount = PartyLobbyLimit::kMaxSettingValueSize )
        string _value{}; ///< 64바이트 이하이다
    };

    /** @brief 만들어진 경기의 팀 하나입니다. */
    REFLECT()
    struct MatchFormedTeam
    {
        REFLECT_BODY();
        PROPERTY( MaxCount = MatchmakingLimit::kMaxTeamSize )
        vector<MatchMember> _listMember{}; ///< 상한은 `MatchmakingLimit::kMaxTeamSize` 와 같다
    };

    /** @brief 만들어진 경기 하나입니다. 서버 버스(배정 주제)로 전용 서버에 보내는 본문입니다. */
    REFLECT()
    struct SW_KIT_API MatchFormed
    {
        REFLECT_BODY();
        static constexpr uint32 kBusVersion = 0; ///< 서버 버스의 의미 버전
        PROPERTY( MaxCount = MatchmakingLimit::kMaxTeamCount )
        vector<MatchFormedTeam> _listTeam{}; ///< 상한은 `MatchmakingLimit::kMaxTeamCount` 와 같다
        PROPERTY( MaxCount = MatchmakingLimit::kMaxMemberCount )
        vector<MatchTicket> _listTicket{};
        PROPERTY( MaxCount = MatchmakingLimit::kMaxIDSize )
        string _modeID{}; ///< 상한은 `MatchmakingLimit::kMaxIDSize` 와 같다
        PROPERTY( MaxCount = ServerRecord::kMaxNameSize )
        string _region{}; ///< 앵커(가장 오래 기다린 티켓)의 지역이다. 전용 서버 배정이 먼저 확인한다
        PROPERTY()
        uint64 _matchID{ 0 };
        PROPERTY( Name = "placedMs" )
        UnixMilliseconds _placed{}; ///< 이 명단을 서버에 배정한 시각(UTC 밀리초)이다. 게임 서버가 같은 계정의 두 명단 중 새것을 고른다. 이 칸이 없는 빌드의 명단은 0 이라 가장 오래된 것이 된다
        PROPERTY()
        int32 _averageRating{ 0 };
        PROPERTY( MaxCount = ReadLimits::kMaxContentCount )
        vector<LobbySetting> _listSetting{}; ///< 로비 경기의 방 설정이다. 매치 서버가 검사한 값이고 게임 서버가 규칙에 적용한다
        PROPERTY()
        AccountID _ownerID{ kInvalidAccountID }; ///< 로비 경기의 방장이다. 게임 서버가 방장 추방을 판정한다. 큐 경기 · 백필 명단은 0 이다
    };

    /**
     * @brief 경기 중 빈 슬롯(백필) 요청입니다. 전용 게임 서버가 권한 매처에 보내는 서버 버스(`mm.backfill.<모드>`)의 본문입니다.
     * @details 팀마다 빈 슬롯 수를 싣습니다. 매처는 대기 티켓을 실력 허용 범위와 지역 규칙으로 골라 채우고, 채운 사람을 같은 경기 id 의 배정으로 게임 서버에 알립니다.
     *          빈 슬롯이 모두 차거나 모드의 `_maxWait` 가 지나면 요청이 끝납니다. 같은 경기 id 로 다시 보내면 빈 슬롯 수를 바꿉니다.
     */
    REFLECT()
    struct SW_KIT_API MatchBackfillRequest
    {
        REFLECT_BODY();
        static constexpr uint32 kBusVersion = 0; ///< 서버 버스의 의미 버전
        PROPERTY( MaxCount = MatchmakingLimit::kMaxTeamCount )
        vector<int32> _listOpenSlot{}; ///< 팀마다 빈 슬롯 수이다. 상한은 `MatchmakingLimit::kMaxTeamCount` 와 같다
        PROPERTY( MaxCount = MatchmakingLimit::kMaxIDSize )
        string _modeID{};
        PROPERTY( MaxCount = ServerRecord::kMaxNameSize )
        string _region{}; ///< 경기의 지역이다
        PROPERTY( MaxCount = ServerRecord::kMaxAddressSize )
        string _address{}; ///< 채운 사람이 접속할 게임 서버 주소이다. 상한은 `ServerRecord::kMaxAddressSize` 와 같다
        PROPERTY()
        uint64 _matchID{ 0 };
        PROPERTY()
        uint64 _serverID{ 0 }; ///< 요청한 게임 서버이다. 채운 사람의 배정을 이 서버의 배정 주제로 보낸다
        PROPERTY( Name = "requestedMs" )
        UnixMilliseconds _requested{};
        PROPERTY()
        int32 _averageRating{ 0 }; ///< 남은 사람들의 평균 실력이다
        PROPERTY()
        uint16 _port{ 0 }; ///< 게임 서버의 첫 게임 포트이다(`ServerDescriptor::_port`)
        PROPERTY( Min = 1, Max = ServerDescriptor::kMaxPortCount )
        uint8 _portCount{ 1 }; ///< 게임 포트 수(포트 샤딩, `ServerDescriptor::_portCount`). 채운 사람의 포트는 `ServerDescriptor::pickShardPort` 가 계정마다 고른다
    };

    /** @brief 백필로 채운 티켓 하나입니다. 매처가 내고 대기열 서비스가 배정으로 보냅니다. */
    struct MatchBackfilled
    {
        MatchBackfillRequest _request{}; ///< 채운 뒤의 남은 빈 슬롯이 아니라 요청의 서버 정보를 쓴다
        MatchTicket          _ticket{};
        int32                _team{ 0 };
    };

    /**
     * @brief 파티 하나의 스냅샷입니다. 캐시 기록, 알림, 응답이 같은 형식을 씁니다. 실력은 두지 않으며, 줄을 설 때 모드의 실력 통계(`_ratingStat`)를 `IAccountStatSource` 에서 읽습니다.
     * @details 알림과 응답은 스키마 결합형이고, 캐시 기록은 배포 중에 다른 빌드의 서버가 읽을 수 있으므로 자기 기술형(A, `CacheRecordTable<PartySnapshot>`)입니다.
     */
    REFLECT()
    struct SW_KIT_API PartySnapshot
    {
        REFLECT_BODY();
        static constexpr uint32 kBusVersion = 0; ///< push 중계(`OnlinePushRelay`)의 의미 버전
        /// 첫 항목이 파티장이다. 상한은 `PartyLobbyLimit::kMaxPartySize` 와 같다.
        PROPERTY( MaxCount = PartyLobbyLimit::kMaxPartySize )
        vector<AccountID> _listMemberID{};
        PROPERTY()
        uint64 _partyID{ 0 };
        PROPERTY()
        uint64 _queuedTicketID{ 0 }; ///< 줄을 서 있으면 그 티켓이다. 낸 서버 id 를 32비트 왼쪽으로 민 값에 순번을 합친 것이다
        PROPERTY( Min = 0, Max = PartyLobbyLimit::kMaxPartySize )
        int32 _maxMemberCount{ 4 };

        AccountID getLeaderID() const { return _listMemberID.empty() ? kInvalidAccountID : _listMemberID.front(); }
        bool      hasMember( AccountID accountID ) const;
    };

    /** @brief 로비 멤버 한 명입니다. */
    REFLECT()
    struct LobbyMember
    {
        REFLECT_BODY();
        PROPERTY()
        AccountID _accountID{ kInvalidAccountID };
        PROPERTY()
        int32 _team{ 0 };
        PROPERTY( Min = 0, Max = 1 )
        uint8 _bReady{ SW_FALSE };
    };

    /** @brief 로비 상태입니다. 와이어 값입니다. */
    ENUM()
    enum class LobbyState : uint8
    {
        Open = 0,
        Starting, ///< 방장이 시작했고 전용 서버를 배정하는 중이다. 실패하면 Open 으로 돌아온다
        Count,
    };

    /**
     * @brief 로비 하나의 스냅샷입니다. 알림, 응답, 만들기 요청은 스키마 결합형이고 캐시 기록은 자기 기술형입니다.
     * @details 상한은 `PartyLobbyLimit` 와 `MatchmakingLimit` 와 같은 값입니다.
     */
    REFLECT()
    struct SW_KIT_API LobbySnapshot
    {
        REFLECT_BODY();
        static constexpr uint32 kBusVersion = 0; ///< push 중계(`OnlinePushRelay`)의 의미 버전
        PROPERTY( MaxCount = PartyLobbyLimit::kMaxLobbySize )
        vector<LobbyMember> _listMember{}; ///< 첫 항목이 방장이다
        PROPERTY( MaxCount = ReadLimits::kMaxContentCount )
        vector<LobbySetting> _listSetting{}; ///< 수는 모드가 선언한 방 규칙(`MatchModeDef::_listRoomRuleDef`)이 묶는다
        PROPERTY( MaxCount = PartyLobbyLimit::kMaxLobbyNameSize )
        string _name{};
        PROPERTY( MaxCount = MatchmakingLimit::kMaxIDSize )
        string _modeID{};
        PROPERTY()
        uint64 _lobbyID{ 0 };
        PROPERTY( Name = "createdMs" )
        UnixMilliseconds _created{};
        PROPERTY( Min = 0, Max = PartyLobbyLimit::kMaxLobbySize )
        int32 _maxMemberCount{ 8 };
        PROPERTY()
        LobbyState _state{ LobbyState::Open };
        /** @brief 진행 중인 투표 추방의 표와 재입장 차단 목록입니다. 차단 목록은 캐시 기록에만 남는다(`clearServerData`). */
        PROPERTY()
        VoteKickState _voteKickState{};
        /** @brief 빠진 계정에게 보내는 알림에만 적는 내보낸 사유입니다. */
        PROPERTY()
        KickReason _removedReason{ KickReason::None };
        /** @brief 시작에 필요한 인원입니다(`MatchModeDef::_minStartMemberCount`). 만들 때 서버가 모드의 값으로 덮어 클라이언트가 보낸 값은 버립니다. */
        PROPERTY( Min = 1, Max = PartyLobbyLimit::kMaxLobbySize )
        int32 _minStartMemberCount{ PartyLobbyLimit::kMinLobbySize };

        AccountID getOwnerID() const { return _listMember.empty() ? kInvalidAccountID : _listMember.front()._accountID; }
        bool      hasMember( AccountID accountID ) const;
        bool      isBanned( AccountID accountID ) const;
        bool      isFull() const { return static_cast<int32>( _listMember.size() ) >= _maxMemberCount; }
        /** @brief 새 사람이 들어올 수 있는지입니다(열려 있고 자리가 있다). 방 목록 화면이 누를 줄을 고릅니다 — 판정은 서버가 다시 합니다. */
        bool canJoin() const { return _state == LobbyState::Open && isFull() == false; }
        /** @brief 방장을 뺀 모두가 준비했고 인원이 `_minStartMemberCount` 이상이면 true 입니다. */
        bool isEveryoneReady() const;
        /** @brief 멤버를 빼고 그 사람이 던진 표 · 그 사람을 겨눈 표도 지웁니다. 멤버가 아니면 false 입니다. */
        [[nodiscard]] bool removeMember( AccountID accountID );
        /** @brief 내보내고 다시 들어오지 못하게 적습니다(`VoteKickState::ban`). 멤버가 아니면 false 입니다. */
        [[nodiscard]] bool kickMember( AccountID accountID, int32 maxBanCount );
        /**
         * @brief @p voterID 의 표를 @p targetID 에게 둡니다. 통과 판정은 `VoteKickState::cast`(대상을 뺀 멤버의 과반이고 @p minVoteCount 이상)입니다.
         * @details 두 명 로비에서는 한 표뿐이라 통과하지 않습니다. 방장은 호출하는 쪽이 대상에서 뺍니다.
         */
        [[nodiscard]] bool castKickVote( AccountID voterID, AccountID targetID, int32 minVoteCount );
        /** @brief 클라이언트에게 보내기 전에 서버만 아는 칸을 비웁니다. */
        void clearServerData() { _voteKickState._listBannedID.clear(); }
    };

    /** @brief 줄을 선 티켓이 끝난 이유입니다. 와이어 값입니다. */
    ENUM()
    enum class MatchQueueResult : uint8
    {
        Found = 0,
        Timeout,   ///< 모드 시한을 넘었거나 권한 서버가 바뀌어 티켓을 잃었다. 다시 줄을 선다
        NoServer,  ///< 경기는 만들었지만 전용 서버에 끝내 배정할 슬롯이 없었거나 게임 서버가 읽을 명단 기록을 남기지 못했다. 다시 줄을 선다
        Cancelled, ///< 대기열에서 빠졌다. 본인이 뺐거나 파티가 바뀐 경우이다
        Count,
    };

    /** @brief 클라이언트가 받는 매칭 결과입니다. `Found` 이면 게임이 계정 클라이언트로 접속 티켓을 받아 그 서버에 UDP 로 접속합니다. 매칭 알림과 서버 버스(결과 주제)의 본문입니다. */
    REFLECT()
    struct SW_KIT_API MatchAssignment
    {
        REFLECT_BODY();
        static constexpr uint32 kBusVersion = 0; ///< 서버 버스와 push 중계의 의미 버전
        PROPERTY( MaxCount = MatchmakingLimit::kMaxTeamSize )
        vector<AccountID> _listTeammate{}; ///< 상한은 `MatchmakingLimit::kMaxTeamSize` 와 같다
        PROPERTY( MaxCount = ServerRecord::kMaxAddressSize )
        string _address{}; ///< 상한은 `ServerRecord::kMaxAddressSize` 와 같다
        PROPERTY( MaxCount = MatchmakingLimit::kMaxIDSize )
        string _modeID{};
        PROPERTY()
        uint64 _matchID{ 0 };
        PROPERTY()
        uint64 _serverID{ 0 }; ///< 계정 키트 접속 티켓의 서버 id 이다. 16진 문자열로 쓴다
        PROPERTY()
        uint64 _ticketID{ 0 }; ///< 로비 시작이면 0이다
        PROPERTY()
        int32 _team{ 0 };
        PROPERTY()
        uint16 _port{ 0 };
        PROPERTY()
        MatchQueueResult _result{ MatchQueueResult::Found };

        /** @brief 줄서기 응답으로 받은 티켓 @p ticketID 의 결과인가. 앞서 그만둔 줄의 결과가 늦게 올 수 있어 받는 쪽은 이것으로 가린다. 티켓이 없으면(0) 로비 경기의 배정과도 맞지 않습니다. */
        bool isForTicket( uint64 ticketID ) const { return ticketID != 0 && _ticketID == ticketID; }
    };
} // namespace sw
