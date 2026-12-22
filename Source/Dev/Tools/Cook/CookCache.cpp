#include "pch.h"

#include "Dev/Tools/Cook/CookCache.h"

#include "Core/Algorithm/ContainerUtil.h"
#include "Core/Base/Constants.h"
#include "Core/File/FileSession.h"
#include "Core/File/FileUtil.h"
#include "Core/File/ProcessRoots.h"
#include "Core/Hash/Hash.h"
#include "Core/String/StringUtil.h"
#include "Core/Time/MonotonicClock.h"

#include "Engine/Base/EngineSubsystems.h"
#include "Engine/Base/PathRemoval.h"
#include "Engine/Data/Asset/AssetManager.h"
#include "Engine/Data/Content/AssetPaths.h"
#include "Engine/Data/Content/ContentHash.h"
#include "Engine/Data/Serialization/Compose/AssetTags.h"
#include "Engine/Data/Serialization/Pack/ContentPackManifest.h"
#include "Engine/System/Config/GameConfig.h"

namespace sw
{
    bool CookPassResult::claimOutput( string_view outputID, string_view sourceID )
    {
        if ( _uniqueOutputID.insert( StringUtil::toLower( outputID ) ).second )
            return true;
        SW_LOG_ERROR_ID( "CookCache.OutputClaimedTwice", "쿠킹: '%#' 의 출력 '%#' 를 이 바퀴의 다른 항목이 이미 굽는다 - 두 작업이 한 출력을 번갈아 덮으므로 굽지 않는다", sourceID, outputID );
        addFailure();
        return false;
    }

    uint32 CookPassResult::report( string_view cookerName, const AbsolutePath& sourceRoot, uint32& inoutFailedCount ) const
    {
        inoutFailedCount += _failedCount;
        switch ( _status )
        {
            case CookPassStatus::NoCookedDir:
            case CookPassStatus::NoSourceRoot:
            {
                SW_LOG_ERROR_ID( "CookCache.PassNeedsRoots", "%#: 소스 루트와 출력 폴더(--cooked-dir)가 있어야 굽는다", cookerName );
                break;
            }
            case CookPassStatus::ListFailed:
            {
                SW_LOG_ERROR_ID( "CookCache.PassListFailed", "%#: '%#' 를 훑지 못해 아무것도 굽지 않았다", cookerName, sourceRoot.str() );
                break;
            }
            case CookPassStatus::Ran:
            {
                SW_LOG_INFO_ID( "CookCache.PassSummary", "%#: %# reused from the DDC, %# cooked, %# failed", cookerName, _stats._reusedCount, _stats._cookedCount, _failedCount );
                break;
            }
        }
        return _stats.getWrittenCount();
    }

    CookCache::CookCache( AbsolutePath recordRootPath, DerivedDataCache derivedDataCache )
        : _recordRootPath{ std::move( recordRootPath ) }
        , _derivedDataCache{ std::move( derivedDataCache ) }
        , _listActivePackRoot{}
        , _outputHashNanos{ 0 }
    {
        vector<string> listActivePackRoot;
        if ( collectActivePackRoots( listActivePackRoot ) )
            _listActivePackRoot = std::move( listActivePackRoot );
    }

    expected<CookCache> CookCache::makeLocal()
    {
        expected<DerivedDataCache> derivedDataCache = DerivedDataCache::open( DerivedDataBucket::Cook );
        if ( derivedDataCache.has_value() == false )
            return unexpected( derivedDataCache.error() );
        return CookCache{ ProcessRoots::get()._derivedData.join( "CookRecord" ), std::move( *derivedDataCache ) };
    }

    AbsolutePath CookCache::makeRecordPath( string_view outputID ) const
    {
        StringBuilder<constant::buffer::kMax512> builder;
        builder.appendFormat( "%#.cookrec", outputID );
        return _recordRootPath.join( builder.view() );
    }

    uint64 CookCache::makeActionKey( const CookJobDesc& desc, string_view outputID )
    {
        return Hasher{}.add( CookJob::computeKey( desc, {} ) ).add( outputID, TextCase::Exact ).finish();
    }

    bool CookCache::reuseFreshOutput( const CookJobDesc& desc, string_view outputID, const AbsolutePath& outputPath ) const
    {
        CookRecord record;
        if ( _derivedDataCache.readRecord( makeActionKey( desc, outputID ), record ) == false )
            return false;
        // `isFresh` 를 부른 뒤 이유를 찾으면 입력 파일을 두 번 해시한다 — 바뀐 입력을 한 번 찾아 판정과 이유에 함께 쓴다.
        const CookInput* const pChanged = record.findChangedInput();
        if ( pChanged != nullptr || record.isKeyCurrent( desc ) == false )
        {
            SW_LOG_INFO_ID( "CookCache.CookCookedAgain", "Cook: '%#' is cooked again - %#%#", outputID, pChanged != nullptr ? "input changed: " : "cooker version or settings changed",
                            pChanged != nullptr ? pChanged->_source : string{} );
            return false;
        }
        // 출력 파일이 이미 기록의 바이트면 다시 쓰지 않는다 — 무변경 재쿠킹이 파일(큰 팩)을 건드리지 않는다.
        // 해시는 내용 해시 캐시로 구한다 — 도장(크기 · 시각)이 지난번과 같으면 큰 팩을 다시 읽지 않는다.
        const expected<uint64> outputHash     = FileUtil::isRegularFile( outputPath ) ? hashOutputFile( outputPath ) : expected<uint64>{ uint64{ 0 } };
        const bool             bOutputCurrent = outputHash.has_value() && *outputHash == record._outputHash; // 읽지 못한 출력은 DDC 에서 다시 쓴다
        if ( bOutputCurrent )
            return keepOutputMarker( record, outputID );
        // DDC 의 출력을 출력 옆 임시 파일로 흘려 쓰고(DDC 가 본문 해시를 본다), 그 해시가 기록과 같을 때만 출력과 바꿔 끼운다 — 다르면 출력 자리를 건드리지 않는다(메모리로 들지도 않는다).
        FileSession&                 session      = FileSession::get();
        const expected<AbsolutePath> recordedTemp = session.beginTemp( outputPath );
        if ( recordedTemp.has_value() == false || _derivedDataCache.find( record._key, CookJob::makeKeyDescription( desc, record._listInput ), *recordedTemp ) == false )
        {
            if ( recordedTemp.has_value() )
                session.discardTemp( *recordedTemp );
            SW_LOG_INFO_ID( "CookCache.CookFreshRecordBut", "Cook: '%#' has a fresh record but no DDC entry (or it could not be copied) - cooked again", outputID );
            return false;
        }
        const AbsolutePath&    tempPath = *recordedTemp;
        const expected<uint64> tempHash = hashOutputFile( tempPath );
        if ( tempHash.has_value() == false || *tempHash != record._outputHash )
        {
            session.discardTemp( tempPath );
            SW_LOG_WARNING_ID( "CookCache.CookDDCEntryDoes", "Cook: the DDC entry of '%#' does not match its record - cooked again", outputID );
            return false;
        }
        if ( FileUtil::replaceFile( tempPath, outputPath ).has_value() == false ) // 바꿔 끼우든 못 하든 세션 기록의 임시를 닫는다
        {
            SW_LOG_WARNING_ID( "CookCache.CookCouldNotWrite", "Cook: could not write '%#' from the DDC - cooked again", outputPath.str() );
            return false;
        }
        return keepOutputMarker( record, outputID );
    }

    bool CookCache::keepOutputMarker( const CookRecord& record, string_view outputID ) const
    {
        const AbsolutePath markerPath = makeRecordPath( outputID );
        if ( FileUtil::exists( markerPath ) || record.write( markerPath ) )
            return true;
        SW_LOG_WARNING_ID( "CookCache.CookMarkerNotWritten", "쿠킹: '%#' 의 출력 표지 기록을 쓰지 못해 다시 굽는다", outputID );
        return false;
    }

    CookJobDesc CookCache::makeJobDesc( const CookJobDesc& desc, string_view output )
    {
        CookJobDesc       jobDesc = desc.forOutput( output );
        const AssetTagSet tags    = engine::getSubsystem<AssetTags>().capture();
        for ( const string& tag : tags.getTags() )
        {
            const AssetTagAxis* const pAxis = AssetTags::findAxisOfTag( tag );
            if ( pAxis != nullptr && pAxis->_timing == AssetTagTiming::Cook )
                jobDesc._target.append( "," ).append( tag );
        }
        return jobDesc;
    }

    CookPassStatus CookCache::collectPassSources( const CookPassDesc& pass, vector<CookSourceFile>& outListSource ) const
    {
        outListSource.clear();
        if ( pass._cookedDir.empty() )
            return CookPassStatus::NoCookedDir;
        if ( pass._sourceRoot.empty() )
            return CookPassStatus::NoSourceRoot;
        if ( _listActivePackRoot.has_value() == false )
            return CookPassStatus::ListFailed;
        // 경로순이다 — 같은 쿠킹본을 쓰는 두 소스 가운데 어느 것이 먼저인지 · 출력 순서가 실행마다 같다.
        const bool bListed = AssetCookPath::collectFilesToCook( pass._sourceRoot, *_listActivePackRoot, pass._listSuffix, outListSource );
        return bListed ? CookPassStatus::Ran : CookPassStatus::ListFailed;
    }

    bool CookCache::collectActivePackRoots( vector<string>& outListPackRoot )
    {
        outListPackRoot.clear();
        const DataPath& gamePackRoot = engine::getSubsystem<GameConfig>()._packRoot;
        if ( gamePackRoot.isSet() == false )
            return true;
        const expected<ContentPackList> packs = ContentPackList::load( gamePackRoot.get() );
        if ( packs.has_value() == false )
        {
            SW_LOG_ERROR_ID( "CookCache.PackListUnreadable", "Cook: the packs of game '%#' could not be listed - %#", gamePackRoot.c_str(), packs.error() );
            return false;
        }
        outListPackRoot = packs->collectPackRoots();
        return true;
    }

    expected<uint64> CookCache::hashOutputFile( const AbsolutePath& outputPath ) const
    {
        const Stopwatch        watch;
        const expected<uint64> hash = ContentHash::computeFile( outputPath );
        _outputHashNanos += watch.getElapsed().toNanoseconds();
        return hash;
    }

    optional<CookResult> CookCache::validateFinishedJob( const CookJob& job, CookOutputResult step, string_view outputID )
    {
        if ( step == CookOutputResult::Skipped )
            return CookResult::Skipped;
        if ( step == CookOutputResult::Failed )
            return CookResult::Failed;
        // 입력이 없는 기록은 무엇이 바뀌어도 새것이다 — 쿠커가 `AssetIO` 를 거치지 않고 읽었다는 뜻이므로 실패로 멈춘다.
        if ( job.getInputs().empty() )
        {
            SW_LOG_ERROR_ID( "Cook.NoInputRecorded", "Cook: '%#' recorded no input - its cooker read its sources around AssetIO, so a change would not cook it again", outputID );
            return CookResult::Failed;
        }
        return nullopt;
    }

    CookResult CookCache::finishStreamedCook( const CookJob& job, const CookStreamedStep& step, string_view outputID, const AbsolutePath& outputPath ) const
    {
        const optional<CookResult> finished = validateFinishedJob( job, step._step, outputID );
        if ( finished.has_value() )
            return *finished;
        return storeCooked( job, CookRecord::make( job, step._outputHash ), outputID, outputPath );
    }

    CookResult CookCache::finishCook( const CookJob& job, CookOutputResult step, string_view outputID, const AbsolutePath& outputPath ) const
    {
        const optional<CookResult> finished = validateFinishedJob( job, step, outputID );
        if ( finished.has_value() )
            return *finished;
        // 출력 해시는 파일을 조각으로 읽어 센다(내용 해시 캐시가 그 값을 남긴다). DDC 에는 파일을 복사한다 — 출력을 한 벡터로 들지 않는다.
        const expected<uint64> outputHash = hashOutputFile( outputPath );
        if ( outputHash.has_value() == false )
        {
            SW_LOG_ERROR_ID( "CookCache.CookReportedWrittenBut", "Cook: '%#' was reported written but cannot be read back", outputPath.str() );
            return CookResult::Failed;
        }
        return storeCooked( job, CookRecord::make( job, *outputHash ), outputID, outputPath );
    }

    CookResult CookCache::storeCooked( const CookJob& job, const CookRecord& record, string_view outputID, const AbsolutePath& outputPath ) const
    {
        const bool bStored = _derivedDataCache.store( record._key, job.makeKeyDescription(), outputPath ) &&
                             _derivedDataCache.writeRecord( makeActionKey( job.getDesc(), outputID ), record ) && record.write( makeRecordPath( outputID ) );
        if ( bStored == false )
        {
            SW_LOG_ERROR_ID( "CookCache.CookCouldNotStore", "Cook: could not store '%#' in the DDC or write its record", outputID );
            return CookResult::Failed;
        }
        return CookResult::Cooked;
    }

    CookResult CookCache::record( string_view outputID, CookResult result ) const
    {
        _stats.add( result );
        if ( result != CookResult::Skipped )
            _uniqueRequestedID.insert( string( outputID ) );
        return result;
    }

    uint32 CookCache::removeUnrequestedOutputs( const AbsolutePath& cookedDir, uint32& outFailedCount ) const
    {
        outFailedCount = 0;
        if ( cookedDir.empty() )
        {
            SW_LOG_ERROR_ID( "CookCache.CookRemovingUnrequestedOutputs", "Cook: removing unrequested outputs needs the cooked directory" );
            ++outFailedCount;
            return 0;
        }
        constexpr string_view kRecordSuffix = ".cookrec";
        const AbsolutePath    recordRoot    = _recordRootPath.join( {} );
        vector<AbsolutePath>  listRecord;
        // 기록 폴더가 아직 없으면 지울 옛 출력도 없다. 도중에 멈춘 목록이면 지울 것을 빠뜨리므로 실패로 센다(경로는 collectFiles 가 알린다).
        if ( FileUtil::isFolder( recordRoot ) && FileUtil::collectFiles( recordRoot, kRecordSuffix, listRecord, ScanDepth::Recursive ) == false )
            ++outFailedCount;
        vector<string>       listOutputID;
        vector<AbsolutePath> listOutputPath;
        for ( const AbsolutePath& recordPath : listRecord )
        {
            const string normalized = PathText::normalizeSeparators( recordPath.str() );
            if ( normalized.size() <= recordRoot.str().size() + 1 + kRecordSuffix.size() )
                continue;
            const string outputID = normalized.substr( recordRoot.str().size() + 1, normalized.size() - recordRoot.str().size() - 1 - kRecordSuffix.size() );
            if ( ContainerUtil::contains( _uniqueRequestedID, outputID ) )
                continue;
            const AbsolutePath outputPath = cookedDir.join( outputID );
            if ( FileUtil::isRegularFile( outputPath ) == false ) // 팩 기록처럼 쿠킹 폴더에 출력이 없는 것은 이 정리의 몫이 아니다
                continue;
            listOutputID.push_back( outputID );
            listOutputPath.push_back( outputPath );
        }
        vector<uint8> listRemoved;
        const uint32  removedCount = engine::removePaths( listOutputPath, engine::PathRemoval::File, listRemoved );
        for ( size_t index = 0; index < listOutputPath.size(); ++index )
        {
            if ( listRemoved[index] == SW_TRUE )
            {
                SW_LOG_INFO_ID( "CookCache.CookRemovedNoCooker", "Cook: removed '%#' - no cooker requested it this run (its source is gone or is no longer cooked)", listOutputID[index] );
            }
            else
            {
                SW_LOG_ERROR_ID( "CookCache.CookCouldNotRemove", "Cook: could not remove the unrequested output '%#'", listOutputPath[index].str() );
                ++outFailedCount;
            }
        }
        return removedCount;
    }

    void CookCache::clearAssetCachesForJob()
    {
        engine::getSubsystem<AssetManager>().clearAssetCaches();
    }
} // namespace sw
