/**
 * @file SceneNetLinkTestBinding.h
 * @brief 단위 테스트가 월드 하나를 서버 · 클라이언트 넷 월드로 만드는 장치입니다 — 아무 데도 보내지 않는 창구와 빈 라우터를 씬 넷 링크(`SceneNetContextSubsystem`)에 올립니다(nogpu, 연결 없음).
 * @details 판정 자리(`GameplayAuthority`)처럼 링크의 역할만 읽거나, 라우터에 단 처리기가 메시지 하나를 받은 뒤를 볼 때 쓴다. 메시지를 주고받는 테스트는 하니스(`NetSimulationWorld`)를 쓴다.
 */
#pragma once
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Object/GameObject/Subsystem/SceneNetContextSubsystem.h"

#include "Foundation/Network/Connection/NetEndpoint.h"
#include "Foundation/Network/Message/NetMessageRouter.h"
#include "Framework/TestCaseRegistration.h"
#include "Unit/Foundation/Network/FakeNetPeers.h"

namespace sw
{
    /** @brief @p manager 의 월드에 역할 @p role 의 넷 링크를 올리고, 사라질 때 내립니다. 매니저보다 먼저 사라져야 한다(지역 변수는 매니저 뒤에 둔다). */
    class SceneNetLinkTestBinding
    {
    public:
        SceneNetLinkTestBinding( GameObjectManager& manager, NetPeerRole role, bool bTicketRequired = false )
            : _peers{ role }
            , _router{}
            , _manager{ manager }
        {
            if ( role == NetPeerRole::Client )
                _peers._clientIndex = 0;
            SceneNetContext link;
            link._pPeers          = &_peers;
            link._pRouter         = &_router;
            link._role            = role;
            link._bTicketRequired = bTicketRequired ? SW_TRUE : SW_FALSE;
            SW_REQUIRE_TRUE( _manager.getSubsystem<SceneNetContextSubsystem>().link( link, 0 ) );
        }
        /** @brief 세션이 닫힌 것처럼 라우터를 닫습니다 — 링크는 저절로 빈 것이 된다. */
        void closeSession() { _router.closeSession(); }
        /** @brief 상대(연결 0)가 보낸 메시지 @p bytes 를 라우터에 단 처리기에 넘깁니다. */
        NetHandleResult deliver( vector_reference<const uint8> bytes )
        {
            NetMessageContext context;
            context._connectionID = 0;
            context._channel      = NetChannelType::ReliableOrdered;
            return _router.dispatch( _peers.isServer() ? NetPeerRole::Server : NetPeerRole::Client, context, bytes.data(), static_cast<int32>( bytes.size() ) );
        }
        ~SceneNetLinkTestBinding() { _manager.getSubsystem<SceneNetContextSubsystem>().unlink(); }

        SceneNetLinkTestBinding( const SceneNetLinkTestBinding& )            = delete;
        SceneNetLinkTestBinding& operator=( const SceneNetLinkTestBinding& ) = delete;

    private:
        test::FakeNetPeers _peers;
        NetMessageRouter   _router;
        GameObjectManager& _manager;
    };
} // namespace sw
