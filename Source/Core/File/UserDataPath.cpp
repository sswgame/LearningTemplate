#include "pch.h"

#include "Core/File/UserDataPath.h"

#include "Core/File/FileUtil.h"
#include "Core/Log/Logger.h"
#include "Core/Process/Process.h"
#include "Core/String/StringUtil.h"

#if defined( SW_PLATFORM_LINUX ) || defined( SW_PLATFORM_ANDROID ) || defined( SW_PLATFORM_WEB )
    #include "Core/Base/PlatformOSHeaders.h"
#endif

namespace sw
{
    namespace
    {
        struct UserDataPathInternal
        {
            static string makeFolderName( string_view gameName ) { return gameName.empty() ? string( "default" ) : StringUtil::toLower( gameName ); }

            /**
             * @brief 환경 변수 @p pName 의 값이 절대 경로면 그 경로, 없거나 상대면 빈 값입니다. 읽은 글은 @p outText 에 남는다.
             * @details 로그를 남기지 않는다(`FileUtil::toDiskPath` 는 상대 경로에 `File.RelativePath` 를 남긴다). `ProcessRoots::get` 이 로그보다 먼저 이 길을 불러,
             *          로그가 다시 `ProcessRoots::get` 을 부르면 재진입이 된다.
             */
            static optional<AbsolutePath> tryReadAbsoluteEnvironment( const utf8* pName, string& outText )
            {
                outText.clear();
                if ( Process::tryReadEnvironmentNonEmpty( pName, outText ) == false )
                    return nullopt;
                return AbsolutePath::tryMake( outText );
            }

            /** @brief `UserDataPath::findEnvironmentFolder` 아래 `<vendor>/<game>` 입니다. 모르면 빈 경로. */
            static AbsolutePath makeUnderEnvironment( const utf8* pRootEnvironment, const utf8* pHomeRelative, const utf8* pVendor, string_view gameName )
            {
                const AbsolutePath root = UserDataPath::findEnvironmentFolder( pRootEnvironment, pHomeRelative );
                return root.empty() ? AbsolutePath{} : root.join( pVendor ).join( makeFolderName( gameName ) );
            }

            /** @brief OS 규칙의 사용자 폴더입니다. 리눅스는 @p pLinuxEnvironment(없으면 `$HOME/<pLinuxHomeRelative>`) 아래, Windows 는 데이터 · 설정 모두 `LOCALAPPDATA` 아래다. */
            static AbsolutePath findPlatformFolder( const utf8* pLinuxEnvironment, const utf8* pLinuxHomeRelative, string_view gameName )
            {
#if defined( SW_PLATFORM_WINDOWS )
                (void)pLinuxEnvironment;
                (void)pLinuxHomeRelative;
                return makeUnderEnvironment( "LOCALAPPDATA", nullptr, "SWEngine", gameName );
#elif defined( SW_PLATFORM_LINUX )
                return makeUnderEnvironment( pLinuxEnvironment, pLinuxHomeRelative, "swengine", gameName );
#elif defined( SW_PLATFORM_ANDROID ) || defined( SW_PLATFORM_WEB )
                // 샌드박스 플랫폼은 사용자 폴더 규칙이 없다 — 플랫폼 부팅이 `kUserDataRootVariable` 을 앱 폴더로 정한다(Android `internalDataPath`, 웹 영속 마운트).
                // 덮어쓰기가 이미 답했어야 한다. 여기 닿았으면 부팅이 정하지 않은 것이다.
                (void)pLinuxEnvironment;
                (void)pLinuxHomeRelative;
                (void)gameName;
                return {};
#else
    #error "Unsupported platform"
#endif
            }

            /** @brief OS 사용자 폴더를 모를 때 멈춥니다 - 작업 폴더의 `Saved` 로 대신하면(옛 폴백) 세이브 · 설정이 띄운 자리마다 갈렸다. */
            [[noreturn]] static void failUnknownUserFolder()
            {
                reportFatalError( "The user data folder is unknown (no LOCALAPPDATA / XDG_*_HOME / HOME) - set %# to choose it", kUserDataRootVariable );
            }

            /**
             * @brief 환경 변수 `kUserDataRootVariable` 이 값을 가지면 그 아래 `<game>` 폴더, 아니면 빈 경로입니다(그때는 OS 의 사용자 폴더 규칙을 따른다).
             * @details 값이 상대 경로면 멈춘다. 사람이 고른 쓰기 자리라 OS 폴더로 물러서면 세이브가 다른 자리에 쌓이고, 기준 폴더도 아직 없다(이 길이 `ProcessRoots` 보다 먼저다).
             */
            static AbsolutePath makeUnderRootOverride( string_view gameName )
            {
                string                       text;
                const optional<AbsolutePath> root = tryReadAbsoluteEnvironment( kUserDataRootVariable, text );
                if ( root.has_value() )
                    return root->join( makeFolderName( gameName ) );
                if ( text.empty() == false )
                    reportFatalError( "%# is '%#' - it must be an absolute path", kUserDataRootVariable, text );
                return {};
            }
        };
    } // namespace
} // namespace sw

namespace sw
{
    AbsolutePath UserDataPath::getDataFolder( string_view gameName )
    {
        AbsolutePath folder = findDataFolder( gameName );
        if ( folder.empty() )
            UserDataPathInternal::failUnknownUserFolder();
        return folder;
    }

    AbsolutePath UserDataPath::findDataFolder( string_view gameName )
    {
        AbsolutePath overridden = UserDataPathInternal::makeUnderRootOverride( gameName );
        if ( overridden.empty() == false )
            return overridden;
        return findPlatformDataFolder( gameName );
    }

    AbsolutePath UserDataPath::findPlatformDataFolder( string_view gameName )
    {
        return UserDataPathInternal::findPlatformFolder( "XDG_DATA_HOME", ".local/share", gameName );
    }

    AbsolutePath UserDataPath::getConfigFolder( string_view gameName )
    {
        using Internal          = UserDataPathInternal;
        AbsolutePath overridden = Internal::makeUnderRootOverride( gameName );
        if ( overridden.empty() == false )
            return overridden;
        AbsolutePath folder = findPlatformConfigFolder( gameName );
        if ( folder.empty() )
            Internal::failUnknownUserFolder();
        return folder;
    }

    AbsolutePath UserDataPath::findPlatformConfigFolder( string_view gameName )
    {
        return UserDataPathInternal::findPlatformFolder( "XDG_CONFIG_HOME", ".config", gameName );
    }

    AbsolutePath UserDataPath::findEnvironmentFolder( const utf8* pEnvironment, const utf8* pHomeRelative )
    {
        string                       text;
        const optional<AbsolutePath> root = UserDataPathInternal::tryReadAbsoluteEnvironment( pEnvironment, text );
        if ( root.has_value() )
            return *root;
        if ( pHomeRelative == nullptr )
            return {};
        const optional<AbsolutePath> home = UserDataPathInternal::tryReadAbsoluteEnvironment( "HOME", text );
        return home.has_value() ? home->join( pHomeRelative ) : AbsolutePath{};
    }

} // namespace sw

namespace sw
{
    LocalStoreLocation::LocalStoreLocation( Kind kind, string path )
        : _path{ std::move( path ) }
        , _kind{ kind }
    {
    }

    LocalStoreLocation LocalStoreLocation::memory()
    {
        return LocalStoreLocation( Kind::Memory, string{} );
    }

    optional<LocalStoreLocation> LocalStoreLocation::tryUnderUserData( string_view relativePath )
    {
        // 느슨한 판정(`isAbsolutePath`)으로 거른다 - 드라이브 상대 · 드라이브 없는 루트도 데이터 폴더 아래 상대 경로가 아니다.
        const bool bLeavesDataFolder = PathText::isAbsolutePath( relativePath ) || PathText::hasParentComponent( relativePath );
        if ( relativePath.empty() || bLeavesDataFolder )
            return nullopt; // `..` 는 데이터 폴더 밖으로 나간다
        return LocalStoreLocation( Kind::UnderUserData, string( relativePath ) );
    }

    LocalStoreLocation LocalStoreLocation::absolute( const AbsolutePath& path )
    {
        return LocalStoreLocation( Kind::Absolute, path.str() );
    }

    AbsolutePath LocalStoreLocation::resolveDiskPath( string_view gameName ) const
    {
        if ( _kind == Kind::Memory )
            reportFatalError( "A memory local store location has no disk path - check getKind() first" );
        if ( _kind == Kind::UnderUserData )
            return UserDataPath::getDataFolder( gameName ).join( _path );
        return FileUtil::toDiskPath( _path );
    }
} // namespace sw
