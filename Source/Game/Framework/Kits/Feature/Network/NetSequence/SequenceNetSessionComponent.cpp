#include "pch.h"

#include "Game/Framework/Kits/Feature/Network/NetSequence/SequenceNetSessionComponent.h"

#include "Core/Log/Logger.h"

#include "Engine/Base/SceneIterationKey.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManagerResolve.inl"
#include "Engine/World/Object/GameObject/Subsystem/SceneNetContextSubsystem.h"

#include "Foundation/Network/Message/NetMessageRouter.h"

namespace sw
{
    SequenceNetSessionComponent::SequenceNetSessionComponent( GameObject& owner )
        : NetSessionComponent{ owner }
        , _server{}
        , _client{}
    {
    }

    void SequenceNetSessionComponent::onNetSessionBegin( const SceneNetContext& link, GameObjectManager& manager, const SceneIterationKey& key )
    {
        startReplicationSession( link, link._pPeers, manager, key, _server, _client, "Sequence" );
    }

    void SequenceNetSessionComponent::updateNetSession( GameObjectManager& /*manager*/ )
    {
        // 보내기는 디렉터(다른 오브젝트)의 재생 상태를 읽고 서버에서는 건너뛰기로 바꾼다 — 틱 뒤 게임 스레드 일이다.
        if ( isServer() )
            _server.update();
        else
            _client.update();
    }
} // namespace sw
