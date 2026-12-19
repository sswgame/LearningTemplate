/**
 * @file LedgerItemInstance.h
 * @brief 인스턴스 아이템(한 개마다 따로 셈하는 아이템)의 수량 규칙입니다. 원장은 개수만 가지므로 아이템 하나를 개수 1 짜리 자산 `item.<정의>-<id 16진>` 으로 둔다.
 * @details 원장이 인스턴스 자산을 따로 지킨다. 다리 하나의 양은 1 이어야 하고, 어느 보유자도 2 개 이상 가질 수 없다(`Ledger::stageTransfer`).
 *          PlayFab Economy v2 의 stack id, 국내 MMO 의 아이템 고유 번호와 같은 구조다. 한 개마다의 상태(내구도 · 강화)는 쓰는 곳이 생길 때 자산 id 를 키로 하는 레코드로 더한다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/string.h"

namespace sw
{
    /** @brief 인스턴스 아이템 규칙입니다. 자산 id 는 `LedgerAssetID::makeItemInstance` 가 만들고 `LedgerAssetKind::ItemInstance` 로 가린다. */
    struct SW_GAME_API LedgerItemInstance
    {
        /**
         * @brief 다리 하나의 수량 규칙입니다. 인스턴스 아이템은 1 개씩이고 그 밖은 1 ~ `LedgerConstant::kMaxAmount` 이다.
         * @details 원장 이동 검사와 그 앞에서 조기 거절하는 서비스(거래 · 길드 창고 · 우편 첨부)가 같은 규칙을 쓴다.
         */
        [[nodiscard]] static bool isValidAmount( string_view assetID, int64 amount );
    };
} // namespace sw
