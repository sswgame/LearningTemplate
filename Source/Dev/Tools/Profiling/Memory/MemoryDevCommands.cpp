/**
 * @file MemoryDevCommands.cpp
 * @brief 메모리 개발 명령입니다 — 태그 표(`memory.report` · `memory.tracking`, 언리얼 `stat llm` 자리), 힙에 간 델리게이트 호출처(`memory.delegates`)와 스냅숏(`memory.snapshot` · `memory.export` · `memory.exportinfo`, 언리얼 `memreport` 자리). 실행 인자 `-memory-export` 는 `MemoryExportSubsystem` 이다.
 * @details 배포 호스트는 DevTools 를 링크하지 않아 명령도 인자 처리도 없다. 설정은 `Config/Dev/DevConfig.json:_memorySnapshot`(`MemorySnapshotPolicy`) — 없으면 명령이 이유를 답하고 아무것도 쓰지 않는다.
 *          시작부터 세려면 `-gv_devConsoleExec=memory.tracking on`(기동 중 할당까지 세려면 Debug 구성).
 */
#include "pch.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Delegate/Delegate.h"
#include "Core/Diagnostics/MemoryProfiler.h"
#include "Core/File/FileUtil.h"
#include "Core/Log/Logger.h"
#include "Core/String/StringBuilder.h"
#include "Core/String/StringUtil.h"
#include "Core/String/fixed_string.h"
#include "Core/String/formatString.h"

#include "Dev/Engine/Console/DevCommandRegistrySubsystem.h"
#include "Dev/Tools/Profiling/Memory/MemoryExportSubsystem.h"
#include "Dev/Tools/Profiling/Memory/MemorySnapshotExport.h"
#include "Dev/Tools/Profiling/Memory/MemorySnapshotSources.h"

#include "Engine/Base/EngineSubsystems.h"
#include "Engine/Config/ConfigSubsystem.h"
#include "Engine/Profiling/MemoryBudgetMonitor.h"

namespace sw
{
    namespace
    {
        struct MemoryDevCommandsInternal
        {
            /** @brief 스냅숏 정책을 읽습니다. 없으면 그 까닭으로 실패합니다. */
            [[nodiscard]] static expected<MemorySnapshotPolicy, DevCommandFailure> readPolicy()
            {
                expected<MemorySnapshotPolicy> policy = ConfigSubsystem::readConfig( MemorySnapshotPolicy::kConfigFile );
                if ( policy.has_value() == false )
                {
                    StringBuilder<constant::buffer::kMax512> reason;
                    reason.appendFormat( "memory: %#", policy.error() );
                    return DevCommandFailure::make( reason.view() );
                }
                return std::move( *policy );
            }

            /** @brief `memory.snapshot`: 이 프로세스의 스냅숏을 전송 글로 답합니다 — 에디터의 원격 메모리 창이 디버그 채널로 부른다. */
            static DevCommandResult runSnapshot( const vector<string>& /*listArgument*/ )
            {
                const expected<MemorySnapshotPolicy, DevCommandFailure> policy = readPolicy();
                if ( policy.has_value() == false )
                    return DevCommandFailure::make( policy.error()._reason );
                return DevCommandReply::ok( MemorySnapshotSources::captureLocal( *policy ).writeText() );
            }

            /** @brief `memory.export [폴더]`: 스냅숏을 찍어 `<폴더>/<시각>/`(폴더가 없으면 `Saved/<_exportFolder>`)에 시트별 CSV 로 씁니다(워커). */
            static DevCommandResult runExport( const vector<string>& listArgument )
            {
                const expected<MemorySnapshotPolicy, DevCommandFailure> policy = readPolicy();
                if ( policy.has_value() == false )
                    return DevCommandFailure::make( policy.error()._reason );
                AbsolutePath root = MemorySnapshotExport::getDefaultRoot( *policy );
                if ( listArgument.size() == 1 )
                {
                    const expected<AbsolutePath, DevCommandFailure> argumentRoot = DevCommandRegistrySubsystem::readDiskPathArgument( listArgument[0] ); // 절대 경로만 받는다
                    if ( argumentRoot.has_value() == false )
                        return DevCommandFailure::make( argumentRoot.error()._reason );
                    root = *argumentRoot;
                }
                MemorySnapshot     snapshot = MemorySnapshotSources::captureLocal( *policy );
                const AbsolutePath folder   = MemorySnapshotExport::reserveFolder( root );
                if ( folder.empty() )
                {
                    StringBuilder<constant::buffer::kMax1024> reply;
                    reply.appendFormat( "memory.export: could not create a folder under '%#'", root.str() );
                    return DevCommandFailure::make( reply.view() );
                }
                MemoryExportSubsystem* const pExport = engine::findSubsystem<MemoryExportSubsystem>(); // 개발 도구 클라이언트가 기동 범위에 세운다 — 엔진 서브시스템 칸이 없는 타입이다
                if ( pExport == nullptr )
                    return DevCommandFailure::make( "memory.export: no memory export subsystem in this host" );
                pExport->writeAsync( make_shared<const MemorySnapshot>( std::move( snapshot ) ), folder );
                StringBuilder<constant::buffer::kMax1024> reply;
                reply.appendFormat( "memory.export -> %#", folder.str() );
                return DevCommandReply::ok( string( reply.view() ) );
            }

            /**
             * @brief `memory.exportinfo [시트]`: 가장 최근 내보내기 폴더의 `<시트>.csv`(없으면 Tags)를 읽어 BOM · 머리말 · 행 수를 답합니다. 셋 중 하나가 틀리면 실패다(시나리오가 파일을 확인하는 자리).
             * @details 행 수는 머리말을 뺀 줄 수다(따옴표 안 줄바꿈은 세지 않는다 — 칸의 줄바꿈은 콜스택 글에만 있고 수집이 한 줄로 접는다).
             */
            static DevCommandResult runExportInfo( const vector<string>& listArgument )
            {
                const string                                            sheetName = listArgument.empty() ? string{ MemorySheetSchema::find( MemorySheetKind::Tags )._pName } : listArgument[0];
                const expected<MemorySnapshotPolicy, DevCommandFailure> policy    = readPolicy();
                if ( policy.has_value() == false )
                    return DevCommandFailure::make( policy.error()._reason );
                const AbsolutePath                      folder = MemorySnapshotExport::findLatestFolder( MemorySnapshotExport::getDefaultRoot( *policy ) );
                fixed_string<constant::buffer::kMax128> fileName;
                if ( fileName.tryAssignFormat( "%#.csv", sheetName ).isTruncated() )
                    return DevCommandFailure::invalidArguments(); // 잘린 이름은 다른 시트 파일을 읽는다
                const AbsolutePath path = folder.join( fileName.view() );
                vector<uint8>      listByte;
                if ( folder.empty() || FileUtil::readFile( path, listByte ).has_value() == false )
                {
                    StringBuilder<constant::buffer::kMax1024> reply;
                    reply.appendFormat( "memory.exportinfo: no file '%#'", path.str() );
                    return DevCommandFailure::make( reply.view() );
                }
                const string_view                         text{ reinterpret_cast<const utf8*>( listByte.data() ), listByte.size() };
                const bool                                bBOM      = StringUtil::startsWith( text, CSVTable::kByteOrderMark );
                const string_view                         body      = bBOM ? text.substr( CSVTable::kByteOrderMark.size() ) : text;
                const size_t                              headerEnd = body.find( "\r\n" );
                const uint32                              lineCount = StringUtil::countChar( body, '\n' );
                StringBuilder<constant::buffer::kMax1024> reply;
                const uint32                              rowCount = lineCount > 0 ? lineCount - 1 : 0u;
                // 태그 시트는 이 빌드의 태그마다 한 줄이다 — 부르는 쪽이 태그 수를 적지 않게 여기서 견준다.
                const bool        bTagSheet = sheetName == MemorySheetSchema::find( MemorySheetKind::Tags )._pName;
                const string_view header    = body.substr( 0, headerEnd == string_view::npos ? body.size() : headerEnd );
                // 시트 서술이 있으면 머리말이 첫 칸 이름으로 시작해야 한다(Summary 는 서술이 없어 비지 않았는지만 본다).
                MemorySheetKind sheetKind      = MemorySheetKind::Tags;
                const bool      bHeaderMatches = MemorySheetSchema::findKind( sheetName, sheetKind )
                                                   ? StringUtil::startsWith( header, MemorySheetSchema::find( sheetKind )._pColumn[0]._pName )
                                                   : header.empty() == false;
                const bool      bTagsComplete  = bTagSheet == false || rowCount == kMemoryTagCount;
                reply.appendFormat( "memory.exportinfo: %#%#%# header=%# rows=%#", sheetName, bBOM ? " bom=yes" : " bom=no", bTagSheet ? ( bTagsComplete ? " tags=all" : " tags=missing" ) : "", header,
                                    rowCount );
                // 시나리오는 답 글을 찾지 않고 단계 결과로 판정한다. BOM · 머리말 · 태그 줄 수 중 하나라도 틀리면 실패다.
                const bool bExportValid = bBOM && bHeaderMatches && bTagsComplete;
                if ( bExportValid == false )
                    return DevCommandFailure::make( reply.view() );
                return DevCommandReply::ok( string( reply.view() ) );
            }

            /** @brief `memory.report`: 태그 표(살아 있는 · 최고치 · 예산)를 로그로 한 번 남깁니다. */
            static DevCommandResult runReport( const vector<string>& /*listArgument*/ )
            {
                const MemoryProfiler* pProfiler = MemoryProfiler::getActive();
                if ( pProfiler == nullptr )
                    return DevCommandFailure::make( "memory: no memory profiler in this build" );
                MemoryBudgetMonitor::logMemoryReport( *pProfiler, "memory.report" );
                return DevCommandReply::ok( pProfiler->isTrackingEnabled() ? "memory: tag table logged" : "memory: tag table logged - tracking is off, the counts did not move (memory.tracking on)" );
            }

            /** @brief `memory.tracking [on|off]`: 메모리 태그 추적을 켜고 끕니다(인자가 없으면 지금 상태를 답한다). 켜거나 끄면 최고치를 다시 잰다 — 꺼진 동안의 할당은 세지 않았다. */
            static DevCommandResult runTracking( const vector<string>& listArgument )
            {
                MemoryProfiler* pProfiler = MemoryProfiler::getActive();
                if ( pProfiler == nullptr )
                    return DevCommandFailure::make( "memory: no memory profiler in this build" );
                if ( listArgument.size() == 1 )
                {
                    bool bOn = false;
                    if ( StringUtil::tryParseBool( listArgument[0], bOn ) == false )
                        return DevCommandFailure::invalidArguments();
                    pProfiler->setTrackingEnabled( bOn );
                    pProfiler->resetPeaks();
                }
                return DevCommandReply::ok( pProfiler->isTrackingEnabled() ? "memory tracking: on" : "memory tracking: off" );
            }

            /** @brief 답에 적는 호출처 수입니다(많이 잡은 차례). */
            static constexpr size_t kDelegateSiteReplyCount = 32;

            /** @brief `memory.delegates`: 인라인 버퍼를 넘어 힙에 간 델리게이트를 호출처(람다 형식)마다 많이 잡은 차례로 답합니다. 프레임 합은 프로파일 카운터 `Delegate.heapAllocs`. */
            static DevCommandResult runDelegates( const vector<string>& /*listArgument*/ )
            {
                vector<DelegateHeapStats::Site> listSite;
                DelegateHeapStats::collectSites( listSite );
                VectorUtil::sort( listSite, []( const DelegateHeapStats::Site& lhs, const DelegateHeapStats::Site& rhs )
                { return lhs._createCount + lhs._copyCount > rhs._createCount + rhs._copyCount; } );
                string reply;
                reply.append( "memory.delegates: create copy site" );
                const size_t replyCount = listSite.size() < kDelegateSiteReplyCount ? listSite.size() : kDelegateSiteReplyCount;
                for ( size_t index = 0; index < replyCount; ++index )
                {
                    const DelegateHeapStats::Site&           site = listSite[index];
                    StringBuilder<constant::buffer::kMax512> line;
                    line.appendFormat( "\n%# %# %#", site._createCount, site._copyCount, site._pName );
                    reply.append( line.view() );
                }
                return DevCommandReply::ok( std::move( reply ) );
            }
        };
    } // namespace

    SW_DEV_COMMAND( MemoryReport, "memory.report", "memory.report", "Log the memory tag table once (live, peak, budget)", &MemoryDevCommandsInternal::runReport );
    SW_DEV_COMMAND( MemoryTracking, "memory.tracking", "memory.tracking [on|off]", "Show or switch memory tag tracking (peaks restart when switched)", &MemoryDevCommandsInternal::runTracking );
    SW_DEV_COMMAND( MemoryDelegates, "memory.delegates", "memory.delegates", "Reply with the delegate call sites whose lambdas went to the heap (create and copy counts, most first)",
                    &MemoryDevCommandsInternal::runDelegates );
    SW_DEV_COMMAND( MemorySnapshotText, "memory.snapshot", "memory.snapshot", "Reply with a memory snapshot as text (tags, sites, assets, GPU resources, types, caches)",
                    &MemoryDevCommandsInternal::runSnapshot );
    SW_DEV_COMMAND( MemoryExport, "memory.export", "memory.export [folder]", "Write a memory snapshot as CSV sheets under <folder or Saved/MemorySnapshots>/<time>",
                    &MemoryDevCommandsInternal::runExport );
    SW_DEV_COMMAND( MemoryExportInfo, "memory.exportinfo", "memory.exportinfo [sheet]", "Read the latest memory export's <sheet>.csv and reply with its BOM, header and row count",
                    &MemoryDevCommandsInternal::runExportInfo );
} // namespace sw
