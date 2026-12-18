#include "pch.h"

#include "Dev/Tools/Network/NetEmulationSubsystem.h"

#include "Core/GlobalVariable/GlobalVariableManager.h"
#include "Core/Log/Logger.h"
#include "Core/Math/MathUtil.h"
#include "Core/String/StringBuilder.h"
#include "Core/String/StringUtil.h"
#include "Core/String/fixed_string.h"
#include "Core/String/formatString.h"

#include "Dev/Engine/Console/DevCommandRegistrySubsystem.h"

#include "Engine/Base/EngineSubsystems.h"
#include "Engine/Config/EngineDefaultAssets.h"
#include "Engine/Config/NetEmulationPresetTable.h"
#include "Engine/Network/NetSessionSubsystem.h"

#include "Foundation/Network/Transport/NetEmulationTransport.h"

namespace sw
{
    SW_TEST_GLOBAL_VARIABLE( int32, gv_netEmulationLatencyMs, 0, "네트워크 흉내: 한쪽 지연(ms) — 언리얼 PktLag" );
    SW_TEST_GLOBAL_VARIABLE( int32, gv_netEmulationJitterMs, 0, "네트워크 흉내: ± 흔들림(ms) — PktLagVariance" );
    SW_TEST_GLOBAL_VARIABLE( int32, gv_netEmulationLossPercent, 0, "네트워크 흉내: 손실(%) — PktLoss" );
    SW_TEST_GLOBAL_VARIABLE( int32, gv_netEmulationDuplicatePercent, 0, "네트워크 흉내: 중복(%) — PktDup" );
    SW_TEST_GLOBAL_VARIABLE( int32, gv_netEmulationReorderPercent, 0, "네트워크 흉내: 순서 뒤바뀜(%) — PktOrder" );
    SW_TEST_GLOBAL_VARIABLE( int32, gv_netEmulationBandwidthKilobytesPerSecond, 0, "네트워크 흉내: 회선 속도(KB/s, 0=제한 없음)" );
    /**
     * @brief `-gv_netEmulationPreset=<이름>`: 회선 흉내를 프리셋 표(`NetEmulationPresetTable`)의 한 줄로 둡니다. 있으면 `gv_netEmulation*` 낱값을 무시합니다.
     * @details 부하 검증의 `<Load network>` 와 하드웨어 프로필이 이 하나로 넘긴다 — 프리셋 값을 밖에 다시 적지 않는다.
     */
    SW_TEST_GLOBAL_VARIABLE( sw::GlobalString, gv_netEmulationPreset, "", "네트워크 흉내: 회선 프리셋 이름(engine/settings/netemulation.presets.xml — 비면 gv_netEmulation* 낱값)" );

    namespace
    {
        struct NetEmulationSubsystemInternal
        {
            /**
             * @brief 낱값 전역 변수(`-gv_netEmulationLatencyMs` · `JitterMs` · `LossPercent` · `DuplicatePercent` · `ReorderPercent` · `BandwidthKilobytesPerSecond`)로 시작 조건을 만듭니다.
             * @details 언리얼의 `PktLag` · `PktLagVariance` · `PktLoss` · `PktDup` · `PktOrder` 에 대응한다. 단위 변환은 흉내 조건의 덮어쓰기 읽기(`NetEmulationConditions::parseOverrides`)
             *          한 곳이 한다 — 같은 키를 쓰는 개발 명령 `net.emulation` 과 같은 길이다. 틀린 값(음수)이면 오류를 남기고 흉내 없이(꺼진 조건) 둔다.
             */
            static NetEmulationConditions makeConditionsFromGlobalVariables()
            {
                fixed_string<constant::buffer::kMax256> overrideText;
                overrideText.assignFormat( "latency=%# jitter=%# lossPercent=%# duplicatePercent=%# reorderPercent=%# bandwidthKBps=%#", static_cast<int32>( gv_netEmulationLatencyMs ),
                                           static_cast<int32>( gv_netEmulationJitterMs ), static_cast<int32>( gv_netEmulationLossPercent ), static_cast<int32>( gv_netEmulationDuplicatePercent ), static_cast<int32>( gv_netEmulationReorderPercent ), static_cast<int32>( gv_netEmulationBandwidthKilobytesPerSecond ) );
                const expected<NetEmulationConditions> conditions = NetEmulationConditions::parseOverrides( overrideText.c_str(), NetEmulationConditions{} );
                if ( conditions.has_value() == false )
                {
                    SW_LOG_ERROR_ID( "NetEmulationSubsystem.GvNetEmulationInvalid", "gv_netEmulation* values are invalid (%#) - no emulation", conditions.error() );
                    return NetEmulationConditions{};
                }
                return *conditions;
            }

            /** @brief 프리셋 표(`EngineDefaultAssets::_netEmulationPresets`)에서 @p name 의 조건을 읽습니다. 표를 못 읽거나 없는 이름이면 그 까닭(명령 답 · 로그 문장)입니다. */
            [[nodiscard]] static expected<NetEmulationConditions> loadPreset( const string& name )
            {
                NetEmulationPresetTable                   presetTable;
                const DataPath&                           presetPath = engine::getSubsystem<EngineDefaultAssets>()._netEmulationPresets;
                StringBuilder<constant::buffer::kMax1024> reason;
                if ( presetTable.loadFromAsset( AssetID{ presetPath.get() } ) == false )
                {
                    reason.appendFormat( "net emulation presets could not be read (%#)", presetPath.get() );
                    return unexpected( Error{ ErrorKind::NotFound, string( reason.view() ) } );
                }
                NetEmulationConditions conditions;
                if ( presetTable.tryGetConditions( name, conditions ) == false )
                {
                    reason.appendFormat( "unknown preset '%#' (%#)", name, presetTable.makePresetNames() );
                    return unexpected( Error{ ErrorKind::NotFound, string( reason.view() ) } );
                }
                return conditions;
            }

            /** @brief 세션 샤드마다 이 서브시스템이 건 흉내에 @p function 을 부릅니다. 흉내를 건 뒤에 다시 연 세션의 샤드는 감싸지 않아 건너뛴다. */
            template <typename TFunction>
            static void forEachShardEmulation( const NetEmulationSubsystem& tool, NetSessionSubsystem& session, TFunction&& function )
            {
                for ( int32 shardIndex = 0; shardIndex < session.getShardCount(); ++shardIndex )
                {
                    if ( NetEmulationTransport* const pEmulation = tool.find( session, shardIndex ) )
                        function( *pEmulation );
                }
            }

            /** @brief 보내는 쪽 · 받는 쪽 조건을 한 줄로 씁니다(`net.emulation` 의 답). */
            static string describeEmulation( const NetEmulationTransport& emulation )
            {
                StringBuilder<constant::buffer::kMax512> text;
                text.appendFormat( "net emulation up [%#] down [%#]%#", emulation.getDefaultConditions().makeOverrideText(), emulation.getIncomingConditions().makeOverrideText(),
                                   emulation.isInOutage() ? " (outage)" : "" );
                return string( text.view() );
            }

            /**
             * @brief `net.emulation` — 이 프로세스의 회선 흉내를 바꿉니다.
             * @details - `net.emulation` : 지금 조건
             *          - `net.emulation <up|down|both> [<프리셋>] [key=value …]` : 프리셋에서 시작해(없으면 지금 조건에서) 덮어쓰기를 적용한다. up 은 보내는 쪽, down 은 받는 쪽이다
             *          - `net.emulation spike <초>` : 그동안 보내고 받는 것을 모두 버린다(0 이면 끝낸다)
             *          - `net.emulation stats` : `NetEmulationReport` 한 줄
             */
            static DevCommandResult runEmulation( const vector<string>& listArgument )
            {
                NetSessionSubsystem* const   pSession = engine::findSubsystem<NetSessionSubsystem>();
                NetEmulationSubsystem* const pTool    = engine::findSubsystem<NetEmulationSubsystem>();
                // 묻기(인자 없음 · stats)는 없다는 답으로 끝나고, 바꾸기는 진다 — 성공 답이면 걸지 않은 조건을 건 것으로 읽는다.
                const bool bQuery         = listArgument.empty() || listArgument[0] == "stats";
                const bool bSessionActive = pSession != nullptr && pSession->isActive();
                if ( bSessionActive == false || pTool == nullptr )
                {
                    constexpr const utf8* kNoSession = "net session: none (start with -gv_netListenPort=<port> or -gv_netConnectAddress=<host:port>)";
                    if ( bQuery )
                        return DevCommandReply::ok( kNoSession );
                    return DevCommandFailure::make( kNoSession );
                }
                // 샤드마다 흉내가 하나씩이고 모두 같은 조건이다 — 첫 샤드에서 읽고, 바꿀 때는 모두에 건다.
                NetEmulationTransport* pEmulation = pTool->find( *pSession, 0 );
                if ( pEmulation == nullptr )
                {
                    constexpr const utf8* kNotInstalled = "net emulation: the session opened before the emulation was installed";
                    if ( bQuery )
                        return DevCommandReply::ok( kNotInstalled );
                    return DevCommandFailure::make( kNotInstalled );
                }
                if ( listArgument.empty() )
                    return DevCommandReply::ok( describeEmulation( *pEmulation ) );
                const string& verb = listArgument[0];
                if ( verb == "stats" )
                    return DevCommandReply::ok( pTool->makeReport( *pSession ).makeLine() );
                if ( verb == "spike" )
                {
                    float32    seconds                = 0.0f;
                    const bool bInvalidSpikeArguments = listArgument.size() != 2 || DevCommandRegistrySubsystem::readFloatArgument( listArgument[1], 0.0f, MathUtil::kMaxFloat, seconds ) == false;
                    if ( bInvalidSpikeArguments )
                        return DevCommandFailure::invalidArguments();
                    forEachShardEmulation( *pTool, *pSession, [seconds]( NetEmulationTransport& shardEmulation )
                    { shardEmulation.startOutage( Duration::fromSeconds( static_cast<float64>( seconds ) ) ); } );
                    StringBuilder<constant::buffer::kMax128> reply;
                    reply.appendFormat( "net emulation spike %# s", listArgument[1] );
                    return DevCommandReply::ok( string( reply.view() ) );
                }
                const bool bUp   = verb == "up" || verb == "both";
                const bool bDown = verb == "down" || verb == "both";
                if ( bUp == false && bDown == false )
                    return DevCommandFailure::invalidArguments();
                size_t                 overrideStart = 1;
                NetEmulationConditions preset;
                const bool             bPreset = listArgument.size() > 1 && listArgument[1].find( '=' ) == string::npos;
                if ( bPreset )
                {
                    const expected<NetEmulationConditions> loaded = loadPreset( listArgument[1] );
                    if ( loaded.has_value() == false )
                        return DevCommandFailure::make( loaded.error() );
                    preset        = *loaded;
                    overrideStart = 2;
                }
                StringBuilder<constant::buffer::kMax256> overrideText;
                for ( size_t index = overrideStart; index < listArgument.size(); ++index )
                {
                    overrideText.appendFormat( "%# ", listArgument[index] );
                }
                // 방향마다 시작점(프리셋 또는 지금 조건)에 같은 덮어쓰기를 얹는다. 하나라도 틀리면 아무것도 바꾸지 않는다.
                const expected<NetEmulationConditions> upConditions   = NetEmulationConditions::parseOverrides( overrideText.view(), bPreset ? preset : pEmulation->getDefaultConditions() );
                const expected<NetEmulationConditions> downConditions = NetEmulationConditions::parseOverrides( overrideText.view(), bPreset ? preset : pEmulation->getIncomingConditions() );
                if ( upConditions.has_value() == false || downConditions.has_value() == false )
                {
                    const Error&                             error = upConditions.has_value() ? downConditions.error() : upConditions.error();
                    StringBuilder<constant::buffer::kMax256> replyBuilder;
                    replyBuilder.appendFormat( "net.emulation: %#", error );
                    return DevCommandFailure::make( replyBuilder.view() );
                }
                forEachShardEmulation( *pTool, *pSession, [&]( NetEmulationTransport& shardEmulation )
                {
                    if ( bUp )
                        shardEmulation.setDefaultConditions( *upConditions );
                    if ( bDown )
                        shardEmulation.setIncomingConditions( *downConditions );
                } );
                return DevCommandReply::ok( describeEmulation( *pEmulation ) );
            }
        };
    } // namespace

    NetEmulationSubsystem::NetEmulationSubsystem( NetSessionSubsystem& session )
        : _pSession{ &session }
        , _listIssued{}
    {
    }

    NetEmulationSubsystem::~NetEmulationSubsystem() = default;

    span<const utf8* const> NetEmulationSubsystem::getSubsystemDependencies() const
    {
        static constexpr const utf8* kArrDependency[] = { NetSessionSubsystem::kSubsystemName };
        return kArrDependency;
    }

    SubsystemInitResult NetEmulationSubsystem::initializeSubsystem()
    {
        _pSession->setTransportDecorator( SW_DELEGATE_METHOD( NetSessionTransportDecoratorDelegate, &NetEmulationSubsystem::decorate, this ) );
        return SubsystemInitResult::Succeeded;
    }

    void NetEmulationSubsystem::shutdownSubsystem()
    {
        _pSession->setTransportDecorator( NetSessionTransportDecoratorDelegate{} ); // 이미 감싼 샤드의 흉내는 세션이 든 채 내려간다(코드는 Core 다)
    }

    unique_ptr<INetTransport> NetEmulationSubsystem::decorate( int32 shardIndex, INetTransport& inner )
    {
        if ( shardIndex < 0 )
            return nullptr;
        // 프리셋이 있으면 낱값을 읽지 않는다(낱값이 틀려도 프리셋 실행에 오류를 남기지 않는다).
        NetEmulationConditions conditions;
        if ( gv_netEmulationPreset.get().empty() )
        {
            conditions = NetEmulationSubsystemInternal::makeConditionsFromGlobalVariables();
        }
        else
        {
            const expected<NetEmulationConditions> loaded = NetEmulationSubsystemInternal::loadPreset( gv_netEmulationPreset.get() );
            if ( loaded.has_value() )
                conditions = *loaded;
            else
                SW_LOG_ERROR_ID( "NetEmulationSubsystem.GvNetEmulationPresetNotPreset", "gv_netEmulationPreset: %# - no emulation", loaded.error() );
        }
        unique_ptr<NetEmulationTransport> emulation = make_unique<NetEmulationTransport>( &inner );
        emulation->setDefaultConditions( conditions );
        // 샤드 수에 상한을 두지 않는다 — 상한 뒤 샤드를 감싸지 않으면 샤드마다 도는 명령이 흉내 없는 샤드를 만난다.
        const size_t index = static_cast<size_t>( shardIndex );
        if ( _listIssued.size() <= index )
            _listIssued.resize( index + 1, nullptr );
        _listIssued[index] = emulation.get();
        return emulation;
    }

    NetEmulationTransport* NetEmulationSubsystem::find( NetSessionSubsystem& session, int32 shardIndex ) const
    {
        if ( shardIndex < 0 || _listIssued.size() <= static_cast<size_t>( shardIndex ) )
            return nullptr;
        // 세션이 지금 든 데코레이터가 이 서브시스템이 마지막으로 만든 것일 때만 흉내다(형식을 짐작해 바꾸지 않는다).
        const INetTransport* const   pDecorator = session.findTransportDecorator( shardIndex );
        NetEmulationTransport* const pIssued    = _listIssued[static_cast<size_t>( shardIndex )];
        return pDecorator != nullptr && pIssued == pDecorator ? pIssued : nullptr;
    }

    NetEmulationReport NetEmulationSubsystem::makeReport( NetSessionSubsystem& session ) const
    {
        NetEmulationReport report = session.makeConnectionReport();
        NetEmulationSubsystemInternal::forEachShardEmulation( *this, session, [&report]( const NetEmulationTransport& emulation )
        {
            const NetEmulationStats stats = emulation.getStats();
            report._sentPacketCount += stats._sentCount;
            report._droppedPacketCount += stats._droppedCount + stats._incomingDroppedCount;
        } );
        return report;
    }

    SW_DEV_COMMAND( NetEmulation, "net.emulation", "net.emulation [up|down|both [<preset>] [key=value ...] | spike <seconds> | stats]",
                    "Change the net session's line emulation at run time (presets: off, lan, wifi, lte, badwifi, disconnected)", &NetEmulationSubsystemInternal::runEmulation );
} // namespace sw
