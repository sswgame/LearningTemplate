/**
 * @file HubNetMessageRange.h
 * @brief 허브가 게임 메시지 영역(`NetMessageRange::kGame` 0xD0..0xFF, 16 개씩 셋)을 나눠 쓰는 자리를 한 곳에 적습니다.
 */
#pragma once
#include "Core/Base/TypeAliases.h"

#include "Foundation/Network/NetProtocol.h"

namespace sw
{
    /**
     * @brief 한 영역은 메시지 표 하나입니다(라우터가 다른 표의 등록을 거절한다). 표를 더할 때 여기에 자리를 더한다.
     * @details `kSessionKick` 의 영역에는 표 없이 연결 사건만 받는 `HubServerLink` 처리기가 함께 달린다(마스크 0 · 판 없음).
     */
    struct HubNetMessageRange
    {
        static constexpr uint8 kSessionKick = NetMessageRange::kGame;
        static constexpr uint8 kMatch       = kSessionKick + NetMessageRange::kSize;
        static constexpr uint8 kLaneBattle  = kMatch + NetMessageRange::kSize;
    };
} // namespace sw
