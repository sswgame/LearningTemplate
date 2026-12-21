#include "pch.h"

#include "Game/Framework/Kits/Feature/Network/NetSequence/SequenceNetSessionComponent.h"

#include "Core/Log/Logger.h"

#include "Engine/Base/SceneIterationKey.h"
#include "Engine/Object/GameObject/GameObject.h"
#include "Engine/Object/GameObject/GameObjectManagerResolve.inl"
#include "Engine/Object/GameObject/Subsystem/SceneNetLinkSubsystem.h"

#include "Foundation/Network/Message/NetMessageRouter.h"

namespace sw
{
    SequenceNetSessionComponent::SequenceNetSessionComponent()
        : _server{}
        , _client{}
    {
    }

    void SequenceNetSessionComponent::onNetSessionBegin( const NetLinkValue& link, GameObjectManager& manager, const SceneIterationKey& key )
    {
        if ( isServer() )
            _server.initialize( link._pPeers, &manager, key );
        else
            _client.initialize( link._pPeers, &manager, key );
        INetMessageHandler& handler = isServer() ? static_cast<INetMessageHandler&>( _server ) : static_cast<INetMessageHandler&>( _client );
        startSession( link, handler, "Sequence" );
    }

    void SequenceNetSessionComponent::updateNetSession( GameObjectManager& manager )
    {
        (void)manager;
        // 보내기는 디렉터(다른 오브젝트)의 재생 상태를 읽고 서버에서는 건너뛰기로 바꾼다 — 틱 뒤 게임 스레드 일이다.
        if ( isServer() )
            _server.update();
        else
            _client.update();
    }
} // namespace sw
