/**
 * @file MinigameReplicationClient.h
 * @brief 하위 레벨 미니게임 복제의 클라이언트 쪽입니다 — 서버가 보낸 목록을 들고 준비를 알린다(메시지 표는 `MinigameReplicationServer.h`).
 */
#pragma once
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/Foundation/Macros.h"
#include "Core/Foundation/TypeAliases.h"
#include "Core/Network/Message/INetMessageHandler.h"
#include "Core/Network/Message/NetMessageTable.h"
#include "Core/Network/Message/NetMessageWriter.h"
#include "Core/Network/NetChannelKind.h"
#include "Core/Network/NetMessageRange.h"

#include "Engine/Scene/SceneSubLevelCapture.h"

#include "GameFramework/GameFrameworkExports.h"
#include "GameFramework/Runtime/Foundation/Minigame/MinigameReplicationServer.h"

namespace sw
{
    class INetPeers;
    /**
     * @class MinigameReplicationClient
     * @brief 클라이언트 쪽 — 받은 목록을 들고, 준비를 알립니다. 세우는 일은 `MinigameSubsystem` 가 합니다.
     */
    class SW_GF_API MinigameReplicationClient : public NetTableHandler<MinigameReplicationClient, MinigameNetMessage::Table, MinigameNetMessage::State>
    {
    public:
        MinigameReplicationClient();

        void initialize( INetPeers* pPeers );
        /** @brief 항목 @p entryID 의 맵을 다 읽었다(@p bLoaded) · 읽지 못했다고 서버에 알립니다. */
        void sendReady( uint32 entryID, bool bLoaded );

        NetHandleResult receive( MinigameNetMessage::State, const NetMessageContext& context, BitReader& body );
        /** @brief 새 월드입니다 — 앞 월드의 목록을 잊습니다. 서버가 처음부터 보낸다. */
        void onWorldOpened( uint32 generation ) override;

        /** @brief 이 월드의 목록을 받았으면 true 입니다. */
        bool                            isKnown() const { return _bKnown == SW_TRUE; }
        const vector<MinigameNetEntry>& getEntries() const { return _listEntry; }

    private:
        vector<MinigameNetEntry> _listEntry;
        NetMessageWriter         _writer;
        INetPeers*               _pPeers;
        uint8                    _bKnown;
    };
} // namespace sw
