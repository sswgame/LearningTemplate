/**
 * @file HubSimulationComponent.h
 * @brief 씬의 허브 오브젝트입니다 — 게임 네트워크 세션의 역할을 보고 서버면 서버 링크(`IHubServer`), 클라이언트면 `HubClientLink` 를 세웁니다.
 * @details 역할은 실행 인자 · 서버 설정이 정한다(`NetSessionSubsystem`). 전용 서버(`Server -server-config=…`)가 허브를 돌리고,
 *          클라이언트는 로그인 뒤 게임 접속 티켓으로 붙는다(`net.ticketconnect` — 서버는 티켓의 계정으로 진행을 읽는다). 세션이 없으면(혼자 띄운 App) 규칙만 확인하고 쉰다.
 *          허브 맵(`maps/hub`)이 이 오브젝트(HubServer)를 둔다 — 전용 서버가 여는 시작 맵이 허브라 서버를 띄우면 허브가 선다. 티켓을 요구하지 않는 세션(리슨 호스트 ·
 *          티켓 없는 설정 — `SceneNetContext::_bTicketRequired`)에는 계정이 없으므로 허브 서버를 세우지 않고, 접속한 클라이언트는 아바타 없이 같은 씬에 있기만 한다. 클라이언트가 매치 서버로 옮기면(온라인 흐름)
 *          링크가 먼저 떨어져 클라이언트 링크를 내리고, 허브로 돌아와 다시 걸리면 새로 세운다.
 *          서버 링크는 서버 전용 코드라 공장(`IHubServerFactory`)으로 세운다. 진행 저장소는 전용 서버의 온라인 조립 저장소(저장소 계약 `ServiceStore`)다 — 두 프로세스
 *          시나리오는 서버 설정의 메모리 저장소라 실행마다 새로 시작하고, 한 번의 서버 실행 안에서 저장 → 재접속 읽기는 그대로 지난다(`py -3 -m Scripts login-connect-session mmo`).
 *          개발 명령 `hub.*` 과 감시 값 `Hub.*` 가 시나리오의 손이다(`dev/game/automation/hub/hub_server_* · net_pair/`).
 */
#pragma once
#include "Core/Base/TypeAliases.h"
#include "Core/Base/expected.h"
#include "Core/Container/string.h"
#include "Core/Memory/Memory.h"

#include "Engine/World/Object/Component/Component.h"
#include "Engine/World/Scene/Streaming/StreamingCellGrid.h"

#include "Game/Samples/Hub/Network/IHubServer.h"
#include "Game/Samples/Hub/Simulation/HubSimulation.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    /** @brief 이 프로세스에서 허브가 선 역할입니다(감시 값 `Hub.NetRole` 이 이름을 읽는다). */
    ENUM()
    enum class HubNetRole : uint8
    {
        Alone = 0, ///< 망 없이 혼자 돈다
        Server,    ///< 허브 서버로 섰다
        Client     ///< 허브 서버에 붙은 클라이언트다
    };

    /**
     * @class HubSimulationComponent
     * @brief 허브 하나의 규칙 데이터와 망 잇기를 듭니다.
     */
    // 틱이 망 처리기 등록 · 서버 갱신 · 클라이언트 펌프를 바로 한다 — 게임 스레드 것이라 병렬 배치에서 돌리지 않는다.
    REFLECT( TickMode = Main, Category = "Hub", DisplayName = "Hub Simulation", Tooltip = "Runs the hub on the dedicated server and shows the server's progress on a client" )
    class HubSimulationComponent : public Component
    {
    public:
        REFLECT_BODY();
        SW_REGISTERED_COMPONENT( HubSimulationComponent );

        explicit HubSimulationComponent( GameObject& owner );
        ~HubSimulationComponent() override = default;

        void onBeginPlay() override;
        void onEndPlay() override;
        void onTick( TickContext& context ) override;

        /** @brief 규칙 데이터가 허브를 세울 수 있으면 1 입니다(세션과 상관없이 시작할 때 본다). */
        FUNCTION( Watch = "Hub.RulesValid", Tooltip = "1 when the scene's hub rules build a valid hub" )
        int32 getRulesValid() const { return _bRulesValid != SW_FALSE ? 1 : 0; }
        FUNCTION( Watch = "Hub.NetRole", Tooltip = "HubNetRole name of this process" )
        HubNetRole getNetRole() const;

        const HubRules& getRules() const { return _rules; }
        /** @brief 서버 역할로 선 서버 링크입니다. 서지 않았으면 nullptr 입니다(폰 복제가 읽는다 — `HubPawnReplicationComponent`). */
        IHubServer*          findServer() const { return _pServer.get(); }
        HubClientLink&       getClient() { return _client; }
        const HubClientLink& getClient() const { return _client; }

        // 서버가 알린 값의 감시 값입니다. 접속 전 · 받기 전에는 값이 없다(0 과 구분한다).
        FUNCTION( Watch = "Hub.AvatarID", Tooltip = "Avatar id the server gave this client" )
        optional<uint32> findAvatarID() const { return findShown( &HubPlayerController::_avatarID ); }
        FUNCTION( Watch = "Hub.Level", Tooltip = "Level the server last sent" )
        optional<int32> findShownLevel() const { return findShown( &HubPlayerController::_shownLevel ); }
        FUNCTION( Watch = "Hub.Experience", Tooltip = "Experience the server last sent" )
        optional<int32> findShownExperience() const { return findShown( &HubPlayerController::_shownExperience ); }
        FUNCTION( Watch = "Hub.Coins", Tooltip = "Coins the server last sent" )
        optional<int32> findShownCoins() const { return findShown( &HubPlayerController::_shownCoins ); }
        FUNCTION( Watch = "Hub.Herbs", Tooltip = "Herbs gathered, as the server last sent" )
        optional<int32> findShownHerbCount() const { return findShown( &HubPlayerController::_shownHerbCount ); }
        FUNCTION( Watch = "Hub.Defeats", Tooltip = "Creatures felled, as the server last sent" )
        optional<int32> findShownDefeatCount() const { return findShown( &HubPlayerController::_shownDefeatCount ); }
        FUNCTION( Watch = "Hub.PartySize", Tooltip = "Party size the server last sent (1 alone)" )
        optional<int32> findShownPartySize() const { return findShown( &HubPlayerController::_shownPartySize ); }
        FUNCTION( Watch = "Hub.ResultCount", Tooltip = "Action results the server sent" )
        optional<int32> findResultCount() const { return _client.isActive() ? optional<int32>( _client.getPlayerController()._resultCount ) : nullopt; }
        FUNCTION( Watch = "Hub.LastResult", Tooltip = "HubActionResult name of the last action result the server sent" )
        optional<HubActionResult> findLastResult() const
        {
            return _client.isActive() && _client.getPlayerController()._resultCount > 0 ? optional<HubActionResult>( _client.getPlayerController()._lastResult ) : nullopt;
        }
        FUNCTION( Watch = "Hub.VisibleNetObjects", Tooltip = "Creatures, herbs and avatars the MMO replication shows this client" )
        optional<int32> countVisibleNetObjects() const { return _client.isActive() ? optional<int32>( _client.getView().getNetObjectCount() ) : nullopt; }

    private:
        /** @brief 접속해 서버의 진행을 받은 뒤(아바타 번호가 있다)에만 @p pField 의 값입니다. */
        template <typename T>
        optional<T> findShown( T HubPlayerController::* pField ) const
        {
            const HubPlayerController& agent = _client.getPlayerController();
            return _client.isActive() && agent._avatarID != 0 ? optional<T>( agent.*pField ) : nullopt;
        }
        /** @brief 씬의 넷 링크가 걸려 있으면 역할에 맞는 링크를 한 번 세웁니다. */
        void tryStartLink();
        /** @brief 서버 · 클라이언트 링크를 모두 내립니다(세션이 닫혔거나 플레이를 마쳤다). */
        void               stopLink();
        [[nodiscard]] bool startServer( INetPeers& peers, NetMessageRouter& router );

    private:
        PROPERTY( Required, Category = "Hub", DisplayName = "Rules", Tooltip = "Combat, gathering, growth and party numbers of the hub" )
        HubRules _rules{};
        PROPERTY( Category = "Hub", DisplayName = "Interest Grid", Tooltip = "Cells the MMO replication uses to find what each player sees" )
        StreamingCellGridDef _interestGrid{};
        PROPERTY( Transient )
        unique_ptr<IHubServer> _pServer; ///< 서버 역할일 때 세운 서버 링크(공장 `IHubServerFactory` — 서버 구성에만 있다)
        PROPERTY( Transient )
        HubClientLink _client;
        PROPERTY( Transient )
        uint32 _linkSessionSerial; ///< 링크를 세운 세션의 번호(`SceneNetContext::_sessionSerial`). 달라졌으면 그 세션은 닫혔다
        PROPERTY( Transient )
        uint8 _bRulesValid;
        PROPERTY( Transient )
        uint8 _bLinkTried; ///< 걸린 넷 링크로 링크를 세워 봤다(실패해도 다시 하지 않는다 — 오류는 한 번 알린다)
    };
} // namespace sw
