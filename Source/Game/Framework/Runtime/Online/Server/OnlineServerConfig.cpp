#include "pch.h"

#include "Game/Framework/Runtime/Online/Server/OnlineServerConfig.h"

#include "Core/Base/Constants.h"
#include "Core/File/FileUtil.h"
#include "Core/File/ProcessRoots.h"
#include "Core/String/StringUtil.h"
#include "Core/String/fixed_string.h"

#include "Engine/System/Config/ConfigSubsystem.h"

#include "Game/Framework/Runtime/Online/Store/Server/ServiceTTLRule.h"

#include "sw/config/ScriptReadMembers/OnlineServerConfig.gen.h" // 스크립트가 쓰는 멤버 이름을 바꾸면 여기서 컴파일이 멈춘다

#include "Foundation/Reflection/TypeInfo.h"

namespace sw
{
    namespace
    {
        struct OnlineServerConfigInternal
        {
            static constexpr string_view kJSONExtension   = ".json";
            static constexpr string_view kOnlineExtension = ".online.json";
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
        formatTruncated( label, "kit '%#' settings", _name );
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
        return path.toString();
    }

    ReadResult OnlineServerConfig::readFile( OnlineServerConfig& outConfig, const DiskPath& path )
    {
        return ConfigSubsystem::readConfigFile( outConfig, path );
    }
} // namespace sw
