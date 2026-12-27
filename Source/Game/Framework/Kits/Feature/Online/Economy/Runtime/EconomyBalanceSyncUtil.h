/**
 * @file EconomyBalanceSyncUtil.h
 * @brief 서버 원장의 잔액을 클라이언트의 `Wallet`(화폐)과 `Inventory`(아이템)에 차이만큼 맞춥니다. 원장이 원본이고 둘은 읽기 사본입니다.
 * @details 화폐(`LedgerAssetKind::Currency`)는 지갑 통화로, 아이템은 아이템 id 로 비춘다. 이름은 `LedgerAssetID::getName` 이다. 아이템 id 는 hashed_string 이라 대소문자를 구분하지 않는다. 게임 고유 자산(Custom)은 건너뛴다.
 *          인스턴스 아이템(장비 개체)은 잔액에 상태가 없어 `applyItemsToInventory` 가 지갑의 개체 상태와 함께 비춘다. 개체 슬롯(`InventorySlot::_instanceID`)은 수량 맞추기에서 세지도 빼지도 않는다.
 *          지갑은 `add` 와 `charge` 로 맞추므로 화면 이벤트("+20 Gold")가 그대로 발생하고 빚(환불 회수로 생긴 음수 잔액)도 그대로 반영한다.
 *          인벤토리는 `addItem` 과 `consumeItem` 으로 맞춘다(원장이 정본이라 빠진 개체는 소비로 본다). 슬롯 배치는 클라이언트의 것이고 빚은 0으로 반영한다.
 *          @p bSnapshot 이 true 이면 목록에 없는 화폐와 아이템을 0으로 맞춘다(지갑 전체 응답). 아니면 목록에 포함된 것만 맞춘다(구매, 거래, 우편 응답의 바뀐 잔액).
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
        /** @brief 잔액을 맞춥니다. 슬롯이나 무게가 모자라 넣지 못한 개수의 합을 반환하며, 화면이 "가방이 가득 참" 을 띄우는 데 씁니다. */
        static int32 applyToInventory( const vector<LedgerBalance>& listBalance, bool bSnapshot, Inventory& inoutInventory );
        /**
         * @brief 장비 개체를 맞춥니다. 가진 개체는 @p listItem 의 상태로 넣거나 덮고, 잃은 개체(@p bSnapshot 이면 목록에 없는 것, 아니면 양 0 으로 온 것)는 가방과 장비에서 뺍니다.
         * @details 낀 개체는 낀 자리에서 갱신하므로 가방에 둘로 늘지 않습니다. @p pEquipment 가 없는 게임은 nullptr 를 적습니다.
         * @return 상태를 모르거나, 가방의 카탈로그에 없는 정의이거나, 자리가 없어 넣지 못한 개체 수입니다. 상태를 모르는 것은 지갑(`GetWallet`)을 다시 받으면 들어옵니다.
         */
        static int32 applyItemsToInventory( const vector<LedgerBalance>& listBalance, const vector<LedgerItem>& listItem, bool bSnapshot, Inventory& inoutBag, Equipment* pEquipment );
    };
} // namespace sw
