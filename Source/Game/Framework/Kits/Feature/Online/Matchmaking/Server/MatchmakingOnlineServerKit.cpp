#include "pch.h"

#include "Core/Base/Constants.h"
#include "Core/Registry/RegistrationList.h"

#include "Engine/Asset/Cache/SharedAssetRef.h"
#include "Engine/Server/IServerService.h"

#include "Game/Framework/Kits/Feature/Online/Matchmaking/Server/MatchBackfillSender.h"
#include "Game/Framework/Kits/Feature/Online/Matchmaking/Server/MatchModeCatalog.h"
#include "Game/Framework/Kits/Feature/Online/Matchmaking/Server/MatchQueueLogic.h"
#include "Game/Framework/Kits/Feature/Online/Matchmaking/Server/MatchServerAgent.h"
#include "Game/Framework/Kits/Feature/Online/Matchmaking/Server/MatchmakingKitConfig.h"
#include "Game/Framework/Kits/Feature/Online/Matchmaking/Server/MatchmakingService.h"
#include "Game/Framework/Kits/Feature/Online/Matchmaking/Server/PartyLobbyLogic.h"
#include "Game/Framework/Kits/Feature/Online/OnlineCore/Server/AccountPresence.h"
#include "Game/Framework/Kits/Feature/Online/OnlineCore/Server/IAccountStatSource.h"
#include "Game/Framework/Kits/Feature/Online/OnlineCore/Server/IGroupChannelMembership.h"
#include "Game/Framework/Runtime/Online/Identity/Server/IAccountBlockList.h"
#include "Game/Framework/Runtime/Online/Server/OnlineServerConfig.h"
#include "Game/Framework/Runtime/Online/Server/OnlineServerKit.h"
#include "Game/Framework/Runtime/Online/Service/Server/OnlineServiceHost.h"

// 매칭 키트의 서버 조립 — 파티 · 로비 · 대기열(권한 매처는 모드마다 캐시 임대) · 바인딩을 만든다. 다른 서버의 파티원에게 결과를 알리려고 접속 상태를 받는다.
// 전용 서버 배정은 디렉터리에 등록된 서버(런타임이 `_publicAddress` 로 등록한다)에서 고른다.
// 설정은 `MatchmakingKitConfig` 이다.
// 채팅 키트가 있으면 파티 채널 멤버를 맞추고, 친구 키트가 있으면 파티 초대가 받는 사람의 차단을 본다.

namespace sw
{
    namespace
    {
        /**
         * @class MatchmakingOnlineServerKit
         * @brief 매칭 키트의 서버 조립입니다.
         */
        class MatchmakingOnlineServerKit final : public OnlineServerKit<OnlineKitRequired<>, OnlineKitOptional<IAccountStatSource, AccountPresence, IGroupChannelMembership, const IAccountBlockList>>
        {
        public:
            MatchmakingOnlineServerKit()
                : _pCatalog{}
                , _listMode{}
                , _partyLobby{}
                , _queue{}
                , _server{}
                , _agent{}
                , _backfill{}
                , _maxPartySize{ 0 }
                , _reconnectGrace{}
                , _cancelConfirmWait{}
                , _partyLobbyPolicy{}
                , _queuePolicy{}
                , _bGameServer{ SW_FALSE }
            {
            }

            [[nodiscard]] expected<void> initialize( OnlineServerKitContext& context, const OnlineServerKitEntry& entry, const Dependencies& ) override
            {
                MatchmakingKitConfig kitConfig;
                expected<void>       result = entry.readSettings( kitConfig );
                if ( result.has_value() == false )
                    return result;
                _maxPartySize      = kitConfig._maxPartySize;
                _reconnectGrace    = kitConfig._reconnectGrace;
                _cancelConfirmWait = kitConfig._cancelConfirmWait;
                _partyLobbyPolicy  = kitConfig._partyLobby;
                _queuePolicy       = kitConfig._queue;
                _bGameServer       = kitConfig._bGameServer ? SW_TRUE : SW_FALSE;
                if ( kitConfig._catalog.empty() == false )
                {
                    _pCatalog = kitConfig._catalog.acquire();
                    if ( _pCatalog == nullptr )
                        return unexpected( Error{ ErrorKind::NotFound, "the match mode catalog could not be read", kitConfig._catalog.path() } );
                    _listMode = _pCatalog->getModes();
                }
                _listMode.insert( _listMode.end(), kitConfig._listMode.begin(), kitConfig._listMode.end() );
                if ( _listMode.empty() )
                    return unexpected( Error{ ErrorKind::InvalidArgument, "the matchmaking kit needs at least one mode (_catalog or _listMode)" } );
                expected<void> registerServerServiceResult = registerServerService( context, entry, &_server );
                if ( registerServerServiceResult.has_value() == false )
                    return registerServerServiceResult;
                if ( _bGameServer == SW_FALSE )
                    return {};
                // 배정받은 계정만 게임 포트에 들이는 정책이다. 계정 키트의 `gameConnect` 가 `start` 에서 찾는다.
                _agent.initialize( context._serverDescriptor._serverID, context._serverDescriptor._capacity, kitConfig._agent );
                _backfill.initialize( &_queue, &_agent, context._serverDescriptor ); // 채운 사람이 접속할 곳은 디렉터리에 올린 이 서버의 설명이다
                return exposeInterface<IConnectAdmission>( context, entry, _agent ).and_then( [&]
                { return exposeInterface<IMatchBackfillSender>( context, entry, _backfill ); } );
            }

            expected<void> start( OnlineServerKitContext& context, const Dependencies& interfaces, const UnorderedDependencies& ) override
            {
                if ( context._pRouter == nullptr )
                    return unexpected( Error{ ErrorKind::InvalidArgument, "matchmaking needs a cache (authority leases and server lists)" } );
                if ( _partyLobby.initialize( context._pRouter, context._serverID, _partyLobbyPolicy, _maxPartySize ) == false )
                    return unexpected( Error{ ErrorKind::InvalidArgument, "matchmaking setting _maxPartySize is out of range (the party lobby service logged the range)" } );
                _partyLobby.linkBlockList( context._pStore, interfaces.find<const IAccountBlockList>() ); // 친구 키트(초대의 차단 확인)
                MatchQueueDependencies dependencies;
                dependencies._pRouter            = context._pRouter;
                dependencies._pBus               = context._pBus;
                dependencies._pPartyLobby        = &_partyLobby;
                dependencies._serverID           = context._serverID;
                dependencies._cancelConfirmWait  = _cancelConfirmWait;
                dependencies._policy             = _queuePolicy;
                dependencies._seatReservationTTL = context._pConfig->_seatReservation;
                dependencies._pStatSource        = interfaces.find<IAccountStatSource>(); // 실력 모드의 통계이다. 순위표 키트가 없으면 실력 모드는 기동 오류다
                if ( _queue.initialize( dependencies, _listMode ) == false )
                {
                    _partyLobby.shutdown(); // 실패한 start 는 `stop` 이 보지 않으므로 세운 파티 · 로비를 여기서 내린다
                    return unexpected( Error{ ErrorKind::InvalidArgument, "the match queue refused its settings (it logged which one - lease times, cancel wait, seat reservation or a rated mode without the leaderboard kit)" } );
                }
                if ( _bGameServer == SW_TRUE )
                    _agent.startReading( context._pRouter );                                                                                                           // 대기열이 남긴 명단 기록을 읽는다(버스 배정은 잃을 수 있다)
                _server.initialize( &_partyLobby, &_queue, _bGameServer == SW_TRUE ? &_agent : nullptr, interfaces.find<AccountPresence>(), context._metricRegistry ); // 배정 구독 · 시한은 서버가 돈다
                _server.setReconnectGrace( _reconnectGrace );
                _server.setGroupChannels( interfaces.find<IGroupChannelMembership>() );
                return {};
            }

            /** @brief 종료 드레인이 기다릴 진행 중인 일 — 큐에 선 이 서버의 티켓과 파티 · 로비 갱신. */
            int32 getOpenJobCount() const override { return _queue.getLocalTicketCount() + _partyLobby.getPendingCount(); }

            void beginShutdown( const ServerShutdownNotice& notification ) override
            {
                // 새 일을 막는 길은 없고(클라이언트는 `kShutdownNotice` 로 먼저 사유를 받는다) 드레인이 끝나기를 기다리는 일의 수만 남긴다 — 운영자가 왜 오래 걸리는지 로그로 본다.
                SW_LOG_INFO_ID( "MatchmakingOnlineServerKit.MatchmakingKitShutdownDrain", "Matchmaking kit: shutdown drain starts with %# open job(s), grace %# s", getOpenJobCount(), notification._graceSeconds );
            }

            /** @brief 매칭 대기열은 캐시 층에만 있고 영속 표가 없다 — 지운 계정은 세션이 끊겨 대기열에서 빠진다. */
            const IAfterDeleteAccount* getAfterDeleteAccount() const override { return nullptr; }

            void stop() override
            {
                if ( isStarted() == false )
                    return;
                _server.shutdown();
                _agent.shutdown();
                _queue.shutdown();
                _partyLobby.shutdown();
            }

        private:
            SharedAssetRef<MatchModeCatalog> _pCatalog; ///< 설정 `_catalog` 의 공유 캐시 한 벌
            vector<MatchModeDef>             _listMode;
            PartyLobbyLogic                  _partyLobby;
            MatchQueueLogic                  _queue;
            MatchmakingService               _server;
            MatchServerAgent                 _agent;    ///< `gameServer` 일 때만 쓴다 — 배정받은 계정 목록(접속 인증기가 네트워크 스레드에서 묻는다)
            MatchBackfillSender              _backfill; ///< `gameServer` 일 때만 건다 — 경기 중 빈 슬롯을 맡기는 입구
            int32                            _maxPartySize;
            Duration                         _reconnectGrace;
            Duration                         _cancelConfirmWait;
            PartyLobbyPolicy                 _partyLobbyPolicy; ///< `initialize` 가 설정에서 읽어 `start` 가 서비스에 넘긴다
            MatchQueuePolicy                 _queuePolicy;      ///< 같다
            uint8                            _bGameServer : 1;
        };
    } // namespace
} // namespace sw

namespace sw
{
    SW_REGISTER_ONLINE_SERVER_KIT( MatchmakingOnlineServerKit, OnlineServerKitName::kMatchmaking );
} // namespace sw
