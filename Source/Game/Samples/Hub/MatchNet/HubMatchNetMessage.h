/**
 * @file HubMatchNetMessage.h
 * @brief 허브 미니게임의 판 복제 메시지 표 하나입니다. 상태를 보내는 판(`HubMatchNetSession`)과 명령 기록을 보내는 판(`CommandLogNetSession`)이 함께 씁니다.
 * @details - **판을 더할 때 고치는 곳은 표의 줄 하나다.** 상태 · 조작 · 명령 본문 형식이 곧 이름표다.
 *          - 표는 게임마다 나누지 않는다. 라우터는 세션 동안 한 영역에 표 하나만 받는다 — 씬마다 다른 표를 달면 다음 판으로 옮기는 동안 두 쪽이 다른 표를 든 순간에 연결이 끊긴다.
 *          - 배틀로얄 자기장은 원 상태(`BattleRoyaleZoneState`)만 싣는다(설정과 시드는 양쪽이 같다).
 *          - 메카 · 호러 스냅샷은 `makeSnapshot` 결과(`REFLECT` 레이아웃)를 그대로 싣는다. 화면용으로 양자화한 값이라 판 상태로 복원하지 않는다(`MechArenaSnapshot` 설명).
 *          - 월드 범위 표(`NetWorldMessageTable`)라 서버가 씬을 바꾸면 앞 월드의 메시지는 라우터가 버린다.
 */
#pragma once
#include "Core/Base/TypeAliases.h"

#include "Engine/Network/Session/NetMessageBodyCodec.h"

#include "Game/Framework/Kits/Genre/Action/AreaSurvival/AreaSurvivalMatch.h"
#include "Game/Framework/Kits/Genre/Action/BattleRoyale/BattleRoyaleZone.h"
#include "Game/Framework/Kits/Genre/Action/BossRaid/BossRaidSnapshot.h"
#include "Game/Framework/Kits/Genre/Action/MechArena/MechArenaSnapshot.h"
#include "Game/Framework/Kits/Genre/Action/SeaVoyage/SeaVoyageSnapshot.h"
#include "Game/Framework/Kits/Genre/Horror/AsymmetricHorror/AsymmetricHorrorSnapshot.h"
#include "Game/Framework/Kits/Genre/Strategy/LaneBattle/LaneBattleMatch.h"

#include "Foundation/Network/Message/INetMessageHandler.h"
#include "Foundation/Network/Message/NetMessageTable.h"
#include "Foundation/Network/NetProtocol.h"
#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    /** @brief 명령 기록 판 — 클라이언트가 받을 준비가 됐다는 신호입니다. 실을 값이 없습니다. */
    REFLECT()
    struct CommandLogJoinBody
    {
        REFLECT_BODY();
    };

    /** @brief 명령 기록 판 — 서버가 흘린 걸음 수입니다. */
    REFLECT()
    struct CommandLogStepBody
    {
        REFLECT_BODY();
        PROPERTY()
        uint32 _stepCount{ 0 };
    };

    /** @brief 명령 기록 판 — 서버가 정한 받는 쪽의 자리입니다. */
    REFLECT()
    struct CommandLogSeatBody
    {
        REFLECT_BODY();
        PROPERTY()
        uint32 _slot{ 0 };
    };

    /** @brief 구역 생존 명령(`SurvivalCommand`)의 넷 본문입니다. 장비 id(`Craft` · `Equip` · `Use`)는 카탈로그 장비 목록 번호 + 1 로 싣고, 없으면 0 입니다. */
    REFLECT()
    struct SurvivalCommandBody
    {
        REFLECT_BODY();
        PROPERTY()
        SurvivalCommandType _type{ SurvivalCommandType::Move };
        PROPERTY()
        int32 _survivor{ 0 };
        PROPERTY()
        int32 _value{ 0 };
        PROPERTY()
        float2 _point{};
        PROPERTY()
        uint32 _gearCode{ 0 };
        PROPERTY()
        uint32 _step{ 0 };
    };

    /** @brief 공격로 대전 명령(`LaneCommand`)의 넷 본문입니다. 챔피언(`Draft`) · 아이템(`Buy` · `Sell`) id 는 카탈로그 목록 번호 + 1 로 싣고, 없으면 0 입니다. */
    REFLECT()
    struct LaneCommandBody
    {
        REFLECT_BODY();
        PROPERTY()
        LaneCommandType _type{ LaneCommandType::Move };
        PROPERTY()
        int32 _champion{ 0 };
        PROPERTY()
        int32 _slot{ 0 };
        PROPERTY()
        int32 _value{ 0 };
        PROPERTY()
        float2 _point{};
        PROPERTY()
        uint32 _idCode{ 0 };
        PROPERTY()
        uint32 _step{ 0 };
    };

    /**
     * @brief 허브 판 복제 메시지의 표입니다. 상태는 서버 → 클라이언트, 조작은 클라이언트 → 서버, 명령은 양쪽(요청과 받아들인 기록)입니다.
     *        스냅샷은 신뢰 순서 채널이라(255 개 목록이 한 패킷을 넘을 수 있다) 보내는 간격을 판 디렉터가 늦춘다.
     */
    struct HubMatchNetMessage
    {
        template <typename TState, uint8 kOffset>
        using StateRow = NetMessageBodyDesc<TState, kOffset, NetMessageDirection::ToClient, NetChannelType::ReliableOrdered, TState>;
        template <typename TInput, uint8 kOffset>
        using InputRow = NetLimitedMessageDesc<NetMessageBodyDesc<TInput, kOffset, NetMessageDirection::ToServer, NetChannelType::ReliableOrdered, TInput>, NetRequestLimit::kCommand>;
        template <typename TCommand, uint8 kOffset>
        using CommandRow = NetLimitedMessageDesc<NetMessageBodyDesc<TCommand, kOffset, NetMessageDirection::Both, NetChannelType::ReliableOrdered, TCommand>, NetRequestLimit::kCommand>;

        using Table = NetWorldMessageTable<NetMessageRange::kMatch,
                                           StateRow<BattleRoyaleZoneState, 0>,
                                           StateRow<MechArenaSnapshot, 1>,
                                           StateRow<AsymmetricHorrorSnapshot, 2>,
                                           StateRow<SeaVoyageSnapshot, 3>,
                                           InputRow<SeaCrewInput, 4>,
                                           StateRow<BossRaidSnapshot, 5>,
                                           InputRow<BossRaidMemberInput, 6>,
                                           InputRow<CommandLogJoinBody, 7>,
                                           StateRow<CommandLogStepBody, 8>,
                                           StateRow<CommandLogSeatBody, 9>,
                                           CommandRow<SurvivalCommandBody, 10>,
                                           CommandRow<LaneCommandBody, 11>>;
    };
} // namespace sw
