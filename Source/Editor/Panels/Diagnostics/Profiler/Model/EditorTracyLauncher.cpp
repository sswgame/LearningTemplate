#include "pch.h"

#include "Editor/Panels/Diagnostics/Profiler/Model/EditorTracyLauncher.h"

#include "Core/File/FileUtil.h"
#include "Core/File/ProcessRoots.h"
#include "Core/GlobalVariable/GlobalVariableManager.h"
#include "Core/Log/Logger.h"
#include "Core/Path/AbsolutePath.h"
#include "Core/Process/Process.h"

#include "Dev/Tools/Profiling/Tracy/TracyProfilerBackend.h"

#include "Editor/Base/Config/EditorPaths.h"
#include "Editor/Base/Workspace/EditorSubsystems.h"

#include "Engine/Data/Content/AssetPaths.h"

namespace sw::editor
{
    namespace
    {
        /** @struct EditorTracyLauncherInternal @brief 이 .cpp 만 쓰는 함수입니다. */
        struct EditorTracyLauncherInternal
        {
            /** @brief 이 플랫폼의 뷰어 실행 파일 이름입니다(Windows 릴리스 zip 의 `tracy-profiler.exe`). */
            static const utf8* getViewerFileName()
            {
#if defined( SW_PLATFORM_WINDOWS )
                return "tracy-profiler.exe";
#else
                return "tracy-profiler";
#endif
            }

            /**
             * @brief 설정한 경로 @p configuredPath(파일이거나 그 파일이 있는 폴더)에서 뷰어 실행 파일을 찾습니다. 상대 경로면 @p projectRoot 기준입니다.
             * @details 경로의 원본은 설정(`gv_tracyViewerPath`, 기본 `Tools/Tracy`) 하나다. 그 경로에 없으면 다른 경로를 더 뒤지지 않는다.
             * @return 있는 파일을 찾았으면 true 입니다. @p configuredPath 가 비거나 경로로 풀리지 않으면(`C:foo` 같은 드라이브 상대) false 입니다.
             */
            static bool tryGetViewerPath( string_view configuredPath, const AbsolutePath& projectRoot, string& outPath )
            {
                outPath.clear();
                // 상대 → 절대는 한 규칙(R5)이다 - 루트가 없거나 풀리지 않는 글을 받은 그대로 작업 폴더 기준으로 찾지 않는다.
                const optional<AbsolutePath> resolved = AbsolutePath::tryResolve( configuredPath, projectRoot );
                if ( resolved.has_value() == false )
                    return false;
                const AbsolutePath& place = *resolved;
                // 폴더를 가리키면 그 안의 실행 파일, 파일을 가리키면 그대로. 폴더를 먼저 본다 — `exists` 는 폴더에도 true 다.
                if ( FileUtil::isFolder( place ) )
                {
                    const AbsolutePath inFolder = place.join( getViewerFileName() );
                    if ( FileUtil::exists( inFolder ) == false )
                        return false;
                    outPath = inFolder.str();
                    return true;
                }
                if ( FileUtil::exists( place ) == false )
                    return false;
                outPath = place.str();
                return true;
            }

            /** @brief 뷰어를 localhost 의 @p port 에 붙여 띄우는 명령입니다(실행 파일은 이 OS 의 구분자로). */
            static Process::Command makeViewerCommand( string_view viewerPath, uint16 port )
            {
                // `-a <주소>` 는 뜨자마자 그 주소에 붙는다(Tracy 뷰어 명령줄). 같은 PC 라 localhost 다.
                const optional<AbsolutePath> executable = AbsolutePath::tryMake( viewerPath );
                if ( executable.has_value() == false )
                    return {}; // 빈 명령 - 띄우기가 실패로 알린다(뷰어 경로는 찾은 파일의 절대 경로다)
                return Process::Command::at( *executable, { "-a", "127.0.0.1", "-p", to_string( static_cast<uint32>( port ) ) } );
            }
        };
    } // namespace

    /**
     * @brief `-gv_tracyViewerPath=<경로>`: "Tracy 열기" 가 띄울 Tracy 뷰어(tracy-profiler, 같은 버전 0.15.1). 파일이나 그 파일이 있는 폴더.
     * @details 상대 경로는 프로젝트 루트 기준이다. 기본은 저장소 안 `Tools/Tracy`(저장소에 넣지 않는다 — `.gitignore`).
     *          경로의 원본은 이 설정 하나이고, 찾기(`EditorTracyLauncher::tryGetViewerPath`)는 다른 경로를 더 뒤지지 않는다.
     */
    SW_GLOBAL_VARIABLE( sw::GlobalString, gv_tracyViewerPath, "Tools/Tracy", "Tracy 뷰어(tracy-profiler 0.15.1) 경로 — 파일이나 폴더, 상대 경로는 프로젝트 루트 기준" );

    EditorTracyLaunchResult EditorTracyLauncher::openViewer()
    {
        if ( TracyProfilerBackend::isCompiled() == false )
            return EditorTracyLaunchResult::TracyNotCompiled;

        string viewerPath;
        if ( EditorTracyLauncherInternal::tryGetViewerPath( gv_tracyViewerPath.get(), ProcessRoots::get()._project, viewerPath ) == false )
        {
            SW_LOG_WARNING_ID( "EditorTracy.TracyViewerNotFound", "Tracy viewer not found at gv_tracyViewerPath '%#' — download the 0.15.1 Windows release and put %# there (or point gv_tracyViewerPath at it)",
                               string( gv_tracyViewerPath.get() ).c_str(), EditorTracyLauncherInternal::getViewerFileName() );
            return EditorTracyLaunchResult::ViewerNotFound;
        }

        // 뷰어가 붙기 전에 출력을 켠다 — 켜는 순간부터 기록하고, 뷰어는 붙을 때 그때까지 쌓인 것을 받는다.
        if ( TracyProfilerBackend::start( false ) == false )
            return EditorTracyLaunchResult::TracyStartFailed; // 링크는 됐다(위에서 봤다) — 까닭은 `start` 가 경고로 남겼다

        const Process::Command command = EditorTracyLauncherInternal::makeViewerCommand( viewerPath, TracyProfilerBackend::getDataPort() );
        if ( Process::launchDetached( command ).has_value() == false )
        {
            SW_LOG_WARNING_ID( "EditorTracy.FailedLaunchTracyViewer", "Failed to launch the Tracy viewer: %#", command.toCommandLine() );
            return EditorTracyLaunchResult::ViewerLaunchFailed;
        }
        SW_LOG_INFO_ID( "EditorTracy.TracyViewerLaunched", "Tracy viewer launched: %#", command.toCommandLine() );
        return EditorTracyLaunchResult::Launched;
    }
} // namespace sw::editor
