/**
 * @file SequenceReplicationClient.h
 * @brief 컷씬 재생 복제의 클라이언트 쪽입니다 — 서버가 튼 재생을 받아 같은 시퀀스를 틀고 건너뛰기를 청한다(메시지 표는 `SequenceReplicationServer.h`).
 */
#pragma once
#include "Core/Base/Constants.h"
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/vector.h"

#include "Engine/Base/EngineConstants.h"
#include "Engine/Network/NetMessageBodyCodec.h"

#include "Game/Framework/GameFrameworkExports.h"
#include "Game/Framework/Kits/Feature/Network/NetKitMessageRange.h"
#include "Game/Framework/Kits/Feature/Network/NetSequence/SequenceReplicationServer.h"
#include "Game/Framework/Runtime/Gameplay/Interaction/SequenceTriggerComponent.h"

#include "Foundation/Network/Message/INetMessageHandler.h"
#include "Foundation/Network/Message/NetMessageTable.h"
#include "Foundation/Network/Message/NetMessageWriter.h"
#include "Foundation/Network/NetProtocol.h"
#include "Foundation/Object/ComponentHandle.h"
#include "Foundation/Object/GameObjectHandle.h"
#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class GameObjectManager;
    class INetPeers;
    class SceneIterationKey;

    /**
     * @class SequenceReplicationClient
     * @brief 클라이언트 쪽입니다. 시작을 받아 그 프레임부터 원격 재생(`SequencePlayerComponent::setRemoteDriven`)으로 틀고, 끝을 받으면 끝으로 건너뛰며,
     *        로컬 건너뛰기 입력은 `Activator` 재생일 때 서버에 요청합니다.
     * @details 로컬 입력은 재생 상태를 직접 바꾸지 않는다. 서버가 검증해 끝을 보내야 끝난다(언리얼 컷씬 스킵의 서버 RPC 와 같은 자리). 메시지는 게임 프레임 앞(`GameNetSessionSubsystem::update`, 게임 스레드 · 틱 밖)에서 받는다. `update` 는 세션 컴포넌트의 틱 뒤 작업이 부른다.
     */
    class SW_KIT_API SequenceReplicationClient : public NetTableHandler<SequenceReplicationClient, NetSequenceMessage::Table, NetSequenceMessage::Start, NetSequenceMessage::End>
    {
    public:
        SequenceReplicationClient();

        void initialize( INetPeers* pHost, GameObjectManager* pManager, const SceneIterationKey& key );
        /** @brief 디렉터에 쌓인 건너뛰기 요청을 꺼내 `Activator` 재생마다 서버에 한 번 보냅니다(게임 스레드, 틱 밖). 전원 재생의 요청은 버린다. */
        void update();

        /** @brief 서버의 새 월드에 들어왔습니다 — 앞 월드의 재생 번호를 잊습니다(서버는 씬마다 1 부터 매긴다). */
        void            onWorldOpened( uint32 generation ) override;
        NetHandleResult receive( NetSequenceMessage::Start, const NetMessageContext& context, const SequenceNetStartBody& body );
        NetHandleResult receive( NetSequenceMessage::End, const NetMessageContext& context, const SequenceNetEndBody& body );

        /** @brief 서버가 끝을 보내지 않은 재생 수입니다. */
        uint32                          getActivePlayCount() const { return static_cast<uint32>( _listPlay.size() ); }
        const SequenceReplicationStats& getStats() const { return _stats; }

    private:
        struct Play
        {
            uint32                  _playID{ 0 };
            GameObjectHandle        _director{};
            SequenceTriggerAudience _audience{ SequenceTriggerAudience::Everyone };
            uint8                   _bSkipRequested{ SW_FALSE }; ///< 서버에 건너뛰기 요청을 보냈다
        };

    private:
        vector<Play>             _listPlay;
        SequenceReplicationStats _stats;
        NetMessageWriter         _writer;
        INetPeers*               _pHost;
        GameObjectManager*       _pManager;
    };
} // namespace sw
