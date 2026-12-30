/**
 * @file SequenceNetSessionComponent.h
 * @brief 게임 인스턴스의 네트워크 세션(월드의 넷 링크 `SceneNetContextSubsystem`)이 열려 있으면 그 씬의 컷씬 재생(시퀀스 트리거)을 복제합니다.
 * @details 씬에 오브젝트 하나로 둔다. 역할은 넷 링크가 정한다: 서버면 `SequenceReplicationServer`, 클라이언트면 `SequenceNetSessionComponent::ReplicationClient`, 링크가 없으면(혼자 하는 게임) 아무것도 하지 않는다.
 *          오브젝트 번호표는 플레이 시작 때 만들고 디렉터 · 폰과 같은 씬 문서에 둔다. 서버는 마지막 틱 그룹(`PostUpdate`)에서 보낸다 — 트리거가 이번 프레임에 튼 재생을
 *          같은 프레임에 보낸다. 클라이언트는 메시지를 게임 프레임 앞에서 받아 바로 틀고, 로컬 건너뛰기 요청은 틱 뒤에 보낸다.
 *          `Game_NetPairedAnimation` 의 세션 컴포넌트와 같은 꼴이다.
 */
#pragma once
#include "Core/Base/Constants.h"
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/vector.h"

#include "Engine/Base/EngineConstants.h"
#include "Engine/Network/Session/NetMessageBodyCodec.h"
#include "Engine/World/Object/GameObject/ComponentHandle.h"
#include "Engine/World/Object/GameObject/GameObjectHandle.h"

#include "Game/Framework/Kits/Feature/Network/NetKitMessageRange.h"
#include "Game/Framework/Kits/Feature/Network/NetSequence/SequenceReplicationServer.h"
#include "Game/Framework/Runtime/Base/Network/NetSessionComponent.h"
#include "Game/Framework/Runtime/Gameplay/Interaction/SequenceTriggerComponent.h"

#include "Foundation/Network/Message/INetMessageHandler.h"
#include "Foundation/Network/Message/NetMessageTable.h"
#include "Foundation/Network/Message/NetMessageWriter.h"
#include "Foundation/Network/NetProtocol.h"
#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class GameObjectManager;
    class INetPeers;
    class SceneIterationKey;

    /**
     * @class SequenceNetSessionComponent
     * @brief 씬 하나의 컷씬 재생 복제를 넷 링크에 잇습니다. 자세한 계약은 파일 머리말 · `SequenceReplicationServer.h` 를 보세요.
     */
    REFLECT( Category = "Network", DisplayName = "Sequence Net Session", Tooltip = "Replicates the cutscenes this scene's sequence triggers play on the server over the world's network link" )
    class SW_KIT_API SequenceNetSessionComponent : public NetSessionComponent
    {
    public:
        REFLECT_BODY();

        static constexpr TickGroup kTickGroup = TickGroup::PostUpdate; ///< 트리거 · 디렉터의 틱 뒤에 보낸다 — 마지막 그룹에서 돈다.

        explicit SequenceNetSessionComponent( GameObject& owner );
        ~SequenceNetSessionComponent() override = default;

        const SequenceReplicationServer& getServer() const { return _server; }

    protected:
        void onNetSessionBegin( const SceneNetContext& link, GameObjectManager& manager, const SceneIterationKey& key ) override;
        void updateNetSession( GameObjectManager& manager ) override;

    private:
        /**
         * @class ReplicationClient
         * @brief 클라이언트 쪽입니다. 시작을 받아 그 프레임부터 원격 재생(`SequencePlayerComponent::playRemote`)으로 틀고, 끝을 받으면 끝으로 건너뛰며,
         *        로컬 건너뛰기 입력은 `Activator` 재생일 때 서버에 요청합니다.
         * @details 로컬 입력은 재생 상태를 직접 바꾸지 않는다. 서버가 검증해 끝을 보내야 끝난다(언리얼 컷씬 스킵의 서버 RPC 와 같은 자리). 메시지는 게임 프레임 앞(`NetSessionSubsystem::update`, 게임 스레드 · 틱 밖)에서 받는다. `update` 는 세션 컴포넌트의 틱 뒤 작업이 부른다.
         */
        class SW_KIT_API ReplicationClient : public NetTableHandler<ReplicationClient, NetSequenceMessage::Table, NetMessageDirection::ToClient>
        {
        public:
            ReplicationClient();

            void initialize( INetPeers* pHost, GameObjectManager* pManager, const SceneIterationKey& key );
            /** @brief 디렉터에 쌓인 건너뛰기 요청을 꺼내 `Activator` 재생마다 서버에 한 번 보냅니다(게임 스레드, 틱 밖). 전원 재생의 요청은 버린다. */
            void update();

            /** @brief 서버의 새 월드에 들어왔습니다 — 앞 월드의 재생 번호를 잊습니다(서버는 씬마다 1 부터 매긴다). */
            void            onWorldOpened( uint32 generation ) override;
            NetHandleResult receive( NetMessageKey<NetSequenceStartMessage>, const NetMessageContext& context, const SequenceNetStartBody& body );
            NetHandleResult receive( NetMessageKey<NetSequenceEndMessage>, const NetMessageContext& context, const SequenceNetEndBody& body );

        private:
            struct Play
            {
                GameObjectHandle        _director{};
                SequenceTriggerAudience _audience{ SequenceTriggerAudience::Everyone };
                uint8                   _bSkipRequested{ SW_FALSE }; ///< 서버에 건너뛰기 요청을 보냈다
                uint32                  _playID{ 0 };
            };

        private:
            vector<Play>       _listPlay;
            NetMessageWriter   _writer;
            INetPeers*         _pHost;
            GameObjectManager* _pManager;
        };

        PROPERTY( NoSave )
        SequenceReplicationServer _server;
        PROPERTY( NoSave )
        ReplicationClient _client;
    };
} // namespace sw
