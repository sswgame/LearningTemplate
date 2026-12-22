#include "pch.h"

#include "Core/File/ProcessRoots.h"

#include "Core/Base/BuildConfig.h"
#include "Core/File/FileUtil.h"
#include "Core/File/UserDataPath.h"
#include "Core/Log/Logger.h"
#include "Core/Process/Process.h"
#include "Core/String/StringBuilder.h"
#include "Core/String/StringUtil.h"
#include "Core/Time/MonotonicClock.h"

#include "sw/config/ConfigConstants.h"

namespace sw
{
    namespace
    {
        struct ProcessRootsInternal
        {
            /** @brief 절대 경로를 만들거나 멈춥니다 - 루트는 폴백 없이 정해져야 한다. */
            static AbsolutePath requireAbsolute( const string& path, const utf8* pWhat )
            {
                const optional<AbsolutePath> absolute = AbsolutePath::tryMake( path );
                if ( absolute.has_value() == false )
                    reportFatalError( "ProcessRoots: the %# path '%#' is not absolute", pWhat, path );
                return *absolute;
            }

#if defined( SW_PLATFORM_ANDROID )
            /** @brief Android 의 바이너리 폴더입니다 - 기동이 넘긴 앱 전용 폴더(`kAndroidAppFolderVariable`). 실행 파일(`/proc/self/exe`)은 시스템의 app_process 라 쓸 수 없다. */
            static AbsolutePath findBinaryFolder()
            {
                string appFolder;
                if ( Process::tryReadEnvironmentNonEmpty( kAndroidAppFolderVariable, appFolder ) == false )
                    reportFatalError( "ProcessRoots: %# is not set - AndroidMain must pass the app folder before anything asks for the roots", kAndroidAppFolderVariable );
                return requireAbsolute( appFolder, "Android app" ); // `toDiskPath` 는 상대 경로에 로그를 남긴다 — 로그가 이 표를 다시 부른다
            }
#elif defined( SW_PLATFORM_WINDOWS ) || defined( SW_PLATFORM_LINUX ) || defined( SW_PLATFORM_WEB )
            /**
             * @brief 바이너리 폴더(`Bin`)입니다 - 실행 파일의 폴더. 모든 실행 파일이 `Bin` 에 있다 — GameFramework · 키트를 쓰는 실행 파일도 그 DLL 을 직접 링크하지 않고
             *        엔진 기동 뒤에 모듈로 올린다(키트 DLL 사본을 옆에 둔 `ToolBin` · `TestBin` 은 없앴다, `Programs/OnlineLoadBot/LoadBotModuleEntry.h`).
             */
            static AbsolutePath findBinaryFolder() { return FileUtil::getExecutablePath().getParent(); }
#else
    #error "Unsupported platform"
#endif

            /** @brief 실행 뿌리입니다. 부모가 준 폴더(`kRunRootVariable`)이고, 없으면 이 실행만의 이름(`<pid>-<시작 ns>`, Windows 가 pid 를 다시 써도 겹치지 않는다)이다. */
            static AbsolutePath findRunRoot( const AbsolutePath& saved, bool& bOutFromParent )
            {
                string run;
                bOutFromParent = Process::tryReadEnvironmentNonEmpty( kRunRootVariable, run );
                if ( bOutFromParent )
                    return requireAbsolute( run, "run" );
                StringBuilder<constant::buffer::kMax64> runName;
                runName.appendFormat( "%#-%#", Process::getCurrentProcessID(), MonotonicClock::now().count() );
                return saved.join( "Automation/Runs" ).join( runName.view() );
            }

            /**
             * @brief `<바이너리>/<모듈 표>` 에서 @p key 로 시작하는 줄(`키<탭>값`)의 값입니다. 그 줄이 없으면 빈 글입니다.
             * @return 파일이 없으면 `Missing`, 읽지 못하면 `Invalid` 입니다.
             */
            static ReadResult readModuleTableValue( const AbsolutePath& binary, string_view key, string& outValue )
            {
                static constexpr uint64 kMaxFileBytes = 1024 * 1024; // 모듈마다 한 줄이다
                outValue.clear();
                string           text;
                const ReadResult result = FileUtil::readOptionalTextFile( binary.join( config::kFileModuleTable ), text, kMaxFileBytes );
                if ( result != ReadResult::Read )
                    return result;
                size_t      cursor = 0;
                string_view line;
                while ( StringUtil::takeLine( text, cursor, line ) )
                {
                    const bool bLongerWithKey = line.size() > key.size() && StringUtil::startsWith( line, key );
                    if ( bLongerWithKey && line[key.size()] == '\t' )
                    {
                        outValue = string{ StringUtil::trim( line.substr( key.size() + 1 ) ) };
                        break;
                    }
                }
                return result;
            }

            /** @brief 배포본의 게임 이름입니다. 없거나 이름 꼴이 아니면 멈춘다 — 게임마다 가른 `Saved` 를 고를 수 없다. */
            static string requireInstalledGameName( const AbsolutePath& binary )
            {
                string name = ProcessRoots::readBuildGameName( binary );
                if ( ProcessRoots::isGameNameText( name ) == false )
                {
                    reportFatalError( "ProcessRoots: the installed build has no game name - the 'game' line of '%#' is missing or is not letters, digits, '_' and '-'",
                                      binary.join( config::kFileModuleTable ).str() );
                }
                return name;
            }

            static ProcessRoots make()
            {
                const AbsolutePath binary      = findBinaryFolder();
                AbsolutePath       project     = ProcessRoots::findSourceTreeRoot( binary );
                const bool         bSourceTree = project.empty() == false;
#if defined( SW_PLATFORM_ANDROID )
                // 팩은 APK 안이라 `<앱 폴더>/Packs` 가 디스크에 없다 — 콘텐츠 소스가 그 경로를 assets/Packs 로 옮긴다. 프로젝트 루트는 앱 폴더다(패키지와 같다).
                if ( project.empty() )
                    project = binary;
#endif
                // 패키지(배포 스테이징)는 소스 트리 밖에서 실행 파일 옆에 `Packs` 만 둔다 - 그때 프로젝트 루트는 바이너리 폴더다. 둘 다 없으면 에셋을 찾을 곳이 없다.
                if ( project.empty() && FileUtil::isFolder( binary.join( constant::path::kPacksFolder ) ) )
                    project = binary;
                if ( project.empty() )
                {
                    reportFatalError( "ProcessRoots: 바이너리 폴더 '%#' 에 소스 트리 파일 '%#'(configure 가 쓴다)도 '%#' 폴더(패키지)도 없다", binary.str(), config::kFileModuleTable,
                                      constant::path::kPacksFolder );
                }

                // 쓰는 뿌리 셋(`Saved` · `DerivedData` · `LocalState`)을 소스 트리든 배포본이든 같은 규칙으로 정한다. 배포본은 설치 폴더(Program Files · /opt)가 읽기 전용일 수 있어
                // 셋 모두 그 게임의 사용자 데이터 폴더 아래다. 소스 트리는 실행 산출물(`Saved`)만 구성의 `Bin` 아래이고, 빌드 구성이 함께 쓰는 둘은 빌드 폴더(`<프로젝트>/build`) 아래다.
                const AbsolutePath installedData  = bSourceTree ? AbsolutePath{} : ProcessRoots::findInstalledDataFolder( binary, requireInstalledGameName( binary ) );
                const AbsolutePath runBase        = bSourceTree ? binary : installedData;
                const AbsolutePath sharedBase     = bSourceTree ? project.join( config::kDirBuild ) : installedData;
                const AbsolutePath saved          = runBase.join( constant::path::kSavedFolder );
                bool               bRunFromParent = false;
                const AbsolutePath run            = findRunRoot( saved, bRunFromParent );
                ProcessRoots       roots{
                    binary,
                    project,
                    project.join( constant::path::kContentFolder ),
                    binary.join( constant::path::kPacksFolder ),
                    saved,
                    sharedBase.join( config::kDirDerivedDataName ),
                    sharedBase.join( config::kDirLocalStateName ),
                    run,
                    static_cast<uint8>( bRunFromParent ? 1 : 0 ),
                    static_cast<uint8>( bSourceTree ? 1 : 0 ),
                };
                return roots;
            }
        };
    } // namespace
} // namespace sw

namespace sw
{
    AbsolutePath ProcessRoots::findSourceTreeRoot( const AbsolutePath& binary )
    {
        const AbsolutePath file = binary.join( config::kFileModuleTable );
        string             text;
        const ReadResult   result = ProcessRootsInternal::readModuleTableValue( binary, "source", text );
        if ( result == ReadResult::Missing )
            return {};
        if ( result == ReadResult::Invalid )
            reportFatalError( "ProcessRoots: 모듈 표 '%#' 을 읽지 못했다", file.str() );
        const AbsolutePath root = ProcessRootsInternal::requireAbsolute( text, "source tree" );
        if ( FileUtil::isFolder( root.join( constant::path::kContentFolder ) ) == false )
        {
            reportFatalError( "ProcessRoots: '%#' 가 적은 소스 트리 '%#' 에 '%#' 폴더가 없다 - 빌드 폴더를 옮겼거나 소스 트리가 사라졌다. 다시 configure 한다", file.str(), root.str(),
                              constant::path::kContentFolder );
        }
        return root;
    }

    AbsolutePath ProcessRoots::findInstalledDataFolder( [[maybe_unused]] const AbsolutePath& binary, [[maybe_unused]] string_view gameName )
    {
#if defined( SW_PLATFORM_WINDOWS ) || defined( SW_PLATFORM_LINUX )
        // 그 게임의 데이터 폴더(`<사용자 데이터 뿌리>/<게임>`)다 — 게임마다 로그 · 캐시가 갈린다(언리얼 `%LOCALAPPDATA%/<프로젝트>/Saved`).
        const AbsolutePath dataFolder = UserDataPath::findDataFolder( gameName );
        if ( dataFolder.empty() )
        {
            reportFatalError( "ProcessRoots: the user data folder is unknown (no LOCALAPPDATA / XDG_DATA_HOME / HOME) - set %# to choose where an installed build writes",
                              kUserDataRootVariable );
        }
        return dataFolder;
#elif defined( SW_PLATFORM_ANDROID ) || defined( SW_PLATFORM_WEB )
        return binary; // 바이너리 폴더가 앱 전용 쓰기 폴더다(앱 내부 저장소 · MEMFS — 앱 하나가 게임 하나다)
#else
    #error "Unsupported platform"
#endif
    }

    string ProcessRoots::readBuildGameName( const AbsolutePath& binary )
    {
        if constexpr ( build::kStaticModules ) // 정적 구성은 링크한 게임 하나다
            return string{ config::kShippingGameName };
        string name;
        if ( ProcessRootsInternal::readModuleTableValue( binary, "game", name ) != ReadResult::Read )
            return {};
        return name;
    }

    bool ProcessRoots::isGameNameText( string_view name )
    {
        if ( name.empty() )
            return false;
        for ( const utf8 character : name )
        {
            if ( ( CharUtil::isAlphaNumeric( character ) || CharUtil::isAnyOf( character, "_-" ) ) == false )
                return false;
        }
        return true;
    }

    const ProcessRoots& ProcessRoots::get()
    {
        // 실행 파일 위치는 프로세스 동안 바뀌지 않는다 - 함수 정적으로 한 번 정한다(스레드 안전 초기화).
        static const ProcessRoots s_roots = ProcessRootsInternal::make();
        return s_roots;
    }
} // namespace sw
