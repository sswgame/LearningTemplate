#include "pch.h"

#include "Dev/Tools/RenderDoc/RenderDocCapture.h"

#include "Core/Concurrency/atomic.h"
#include "Core/File/FileUtil.h"
#include "Core/File/ProcessRoots.h"
#include "Core/Module/DynamicLibrary.h"
#include "Core/Path/AbsolutePath.h"
#include "Core/Process/Process.h"

#include "Dev/Engine/Console/DevCommandRegistrySubsystem.h"

#include <renderdoc_app.h>

namespace sw
{
    namespace
    {
        struct RenderDocCaptureInternal
        {
            /** @brief 캡처 파일 경로 템플릿입니다(RenderDoc 이 `_frame<N>.rdc` 를 붙입니다). 실행 산출물 루트(`ProcessRoots::_saved`) 아래다. */
            static string makeCaptureFilePathTemplate() { return ProcessRoots::get()._saved.join( "RenderDoc/capture" ).str(); }

            inline static RENDERDOC_API_1_6_0* _s_pAPI = nullptr;
            inline static atomic<bool>         _s_bTried{ false };

            /**
             * @brief 프로젝트가 받아 두는 RenderDoc 폴더(프로젝트 루트 기준)입니다. `py -3 -m Scripts setup --install` 이 판을 고정해 받는 자리와 같다
             *        (`Config/Environment/search_paths.defaults.json` 의 `renderdoc_tools_subdir`). 판을 저장소가 정해 기계마다 같은 RenderDoc 을 쓴다.
             */
            static constexpr const utf8* kToolsFolder = "Tools/RenderDoc";

            /**
             * @brief RenderDoc 라이브러리를 로드하고 프로세스 끝까지 둡니다(API 포인터가 기댄다). 없으면 빈 뷰입니다.
             * @details Windows 는 프로젝트 `Tools/RenderDoc`, 그다음 설치 폴더(`%ProgramFiles%/RenderDoc`) 차례로 찾는다. Linux 는 동적 링커 검색 경로다(배포판 꾸러미).
             */
            static DynamicLibraryView loadInstalledLibrary( const string& libraryName )
            {
#if defined( SW_PLATFORM_WINDOWS )
                vector<AbsolutePath> listFolder{ ProcessRoots::get()._project.join( kToolsFolder ) };
                string               programFiles;
                if ( Process::tryReadEnvironmentNonEmpty( "ProgramFiles", programFiles ) )
                {
                    const optional<AbsolutePath> programFilesPath = AbsolutePath::tryMake( programFiles );
                    if ( programFilesPath.has_value() )
                        listFolder.push_back( programFilesPath->join( "RenderDoc" ) );
                }
                for ( const AbsolutePath& folder : listFolder )
                {
                    const AbsolutePath libraryPath = folder.join( libraryName );
                    if ( FileUtil::isRegularFile( libraryPath ) )
                        return DynamicLibrary::loadAt( libraryPath ).leakForProcessLifetime();
                }
                return {}; // 받지도 설치하지도 않았다 - 로드 실패 경고를 내지 않는다
#elif defined( SW_PLATFORM_POSIX )
                return DynamicLibrary::loadSystem( libraryName ).leakForProcessLifetime();
#else
    #error "Unsupported platform"
#endif
            }

            /**
             * @brief RenderDoc 의 `RENDERDOC_GetAPI` 입니다. 없으면 nullptr 입니다.
             * @details 찾는 차례는 여기 하나다: 이미 로드된 것(RenderDoc UI 가 주입) → @p bLoadIfMissing 이면 `loadInstalledLibrary`(프로젝트 Tools → 설치 폴더).
             */
            static pRENDERDOC_GetAPI findGetAPI( bool bLoadIfMissing )
            {
                // 주입된 RenderDoc 은 참조 없이 빌리지 않는다 - 고정해 API 포인터(`_s_pAPI`)가 사는 동안 내려가지 않게 한다.
                const string       libraryName = DynamicLibrary::formatSharedLibraryName( "renderdoc" );
                DynamicLibraryView renderDoc   = DynamicLibraryView::findLoadedAndPin( libraryName );
                if ( renderDoc.isValid() == false && bLoadIfMissing )
                    renderDoc = loadInstalledLibrary( libraryName );
                return reinterpret_cast<pRENDERDOC_GetAPI>( renderDoc.findSymbol( "RENDERDOC_GetAPI" ) ); // 모듈이 없으면 nullptr
            }

            static DevCommandResult runCapture( const vector<string>& listArgument )
            {
                if ( listArgument.empty() == false )
                    return DevCommandFailure::invalidArguments();
                if ( RenderDocCapture::isAvailable() == false )
                    return DevCommandFailure::make( "RenderDoc is not attached - start with -renderdoc or launch from RenderDoc" );
                RenderDocCapture::triggerCapture();
                return DevCommandReply::ok( "capturing the next frame" );
            }

            static DevCommandResult runUI( const vector<string>& listArgument )
            {
                if ( listArgument.empty() == false )
                    return DevCommandFailure::invalidArguments();
                if ( RenderDocCapture::launchReplayUI() == false )
                    return DevCommandFailure::make( "RenderDoc replay UI could not be started" );
                return DevCommandReply::ok( "RenderDoc replay UI started" );
            }
        };
    } // namespace

    SW_DEV_COMMAND( RenderDocCaptureFrame, "renderdoc.capture", "renderdoc.capture", "Capture the next frame with RenderDoc (needs -renderdoc or a RenderDoc launch)",
                    &RenderDocCaptureInternal::runCapture );
    SW_DEV_COMMAND( RenderDocReplayUI, "renderdoc.ui", "renderdoc.ui", "Open the RenderDoc replay UI attached to this process", &RenderDocCaptureInternal::runUI );
} // namespace sw

namespace sw
{
    void RenderDocCapture::initialize( bool bLoadIfMissing )
    {
        if ( RenderDocCaptureInternal::_s_bTried.exchange( true ) ) // 첫 호출 하나만 초기화한다
            return;

        const pRENDERDOC_GetAPI pfnGetAPI = RenderDocCaptureInternal::findGetAPI( bLoadIfMissing );
        if ( pfnGetAPI == nullptr )
        {
            if ( bLoadIfMissing )
                SW_LOG_WARNING_ID( "RenderDoc.RenderdocRenderDocNotInstalled", "-renderdoc: RenderDoc not found (Tools/RenderDoc or the default install location; run 'py -3 -m Scripts setup --install') - captures are unavailable" );
            return;
        }
        void* pAPI = nullptr;
        if ( pfnGetAPI( eRENDERDOC_API_Version_1_6_0, &pAPI ) != 1 || pAPI == nullptr )
        {
            SW_LOG_WARNING_ID( "RenderDoc.RenderDocLoadedButDid", "RenderDoc is loaded but did not provide API 1.6.0 - captures are unavailable" );
            return;
        }
        RenderDocCaptureInternal::_s_pAPI = static_cast<RENDERDOC_API_1_6_0*>( pAPI );
        const string captureTemplate      = RenderDocCaptureInternal::makeCaptureFilePathTemplate();
        RenderDocCaptureInternal::_s_pAPI->SetCaptureFilePathTemplate( captureTemplate.c_str() );
        // 화면 글자를 끈다. 캡처하지 않는 프레임의 스크린샷과 픽셀 테스트가 흔들리지 않게 하기 위해서다.
        RenderDocCaptureInternal::_s_pAPI->MaskOverlayBits( eRENDERDOC_Overlay_None, eRENDERDOC_Overlay_None );
        SW_LOG_INFO_ID( "RenderDoc.RenderDocAttachedCapturesGo", "RenderDoc attached - captures go to %#_frame<N>.rdc", captureTemplate );
    }

    bool RenderDocCapture::isAvailable()
    {
        return RenderDocCaptureInternal::_s_pAPI != nullptr;
    }

    void RenderDocCapture::triggerCapture()
    {
        if ( RenderDocCaptureInternal::_s_pAPI == nullptr )
            return;
        RenderDocCaptureInternal::_s_pAPI->TriggerCapture();
        SW_LOG_INFO_ID( "RenderDoc.CaptureRequested", "RenderDoc capture requested for the next frame" );
    }

    bool RenderDocCapture::launchReplayUI()
    {
        if ( RenderDocCaptureInternal::_s_pAPI == nullptr )
            return false;
        if ( RenderDocCaptureInternal::_s_pAPI->IsTargetControlConnected() != 0 )
            return RenderDocCaptureInternal::_s_pAPI->ShowReplayUI() != 0;
        return RenderDocCaptureInternal::_s_pAPI->LaunchReplayUI( 1, nullptr ) != 0;
    }
} // namespace sw
