/**
 * @file HubBagMessage.h
 * @brief 서버가 폰의 가방을 그 주인에게만 보내는 메시지입니다 — 바뀐 가방 상태와 마지막 가방 명령의 결과.
 * @details 명령은 원격 호출(`CharacterEquipmentComponent` 의 `Server` 함수)로 가고 답은 이 메시지로 온다. 스냅샷 복제는 객체 하나가 255 바이트까지이고 모두에게 보여 가방에 쓰지 못한다.
 */
#pragma once
#include "Core/Base/TypeAliases.h"
#include "Core/Container/vector.h"

#include "Engine/Network/Session/NetMessageBodyCodec.h"

#include "Game/Framework/Runtime/Gameplay/Inventory/Item/ItemWorkshop.h"
#include "Game/Samples/Hub/Network/HubNetMessageRange.h"
#include "Game/Samples/Hub/Simulation/HubSimulation.h"

#include "Foundation/Network/Message/NetMessageTable.h"
#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    /** @brief 주인에게 보내는 가방 소식 하나입니다. */
    REFLECT()
    struct HubBagBody
    {
        REFLECT_BODY();
        PROPERTY( MaxCount = HubProfile::kMaxBagBytes, Min = 0, Max = 255 )
        vector<uint8> _state{}; ///< `CharacterEquipmentComponent::writeOwnerState`. 비면 가방은 그대로다
        PROPERTY()
        InventoryCommandReport _report{}; ///< `_count` 가 0 이면 새 결과가 없다
    };

    /** @brief 가방 메시지 표입니다. 월드 범위라 허브 씬에 들어온 연결에만 간다. */
    struct HubBagMessage
    {
        using Table = NetWorldMessageTable<HubNetMessageRange::kHubBag,
                                           NetMessageBodyDesc<struct HubBagUpdateMessage, 0, NetMessageDirection::ToClient, NetChannelType::ReliableOrdered, HubBagBody>>;
    };
} // namespace sw
