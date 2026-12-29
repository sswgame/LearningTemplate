#include "pch.h"

#include "Game/Samples/Hub/Simulation/HubSimulationComponent.h"

#include "Core/Serialization/BitWriter.h"
#include "Core/String/StringBuilder.h"
#include "Core/String/StringUtil.h"

#include "Engine/Data/Serialization/Layout/ReplicatedLayout.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Object/GameObject/GameObjectManager.inl"
#include "Engine/World/Object/GameObject/Subsystem/SceneNetContextSubsystem.h"
#include "Engine/World/Scene/Scene.h"
#include "Engine/World/Scene/SceneSubsystem.h"

#include "Game/Framework/Runtime/Base/Subsystem/GameSubsystems.h"
#include "Game/Framework/Runtime/Gameplay/Appearance/Component/CharacterEquipmentComponent.h"

namespace sw
{
    namespace
    {
        constexpr float32 kHubInterestCellSize      = 32.0f;
        constexpr float32 kHubInterestLoadingRadius = 96.0f;
    } // namespace

    HubSimulationComponent::HubSimulationComponent( GameObject& owner )
        : Component{ owner }
        , _pServer{}
        , _client{}
        , _linkSessionSerial{ 0 }
        , _bRulesValid{ SW_FALSE }
        , _bLinkTried{ SW_FALSE }
    {
        _interestGrid._cellSize      = kHubInterestCellSize;
        _interestGrid._loadingRadius = kHubInterestLoadingRadius;
    }

    NetSessionRole HubSimulationComponent::getNetRole() const
    {
        if ( _pServer != nullptr )
            return NetSessionRole::Server;
        return _client.isActive() ? NetSessionRole::Client : NetSessionRole::None;
    }

    void HubSimulationComponent::onBeginPlay()
    {
        Component::onBeginPlay();
        _bRulesValid = _rules.validate() ? SW_TRUE : SW_FALSE;
        _bLinkTried  = SW_FALSE;
        tryStartLink();
    }

    void HubSimulationComponent::tryStartLink()
    {
        // 세션은 기동 때(전용 서버) 열리거나 플레이 중에(클라이언트 `net.ticketconnect` · 온라인 흐름) 열린다 — 링크가 걸리는 첫 틱에 한 번 세운다.
        const SceneNetContext* pLink     = SceneNetContextSubsystem::findBoundFor( *this );
        const bool             bLinkLost = pLink == nullptr || pLink->_sessionSerial != _linkSessionSerial;
        if ( _bLinkTried != SW_FALSE && bLinkLost )
        {
            stopLink(); // 매치 서버로 옮기며 허브 세션을 떠났거나 서버가 세션을 닫았다(틱 사이에 새 세션이 열린 것까지 번호로 가린다) — 다시 걸리면 새로 세운다
            _bLinkTried = SW_FALSE;
        }
        const bool bCannotLink = _bRulesValid == SW_FALSE || pLink == nullptr;
        if ( _bLinkTried != SW_FALSE || bCannotLink )
            return;
        _bLinkTried                 = SW_TRUE;
        _linkSessionSerial          = pLink->_sessionSerial;
        const SceneNetContext& link = *pLink;
        if ( link._role == NetPeerRole::Server )
        {
            // 허브는 계정마다 진행을 저장한다 — 티켓을 요구하지 않는 세션(개발 · 리슨 호스트)에는 계정이 없어 허브 서버를 세우지 않는다. 접속한 클라이언트는 아바타 없이 같은 씬에 있다.
            if ( link._bTicketRequired == SW_FALSE )
            {
                SW_LOG_INFO_ID( "Hub.NoTicketSession", "[Hub] this session does not require game connect tickets (server config _bGameConnectTicket) - the hub server does not start" );
                return;
            }
            if ( startServer( *link._pPeers, *link._pRouter ) == false )
                SW_LOG_ERROR_ID( "Hub.ServerNotStarted", "[Hub] the hub server did not start - see the errors above" );
            return;
        }
        if ( _client.initialize( *link._pPeers, *link._pRouter ) == false )
        {
            SW_LOG_ERROR_ID( "Hub.ClientNotStarted", "[Hub] the hub client did not start - see the errors above" );
            return;
        }
        // 이 오브젝트의 장비가 서버에 선 자기 폰의 가방을 비춘다. 플레이어에 달면 혼자 하는 허브의 줍기가 조종자 가방보다 이 가방을 먼저 찾는다.
        if ( CharacterEquipmentComponent* const pBag = getOwner().getComponent<CharacterEquipmentComponent>() )
            _client.bindBag( *pBag );
    }

    bool HubSimulationComponent::startServer( INetPeers& peers, NetMessageRouter& router )
    {
        // 서버 링크는 서버 전용 코드다 — 클라이언트 구성에는 공장이 없다. 진행 저장소는 전용 서버의 온라인 조립 저장소다(공장이 찾는다).
        IHubServerFactory* const pFactory = GameInstanceSubsystem::findSubsystem<IHubServerFactory>();
        GameObjectManager* const pManager = findMutableManager();
        if ( pFactory == nullptr )
        {
            SW_LOG_ERROR_ID( "Hub.ServerCodeMissing", "[Hub] this build has no hub server code (client configuration) - the server role cannot start" );
            return false;
        }
        if ( pManager == nullptr )
            return false;
        _pServer = pFactory->createServer( peers, router, _rules, _interestGrid, *pManager );
        return _pServer != nullptr;
    }

    void HubSimulationComponent::stopLink()
    {
        if ( _pServer != nullptr )
            _pServer->shutdown();
        _pServer.reset();
        _client.shutdown();
    }

    void HubSimulationComponent::onEndPlay()
    {
        stopLink();
        Component::onEndPlay();
    }

    void HubSimulationComponent::onTick( TickContext& context )
    {
        Component::onTick( context );
        tryStartLink();
        if ( _pServer != nullptr )
            _pServer->update( context.getDeltaTime().count() );
        _client.update();
    }
} // namespace sw
