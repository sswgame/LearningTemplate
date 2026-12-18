#include "pch.h"

#include "Core/Registry/RegistrationList.h"

#include "Engine/Asset/Cache/SharedAssetRef.h"

#include "Game/Framework/Kits/Feature/Online/Leaderboard/Server/LeaderboardCatalog.h"
#include "Game/Framework/Kits/Feature/Online/Leaderboard/Server/LeaderboardKitConfig.h"
#include "Game/Framework/Kits/Feature/Online/Leaderboard/Server/LeaderboardLogic.h"
#include "Game/Framework/Kits/Feature/Online/Leaderboard/Server/LeaderboardScoreSender.h"
#include "Game/Framework/Kits/Feature/Online/Leaderboard/Server/LeaderboardService.h"
#include "Game/Framework/Kits/Feature/Online/OnlineCore/Server/AccountPresence.h"
#include "Game/Framework/Kits/Feature/Online/OnlineCore/Server/Store/ServiceIdempotency.h"
#include "Game/Framework/Runtime/Online/Identity/Server/IAccountDirectory.h"
#include "Game/Framework/Runtime/Online/Identity/Server/IAccountNameIndex.h"
#include "Game/Framework/Runtime/Online/Identity/Server/IAfterDeleteAccount.h"
#include "Game/Framework/Runtime/Online/Server/OnlineServerConfig.h"
#include "Game/Framework/Runtime/Online/Server/OnlineServerKit.h"
#include "Game/Framework/Runtime/Online/Service/Server/OnlineServiceHost.h"

// 순위표 키트의 서버 조립 — 순위표 서비스와 바인딩을 만들고, 보드 · 업적 정의 데이터를 등록하며, 시즌 정산을 예약 작업에 건다.
// 표시 이름과 접속 여부는 계정 키트, 다른 서버 계정의 업적 알림은 접속 상태를 받는다.
// 설정은 `LeaderboardKitConfig` 이다.

namespace sw
{
    namespace
    {
        /**
         * @class LeaderboardOnlineServerKit
         * @brief 순위표 키트의 서버 조립입니다.
         */
        class LeaderboardOnlineServerKit final : public OnlineServerKit<OnlineKitRequired<>, OnlineKitOptional<IAccountDirectory, const IAccountNameIndex, AccountPresence>>
        {
        public:
            LeaderboardOnlineServerKit()
                : _pCatalog{}
                , _listInlineBoardID{}
                , _service{}
                , _server{}
                , _scoreSender{ _service }
                , _afterDeleteAccount{ &_service }
            {
            }

            [[nodiscard]] expected<void> initialize( OnlineServerKitContext& context, const OnlineServerKitEntry& entry, const Dependencies& ) override
            {
                LeaderboardKitConfig kitConfig;
                expected<void>       result = entry.readSettings( kitConfig );
                if ( result.has_value() == false )
                    return result;
                _listInlineBoardID = std::move( kitConfig._listBoardID );
                _pCatalog          = kitConfig._catalog.acquire();
                if ( kitConfig._catalog.empty() == false && _pCatalog == nullptr )
                    return unexpected( Error{ ErrorKind::NotFound, "the leaderboard catalog could not be read", kitConfig._catalog.path() } );
                if ( kitConfig._catalog.empty() && _listInlineBoardID.empty() )
                    SW_LOG_WARNING_ID( "LeaderboardOnlineServerKit.LeaderboardKitNeitherCatalog", "Leaderboard kit: neither _catalog nor _listBoardID - no boards are registered" );
                // 옛 점수 · 시즌 결과의 백필은 카탈로그 보드의 사본으로 줄 시각을 잰다. 인라인 보드(_listBoardID)는 초기화가 없어 지울 것이 없다
                const vector<LeaderboardDef> listCatalogBoard = _pCatalog != nullptr ? _pCatalog->getBoards() : vector<LeaderboardDef>{};
                ServiceTTLRule               scoreRule        = LeaderboardLogic::makeScoreTTLRule( kitConfig._pastScoreTTL.getExpireAfter() );
                scoreRule._pBackfillSource                    = LeaderboardLogic::makeScoreBackfillSource( listCatalogBoard );
                scoreRule._backfillVersion                    = 0;
                ServiceTTLRule resultRule                     = LeaderboardLogic::makeSeasonResultTTLRule( kitConfig._seasonResultTTL.getExpireAfter() );
                resultRule._pBackfillSource                   = LeaderboardLogic::makeSeasonResultBackfillSource( listCatalogBoard );
                resultRule._backfillVersion                   = 0;
                _service.setReadPolicy( kitConfig._maxAroundRadius, kitConfig._nameCacheTTL );
                _service.setPastScoreRetention( kitConfig._pastScoreTTL.getExpireAfter() ); // 탈퇴 정리가 지울 지난 기간 — TTL 규칙과 같은 값
                // 매칭 키트가 실력 모드의 통계를 읽는다. 접속한 계정의 통계만 메모리에 있다.
                return registerServerService( context, entry, &_server )
                    .and_then( [&]
                { return exposeInterface<IAccountStatSource>( context, entry, _service ); } )
                    .and_then( [&]
                { return exposeInterface<ILeaderboardScoreSender>( context, entry, _scoreSender ); } ) // 전용 서버의 게임이 판의 점수를 낸다
                    .and_then( [&]
                { return addTTLRule( context, entry, scoreRule, kitConfig._pastScoreTTL ); } )
                    .and_then( [&]
                { return addTTLRule( context, entry, resultRule, kitConfig._seasonResultTTL ); } )
                    .and_then( [&]
                {
                    const ServiceTTLConfig& idempotencyTTL = ServiceIdempotency::getTTLConfig( *context._pConfig );
                    return addSharedTTLRule( context, entry, ServiceIdempotency::makeTTLRule( idempotencyTTL.getExpireAfter() ), idempotencyTTL );
                } );
            }

            expected<void> start( OnlineServerKitContext& context, const Dependencies& interfaces, const UnorderedDependencies& ) override
            {
                if ( context._pRouter == nullptr )
                    return unexpected( Error{ ErrorKind::InvalidArgument, "the leaderboard needs a cache (ranks live in sorted sets)" } );
                LeaderboardLogicDependencies dependencies;
                dependencies._pStore     = context._pStore;
                dependencies._pRouter    = context._pRouter;
                dependencies._pNameIndex = interfaces.find<const IAccountNameIndex>();
                _service.initialize( dependencies );
                _service.setScheduler( context._pScheduler ); // 보드 등록 전 — 시즌 보드의 정산 작업이 예약 테이블에 걸린다
                expected<void> definitions = registerDefinitions();
                if ( definitions.has_value() == false )
                {
                    _service.shutdown(); // 실패한 start 는 `stop` · `shutdown` 이 보지 않으므로 세운 서비스를 여기서 내린다
                    return definitions;
                }
                _server.initialize( &_service, interfaces.find<IAccountDirectory>(), interfaces.find<AccountPresence>(), context._metricRegistry );
                return {};
            }

            /** @brief 탈퇴한 계정의 통계 · 업적 · 점수 · 시즌 결과와 캐시 순위 · 이름을 지운다(`LeaderboardLogic::deleteAccount`). */
            const IAfterDeleteAccount* getAfterDeleteAccount() const override { return &_afterDeleteAccount; }

            /** @brief 종료 드레인이 기다릴 진행 중인 일 — 저장소에 맡긴 기록 쓰기. */
            int32 getOpenJobCount() const override { return _service.getPendingCount(); }

            void stop() override
            {
                if ( isStarted() )
                    _server.shutdown();
            }

            void shutdown() override
            {
                // 순위표 로직은 맡긴 저장 일을 회수한 뒤(저장소를 종료한 뒤) 종료한다 — 서비스 계약.
                if ( isStarted() )
                    _service.shutdown();
            }

        private:
            /** @brief 보드 · 업적 정의를 서비스에 올립니다. 규칙을 어긴 정의가 있으면 대상이 그 id 인 오류입니다. */
            [[nodiscard]] expected<void> registerDefinitions()
            {
                const vector<LeaderboardDef>        listNoBoard;
                const vector<OnlineAchievementDef>  listNoAchievement;
                const vector<LeaderboardDef>&       listBoard       = _pCatalog != nullptr ? _pCatalog->getBoards() : listNoBoard;
                const vector<OnlineAchievementDef>& listAchievement = _pCatalog != nullptr ? _pCatalog->getAchievements() : listNoAchievement;
                for ( const LeaderboardDef& board : listBoard )
                {
                    if ( _service.registerBoard( board ) == false )
                        return unexpected( Error{ ErrorKind::InvalidArgument, "the leaderboard breaks a board rule (see the warning above)", board._boardID } );
                }
                for ( const string& boardID : _listInlineBoardID )
                {
                    LeaderboardDef board;
                    board._boardID = boardID;
                    if ( _service.registerBoard( board ) == false )
                        return unexpected( Error{ ErrorKind::InvalidArgument, "the leaderboard breaks a board rule (see the warning above)", boardID } );
                }
                for ( const OnlineAchievementDef& achievement : listAchievement )
                {
                    if ( _service.registerAchievement( achievement ) == false )
                        return unexpected( Error{ ErrorKind::InvalidArgument, "the achievement breaks an achievement rule (see the warning above)", achievement._achievementID } );
                }
                return {};
            }

        private:
            SharedAssetRef<LeaderboardCatalog>                                                                               _pCatalog;          ///< 설정 `_catalog` 의 공유 캐시 한 벌(없으면 nullptr)
            vector<string>                                                                                                   _listInlineBoardID; ///< 설정 `_listBoardID`
            LeaderboardLogic                                                                                                 _service;
            LeaderboardService                                                                                               _server;
            LeaderboardScoreSender                                                                                           _scoreSender;        ///< `_service` 를 빌린다(뒤에 선언)
            AfterDeleteAccountMember<LeaderboardLogic, &LeaderboardLogic::deleteAccount, IAfterDeleteAccount::kFirstVersion> _afterDeleteAccount; ///< `_service` 를 빌린다(뒤에 선언)
        };
    } // namespace
} // namespace sw

namespace sw
{
    SW_REGISTER_ONLINE_SERVER_KIT( LeaderboardOnlineServerKit, OnlineServerKitName::kLeaderboard );
} // namespace sw
