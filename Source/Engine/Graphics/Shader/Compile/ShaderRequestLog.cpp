#include "pch.h"

#include "Engine/Graphics/Shader/Compile/ShaderRequestLog.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Container/set.h"
#include "Core/Encoding/HexUtil.h"
#include "Core/File/FileUtil.h"
#include "Core/Foundation/CharUtil.h"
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

            /** @brief 파일 줄에서 요청 줄과 의존 키 사이의 표지입니다. define 이름은 `#` 로 시작하지 않는다. */
            static constexpr string_view kDependencyMark = "\t#";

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

    bool ShaderRequestLog::add( const ShaderCompileDesc& desc, uint64 dependencyKey )
    {
        const auto [iter, bNew] = _mapLine.try_emplace( makeLine( desc ) );
        iter->second.clear();
        iter->second.push_back( dependencyKey );
        return bNew;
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
        bool           bLegacy     = false;
        expected<void> parsed      = {};
        StringUtil::forEachLine( text, [&]( string_view line )
        {
            if ( bHeaderSeen == false )
            {
                bHeaderSeen = true;
                bLegacy     = line == string_view( kLegacyHeaderLine );
                if ( line != string_view( kHeaderLine ) && bLegacy == false )
                    parsed = unexpected( Error{ ErrorKind::InvalidArgument, "a shader request log starts with its header line", line } );
                return parsed.has_value();
            }
            if ( line.empty() )
                return true;
            string_view requestLine   = line;
            uint64      dependencyKey = 0; // 옛 형식은 의존 키를 모른다 — 진 컴파일은 낡은 요청이다
            if ( bLegacy == false )
            {
                const size_t      mark   = line.rfind( Internal::kDependencyMark );
                const string_view keyHex = mark == string_view::npos ? string_view{} : line.substr( mark + Internal::kDependencyMark.size() );
                if ( keyHex.size() != CharUtil::kMaxHexDigitCount || CharUtil::tryParseHexFixed( keyHex, dependencyKey ) == false )
                {
                    parsed = unexpected( Error{ ErrorKind::InvalidArgument, "a shader request line ends with \\t#<dependency key hex16>", line } );
                    return false;
                }
                requestLine = line.substr( 0, mark );
            }
            const expected<ShaderCompileDesc> desc = parseLine( requestLine );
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
            parsed = unexpected( Error{ ErrorKind::InvalidArgument, "a shader request log is empty (no header line)" } );
        if ( parsed.has_value() == false )
            return parsed;
        for ( size_t index = 0; index < listLine.size(); ++index )
        {
            vector<uint64>& listKey = _mapLine[std::move( listLine[index] )];
            if ( VectorUtil::contains( listKey, listDependencyKey[index] ) == false )
                listKey.push_back( listDependencyKey[index] );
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

    bool ShaderRequestLog::isStale( const ShaderCompileDesc& desc, uint64 currentDependencyKey ) const
    {
        const auto it = _mapLine.find( makeLine( desc ) );
        if ( it == _mapLine.end() || currentDependencyKey == 0 )
            return false;
        return VectorUtil::contains( it->second, currentDependencyKey ) == false;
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

        const vector<Internal::WarmResult> listWarmResult =
            ShaderCompiler::compileBatch( listDesc, ShaderRecordScope::Request, SW_DELEGATE_FUNCTION( ShaderCompileTransform<Internal::WarmResult>, &Internal::makeWarmResult ) );
        for ( size_t index = 0; index < listWarmResult.size(); ++index )
        {
            if ( listWarmResult[index]._bFailed == 0 )
                continue;
            const ShaderCompileDesc& desc       = listDesc[index];
            const string_view        formatName = ShaderCooker::getSubfolderForFormat( desc._targetFormat );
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
        SW_LOG_INFO_ID( "ShaderRequestLog.Warmed", "Shader warm-up from '%#': %# request(s), %# skipped (source gone), %# stale (source or include changed), %# failed", folder.str(), summary._requestCount,
                        summary._missingSourceCount, summary._staleCount, summary._failedCount );
        return summary._failedCount == 0;
    }
} // namespace sw
