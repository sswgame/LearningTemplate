/**
 * @file HubNetMessageRange.h
 * @brief 허브가 게임 메시지 영역(`NetMessageRange::getGameRange`, 셋)을 나눠 쓰는 자리를 한 곳에 적습니다.
 */
#pragma once
#include "Core/Base/TypeAliases.h"

#include "Foundation/Network/NetProtocol.h"

namespace sw
{
    /**
     * @brief 한 영역은 메시지 표 하나입니다(라우터가 다른 표의 등록을 거절한다). 표를 더할 때 여기에 자리를 더한다.
     *        영역은 셋뿐이라 같은 씬에 함께 서지 않는 판의 표는 한 영역을 나눠 쓴다.
     * @details `kSessionKick` 의 영역에는 표 없이 연결 사건만 받는 `HubServerLink` 처리기가 함께 달린다(마스크 0 · 판 없음).
     */
    struct HubNetMessageRange
    {
        static constexpr uint8 kSessionKick  = NetMessageRange::getGameRange<0>();
        static constexpr uint8 kMatch        = NetMessageRange::getGameRange<1>(); ///< 대결 씬의 `HubMatchNetMessage`
        static constexpr uint8 kHubBag       = kMatch;                             ///< 허브 씬의 `HubBagMessage`. 대결 씬과 함께 서지 않는다
        static constexpr uint8 kCommandLog   = NetMessageRange::getGameRange<2>(); ///< 명령 기록 복제(공격로 대전 · 구역 생존)
        static constexpr uint8 kStrangerRoad = kCommandLog;                        ///< 낯선 길 씬. 명령 기록 씬과 함께 서지 않는다
    };
} // namespace sw
