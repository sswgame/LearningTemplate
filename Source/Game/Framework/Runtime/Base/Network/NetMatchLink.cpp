#include "pch.h"

#include "Game/Framework/Runtime/Base/Network/NetMatchLink.h"

#include "Core/Log/Logger.h"

#include "Engine/Network/Session/NetSessionSubsystem.h"

#include "Game/Framework/Runtime/Base/Subsystem/GameSubsystems.h"

#include "Foundation/Network/Connection/NetEndpoint.h"
#include "Foundation/Network/Message/INetMessageHandler.h"

namespace sw
{
    bool NetMatchLink::attach( INetMessageHandler& handler )
    {
        close();
        NetSessionSubsystem* const pNetSession = GameInstanceSubsystem::findSubsystem<NetSessionSubsystem>();
        if ( pNetSession == nullptr || pNetSession->isActive() == false )
            return true; // 혼자 하는 판이다
        _subscription = pNetSession->getRouter().registerHandler( &handler );
        if ( _subscription.isActive() == false )
        {
            SW_LOG_ERROR_ID( "NetMatchLink.HandlerTaken", "[NetMatchLink] 메시지 영역 %# 을 다른 처리기가 쥐고 있어 넷 판을 시작하지 않는다", static_cast<uint32>( handler.getMessageRangeBase() ) );
            return false;
        }
        _pNetSession = pNetSession;
        return true;
    }

    void NetMatchLink::close()
    {
        _subscription.reset();
        _pNetSession = nullptr;
    }

    bool NetMatchLink::isServer() const
    {
        return _pNetSession != nullptr && _pNetSession->getPeers().isServer();
    }

    bool NetMatchLink::isClient() const
    {
        return _pNetSession != nullptr && _pNetSession->getPeers().isServer() == false;
    }

    INetPeers& NetMatchLink::getPeers() const
    {
        return _pNetSession->getPeers();
    }

    uint32 NetMatchLink::getWorldGeneration() const
    {
        return _pNetSession->getRouter().getWorldGeneration();
    }
} // namespace sw
