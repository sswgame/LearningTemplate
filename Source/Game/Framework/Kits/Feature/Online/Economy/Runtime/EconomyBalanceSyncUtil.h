/**
 * @file EconomyBalanceSyncUtil.h
 * @brief 서버 원장의 잔액을 클라이언트의 `Wallet`(화폐)과 `Inventory`(장비 개체)에 차이만큼 맞춥니다. 원장이 원본이고 둘은 읽기 사본입니다.
 * @details 화폐(`LedgerAssetKind::Currency`)는 지갑 통화로 비춘다. 이름은 `LedgerAssetID::getName` 이다. 게임 고유 자산(Custom)은 건너뛴다.
 *          인스턴스 아이템(장비 개체)은 잔액에 상태가 없어 `applyItemsToInventory` 가 지갑의 개체 상태와 함께 비춘다.
 *          쌓이는 아이템(`LedgerAssetKind::Item`)의 수량은 비추지 않는다 — 가방의 로컬 묶음과 가를 표지(`InventorySlot::_instanceID`)가 없어 원장 수량으로 맞추면 로컬 아이템을 지운다.
 *          지갑은 `add` 와 `charge` 로 맞추므로 화면 이벤트("+20 Gold")가 그대로 발생하고 빚(환불 회수로 생긴 음수 잔액)도 그대로 반영한다.
 *          @p bSnapshot 이 true 이면 목록에 없는 화폐를 0으로 맞추고 목록에 없는 개체를 뺀다(지갑 전체 응답). 아니면 목록에 포함된 것만 맞춘다(구매, 거래, 우편 응답의 바뀐 잔액).
 *          온라인 게임은 지갑을 로컬에서 바꾸지 않으며 `add` 와 `trySpend` 는 이 클래스만 부른다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/vector.h"

#include "Game/Framework/Runtime/Online/Ledger/LedgerTransferRequest.h"

namespace sw
{
    class Equipment;
    class Inventory;
    class Wallet;

    /** @brief 원장 잔액을 지갑과 인벤토리에 비추는 미러입니다. */
    struct SW_KIT_API EconomyBalanceSyncUtil
    {
        static void applyToWallet( const vector<LedgerBalance>& listBalance, bool bSnapshot, Wallet& inoutWallet );
        /**
         * @brief 장비 개체를 맞춥니다. 가진 개체는 @p listItem 의 상태로 넣거나 덮고, 잃은 개체(@p bSnapshot 이면 목록에 없는 것, 아니면 양 0 으로 온 것)는 가방과 장비에서 뺍니다.
         * @details 낀 개체는 낀 자리에서 갱신하므로 가방에 둘로 늘지 않습니다. @p pEquipment 가 없는 게임은 nullptr 를 적습니다.
         * @return 상태를 모르거나, 가방의 카탈로그에 없는 정의이거나, 자리가 없어 넣지 못한 개체 수입니다. 상태를 모르는 것은 지갑(`GetWallet`)을 다시 받으면 들어옵니다.
         */
        static int32 applyItemsToInventory( const vector<LedgerBalance>& listBalance, const vector<LedgerItem>& listItem, bool bSnapshot, Inventory& inoutBag, Equipment* pEquipment );
    };
} // namespace sw
