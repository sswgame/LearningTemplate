#include "pch.h"

#include "Engine/Diagnostics/Telemetry/CrashReportStore.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Container/pair.h"
#include "Core/File/FileUtil.h"
#include "Core/String/StringBuilder.h"
#include "Core/String/StringUtil.h"

#include "Engine/Base/PathRemovalType.h"
#include "Engine/Diagnostics/Telemetry/ICrashReportUploader.h"

namespace sw
{
    namespace
    {
        struct CrashReportStoreInternal
        {
            struct CrashTimeLess
            {
                bool operator()( const CrashReportStore::Summary& lhs, const CrashReportStore::Summary& rhs ) const { return lhs._crashTime < rhs._crashTime; }
            };

            /** @brief 묶음 폴더가 담을 수 있는 파일 이름(묶기가 쓰는 이름)이면 true 입니다. 매니페스트의 `files[].name` 은 이 이름만 받는다. */
            [[nodiscard]] static bool isReportFileName( string_view name )
            {
                for ( const CrashReportStore::CrashFileType& type : CrashReportStore::kArrCrashFile )
                {
                    if ( StringUtil::equals( name, type._pReportFileName ) )
                        return true;
                }
                return StringUtil::equals( name, CrashReportStore::kLogFileName );
            }

            /** @brief 매니페스트 @p manifest 로 올릴 내용을 만듭니다. 목록이 깨졌거나 묶음 밖 파일을 적었으면 알리고 비어 있습니다. */
            [[nodiscard]] static optional<CrashReportPayload> makePayload( const CrashReportManifest& manifest, const AbsolutePath& reportFolder )
            {
                CrashReportPayload report;
                report._folder                = reportFolder.str();
                report._sessionID             = manifest._session;
                expected<string> manifestText = manifest.toText();
                if ( manifestText.has_value() == false )
                {
                    SW_LOG_ERROR_ID( "CrashReportSubsystem.ManifestNotWritable", "Crash report manifest in %# could not be written as JSON: %# - not sent", reportFolder.str(), manifestText.error() );
                    return nullopt;
                }
                report._manifest = std::move( *manifestText );
                // 매니페스트는 디스크의 글이다. 묶기가 쓰는 이름만 받고, 링크를 푼 실제 경로도 묶음 폴더 안이어야 읽어 올린다.
                const optional<vector<CrashReportFileEntry>> listFile = manifest.readFileEntries( reportFolder.str() );
                if ( listFile.has_value() == false )
                    return nullopt; // 깨진 목록은 보내지 않는다(읽기가 알렸다)
                for ( const CrashReportFileEntry& file : *listFile )
                {
                    const AbsolutePath path = reportFolder.join( file._name );
                    if ( isReportFileName( file._name ) == false || FileUtil::isPathUnderFolder( reportFolder, path ) == false )
                    {
                        SW_LOG_ERROR_ID( "CrashReport.ManifestFileRejected", "Crash report manifest in %# lists '%#', which is not a bundle file inside the folder - not sent", reportFolder.str(), file._name );
                        return nullopt;
                    }
                    report._listFilePath.push_back( path );
                }
                return report;
            }
        };
    } // namespace

    CrashReportStore::CrashReportStore( const AbsolutePath& folder )
        : _folder{ folder.join( {} ) }
    {
    }

    AbsolutePath CrashReportStore::makeReportFolderPath( string_view sessionID ) const
    {
        StringBuilder<constant::buffer::kMax128> reportName;
        reportName.appendFormat( "%#%#", kFolderPrefix, sessionID );
        return _folder.join( reportName.view() );
    }

    CrashReportState CrashReportStore::getInitialState( CrashReportConsent consent )
    {
        if ( consent == CrashReportConsent::Ask )
            return CrashReportState::AwaitingDecision;
        return consent == CrashReportConsent::Send ? CrashReportState::Queued : CrashReportState::Local;
    }

    void CrashReportStore::collectReportFolders( vector<AbsolutePath>& outListFolder ) const
    {
        outListFolder.clear();
        vector<AbsolutePath> listFolder;
        if ( FileUtil::isFolder( _folder ) == false || FileUtil::collectFolders( _folder, listFolder, ScanDepth::TopOnly ) == false )
            return;
        for ( const AbsolutePath& folder : listFolder )
        {
            if ( StringUtil::startsWith( PathUtil::getFileNamePart( folder.str() ), kFolderPrefix ) )
                outListFolder.push_back( folder );
        }
        VectorUtil::sort( outListFolder );
    }

    void CrashReportStore::applyConsent( CrashReportConsent consent ) const
    {
        vector<AbsolutePath> listFolder;
        collectReportFolders( listFolder );
        for ( const AbsolutePath& folder : listFolder )
        {
            optional<CrashReportManifest> manifest = CrashReportManifest::load( folder );
            if ( manifest.has_value() == false )
                continue;
            const CrashReportState state     = manifest->getState();
            CrashReportState       nextState = state;
            const bool             bWaiting  = state == CrashReportState::AwaitingDecision || state == CrashReportState::Queued;
            if ( consent == CrashReportConsent::Local && bWaiting )
                nextState = CrashReportState::Local; // 철회 — 보내지 않은 것은 기계 안으로
            else if ( consent == CrashReportConsent::Send && state == CrashReportState::AwaitingDecision )
                nextState = CrashReportState::Queued;
            if ( nextState == state )
                continue;
            manifest->setState( nextState );
            (void)manifest->save( folder ); // 못 쓰면 옛 상태로 남아 다음 동기화가 같은 전환을 다시 한다
        }
    }

    void CrashReportStore::enforceReportCap() const
    {
        vector<AbsolutePath> listFolder;
        collectReportFolders( listFolder );
        if ( listFolder.size() <= kMaxReports )
            return;
        // 크래시 시각 순으로 — 오래된 것부터 지운다.
        vector<pair<uint64, AbsolutePath>> listByTime;
        for ( const AbsolutePath& folder : listFolder )
        {
            // 매니페스트를 읽지 못한 묶음은 가장 오래된 것으로 쳐 먼저 지운다(보낼 수 없는 묶음이다).
            const optional<CrashReportManifest> manifest = CrashReportManifest::load( folder );
            listByTime.push_back( { manifest.has_value() ? manifest->_crashTime : uint64{ 0 }, folder } );
        }
        VectorUtil::sort( listByTime );
        vector<AbsolutePath> listClaimed;
        for ( size_t index = 0; index + kMaxReports < listByTime.size(); ++index )
        {
            // 같은 폴더를 쓰는 다른 프로세스(서버 · 클라이언트를 함께 띄운 실행)도 같은 묶음을 정리한다 — 이름을 옮긴 하나만 지운다. 옮기지 못했으면 남이 지우는 중이거나 읽는 중이다(다음 정리가 다시 본다).
            const AbsolutePath&                      report     = listByTime[index].second;
            const string_view                        reportName = PathUtil::getFileNamePart( report.str() );
            StringBuilder<constant::buffer::kMax256> claimedName;
            claimedName.appendFormat( "removing_%#", reportName );
            const AbsolutePath claimed = report.getParent().join( claimedName.view() );
            if ( FileUtil::renamePath( report, claimed ).has_value() )
                listClaimed.push_back( claimed );
        }
        vector<uint8> listRemoved; // 실패는 removeFolder 가 경고로 남긴다
        (void)engine::PathRemovalUtil::removePaths( listClaimed, engine::PathRemovalType::Folder, listRemoved );
    }

    void CrashReportStore::collectReports( vector<Summary>& outListReport ) const
    {
        outListReport.clear();
        vector<AbsolutePath> listFolder;
        collectReportFolders( listFolder );
        for ( const AbsolutePath& folder : listFolder )
        {
            const optional<CrashReportManifest> manifest = CrashReportManifest::load( folder );
            if ( manifest.has_value() == false )
                continue; // 사라졌거나 깨진 매니페스트다. 깨진 것은 읽기가 키와 함께 알렸다
            Summary summary;
            summary._sessionID = manifest->_session;
            summary._folder    = folder.str();
            summary._reason    = manifest->_reason;
            summary._buildID   = manifest->_buildID;
            summary._crashTime = manifest->_crashTime;
            summary._attempts  = manifest->_attempts;
            summary._state     = manifest->getState();
            outListReport.push_back( summary );
        }
        VectorUtil::sort<SortStability::Stable>( outListReport, CrashReportStoreInternal::CrashTimeLess{} );
    }

    uint32 CrashReportStore::countPendingUploads() const
    {
        vector<Summary> listReport;
        collectReports( listReport );
        uint32 count = 0;
        for ( const Summary& report : listReport )
        {
            count += report._state == CrashReportState::Queued && report._attempts < kMaxAttempts ? 1u : 0u;
        }
        return count;
    }

    bool CrashReportStore::decide( string_view sessionID, bool bSend ) const
    {
        const AbsolutePath            reportFolder = makeReportFolderPath( sessionID );
        optional<CrashReportManifest> manifest     = CrashReportManifest::load( reportFolder );
        if ( manifest.has_value() == false || manifest->getState() != CrashReportState::AwaitingDecision )
            return false;
        manifest->setState( bSend ? CrashReportState::Queued : CrashReportState::Declined );
        return manifest->save( reportFolder );
    }

    uint32 CrashReportStore::uploadQueuedReports( IUploader<CrashReportPayload>& uploader ) const
    {
        vector<AbsolutePath> listFolder;
        collectReportFolders( listFolder );
        uint32 sentCount = 0;
        for ( const AbsolutePath& folder : listFolder )
        {
            if ( uploadReport( folder, uploader ) )
                ++sentCount;
        }
        return sentCount;
    }

    bool CrashReportStore::uploadReport( const AbsolutePath& reportFolder, IUploader<CrashReportPayload>& uploader ) const
    {
        if ( FileUtil::isPathUnderFolder( _folder, reportFolder ) == false )
        {
            SW_LOG_WARNING_ID( "CrashReport.ReportOutsideReportsFolder", "Crash report: '%#' resolves outside '%#' - not sent", reportFolder.str(), _folder.str() );
            return false;
        }
        const optional<CrashReportManifest> manifest = CrashReportManifest::load( reportFolder );
        const bool                          bQueued  = manifest.has_value() && manifest->getState() == CrashReportState::Queued;
        if ( bQueued == false || manifest->_attempts >= kMaxAttempts )
            return false;
        const optional<CrashReportPayload> report = CrashReportStoreInternal::makePayload( *manifest, reportFolder );
        if ( report.has_value() == false )
            return false;
        const TelemetryUploadResult result = uploader.upload( *report );
        if ( result == TelemetryUploadResult::Kept )
            return false; // 보내지 않은 업로더(기본)는 시도가 아니다 — 시도 수를 쓰면 끝점을 나중에 정해도 묶음이 상한에 걸려 영영 못 간다. 매니페스트도 쓰지 않아 같은 묶음을 올리는 다른 프로세스와 겹쳐 쓰지 않는다
        // 올리는 동안 게임 프로세스가 동의를 거뒀으면(`applyConsent` 가 Local 로 썼다) 그 결정을 결과로 덮어쓰지 않는다.
        optional<CrashReportManifest> latest = CrashReportManifest::load( reportFolder );
        if ( latest.has_value() == false || latest->getState() != CrashReportState::Queued )
        {
            SW_LOG_INFO_ID( "CrashReport.StateChangedDuringUpload", "Crash report in %# left the upload queue while it was being sent - the manifest keeps the new state", reportFolder.str() );
            return false;
        }
        if ( result != TelemetryUploadResult::Sent )
        {
            latest->_attempts = manifest->_attempts + 1;
            (void)latest->save( reportFolder ); // 못 쓰면 옛 시도 수로 남아 다음 보내기가 다시 시도한다
            return false;
        }
        latest->setState( CrashReportState::Sent );
        // 받는 쪽이 덤프를 가졌다. 큰 파일만 지우고 매니페스트 · 글 파일은 "무엇을 보냈나" 로 남긴다.
        // 매니페스트를 Sent 로 쓴 뒤에만 지운다 — 못 쓰면 다음 보내기가 덤프째 다시 보낸다(최소 한 번 전송).
        if ( latest->save( reportFolder ) )
        {
            // 올리는 동안 폴더가 링크로 바뀌었을 수 있다. 지우기 바로 앞에서 열어 가두고, 그 핸들로 지운다.
            const expected<FileWriteTarget> dump = FileWriteTarget::open( reportFolder.join( kDumpFileName ) );
            if ( dump.has_value() && dump->isUnder( _folder, RootInclusion::ExcludeRoot ) )
                (void)FileUtil::removeFile( *dump );
            else
                SW_LOG_WARNING_ID( "CrashReport.DumpOutsideReportsFolder", "Crash report: the dump in '%#' resolves outside '%#' - not removed", reportFolder.str(), _folder.str() );
        }
        return true;
    }
} // namespace sw
