/**
 * @file HubNetMessage.h
 * @brief 허브 게임의 넷 메시지 표 하나입니다 — 서버가 폰의 가방을 그 주인에게만 보내는 메시지와, 낯선 길 동행의 신호 · 상태입니다.
 * @details - 라우터는 세션 동안 한 영역에 표 하나만 받는다. 게임 메시지는 모두 여기에 줄로 더하고, 줄마다 받는 처리기를 적는다(`NetHandledMessageDesc`) — 처리기 둘이 한 씬에 서도 겹치지 않는다.
 *          - 가방: 명령은 원격 호출(`CharacterEquipmentComponent` 의 `Server` 함수)로 가고 답은 이 메시지로 온다. 스냅샷 복제는 모두에게 보여 가방에 쓰지 못한다.
 */
#pragma once
#include "Core/Base/TypeAliases.h"
#include "Core/Container/vector.h"

#include "Engine/Network/Session/NetMessageBodyCodec.h"
#include "Engine/Network/Session/NetStatePiece.h"

#include "Game/Framework/Runtime/Gameplay/Inventory/Item/ItemWorkshop.h"
#include "Game/Framework/Runtime/Gameplay/Party/StrangerBond.h"
#include "Game/Samples/Hub/Simulation/HubSimulation.h"

#include "Foundation/Network/Message/NetMessageTable.h"
#include "Foundation/Network/NetProtocol.h"
#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class HubBagUpdates;
    class NetStrangerRoadClient;
    class NetStrangerRoadServer;

    /** @brief 주인에게 보내는 가방 소식 하나입니다. 가방은 콘텐츠와 함께 커지므로 통째로 `LayoutSerializer` 바이트로 만들어 나눠 보냅니다(`NetStatePiece`). */
    REFLECT()
    struct HubBagBody
    {
        REFLECT_BODY();
        PROPERTY( MaxCount = HubProfile::kMaxBagBytes, Min = 0, Max = 255 )
        vector<uint8> _state{}; ///< `CharacterEquipmentComponent::writeOwnerState`. 비면 가방은 그대로다
        PROPERTY()
        InventoryCommandReport _report{}; ///< `_count` 가 0 이면 새 결과가 없다
    };

    /** @brief 낯선 길의 짝에게 내는 신호입니다. 누가 냈는지는 연결이 정하므로 실을 값이 없습니다. */
    REFLECT()
    struct StrangerPingBody
    {
        REFLECT_BODY();
    };

    /** @brief 허브 게임의 메시지 표입니다. 월드 범위라 그 씬에 들어온 연결에만 간다. */
    struct HubNetMessage
    {
        using Table = NetWorldMessageTable<NetMessageRange::kGame,
                                           NetHandledMessageDesc<NetMessageBodyDesc<struct HubBagUpdateMessage, 0, NetMessageDirection::ToClient, NetChannelType::ReliableOrdered, NetStatePiece>, HubBagUpdates>,
                                           NetHandledMessageDesc<NetLimitedMessageDesc<NetMessageBodyDesc<struct NetStrangerRoadPingMessage, 1, NetMessageDirection::ToServer, NetChannelType::ReliableOrdered, StrangerPingBody>, NetRequestLimit::kCommand>, NetStrangerRoadServer>,
                                           NetHandledMessageDesc<NetMessageBodyDesc<struct NetStrangerRoadStateMessage, 2, NetMessageDirection::ToClient, NetChannelType::ReliableOrdered, StrangerPartnerView>, NetStrangerRoadClient>>;
    };
} // namespace sw
