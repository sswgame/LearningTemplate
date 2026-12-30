#include "pch.h"

#include "Core/Base/Constants.h"
#include "Core/Registry/RegistrationList.h"

#include "Engine/Data/Asset/Cache/SharedAssetRef.h"
#include "Engine/Network/Server/IServerService.h"

#include "Game/Framework/Kits/Feature/Online/Matchmaking/Runtime/MatchModeCatalog.h"
#include "Game/Framework/Kits/Feature/Online/Matchmaking/Server/MatchBackfillSink.h"
#include "Game/Framework/Kits/Feature/Online/Matchmaking/Server/MatchQueueLogic.h"
#include "Game/Framework/Kits/Feature/Online/Matchmaking/Server/MatchSanctionSource.h"
#include "Game/Framework/Kits/Feature/Online/Matchmaking/Server/MatchServerRoster.h"
#include "Game/Framework/Kits/Feature/Online/Matchmaking/Server/MatchStateStore.h"
#include "Game/Framework/Kits/Feature/Online/Matchmaking/Server/MatchmakingKitConfig.h"
#include "Game/Framework/Kits/Feature/Online/Matchmaking/Server/MatchmakingService.h"
#include "Game/Framework/Kits/Feature/Online/Matchmaking/Server/PartyLobbyLogic.h"
#include "Game/Framework/Kits/Feature/Online/OnlineCore/Server/AccountPresence.h"
#include "Game/Framework/Kits/Feature/Online/OnlineCore/Server/IAccountStatSource.h"
#include "Game/Framework/Kits/Feature/Online/OnlineCore/Server/IGroupChannelMembership.h"
#include "Game/Framework/Kits/Feature/Online/OnlineCore/Server/ILiveEventQuery.h"
#include "Game/Framework/Kits/Feature/Online/OnlineCore/Server/IPartyQuery.h"
#include "Game/Framework/Runtime/Online/Identity/Server/IAccountBlockList.h"
#include "Game/Framework/Runtime/Online/Server/OnlineServerConfig.h"
#include "Game/Framework/Runtime/Online/Server/OnlineServerKit.h"
#include "Game/Framework/Runtime/Online/Service/Server/OnlineServiceHost.h"

#include "sw/config/ScriptReadMembers/MatchmakingKitConfig.gen.h" // 스크립트가 쓰는 멤버 이름을 바꾸면 여기서 컴파일이 멈춘다

// 매칭 키트의 서버 조립 — 파티 · 로비 · 대기열(권한 매처는 모드마다 캐시 임대) · 바인딩을 만든다. 다른 서버의 파티원에게 결과를 알리려고 접속 상태를 받는다.
// 전용 서버 배정은 디렉터리에 등록된 서버(런타임이 `_publicAddress` 로 등록한다)에서 고른다.
// 설정은 `MatchmakingKitConfig` 이다.
// 채팅 키트가 있으면 파티 채널 멤버를 맞추고, 친구 키트가 있으면 파티 초대가 받는 사람의 차단을 본다.

namespace sw
{
    namespace
    {
        /** @brief 채널 이동의 파티 따라가기가 파티 로직에 묻는 창입니다. */
        class PartyLobbyQuery final : public IPartyQuery
        {
        public:
            explicit PartyLobbyQuery( PartyLobbyLogic& partyLobby )
                : _mapTagToAsk{}
                , _pPartyLobby{ &partyLobby }
                , _nextTag{ 1 }
            {
            }

            void requestParty( AccountID accountID, uint64 tag, const PartyQueryDelegate& onFound ) override
            {
                const uint64 lookupTag  = _nextTag++;
                _mapTagToAsk[lookupTag] = Ask{ onFound, tag };
                _pPartyLobby->submitFindPartyOfAccount( accountID, lookupTag, SW_DELEGATE_METHOD( PartyLobbyLogic::PartyFoundDelegate, &PartyLobbyQuery::onPartyFound, this ) );
            }

        private:
            struct Ask
            {
                PartyQueryDelegate _onFound{};
                uint64             _tag{ 0 };
            };

            void onPartyFound( uint64 lookupTag, MatchmakingServiceResult result, const PartySnapshot& party )
            {
                const auto askIt = _mapTagToAsk.find( lookupTag );
                if ( askIt == _mapTagToAsk.end() )
                    return;
                const Ask ask = askIt->second;
                _mapTagToAsk.erase( askIt );
                PartyQueryResult answer;
                answer._bFailed = result.isFailed() ? SW_TRUE : SW_FALSE; // 파티가 없는 것은 실패가 아니다
                if ( result == MatchmakingResult::Ok && party._partyID != 0 )
                {
                    answer._listMemberID = party._listMemberID;
                    answer._leaderID     = party.getLeaderID();
                }
                ask._onFound( ask._tag, answer );
            }

        private:
            unordered_map<uint64, Ask> _mapTagToAsk;
            PartyLobbyLogic*           _pPartyLobby;
            uint64                     _nextTag;
        };

        /**
         * @class MatchmakingOnlineServerKit
         * @brief 매칭 키트의 서버 조립입니다.
         */
        class MatchmakingOnlineServerKit final : public OnlineServerKit<OnlineKitRequired<>, OnlineKitOptional<IAccountStatSource, AccountPresence, IGroupChannelMembership, const IAccountBlockList, const ILiveEventQuery>>
        {
        public:
            MatchmakingOnlineServerKit()
                : _pCatalog{}
                , _listMode{}
                , _partyLobby{}
                , _partyQuery{ _partyLobby }
                , _matchSanction{}
                , _queue{}
                , _service{}
                , _agent{}
                , _backfill{}
                , _matchState{}
                , _settings{}
            {
            }

            [[nodiscard]] expected<void> initialize( OnlineServerKitContext& context, const OnlineServerKitEntry& entry, const Dependencies& ) override
            {
                expected<void> result = entry.readSettings( _settings );
                if ( result.has_value() == false )
                    return result;
                const MatchmakingKitConfig& kitConfig = _settings;
                if ( kitConfig._catalog.empty() == false )
                {
                    _pCatalog = kitConfig._catalog.load();
                    if ( _pCatalog == nullptr )
                        return unexpected( Error{ Error::Type::NotFound, "the match mode catalog could not be read", kitConfig._catalog.path() } );
                    _listMode = _pCatalog->getModes();
                }
                if ( _listMode.empty() )
                    return unexpected( Error{ Error::Type::InvalidArgument, "the matchmaking kit needs at least one mode (_catalog)" } );
                expected<void> registerServerServiceResult = registerServerService( context, entry, &_service );
                if ( registerServerServiceResult.has_value() == false )
                    return registerServerServiceResult;
                expected<void> exposed = exposeInterface<IPartyQuery>( context, entry, _partyQuery );
                if ( exposed.has_value() == false )
                    return exposed;
                if ( kitConfig._bGameServer == false )
                    return {};
                // 배정받은 계정만 게임 포트에 들이는 정책이다. 계정 키트의 `gameConnect` 가 `start` 에서 찾는다.
                _agent.initialize( context._serverDescriptor._serverID, context._serverDescriptor._capacity, kitConfig._agent );
                _backfill.initialize( &_queue, &_agent, context._serverDescriptor ); // 채운 사람이 접속할 곳은 디렉터리에 올린 이 서버의 설명이다
                return exposeInterface<IConnectAdmission>( context, entry, _agent )
                    .and_then( [&]
                { return exposeInterface<IMatchBackfillSink>( context, entry, _backfill ); } )
                    .and_then( [&]
                { return exposeInterface<IMatchStateStore>( context, entry, _matchState ); } );
            }

            expected<void> start( OnlineServerKitContext& context, const Dependencies& interfaces, const UnorderedDependencies& ) override
            {
                if ( context._pRouter == nullptr )
                    return unexpected( Error{ Error::Type::InvalidArgument, "matchmaking needs a cache (authority leases and server lists)" } );
                if ( _partyLobby.initialize( context._pRouter, context._pStore, context._serverID, _settings._partyLobby, _settings._maxPartySize ) == false )
                    return unexpected( Error{ Error::Type::InvalidArgument, "matchmaking setting _maxPartySize is out of range (the party lobby service logged the range)" } );
                _partyLobby.setBlockList( interfaces.find<const IAccountBlockList>() ); // 친구 키트(초대의 차단 확인)
                MatchQueueLogic::Dependencies dependencies;
                _matchSanction.linkStore( context._pStore );
                dependencies._pMatchSanction     = &_matchSanction;
                dependencies._pRouter            = context._pRouter;
                dependencies._pBus               = context._pBus;
                dependencies._pPartyLobby        = &_partyLobby;
                dependencies._serverID           = context._serverID;
                dependencies._cancelConfirmWait  = _settings._cancelConfirmWait;
                dependencies._policy             = _settings._queue;
                dependencies._pLiveEvents        = interfaces.find<const ILiveEventQuery>(); // 일정 모드(월드 보스)의 열림
                dependencies._seatReservationTTL = context._pConfig->_seatReservation;
                dependencies._pStatSource        = interfaces.find<IAccountStatSource>(); // 실력 모드의 통계이다. 순위표 키트가 없으면 실력 모드는 기동 오류다
                if ( _queue.initialize( dependencies, _listMode ) == false )
                {
                    _partyLobby.shutdown(); // 실패한 start 는 `stop` 이 보지 않으므로 세운 파티 · 로비를 여기서 내린다
                    return unexpected( Error{ Error::Type::InvalidArgument, "the match queue refused its settings (it logged which one - lease times, cancel wait, seat reservation or a rated mode without the leaderboard kit)" } );
                }
                if ( _settings._bGameServer )
                {
                    _agent.startReading( context._pRouter ); // 대기열이 남긴 명단 기록을 읽는다(버스 배정은 잃을 수 있다)
                    _matchState.initialize( context._pStore, context._serverID, _settings._matchState, &_agent );
                    _matchState.startLoading( context._now ); // 지난 실행의 경기 상태 — 게임은 다 읽힌 뒤에 사람을 앉힌다
                }
                _service.initialize( &_partyLobby, &_queue, _settings._bGameServer ? &_agent : nullptr, interfaces.find<AccountPresence>(), _settings._reconnectGrace,
                                     context._metricRegistry ); // 배정 구독 · 시한은 서버가 돈다
                _service.setGroupChannels( interfaces.find<IGroupChannelMembership>() );
                return {};
            }

            /** @brief 종료 드레인이 기다릴 진행 중인 일 — 큐에 선 이 서버의 티켓과 파티 · 로비 갱신. */
            int32 getOpenJobCount() const override { return _queue.getLocalTicketCount() + _partyLobby.getPendingCount() + _matchState.getPendingCount(); }

            void beginShutdown( const ServerShutdownNotification& notification ) override
            {
                // 새 일을 막는 길은 없고(클라이언트는 `NetSessionShutdownNotificationMessage` 로 먼저 사유를 받는다) 드레인이 끝나기를 기다리는 일의 수만 남긴다 — 운영자가 왜 오래 걸리는지 로그로 본다.
                SW_LOG_INFO_ID( "MatchmakingOnlineServerKit.MatchmakingKitShutdownDrain", "Matchmaking kit: shutdown drain starts with %# open job(s), grace %# s", getOpenJobCount(), notification._graceSeconds );
            }

            /** @brief 매칭 대기열은 캐시 층에만 있다. 영속 표는 서버마다 한 줄인 경기 상태뿐이고(계정 번호만 싣는다) 경기 끝 · 수명에 버려진다 — 지울 계정 데이터가 없다. */
            const IAccountDeletionListener* getAccountDeletionListener() const override { return nullptr; }

            void stop() override
            {
                if ( isStarted() == false )
                    return;
                _service.shutdown();
                _agent.shutdown();
                _queue.shutdown();
                _matchSanction.shutdown(); // 대기열 뒤에 비운다(늦은 확인 답이 새 일을 시작하지 않는다)
                _partyLobby.shutdown();
            }

        private:
            SharedAssetRef<MatchModeCatalog> _pCatalog; ///< 설정 `_catalog` 의 공유 캐시 한 벌
            vector<MatchModeDef>             _listMode;
            PartyLobbyLogic                  _partyLobby;
            PartyLobbyQuery                  _partyQuery;
            MatchSanctionSource              _matchSanction; ///< `_queue` 가 가리킨다
            MatchQueueLogic                  _queue;
            MatchmakingService               _service;
            MatchServerRoster                _agent;      ///< `gameServer` 일 때만 쓴다 — 배정받은 계정 목록(접속 인증기가 네트워크 스레드에서 묻는다)
            MatchBackfillSink                _backfill;   ///< `gameServer` 일 때만 건다 — 경기 중 빈 슬롯을 맡기는 입구
            MatchStateStore                  _matchState; ///< `gameServer` 일 때만 건다 — 진행 중인 경기 상태의 저장 · 복구
            MatchmakingKitConfig             _settings;   ///< `initialize` 가 읽어 `start` 가 서비스에 넘긴다
        };
    } // namespace

    const OnlineServerKitAutoRegister<MatchmakingOnlineServerKit> s_matchmakingOnlineServerKitAutoRegister{ OnlineServerKitName::kMatchmaking };
} // namespace sw
