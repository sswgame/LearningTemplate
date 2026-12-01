#include "pch.h"

#include "GameFramework/Runtime/Online/Server/OnlineServerConfig.h"

#include "Core/File/FileUtil.h"
#include "Core/File/ProcessRoots.h"
#include "Core/Foundation/Constants.h"
#include "Core/Log/Logger.h"
#include "Core/String/StringUtil.h"

#include "Engine/Config/ConfigSubsystem.h"
#include "Engine/Config/PlatformConfigOverride.h"
#include "Engine/Reflection/TypeInfo.h"
#include "Engine/Serialization/JSON/JSONDocument.h"

#include "GameFramework/Runtime/Online/Store/Server/ServiceTTLRule.h"

namespace sw
{
    namespace
    {
        struct OnlineServerConfigInternal
        {
            static constexpr string_view kJSONExtension   = ".json";
            static constexpr string_view kOnlineExtension = ".online.json";
            static constexpr string_view kBaseKey         = "_base";
        };
    } // namespace
} // namespace sw

namespace sw
{
    Duration ServiceTTLConfig::getExpireAfter() const
    {
        return Duration::fromSeconds( static_cast<int64>( _expireAfterDays ) * constant::time::kSecondsPerDay );
    }

    void ServiceTTLConfig::applySweepLimits( ServiceTTLRule& inoutRule ) const
    {
        inoutRule._maxScanPerSweep   = _maxScanPerSweep;
        inoutRule._maxDeletePerSweep = _maxDeletePerSweep;
    }

    expected<void> OnlineServerKitEntry::readSettingsInto( void* pSettings, const TypeInfo& typeInfo ) const
    {
        fixed_string<constant::buffer::kMax256> label;
        formatstring( label.data(), label.capacity(), "kit '%#' settings", _name );
        if ( ConfigSubsystem::readConfigJSON( pSettings, typeInfo, _settings.empty() ? string_view( "{}" ) : string_view( _settings ), label.c_str() ) )
            return {};
        return unexpected( Error{ ErrorKind::InvalidArgument, "the kit settings are invalid (see the errors above)", _name } );
    }

    expected<optional<AbsolutePath>> OnlineServerKitEntry::resolveFile( const string& text, const utf8* pFieldName ) const
    {
        if ( text.empty() )
            return optional<AbsolutePath>{};
        optional<AbsolutePath> path = AbsolutePath::tryResolve( text, ProcessRoots::get()._project );
        if ( path.has_value() )
            return path;
        Error error{ ErrorKind::InvalidArgument, "a kit setting must be a file path (absolute or relative to the project root)", pFieldName };
        error.appendDetail( " = '" ).appendDetail( text ).appendDetail( "'" );
        return unexpected( error );
    }

    string OnlineServerConfig::makeConfigPath( string_view serverConfigPath )
    {
        string_view stem = serverConfigPath;
        if ( StringUtil::endsWith( stem, OnlineServerConfigInternal::kJSONExtension ) )
            stem = stem.substr( 0, stem.size() - OnlineServerConfigInternal::kJSONExtension.size() );
        StringBuilder<constant::buffer::kMax256> path;
        path.appendFormat( "%#%#", stem, OnlineServerConfigInternal::kOnlineExtension );
        return string( path.view() );
    }

    ReadResult OnlineServerConfig::readFile( OnlineServerConfig& outConfig, const DiskPath& path )
    {
        string           text;
        const ReadResult read = FileUtil::readOptionalTextFile( path, text );
        if ( read != ReadResult::Read )
            return read; // 없으면 Missing, 틀리면 Invalid(이유는 읽기가 오류로 남겼다)
        return readText( outConfig, text, path.c_str() );
    }

    ReadResult OnlineServerConfig::readText( OnlineServerConfig& outConfig, string_view jsonText, const utf8* pSourceLabel )
    {
        JSONDocument document;
        if ( document.parse( jsonText, pSourceLabel ) == false || document.getRoot().isObject() == false )
        {
            SW_LOG_ERROR_ID( "OnlineServerConfig.NotObject", "Online config %#: not a JSON object", pSourceLabel );
            return ReadResult::Invalid;
        }
        const JSONValue baseValue = document.getRoot().get( OnlineServerConfigInternal::kBaseKey );
        if ( baseValue.isValid() == false )
            return ConfigSubsystem::readConfigJSON( outConfig, jsonText, pSourceLabel ) ? ReadResult::Read : ReadResult::Invalid;
        if ( baseValue.isString() == false || baseValue.asString().empty() )
        {
            SW_LOG_ERROR_ID( "OnlineServerConfig.BaseNotPath", "Online config %#: _base must be a file path", pSourceLabel );
            return ReadResult::Invalid;
        }
        const AbsolutePath basePath = ConfigSubsystem::resolveConfigPath( baseValue.asString() );
        string             baseText;
        if ( FileUtil::readOptionalTextFile( basePath, baseText ) != ReadResult::Read )
        {
            SW_LOG_ERROR_ID( "OnlineServerConfig.BaseMissing", "Online config %#: the _base file '%#' could not be read", pSourceLabel, basePath.c_str() );
            return ReadResult::Invalid;
        }
        // 바탕은 한 층이다. 사슬을 허락하면 어느 파일이 값을 정했는지 따라가기 어렵고 순환도 따로 막아야 한다.
        JSONDocument baseDocument;
        if ( baseDocument.parse( baseText, basePath.c_str() ) == false || baseDocument.getRoot().has( OnlineServerConfigInternal::kBaseKey ) )
        {
            SW_LOG_ERROR_ID( "OnlineServerConfig.BaseChained", "Online config %#: the _base file '%#' is not JSON or has its own _base (one layer only)", pSourceLabel, basePath.c_str() );
            return ReadResult::Invalid;
        }
        string merged;
        if ( PlatformConfigOverride::apply( baseText, jsonText, pSourceLabel, merged ) == false )
            return ReadResult::Invalid;
        return ConfigSubsystem::readConfigJSON( outConfig, merged, pSourceLabel ) ? ReadResult::Read : ReadResult::Invalid;
    }
} // namespace sw
