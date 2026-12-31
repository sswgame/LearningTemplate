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

#include "Engine/Base/PathRemovalType.h"
#include "Engine/Base/Subsystem/EngineSubsystems.h"
#include "Engine/Data/Asset/AssetManager.h"
#include "Engine/Data/Content/AssetPaths.h"
#include "Engine/Data/Content/AssetTypeRegistry.h"
#include "Engine/Data/Content/ContentHash.h"
#include "Engine/Data/Serialization/Compose/AssetTags.h"
#include "Engine/Data/Serialization/Inherit/DataCatalogInheritance.h"
#include "Engine/Data/Serialization/Inherit/DataInheritance.h"

namespace sw
{
    namespace
    {
        struct CookCacheInternal
        {
            /** @brief 동작 기록 하나를 읽어 판정한 값입니다. */
            struct RecordProbe
            {
                CookRecord _record;
                string     _changedSource;   ///< 지금 해시가 기록과 다른 첫 입력(없으면 빈 글)
                bool       _bFound{ false }; ///< 기록이 있다
                bool       _bFresh{ false }; ///< 입력이 그대로이고 키가 물은 작업의 것이다
            };

            /** @brief 동작 키 @p actionKey 의 기록을 읽어 작업 @p desc 로 판정합니다. 로그는 남기지 않는다(`CookCache::reuseFreshOutput` 이 까닭을 한 번 남긴다). */
            [[nodiscard]] static RecordProbe probeRecord( const DerivedDataCache& cache, uint64 actionKey, const CookJobDesc& desc )
            {
                RecordProbe probe;
                probe._bFound = cache.readRecord( actionKey, probe._record );
                if ( probe._bFound == false )
                    return probe;
                // `isFresh` 를 부른 뒤 이유를 찾으면 입력 파일을 두 번 해시한다 — 바뀐 입력을 한 번 찾아 판정과 이유에 함께 쓴다.
                const CookInput* const pChanged = probe._record.findChangedInput();
                if ( pChanged != nullptr )
                    probe._changedSource = pChanged->_source;
                probe._bFresh = pChanged == nullptr && probe._record.isKeyCurrent( desc );
                return probe;
            }

            /** @brief 내용 입력 @p input 의 지금 바이트를 읽습니다(`CookInput::computeCurrentHash` 가 해시하는 그 파일). 찾거나 읽지 못하면 false 입니다. */
            [[nodiscard]] static bool readInputBytes( const CookInput& input, vector<uint8>& outBytes )
            {
                if ( input._type == CookInputType::DiskFile )
                    return FileUtil::readFile( FileUtil::toDiskPath( input._source ), outBytes ).has_value();
                const optional<DiskPath> loosePath = engine::EngineScopeUtil::getSubsystem<AssetPaths>().findLooseFile( input._source );
                return loosePath.has_value() && FileUtil::readFile( *loosePath, outBytes ).has_value();
            }

            /**
             * @brief 작업이 읽은 입력 @p listInput 가운데 대상(쿠킹 축 태그 · 호스트)에 따라 달리 읽히는 것이 있으면 true 입니다. 확인하지 못한 입력도 true 다(태그를 키에 남긴다).
             * @details 합성기가 손대지 않는 글만 대상과 무관하다고 본다. 쿠킹 작업 안에서 데이터가 태그를 묻는 길은 조건 원소(`_when`)뿐이고(경로 교체는 작업 안에서 꺼져 있다 —
             *          `AssetIO` 의 `remapForRead`), 부모(`_base`) · 틀(`_abstract`)을 펼치는 규칙 표는 작업 밖에서 읽힌 것일 수 있어 입력에 남지 않는다. 합성기는 그 이름들이 없는 글을 그대로 넘긴다
             *          (`AssetComposer::compose` 의 첫 검사와 같은 글자 찾기라, 주석에만 있어도 기대는 쪽으로 센다).
             *          호스트가 읽지 않는 종류(전용 서버의 텍스처 · 오디오)는 서버에서 없는 입력으로 읽힌다(`AssetPaths::isExcludedForHost`).
             */
            [[nodiscard]] static bool needsCookAxisTags( const vector<CookInput>& listInput )
            {
                vector<uint8> bytes;
                for ( const CookInput& input : listInput )
                {
                    const bool bListing = input._type == CookInputType::Listing;
                    // 목록은 확장자가, 파일은 경로가 종류를 정한다.
                    if ( AssetTypeRegistry::findExcludeGroup( bListing ? string_view( input._extension ) : string_view( input._source ) ).empty() == false )
                        return true;
                    // 이름 목록과 없는 파일에는 글이 없다 — 파일이 생기면 입력이 바뀌어 다시 굽는다.
                    if ( bListing || input._contentHash.has_value() == false )
                        continue;
                    // 기록한 바이트를 본다. 굽는 사이 바뀐 파일은 기록의 글이 아니다.
                    const bool bRecordedBytes = readInputBytes( input, bytes ) && ContentHash::computeBytesHash( bytes ) == *input._contentHash;
                    if ( bRecordedBytes == false )
                        return true;
                    const string_view text = StringUtil::viewBytes( bytes );
                    if ( text.find( DataInheritance::kWhenElement ) != string_view::npos || DataCatalogInheritance::isInheritanceMentioned( text ) )
                        return true;
                }
                return false;
            }
        };
    } // namespace

    bool CookCache::PassResult::claimOutput( string_view outputID, string_view sourceID )
    {
        if ( _uniqueOutputID.insert( StringUtil::toLower( outputID ) ).second )
            return true;
        SW_LOG_ERROR_ID( "CookCache.OutputClaimedTwice", "쿠킹: '%#' 의 출력 '%#' 를 이 바퀴의 다른 항목이 이미 굽는다 - 두 작업이 한 출력을 번갈아 덮으므로 굽지 않는다", sourceID, outputID );
        addFailure();
        return false;
    }

    uint32 CookCache::PassResult::report( string_view cookerName, const AbsolutePath& sourceRoot, uint32& inoutFailedCount ) const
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
        , _outputHashNanos{ 0 }
    {
    }

    expected<CookCache> CookCache::makeLocal()
    {
        expected<DerivedDataCache> derivedDataCache = DerivedDataCache::open( DerivedDataBucket::Cook );
        if ( derivedDataCache.has_value() == false )
            return unexpected( derivedDataCache.error() );
        return CookCache{ ProcessRoots::get()._cache.join( "CookRecord" ), std::move( *derivedDataCache ) };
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

    bool CookCache::reuseFreshOutput( const CookJobDesc& desc, CookTagUse tagUse, string_view outputID, const AbsolutePath& outputPath ) const
    {
        using Internal = CookCacheInternal;
        // 대상에 기대지 않는 출력의 기록은 태그 없는 키에 있다(`storeCooked`) — 입력이 그대로면 어느 대상이 구웠든 같은 바이트라 먼저 본다.
        const bool                  bTargetFreeKey = tagUse == CookTagUse::InputCondition;
        const Internal::RecordProbe shared         = bTargetFreeKey ? Internal::probeRecord( _derivedDataCache, makeActionKey( desc, outputID ), desc ) : Internal::RecordProbe{};
        if ( shared._bFresh )
            return restoreRecordedOutput( desc, shared._record, outputID, outputPath );
        const CookJobDesc           taggedDesc = addCookAxisTags( desc );
        const Internal::RecordProbe tagged     = Internal::probeRecord( _derivedDataCache, makeActionKey( taggedDesc, outputID ), taggedDesc );
        if ( tagged._bFresh )
            return restoreRecordedOutput( taggedDesc, tagged._record, outputID, outputPath );
        // 굽는 까닭은 한 번만 남긴다 — 대상별 기록이 있으면 그것의, 없으면 태그 없는 기록의 까닭이다.
        const Internal::RecordProbe& stale = tagged._bFound ? tagged : shared;
        if ( stale._bFound == false )
        {
            // 기록이 없으면 이 키로는 처음 굽는 것이다. 키의 값을 남긴다 — 없으면 "재사용 0" 을 캐시 결함과 가를 수 없다(대상 · 코드 지문 · 설정 가운데 무엇이 바뀌었는지 앞 로그와 견준다).
            SW_LOG_INFO_ID( "CookCache.CookNoRecordForKey", "쿠킹: '%#' 는 이 키의 기록이 없어 굽는다 - 대상 '%#' · 쿠커 코드 지문 %# · 설정 %# 으로는 처음이다", outputID, taggedDesc._target,
                            taggedDesc.getCodeDigest(), taggedDesc._settingsHash );
            return false;
        }
        SW_LOG_INFO_ID( "CookCache.CookCookedAgain", "Cook: '%#' is cooked again - %#%#", outputID, stale._changedSource.empty() ? "cooker version or settings changed" : "input changed: ",
                        stale._changedSource );
        return false;
    }

    bool CookCache::restoreRecordedOutput( const CookJobDesc& desc, const CookRecord& record, string_view outputID, const AbsolutePath& outputPath ) const
    {
        // 출력 파일이 이미 기록의 바이트면 다시 쓰지 않는다 — 무변경 재쿠킹이 파일(큰 팩)을 건드리지 않는다.
        // 해시는 내용 해시 캐시로 구한다 — 도장(크기 · 시각)이 지난번과 같으면 큰 팩을 다시 읽지 않는다.
        const expected<uint64> outputHash     = FileUtil::isRegularFile( outputPath ) ? hashOutputFile( outputPath ) : expected<uint64>{ uint64{ 0 } };
        const bool             bOutputCurrent = outputHash.has_value() && *outputHash == record._outputHash; // 읽지 못한 출력은 DDC 에서 다시 쓴다
        if ( bOutputCurrent )
            return keepOutputMarker( record, outputID );
        // DDC 의 출력을 출력 옆 임시 파일로 흘려 쓰고(DDC 가 본문 해시를 본다), 그 해시가 기록과 같을 때만 출력과 바꿔 끼운다 — 다르면 출력 자리를 건드리지 않는다(메모리로 들지도 않는다).
        FileSession&                 session      = FileSession::get();
        const expected<AbsolutePath> recordedTemp = session.beginTemp( outputPath );
        if ( recordedTemp.has_value() == false || _derivedDataCache.tryGet( record._key, CookJob::makeKeyDescription( desc, record._listInput ), *recordedTemp ) == false )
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

    CookJobDesc CookCache::addCookAxisTags( const CookJobDesc& desc )
    {
        CookJobDesc       taggedDesc = desc;
        const AssetTagSet tags       = engine::EngineScopeUtil::getSubsystem<AssetTags>().capture();
        for ( const string& tag : tags.getTags() )
        {
            const AssetTagAxis* const pAxis = AssetTags::findAxisOfTag( tag );
            if ( pAxis != nullptr && pAxis->_timing == AssetTagTiming::Cook )
                taggedDesc._target.append( "," ).append( tag );
        }
        return taggedDesc;
    }

    CookPassStatus CookCache::collectPassSources( const CookPassDesc& pass, vector<CookSourceFile>& outListSource ) const
    {
        outListSource.clear();
        if ( pass._cookedDir.empty() )
            return CookPassStatus::NoCookedDir;
        if ( pass._sourceRoot.empty() )
            return CookPassStatus::NoSourceRoot;
        // 경로순이다 — 같은 쿠킹본을 쓰는 두 소스 가운데 어느 것이 먼저인지 · 출력 순서가 실행마다 같다.
        const bool bListed = CookSourceRules::collectFilesToCook( pass._sourceRoot, pass._listSuffix, outListSource );
        return bListed ? CookPassStatus::Ran : CookPassStatus::ListFailed;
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

    CookResult CookCache::finishStreamedCook( const CookJob& job, const StreamedResult& streamed, string_view outputID, const AbsolutePath& outputPath ) const
    {
        const optional<CookResult> finished = validateFinishedJob( job, streamed._outputResult, outputID );
        if ( finished.has_value() )
            return *finished;
        return storeCooked( job, CookTagUse::Always, streamed._outputHash, outputID, outputPath );
    }

    CookResult CookCache::finishCook( const CookJob& job, CookTagUse tagUse, CookOutputResult step, string_view outputID, const AbsolutePath& outputPath ) const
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
        return storeCooked( job, tagUse, *outputHash, outputID, outputPath );
    }

    CookResult CookCache::storeCooked( const CookJob& job, CookTagUse tagUse, uint64 outputHash, string_view outputID, const AbsolutePath& outputPath ) const
    {
        // 작업의 값은 태그를 더하기 전의 것이다. 읽은 입력이 대상에 기대지 않는 출력만 그 값으로 기록한다 — 다른 대상의 쿠킹이 같은 키에서 찾는다.
        const bool        bTargetFree = tagUse == CookTagUse::InputCondition && CookCacheInternal::needsCookAxisTags( job.getInputs() ) == false;
        const CookJobDesc desc        = bTargetFree ? job.getDesc() : addCookAxisTags( job.getDesc() );
        CookRecord        record;
        record._key        = CookJob::computeKey( desc, job.getInputs() );
        record._outputHash = outputHash;
        record._listInput  = job.getInputs();
        const bool bStored = _derivedDataCache.store( record._key, CookJob::makeKeyDescription( desc, record._listInput ), outputPath ) &&
                             _derivedDataCache.writeRecord( makeActionKey( desc, outputID ), record ) && record.write( makeRecordPath( outputID ) );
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
            const string normalized = PathUtil::normalizeSeparators( recordPath.str() );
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
        const uint32  removedCount = engine::PathRemovalUtil::removePaths( listOutputPath, engine::PathRemovalType::File, listRemoved );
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
        engine::EngineScopeUtil::getSubsystem<AssetManager>().getCacheRegistry().clearAssetCaches();
    }
} // namespace sw
