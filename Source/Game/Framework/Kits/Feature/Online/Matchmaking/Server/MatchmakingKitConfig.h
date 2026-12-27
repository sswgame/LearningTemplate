/**
 * @file MatchmakingKitConfig.h
 * @brief 매칭 키트의 서버 설정입니다(`_kitMap` 의 키트 설정 객체).
 */
#pragma once
#include "Core/Base/TypeAliases.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"

#include "Engine/Data/Asset/AssetRef.h"

#include "Game/Framework/Kits/Feature/Online/Matchmaking/Runtime/MatchModeCatalog.h"
#include "Game/Framework/Kits/Feature/Online/Matchmaking/Runtime/MatchmakingTypes.h"
#include "Game/Framework/Kits/Feature/Online/Matchmaking/Server/MatchQueueLogic.h"
#include "Game/Framework/Kits/Feature/Online/Matchmaking/Server/MatchServerRoster.h"
#include "Game/Framework/Kits/Feature/Online/Matchmaking/Server/MatchStateStore.h"
#include "Game/Framework/Kits/Feature/Online/Matchmaking/Server/PartyLobbyLogic.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    /** @brief 매칭 키트의 서버 설정입니다. 모드는 `_catalog` 에 하나는 있어야 합니다. */
    REFLECT()
    struct MatchmakingKitConfig
    {
        REFLECT_BODY();
        /** @brief 모드 정의(`<MatchModeCatalog>`)입니다 — 글 칸이었을 때는 같은 이름의 참조 칸과 GUID 이전 도구가 가르지 못했다. */
        PROPERTY()
        AssetRef<MatchModeCatalog> _catalog;
        /** @brief 파티 최대 인원입니다. */
        PROPERTY( Required, Min = PartyLobbyLimit::kMinPartySize, Max = PartyLobbyLimit::kMaxPartySize )
        int32 _maxPartySize{ 0 };
        /** @brief 떠난 계정을 파티와 로비에 남겨 둘 밀리초입니다. 0 이면 바로 뺍니다. */
        PROPERTY( Required, Min = 0, Max = 3600000, Units = ms )
        Duration _reconnectGrace{};
        /** @brief 빠지기가 권한 서버의 확인 답을 기다리는 밀리초입니다. 넘으면 권한 서버가 없는 것으로 보고 빠진 것으로 끝냅니다(감사 O-18). */
        PROPERTY( Required, Min = 1, Max = 60000, Units = ms )
        Duration _cancelConfirmWait{};
        /**
         * @brief 이 서버가 매칭이 배정하는 전용 게임 서버인지입니다.
         * @details 켜면 배정 주제(`mm.assign.<서버 id>`)를 받아 배정받은 계정만 게임 포트에 들입니다. 받아들이기 정책(`IConnectAdmission`)을 문맥에 내놓고 계정 키트의 `gameConnect` 가 씁니다.
         */
        PROPERTY()
        bool _bGameServer{ false };
        /** @brief 파티 · 로비 · 초대 레코드의 수명입니다. */
        PROPERTY( Required )
        PartyLobbySettings _partyLobby{};
        /** @brief 대기열의 임대 · 포기 · 통계 대기 시한입니다. */
        PROPERTY( Required )
        MatchQueueSettings _queue{};
        /** @brief 게임 서버가 배정 명단을 받는 운영 값입니다(`_bGameServer` 가 꺼진 서버도 적는다 — 켜는 순간 값이 있어야 한다). */
        PROPERTY( Required )
        MatchServerRosterSettings _agent{};
        /** @brief 진행 중인 경기 상태의 저장 간격 · 수명 · 크기 상한입니다(`_bGameServer` 일 때 쓴다). */
        PROPERTY( Required )
        MatchStateSettings _matchState{};
    };
} // namespace sw
