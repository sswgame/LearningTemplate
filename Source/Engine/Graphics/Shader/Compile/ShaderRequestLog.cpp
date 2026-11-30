#include "pch.h"

#include "Engine/Graphics/Shader/Compile/ShaderRequestLog.h"

#include "Core/Container/set.h"
#include "Core/File/FileUtil.h"
#include "Core/Log/Logger.h"
#include "Core/String/StringBuilder.h"
#include "Core/String/StringUtil.h"

#include "Engine/Content/AssetPaths.h"
#include "Engine/Foundation/EngineParallel.h"
#include "Engine/Foundation/EngineSubsystems.h"
#include "Engine/Graphics/Shader/Compile/ShaderCooker.h"
#include "Engine/Graphics/Shader/Compile/ShaderSourceResolver.h"

namespace sw
{
    namespace
    {
        struct ShaderRequestLogInternal
        {
            /** @brief 줄의 칸 구분자입니다. 에셋 경로 · 진입점 · define 에 탭은 없다. */
            static constexpr char kFieldSeparator = '\t';
            /** @brief define 앞의 고정 칸 수(형식 · 스테이지 · 소스 · 진입점)입니다. */
            static constexpr size_t kFixedFieldCount = 4;

            /** @brief 형식 폴더 이름(`dx12` …)의 형식입니다. 모르면 빈 값입니다. */
            static optional<ShaderTargetFormat> findFormat( string_view folder )
            {
                for ( uint32 index = 0; index < static_cast<uint32>( ShaderTargetFormat::Count ); ++index )
                {
                    const ShaderTargetFormat format = static_cast<ShaderTargetFormat>( index );
                    if ( ShaderCooker::getSubfolderForFormat( format ) == folder )
                        return format;
                }
                return nullopt;
            }

            /** @brief 스테이지 태그(`vs` …)의 스테이지입니다. 모르면 빈 값입니다. */
            static optional<ShaderStage> findStage( string_view tag )
            {
                for ( uint32 index = 0; index < static_cast<uint32>( ShaderStage::Count ); ++index )
                {
                    const ShaderStage stage = static_cast<ShaderStage>( index );
                    if ( string_view( ShaderStageInfo::find( stage )._pTag ) == tag )
                        return stage;
                }
                return nullopt;
            }

            /** @brief 묶음 컴파일 결과 하나가 졌으면 1 입니다 — 데우기는 바이트코드를 쥐지 않고 진 수만 센다(워커에서 불린다). */
            static uint8 isFailed( uint32 /*requestIndex*/, const ShaderCompileResult& result ) { return result._bSuccess ? 0 : 1; }
        };
    } // namespace
} // namespace sw

namespace sw
{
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
            line.append( Internal::kFieldSeparator ).append( define._name ).append( '=' ).append( define._value );
        }
        return string( line.view() );
    }

    expected<ShaderCompileDesc> ShaderRequestLog::parseLine( string_view line )
    {
        using Internal                       = ShaderRequestLogInternal;
        const vector<string_view> listField  = StringUtil::split( line, string_view( &Internal::kFieldSeparator, 1 ) );
        const bool                bWellSized = listField.size() >= Internal::kFixedFieldCount;
        if ( bWellSized == false )
            return unexpected( Error{ ErrorKind::InvalidArgument, "a shader request line needs <format>\\t<stage>\\t<source>\\t<entry>[\\t<define>...]", line } );
        const optional<ShaderTargetFormat> format = Internal::findFormat( listField[0] );
        const optional<ShaderStage>        stage  = Internal::findStage( listField[1] );
        if ( format.has_value() == false || stage.has_value() == false || listField[2].empty() )
            return unexpected( Error{ ErrorKind::InvalidArgument, "a shader request line has an unknown format, an unknown stage or no source", line } );
        ShaderCompileDesc desc{};
        desc._targetFormat = *format;
        desc._stage        = *stage;
        desc._source       = ShaderSourceID{ listField[2] };
        desc._entryPoint   = string( listField[3] );
        for ( size_t index = Internal::kFixedFieldCount; index < listField.size(); ++index )
        {
            desc._listDefine.push_back( ShaderMacroDefine::parse( listField[index] ) );
        }
        return desc;
    }

    bool ShaderRequestLog::add( const ShaderCompileDesc& desc )
    {
        return _mapLine.try_emplace( makeLine( desc ), int64{ 0 } ).second;
    }

    string ShaderRequestLog::makeText() const
    {
        string text{ kHeaderLine };
        text += '\n';
        for ( const auto& entry : _mapLine )
        {
            text += entry.first;
            text += '\n';
        }
        return text;
    }

    expected<void> ShaderRequestLog::mergeText( string_view text, int64 recordTicks )
    {
        vector<string> listLine;
        bool           bHeaderSeen = false;
        expected<void> parsed      = {};
        StringUtil::forEachLine( text, [&]( string_view line )
        {
            if ( bHeaderSeen == false )
            {
                bHeaderSeen = true;
                if ( line != string_view( kHeaderLine ) )
                    parsed = unexpected( Error{ ErrorKind::InvalidArgument, "a shader request log starts with its header line", line } );
                return parsed.has_value();
            }
            if ( line.empty() )
                return true;
            const expected<ShaderCompileDesc> desc = parseLine( line );
            if ( desc.has_value() == false )
            {
                parsed = unexpected( desc.error() );
                return false;
            }
            listLine.push_back( makeLine( *desc ) ); // 읽은 줄을 다시 적어 같은 요청은 같은 키가 된다
            return true;
        } );
        if ( parsed.has_value() && bHeaderSeen == false )
            parsed = unexpected( Error{ ErrorKind::InvalidArgument, "a shader request log is empty (no header line)" } );
        if ( parsed.has_value() == false )
            return parsed;
        for ( string& line : listLine )
        {
            int64& lineTicks = _mapLine[std::move( line )];
            if ( recordTicks > lineTicks )
                lineTicks = recordTicks; // 늦은 기록 하나라도 지금 소스로 성공했으면 그 요청은 낡지 않았다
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

    expected<ShaderRequestLog> ShaderRequestLog::readFolder( const AbsolutePath& folder )
    {
        ShaderRequestLog requestLog;
        if ( FileUtil::isDirectory( folder ) == false )
            return requestLog; // 기록한 실행이 아직 없다
        vector<AbsolutePath> listFile;
        if ( FileUtil::collectFiles( folder, kFileExtension, listFile, ScanDepth::TopOnly ) == false )
            return unexpected( Error{ ErrorKind::ExternalFailure, "could not list the shader request logs", folder.str() } );
        for ( const AbsolutePath& path : listFile )
        {
            string text;
            if ( FileUtil::readTextFile( path, text ).has_value() == false )
                return unexpected( Error{ ErrorKind::ExternalFailure, "could not read a shader request log", path.str() } );
            FileStat logStat{};
            if ( FileUtil::getFileStat( path, logStat ) == false )
                return unexpected( Error{ ErrorKind::ExternalFailure, "could not read the write time of a shader request log", path.str() } );
            expected<void> merged = requestLog.mergeText( text, static_cast<int64>( logStat._writeTime ) );
            if ( merged.has_value() == false )
                return unexpected( merged.error().prependDetail( ": " ).prependDetail( path.str() ) );
        }
        return requestLog;
    }

    void ShaderRequestLog::removeMissingSources( vector<ShaderCompileDesc>& inoutList, const ShaderSourceResolver& resolver, vector<string>& outListMissing )
    {
        vector<ShaderCompileDesc> listPresent;
        listPresent.reserve( inoutList.size() );
        set<string> setMissing;
        for ( ShaderCompileDesc& desc : inoutList )
        {
            if ( resolver.resolve( desc._source ).has_value() )
                listPresent.push_back( std::move( desc ) );
            else
                setMissing.insert( desc._source.str() );
        }
        inoutList = std::move( listPresent );
        outListMissing.assign( setMissing.begin(), setMissing.end() );
    }

    bool ShaderRequestLog::wasSourceChangedSinceRecord( const ShaderCompileDesc& desc, const ShaderSourceResolver& resolver ) const
    {
        const auto it = _mapLine.find( makeLine( desc ) );
        if ( it == _mapLine.end() || it->second == 0 )
            return false;
        const expected<ShaderCompileInput> input = resolver.resolve( desc._source );
        FileStat                           sourceStat{};
        if ( input.has_value() == false || FileUtil::getFileStat( input->_source, sourceStat ) == false )
            return false;
        return static_cast<int64>( sourceStat._writeTime ) > it->second;
    }

    ShaderWarmSummary ShaderRequestLog::compileAll( const ShaderEnginePolicy& enginePolicy ) const
    {
        using Internal = ShaderRequestLogInternal;
        ShaderWarmSummary summary{};
        summary._requestCount                         = static_cast<uint32>( _mapLine.size() );
        const optional<ShaderSourceResolver> resolver = ShaderSourceResolver::make( engine::getSubsystem<AssetPaths>() );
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
        summary._missingSourceCount = summary._requestCount - static_cast<uint32>( listDesc.size() );
        for ( ShaderCompileDesc& desc : listDesc )
        {
            desc._enginePolicy = enginePolicy;
        }

        const vector<uint8> listFailed = ShaderCompiler::compileBatch( listDesc, ShaderRecordScope::Request, SW_DELEGATE_FUNCTION( ShaderCompileTransform<uint8>, &Internal::isFailed ) );
        for ( size_t index = 0; index < listFailed.size(); ++index )
        {
            if ( listFailed[index] == 0 )
                continue;
            const ShaderCompileDesc& desc       = listDesc[index];
            const string_view        formatName = ShaderCooker::getSubfolderForFormat( desc._targetFormat );
            if ( wasSourceChangedSinceRecord( desc, *resolver ) )
            {
                ++summary._staleCount;
                SW_LOG_WARNING_ID( "ShaderRequestLog.SourceChanged", "A recorded shader request no longer compiles and its source changed after the record - skipped as stale: '%#' %# (%#)",
                                   desc._source.str(), desc._entryPoint, formatName );
                continue;
            }
            ++summary._failedCount;
            SW_LOG_ERROR_ID( "ShaderRequestLog.RequestFailed", "A recorded shader request fails on a source unchanged since the record: '%#' %# (%#)", desc._source.str(), desc._entryPoint,
                             formatName );
        }
        return summary;
    }

    bool ShaderRequestLog::warmFromFolder( const AbsolutePath& folder )
    {
        const expected<ShaderRequestLog> requestLog = readFolder( folder );
        if ( requestLog.has_value() == false )
        {
            SW_LOG_ERROR_ID( "ShaderRequestLog.ReadFailed", "%#: %#", requestLog.error().message(), requestLog.error().detail() );
            return false;
        }
        if ( requestLog->size() == 0 )
        {
            SW_LOG_INFO_ID( "ShaderRequestLog.NothingToWarm", "No shader request log under '%#' yet - nothing to warm", folder.str() );
            return true;
        }
        const ShaderWarmSummary summary = requestLog->compileAll( ShaderEnginePolicy::capture() );
        SW_LOG_INFO_ID( "ShaderRequestLog.Warmed", "Shader warm-up from '%#': %# request(s), %# skipped (source gone), %# stale (source changed), %# failed", folder.str(), summary._requestCount,
                        summary._missingSourceCount, summary._staleCount, summary._failedCount );
        return summary._failedCount == 0;
    }
} // namespace sw
