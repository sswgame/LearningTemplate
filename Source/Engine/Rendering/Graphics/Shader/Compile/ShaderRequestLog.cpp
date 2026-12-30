#include "pch.h"

#include "Engine/Rendering/Graphics/Shader/Compile/ShaderRequestLog.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Concurrency/scoped_lock.h"
#include "Core/Container/EnumArray.h"
#include "Core/Container/set.h"
#include "Core/Encoding/HexUtil.h"
#include "Core/File/FileUtil.h"
#include "Core/File/ProcessRoots.h"
#include "Core/Hash/Hash.h"
#include "Core/Log/Logger.h"
#include "Core/Log/ScopedDeferredLog.h"
#include "Core/Process/Process.h"
#include "Core/String/StringBuilder.h"
#include "Core/String/StringUtil.h"

#include "Engine/Base/EngineThreadAccess.h"
#include "Engine/Base/Subsystem/EngineSubsystems.h"
#include "Engine/Data/Content/AssetPaths.h"
#include "Engine/Rendering/Graphics/RHI/RHIBackendInfo.h"
#include "Engine/Rendering/Graphics/Shader/Compile/ShaderCooker.h"
#include "Engine/Rendering/Graphics/Shader/Compile/ShaderSourceResolver.h"

namespace sw
{
    /** @struct ShaderWarmSummary @brief 기록을 컴파일한 결과의 수입니다. */
    struct ShaderWarmSummary
    {
        uint32 _requestCount{ 0 };            ///< 기록의 요청 수
        uint32 _missingSourceCount{ 0 };      ///< 소스가 없어 건너뛴 요청 수
        uint32 _staleCount{ 0 };              ///< 기록 뒤에 의존 입력(주 소스 · include)이 바뀌었고 컴파일이 진 요청 수(낡은 요청, `isStale`)
        uint32 _failedCount{ 0 };             ///< 기록 때와 같은 의존 입력인데 컴파일이 진 요청 수
        uint32 _bakedCount{ 0 };              ///< 구운 수(기록의 요청 × 검증 백엔드 가운데 컴파일이 이긴 것)
        uint32 _otherBackendFailedCount{ 0 }; ///< 다른 백엔드의 요청을 이 백엔드로 옮겨 굽다 진 수(그 백엔드가 쓰지 않는 변형)
    };

    namespace
    {
        struct ShaderRequestLogInternal
        {
            /** @brief 줄의 칸 구분자입니다. 에셋 경로 · 진입점 · define 에 탭은 없다. */
            static constexpr char kFieldSeparator = '\t';
            /** @brief define 앞의 고정 칸 수(형식 · 스테이지 · 소스 · 진입점)입니다. */
            static constexpr size_t kFixedFieldCount = 4;

            /** @brief 스테이지 태그(`vs` …)의 스테이지입니다. 모르면 빈 값입니다. */
            static optional<ShaderStage> findStage( string_view tag )
            {
                ShaderStage stage{};
                if ( EnumRange<ShaderStage>::tryGetEnumIf( [tag]( ShaderStage candidate )
                { return string_view( ShaderStageInfo::find( candidate )._pTag ) == tag; }, stage ) )
                    return stage;
                return nullopt;
            }

            /** @brief 파일 줄에서 요청 줄과 의존 키 사이의 표지입니다. define 이름은 `#` 로 시작하지 않는다. */
            static constexpr string_view kDependencyMark = "\t#";
            /** @brief 굽기가 읽은 기록들을 하나로 합쳐 남기는 파일의 이름입니다. */
            static constexpr const utf8* kKeptFileName = "baked.shaderrequests";

            /** @brief 데우기의 요청 하나의 결과입니다 — 바이트코드는 쥐지 않는다. */
            struct WarmResult
            {
                uint64 _dependencyKey{ 0 }; ///< 결과의 `CookRecord::_key`(진 결과는 진 자리까지 읽은 입력의 키)
                uint8  _bFailed{ 0 };
            };

            /** @brief 묶음 컴파일 결과 하나를 데우기 결과로 바꿉니다(워커에서 불린다). */
            static WarmResult makeWarmResult( uint32 /*requestIndex*/, const ShaderCompileResult& result )
            {
                return WarmResult{ result._record._key, static_cast<uint8>( result._bSuccess ? 0 : 1 ) };
            }
        };
    } // namespace

    ShaderRequestLog::ShaderRequestLog()
        : _mapLine{}
    {
    }

    string ShaderRequestLog::makeLine( const ShaderCompileDesc& desc )
    {
        using Internal = ShaderRequestLogInternal;
        StringBuilder<constant::buffer::kMax256> line;
        line.append( ShaderCooker::getSubfolderForFormat( desc._targetFormat ) ).append( Internal::kFieldSeparator );
        line.append( ShaderStageInfo::find( desc._stage )._pTag ).append( Internal::kFieldSeparator );
        line.append( desc._source.str() ).append( Internal::kFieldSeparator ).append( desc._entryPoint );
        for ( const ShaderMacroDefine& define : desc._listDefine )
        {
            line.append( Internal::kFieldSeparator ).append( define.makeText() );
        }
        return line.toString();
    }

    expected<ShaderCompileDesc> ShaderRequestLog::parseLine( string_view line )
    {
        using Internal                       = ShaderRequestLogInternal;
        const vector<string_view> listColumn = StringUtil::split( line, string_view( &Internal::kFieldSeparator, 1 ) );
        const bool                bWellSized = listColumn.size() >= Internal::kFixedFieldCount;
        if ( bWellSized == false )
            return unexpected( Error{ Error::Type::InvalidArgument, "a shader request line needs <format>\\t<stage>\\t<source>\\t<entry>[\\t<define>...]", line } );
        const optional<RHIBackend>  format       = ShaderCooker::findFormatForSubfolder( listColumn[0] );
        const optional<ShaderStage> stage        = Internal::findStage( listColumn[1] );
        const bool                  bKnownTarget = format.has_value() && stage.has_value();
        if ( bKnownTarget == false || listColumn[2].empty() )
            return unexpected( Error{ Error::Type::InvalidArgument, "a shader request line has an unknown format, an unknown stage or no source", line } );
        expected<ShaderCompileDesc> desc{ std::in_place };
        desc->_targetFormat = *format;
        desc->_stage        = *stage;
        desc->_source       = ShaderSourceID{ listColumn[2] };
        desc->_entryPoint   = string( listColumn[3] );
        ShaderMacroDefine::appendParsed( listColumn, desc->_listDefine, Internal::kFixedFieldCount );
        return desc;
    }

    bool ShaderRequestLog::add( const ShaderCompileDesc& desc, uint64 dependencyKey )
    {
        const auto [iter, bNew] = _mapLine.try_emplace( makeLine( desc ) );
        iter->second.clear();
        iter->second.push_back( dependencyKey );
        return bNew;
    }

    string ShaderRequestLog::makeAppendText( const ShaderCompileDesc& desc, uint64 dependencyKey )
    {
        ShaderRequestLog single;
        (void)single.add( desc, dependencyKey ); // 빈 기록이라 늘 새 요청이다
        return single.makeText();
    }

    string ShaderRequestLog::makeText() const
    {
        using Internal = ShaderRequestLogInternal;
        string text{ kHeaderLine };
        text += '\n';
        for ( const auto& entry : _mapLine )
        {
            for ( const uint64 dependencyKey : entry.second )
            {
                text += entry.first;
                text += Internal::kDependencyMark;
                HexUtil::appendUint64( text, dependencyKey );
                text += '\n';
            }
        }
        return text;
    }

    expected<void> ShaderRequestLog::mergeText( string_view text )
    {
        using Internal = ShaderRequestLogInternal;
        vector<string> listLine;
        vector<uint64> listDependencyKey;
        bool           bHeaderSeen = false;
        expected<void> parsed      = {};
        StringUtil::forEachLine( text, [&]( string_view line )
        {
            if ( line == string_view( kHeaderLine ) )
            {
                bHeaderSeen = true; // 덧붙일 때마다 다시 나온다(`makeAppendText`)
                return true;
            }
            if ( bHeaderSeen == false )
            {
                bHeaderSeen = true;
                parsed      = unexpected( Error{ Error::Type::InvalidArgument, "a shader request log starts with its header line", line } );
                return false;
            }
            if ( line.empty() )
                return true;
            uint64            dependencyKey = 0;
            const size_t      mark          = line.rfind( Internal::kDependencyMark );
            const string_view keyHex        = mark == string_view::npos ? string_view{} : line.substr( mark + Internal::kDependencyMark.size() );
            if ( Hash::tryParseText( keyHex, dependencyKey ) == false )
            {
                parsed = unexpected( Error{ Error::Type::InvalidArgument, "a shader request line ends with \\t#<dependency key hex16>", line } );
                return false;
            }
            const expected<ShaderCompileDesc> desc = parseLine( line.substr( 0, mark ) );
            if ( desc.has_value() == false )
            {
                parsed = unexpected( desc.error() );
                return false;
            }
            listLine.push_back( makeLine( *desc ) ); // 읽은 줄을 다시 적어 같은 요청은 같은 키가 된다
            listDependencyKey.push_back( dependencyKey );
            return true;
        } );
        if ( parsed.has_value() && bHeaderSeen == false )
            parsed = unexpected( Error{ Error::Type::InvalidArgument, "a shader request log is empty (no header line)" } );
        if ( parsed.has_value() == false )
            return parsed;
        for ( size_t index = 0; index < listLine.size(); ++index )
        {
            VectorUtil::addUnique( _mapLine[std::move( listLine[index] )], listDependencyKey[index] );
        }
        return {};
    }

    vector<ShaderCompileDesc> ShaderRequestLog::collectDescs() const
    {
        vector<ShaderCompileDesc> listDesc;
        listDesc.reserve( _mapLine.size() );
        for ( const auto& entry : _mapLine )
        {
            listDesc.push_back( *parseLine( entry.first ) ); // 이 기록이 적은 줄이라 늘 읽힌다
        }
        return listDesc;
    }

    AbsolutePath ShaderRequestLog::getFolderPath()
    {
        return ProcessRoots::get()._cache.join( "ShaderRequests" );
    }

    expected<ShaderRequestLog> ShaderRequestLog::readFolder( const AbsolutePath& folder, vector<AbsolutePath>* pOutListFile )
    {
        ShaderRequestLog requestLog;
        if ( FileUtil::isFolder( folder ) == false )
            return requestLog; // 기록한 실행이 아직 없다
        vector<AbsolutePath>  listLocalFile;
        vector<AbsolutePath>& listFile = pOutListFile != nullptr ? *pOutListFile : listLocalFile;
        if ( FileUtil::collectFiles( folder, kFileExtension, listFile, ScanDepth::TopOnly ) == false )
            return unexpected( Error{ Error::Type::ExternalFailure, "could not list the shader request logs", folder.str() } );
        for ( const AbsolutePath& path : listFile )
        {
            string text;
            if ( FileUtil::readTextFile( path, text ).has_value() == false )
                return unexpected( Error{ Error::Type::ExternalFailure, "could not read a shader request log", path.str() } );
            expected<void> merged = requestLog.mergeText( text );
            if ( merged.has_value() == false )
                return unexpected( merged.error().prependDetail( ": " ).prependDetail( path.str() ) );
        }
        return requestLog;
    }

    void ShaderRequestLog::removeMissingSources( vector<ShaderCompileDesc>& inoutList, const ShaderSourceResolver& resolver, vector<string>& outListMissing )
    {
        vector<ShaderCompileDesc> listPresent;
        listPresent.reserve( inoutList.size() );
        set<string> uniqueMissing;
        for ( ShaderCompileDesc& desc : inoutList )
        {
            if ( resolver.resolve( desc._source ).has_value() )
                listPresent.push_back( std::move( desc ) );
            else
                uniqueMissing.insert( desc._source.str() );
        }
        inoutList = std::move( listPresent );
        outListMissing.assign( uniqueMissing.begin(), uniqueMissing.end() );
    }

    bool ShaderRequestLog::isStale( const ShaderCompileDesc& desc, uint64 currentDependencyKey ) const
    {
        const auto it = _mapLine.find( makeLine( desc ) );
        if ( it == _mapLine.end() || currentDependencyKey == 0 )
            return false;
        return VectorUtil::contains( it->second, currentDependencyKey ) == false;
    }

    void ShaderRequestLog::appendOtherBackends( vector<ShaderCompileDesc>& inoutList ) const
    {
        set<string>  uniqueLine;
        const size_t recordedCount = inoutList.size();
        for ( size_t index = 0; index < recordedCount; ++index )
        {
            for ( const RHIBackend backend : RHIAvailability::getScenarioBackends() )
            {
                ShaderCompileDesc desc = inoutList[index];
                desc._targetFormat     = backend;
                string     line        = makeLine( desc );
                const bool bNewLine    = ContainerUtil::contains( _mapLine, line ) == false && uniqueLine.insert( std::move( line ) ).second;
                if ( bNewLine )
                    inoutList.push_back( std::move( desc ) );
            }
        }
    }

    ShaderWarmSummary ShaderRequestLog::compileAll( const ShaderCompileKey& key, const ShaderEnginePolicy& enginePolicy, ShaderRequestLog& outKept ) const
    {
        using Internal = ShaderRequestLogInternal;
        ShaderWarmSummary summary{};
        summary._requestCount                         = static_cast<uint32>( _mapLine.size() );
        const optional<ShaderSourceResolver> resolver = ShaderSourceResolver::make( engine::EngineScopeUtil::getSubsystem<AssetPaths>() );
        if ( resolver.has_value() == false )
        {
            summary._failedCount = summary._requestCount; // 해석기가 까닭을 남겼다
            return summary;
        }
        vector<ShaderCompileDesc> listDesc = collectDescs();
        vector<string>            listMissing;
        removeMissingSources( listDesc, *resolver, listMissing );
        for ( const string& source : listMissing )
        {
            SW_LOG_WARNING_ID( "ShaderRequestLog.SourceGone", "A recorded shader request names a source that is gone now - skipped: '%#'", source );
        }
        const size_t recordedCount  = listDesc.size();
        summary._missingSourceCount = summary._requestCount - static_cast<uint32>( recordedCount );
        appendOtherBackends( listDesc );
        for ( ShaderCompileDesc& desc : listDesc )
        {
            desc._enginePolicy = enginePolicy;
        }

        const vector<Internal::WarmResult> listWarmResult =
            ShaderCompiler::compileBatch( key, listDesc, ShaderRecordScope::Request, SW_DELEGATE_FUNCTION( ShaderCompileTransform<Internal::WarmResult>, &Internal::makeWarmResult ) );
        for ( size_t index = 0; index < listWarmResult.size(); ++index )
        {
            const ShaderCompileDesc& desc      = listDesc[index];
            const bool               bRecorded = index < recordedCount;
            if ( listWarmResult[index]._bFailed == 0 )
            {
                ++summary._bakedCount;
                if ( bRecorded )
                    (void)outKept.add( desc, listWarmResult[index]._dependencyKey ); // 빈 기록에 더하므로 늘 새 요청이다
                continue;
            }
            const string_view formatName = ShaderCooker::getSubfolderForFormat( desc._targetFormat );
            if ( bRecorded == false )
            {
                // 그 백엔드가 실제로 쓰는 요청이면 실행이 굽지 않은 셰이더 오류로 적고, 다음 굽기에서는 기록된 요청으로 진다.
                ++summary._otherBackendFailedCount;
                SW_LOG_WARNING_ID( "ShaderRequestLog.OtherBackendFailed", "A shader request recorded on another backend does not compile here - skipped: '%#' %# (%#)", desc._source.str(), desc._entryPoint, formatName );
                continue;
            }
            if ( isStale( desc, listWarmResult[index]._dependencyKey ) )
            {
                ++summary._staleCount;
                SW_LOG_WARNING_ID( "ShaderRequestLog.SourceChanged", "A recorded shader request no longer compiles and its source or includes changed after the record - skipped as stale: '%#' %# (%#)",
                                   desc._source.str(), desc._entryPoint, formatName );
                continue;
            }
            ++summary._failedCount;
            SW_LOG_ERROR_ID( "ShaderRequestLog.RequestFailed", "A recorded shader request fails on a source and includes unchanged since the record: '%#' %# (%#)", desc._source.str(), desc._entryPoint,
                             formatName );
        }
        return summary;
    }

    bool ShaderRequestLog::warmFromFolder( const ShaderCompileKey& key, const AbsolutePath& folder )
    {
        using Internal = ShaderRequestLogInternal;
        vector<AbsolutePath>             listFile;
        const expected<ShaderRequestLog> requestLog = readFolder( folder, &listFile );
        if ( requestLog.has_value() == false )
        {
            SW_LOG_ERROR_ID( "ShaderRequestLog.ReadFailed", "%#", requestLog.error() );
            return false;
        }
        if ( requestLog->size() == 0 )
        {
            SW_LOG_INFO_ID( "ShaderRequestLog.NothingToWarm", "No shader request log under '%#' yet - nothing to warm", folder.str() );
            return true;
        }
        ShaderRequestLog        kept;
        const ShaderWarmSummary summary = requestLog->compileAll( key, ShaderEnginePolicy::capture(), kept );
        SW_LOG_INFO_ID( "ShaderRequestLog.Warmed", "Shader warm-up from '%#': %# request(s), %# baked for every backend, %# skipped (source gone), %# stale (source or include changed), %# not for another backend, %# failed",
                        folder.str(), summary._requestCount, summary._bakedCount, summary._missingSourceCount, summary._staleCount, summary._otherBackendFailedCount, summary._failedCount );
        if ( summary._failedCount != 0 )
            return false; // 기록을 그대로 둔다 — 고친 뒤 다시 굽는다

        // shortcut: 실행이 더는 부르지 않는 요청도 컴파일되는 동안 남는다, 데우기가 1 분을 넘으면 실행이 부른 요청의 날짜를 적어 오래된 것을 뺀다.
        const AbsolutePath keptPath = folder.join( Internal::kKeptFileName );
        if ( FileUtil::writeFile( keptPath, kept.makeText() ).has_value() == false )
        {
            SW_LOG_ERROR_ID( "ShaderRequestLog.WriteFailed", "Could not write the merged shader request log '%#'", keptPath.str() );
            return false;
        }
        for ( const AbsolutePath& path : listFile )
        {
            // 읽은 파일만 지운다. 굽는 동안 다른 실행이 쓴 기록은 다음 굽기가 읽는다.
            if ( path != keptPath && FileUtil::removeFile( path ).has_value() == false )
                SW_LOG_WARNING_ID( "ShaderRequestLog.NotRemoved", "Could not remove the merged shader request log '%#' - the next bake reads it again", path.str() );
        }
        return true;
    }

    ShaderRequestRecorder::ShaderRequestRecorder()
        : _mutex{}
        , _folder{}
        , _path{}
        , _requestLog{}
    {
    }

    void ShaderRequestRecorder::start( const AbsolutePath& folder )
    {
        scoped_lock<mutex> lock{ _mutex };
        _folder = folder;
    }

    void ShaderRequestRecorder::record( const ShaderCompileDesc& desc, uint64 dependencyKey )
    {
        // 작업 도메인의 소스는 이 실행과 함께 사라져 다음 굽기가 풀지 못한다.
        if ( AssetPaths::isScratchAssetID( desc._source.str() ) )
            return;
        ScopedDeferredLog  deferredLog; // 잠금 안의 파일 쓰기가 남기는 줄은 잠금을 놓은 뒤 나간다
        scoped_lock<mutex> lock{ _mutex };
        if ( _folder.empty() || _requestLog.add( desc, dependencyKey ) == false )
            return;
        // 실행마다 새 파일이다. 여러 백엔드가 함께 돌고, 굽기가 읽은 파일만 지운다.
        if ( _path.empty() )
            _path = FileUtil::reserveUniquePath( _folder.join( to_string( Process::getCurrentProcessID() ) ), ShaderRequestLog::kFileExtension, FileEntryType::File );
        if ( FileUtil::writeFile( _path, ShaderRequestLog::makeAppendText( desc, dependencyKey ), FileUtil::WriteParams{ FileUtil::WriteParams::Mode::Append } ).has_value() == false )
            SW_LOG_WARNING_ID( "ShaderRequestRecorder.NotWritten", "Could not write the shader request log '%#' - the next bake does not cover this run", _path.str() );
    }
} // namespace sw
