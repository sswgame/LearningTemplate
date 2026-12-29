#include "pch.h"

#include "Programs/OnlineLoadBot/LoadBotLocalServer.h"

#include "Core/Time/Deadline.h"
#include "Core/Time/IClock.h"
#include "Core/Time/WallClock.h"

#include "Engine/Base/Subsystem/EngineSubsystems.h"
#include "Engine/Diagnostics/Observability/MetricRegistry.h"
#include "Engine/Network/Session/NetSessionSubsystem.h"
#include "Engine/System/Config/Network/ServerConfig.h"

#include "Game/Framework/Runtime/Online/Cache/Server/ICacheStoreDriver.h"
#include "Game/Framework/Runtime/Online/Mail/Server/ServiceMailCampaign.h"
#include "Game/Framework/Runtime/Online/Server/OnlineServerConfig.h"
#include "Game/Framework/Runtime/Online/Server/OnlineServerKit.h"
#include "Game/Framework/Runtime/Online/Server/OnlineServerRuntime.h"
#include "Game/Framework/Runtime/Online/Service/Server/OnlineServiceHost.h"
#include "Game/Framework/Runtime/Online/Store/Server/IServiceStoreDriver.h"
#include "Game/Framework/Runtime/Online/Store/Server/ServiceCommitRunner.h"
#include "Game/Framework/Runtime/Online/Store/Server/ServiceStoreTracker.h"

#include "Programs/OnlineLoadBot/LoadBotMetrics.h"

#include "Foundation/Network/NetAddress.h"

namespace sw
{
    namespace
    {
        struct LoadBotLocalServerInternal
        {
            static constexpr uint16 kGameServerPort = 7777;
            // 기동 때 넣는 전체 우편 — 봇 시나리오의 `mailbox_claim_all` 이 받을 첨부(원장 발행). 자산은 `LoadBot.online.json` 의 화폐 카탈로그에 있다.
            static constexpr const utf8* kCampaignAsset    = "cur.gold";
            static constexpr int64       kCampaignAmount   = 100;
            static constexpr Duration    kCampaignLead     = Duration::fromSeconds( 60 );   ///< 시작 시각을 조금 앞에 둔다 — 서버 시각과 같은 밀리초에 받을 수 없는 일이 없게
            static constexpr Duration    kCampaignLifetime = Duration::fromSeconds( 3600 ); ///< 한 시간 — 남는 저장소(PostgreSQL)에 쌓이지 않게 짧게, 우편함 `_endedCampaignTTL` 이 치운다

            /**
             * @brief @p run 을 저장소 스레드에 맡기고 완료(@p complete)가 불릴 때까지 완료를 거둡니다. 저장소는 일마다 완료를 정확히 한 번 부른다 — 시한 없이 기다려도 끝난다.
             * @param mode 스냅샷 읽기면 @p run 의 모든 읽기가 한 시점이다(원장 감사)
             */
            template <typename TRun, typename TComplete>
            static void runStoreJob( ServiceStore& store, ServiceStoreJobMode mode, TRun&& run, TComplete&& complete )
            {
                ServiceStoreTracker tracker;
                tracker.linkStore( &store );
                if ( mode == ServiceStoreJobMode::SnapshotRead )
                    tracker.submitSnapshotRead( std::forward<TRun>( run ), std::forward<TComplete>( complete ) );
                else
                    tracker.submit( std::forward<TRun>( run ), std::forward<TComplete>( complete ) );
                // 바깥 고리에는 시한을 두지 않는다. `complete` 가 지역 변수를 참조로 잡아 완료 전에 돌아갈 수 없고, 저장소는 일마다 완료를 꼭 한 번 부른다(종료 중이면 닫힌 연결로).
                // 대기 한 번은 완료가 깨우거나 `kStopDrain` 에서 끝난다.
                while ( tracker.isIdle() == false )
                {
                    (void)store.waitCompletions( Deadline::after( ClockReference::realTime(), ServiceStore::kStopDrain ) );
                }
            }

            /** @brief 전체 우편 하나를 넣습니다. id 는 시작 시각이라 실행마다 새 캠페인이다(남는 저장소에서도 봇마다 한 번씩 받는다). */
            [[nodiscard]] static expected<void> seedCampaign( ServiceStore& store, UnixMilliseconds startMs )
            {
                ServiceMailCampaign campaign;
                campaign._campaignID          = static_cast<uint64>( startMs.count() );
                campaign._titleKey            = "loadbot.campaign";
                campaign._senderName          = "loadbot";
                campaign._start               = startMs - kCampaignLead;
                campaign._end                 = startMs + kCampaignLifetime;
                LedgerAssetAmount& attachment = campaign._listAttachment.emplace_back();
                attachment._assetID           = LedgerAssetID::parseOrEmpty( kCampaignAsset );
                attachment._amount            = kCampaignAmount;
                ServiceStoreResult result     = ServiceStoreResult::Unavailable;
                runStoreJob(
                    store, ServiceStoreJobMode::ReadWrite, [campaign]( IServiceStoreConnection& connection )
                {
                    ServiceTransaction transaction;
                    if ( ServiceMailCampaign::stageCreate( campaign, transaction ) == false )
                        return ServiceStoreResult::Invalid;
                    return ServiceCommitRunner::commitOnce( connection, transaction );
                }, [&result]( ServiceStoreResult committed )
                { result = committed; } );
                if ( result != ServiceStoreResult::Ok )
                    return unexpected( Error{ Error::Type::ExternalFailure, "the load mail campaign could not be written to the store" } );
                return {};
            }

            /** @brief 파일에서 읽은 설정 위에 부하에 딸린 값을 얹습니다. 키트 목록 · 옵션(가벼운 비밀번호 해시 포함)은 파일이 정본이다 — 코드가 키트 설정 글을 고쳐 쓰지 않는다. */
            static void applyLoad( const LoadBotLocalServerDesc& settings, OnlineServerConfig& inoutConfig )
            {
                inoutConfig._serverID                = static_cast<int32>( settings._serverID );
                inoutConfig._region                  = settings._region;
                inoutConfig._maxConnections          = settings._maxConnections;
                inoutConfig._maxConnectionsPerRemote = settings._maxConnections; // 봇은 모두 루프백 한 주소에서 붙는다
            }
        };
    } // namespace

    LoadBotLocalServer::LoadBotLocalServer()
        : _metricRegistry{ make_unique<MetricRegistry>() }
        , _runtime{ make_unique<OnlineServerRuntime>() }
        , _gamePort{ 0 }
    {
    }

    LoadBotLocalServer::~LoadBotLocalServer()
    {
        shutdown();
    }

    expected<void> LoadBotLocalServer::initialize( const LoadBotLocalServerDesc& settings )
    {
        using Internal = LoadBotLocalServerInternal;
        if ( settings._bGamePort )
        {
            const expected<void> opened = openGamePort( settings._maxConnections );
            if ( opened.has_value() == false )
                return opened;
        }
        OnlineServerRuntime::Desc runtimeSettings;
        runtimeSettings._config = settings._config;
        Internal::applyLoad( settings, runtimeSettings._config );
        runtimeSettings._listenAddress   = NetAddress::makeLoopback( settings._port );
        runtimeSettings._gamePort        = _gamePort != 0 ? _gamePort : Internal::kGameServerPort; // 디렉터리에 알리는 포트 — 열지 않았으면 배정 답만 채우는 이름뿐인 값이다
        runtimeSettings._bTLS            = SW_FALSE;                                               // 봇과 테스트는 평문 루프백이다
        runtimeSettings._pMetricRegistry = _metricRegistry.get();
        if ( settings._pStoreConfig != nullptr )
        {
            // 전용 서버와 같은 규칙으로 고른다 — 이름이 비거나 목록에 없으면 오류(메모리로 대신하지 않는다)
            const expected<void> resolved = OnlineServerRuntime::resolveStores( *settings._pStoreConfig, runtimeSettings._config, runtimeSettings );
            if ( resolved.has_value() == false )
                return resolved;
        }
        else
        {
            runtimeSettings._store._driver = OnlineServerStoreDesc::kMemoryDriverName; // 봇 서버는 부하를 재고 사라진다 - 저장을 남기지 않는다
            runtimeSettings._cache._driver = OnlineServerStoreDesc::kMemoryDriverName;
        }
        const UnixMilliseconds startMs = settings._startMs != UnixMilliseconds{ 0 } ? settings._startMs : WallClock::nowUnixMilliseconds();
        const expected<void>   started = _runtime->initialize( std::move( runtimeSettings ), startMs );
        if ( started.has_value() == false )
            return unexpected( Error{ Error::Type::ExternalFailure, "the online server runtime did not start", started.error() } );
        // 우편함이 첫 틱에 캠페인을 읽는다 — 그 전에 넣는다
        return Internal::seedCampaign( *_runtime->getContext()._pStore, startMs );
    }

    expected<void> LoadBotLocalServer::openGamePort( const int32 maxConnections )
    {
        NetSessionSubsystem& session = engine::EngineScopeUtil::getSubsystem<NetSessionSubsystem>();
        if ( session.isActive() )
            return unexpected( Error{ Error::Type::InvalidArgument, "엔진 네트워크 세션이 이미 열려 있어 부하 서버의 게임 포트를 열 수 없다" } );
        session.setRunWireContent( NetSessionWireContent{} ); // 게임 인스턴스가 없어 섞을 복제 스키마 · 콘텐츠 구성이 없다 — 봇(`LoadBotGameSession`)의 기본 버전과 같다
        NetSessionParams params;                              // 포트 0 · 루프백만이 기본값이다
        params._role                         = NetSessionRole::Server;
        params._hostSettings._maxConnections = maxConnections;
        if ( session.initialize( params ) == false )
            return unexpected( Error{ Error::Type::ExternalFailure, "부하 서버의 게임 UDP 포트를 열지 못했다(이유는 세션 로그)" } );
        _gamePort = session.getListenPort();
        return {};
    }

    void LoadBotLocalServer::shutdown()
    {
        _runtime->shutdown();
        if ( _gamePort != 0 )
        {
            engine::EngineScopeUtil::getSubsystem<NetSessionSubsystem>().shutdown();
            _gamePort = 0;
        }
    }

    void LoadBotLocalServer::update( UnixMilliseconds now )
    {
        _runtime->update( now );
        if ( _gamePort != 0 )
            engine::EngineScopeUtil::getSubsystem<NetSessionSubsystem>().update();
    }

    uint16 LoadBotLocalServer::getListenPort() const
    {
        return _runtime->getListenPort();
    }

    expected<LedgerAuditReport> LoadBotLocalServer::readLedgerAudit()
    {
        ServiceStore* const pStore = _runtime->isInitialized() ? _runtime->getContext()._pStore : nullptr;
        if ( pStore == nullptr )
            return unexpected( Error{ Error::Type::InvalidArgument, "the local server is not running - nothing to audit" } );
        return runLedgerAudit( *pStore );
    }

    const ServiceStoreCommitStats* LoadBotLocalServer::findCommitStats() const
    {
        const ServiceStore* const pStore = _runtime->isInitialized() ? _runtime->getContext()._pStore : nullptr;
        return pStore != nullptr ? &pStore->getCommitStats() : nullptr;
    }

    expected<LedgerAuditReport> LoadBotLocalServer::runLedgerAudit( ServiceStore& store )
    {
        // 봇이 멈춘 뒤 남은 일(정산 · 수령의 완료)을 먼저 거둔다 — 그 완료가 새 일을 맡기면 그것도 거둔다(시한은 저장소 종료 대기와 같다)
        (void)store.drain( Deadline::after( ClockReference::realTime(), ServiceStore::kShutdownWait ) );
        ServiceStoreRead<LedgerAuditReport> audit;
        // 한 시점에서 읽는다 — PostgreSQL 에서 쪽마다 다른 시점이면 그사이 서버 예약 작업(만료 반환 · 정산)이 끼어 거짓 불균형을 본다
        LoadBotLocalServerInternal::runStoreJob(
            store, ServiceStoreJobMode::SnapshotRead, []( IServiceStoreConnection& connection )
        {
            ServiceStoreRead<LedgerAuditReport> read;
            read._result = LedgerAuditReport::computeReport( connection, read._value );
            return read;
        }, [&audit]( ServiceStoreRead<LedgerAuditReport>& read )
        { audit = std::move( read ); } );
        if ( audit.isOk() == false )
            return unexpected( Error{ Error::Type::ExternalFailure, "the ledger audit could not read the store" } );
        return std::move( audit._value );
    }

    LoadBotServerStats LoadBotLocalServer::makeServerStats( const ServiceStoreCommitStats& commitStats, const LedgerAuditReport& report )
    {
        LoadBotServerStats serverStats;
        serverStats._bRead                 = SW_TRUE;
        serverStats._commitCount           = commitStats._commitCount.load( std::memory_order_relaxed );
        serverStats._conflictCount         = commitStats._conflictCount.load( std::memory_order_relaxed );
        serverStats._bBalanced             = report.isBalanced() ? SW_TRUE : SW_FALSE;
        serverStats._assetCount            = static_cast<int32>( report._listAsset.size() );
        serverStats._journalCount          = report._journalCount;
        serverStats._negativeEscrowCount   = report._negativeEscrowCount;
        serverStats._unreadableRecordCount = report._unreadableRecordCount;
        for ( const LedgerAuditReport::AssetAudit& asset : report._listAsset )
        {
            serverStats._mismatchedAssetCount += asset.isBalanced() ? 0 : 1;
        }
        return serverStats;
    }
} // namespace sw
