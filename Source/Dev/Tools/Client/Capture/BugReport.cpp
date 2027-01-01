#include "pch.h"

#include "Dev/Tools/Client/Capture/BugReport.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Base/BuildConfig.h"
#include "Core/Base/Constants.h"
#include "Core/CommandLine/CommandLine.h"
#include "Core/Encoding/HexUtil.h"
#include "Core/File/FileUtil.h"
#include "Core/File/ProcessRoots.h"
#include "Core/Hash/Hash.h"
#include "Core/Log/Logger.h"
#include "Core/Math/MathUtil.h"
#include "Core/Math/OrientationUtil.h"
#include "Core/String/FormatString.h"
#include "Core/String/StringBuilder.h"
#include "Core/String/StringUtil.h"
#include "Core/String/fixed_string.h"
#include "Core/Time/Deadline.h"
#include "Core/Time/WallClock.h"

#include "Dev/Tools/Console/Interface/DevCommandRegistrySubsystem.h"
#include "Dev/Tools/DevToolsHostSubsystem.h"
#include "Dev/Tools/DevToolsVariables.h"
#include "Dev/Tools/Diagnostics/TimeLabelFolder.h"
#include "Dev/Tools/Profiling/ProfilerTraceFile.h"
#include "Dev/Tools/RHI/RHIBackendCommandLine.h"
#include "Dev/Tools/World/ReplayRawInputTrack.h"

#include "Engine/Base/Subsystem/EngineSubsystems.h"
#include "Engine/Data/Asset/AssetStreamingQueueSubsystem.h"
#include "Engine/Data/Content/AssetIO.h"
#include "Engine/Diagnostics/Profiling/FrameProfilerSubsystem.h"
#include "Engine/Platform/Input/InputSubsystem.h"
#include "Engine/Rendering/Graphics/RHI/IRHIDevice.h"
#include "Engine/Rendering/Graphics/View/ScreenshotRequestQueueSubsystem.h"
#include "Engine/Rendering/Renderer/Frame/FrameRenderer.h"
#include "Engine/System/Config/DevOnlyArguments.h"
#include "Engine/System/Config/Pack/PackEngineSettings.h"
#include "Engine/World/Object/Component/CameraComponent.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Object/GameObject/Registry/CameraRegistry.h"
#include "Engine/World/Scene/Scene.h"
#include "Engine/World/Scene/SceneSubsystem.h"

#include "sw/config/ConfigConstants.h"
#include "sw/config/TimeLimits.gen.h"

#include <cstdio>

namespace sw
{
    namespace
    {
        struct BugReportInternal
        {
            /** @brief 다른 씬을 열 때 기다리는 한도입니다(`Config/Dev/TimeLimits.json`). */
            static constexpr Duration kSceneLoadTimeout = Duration::fromMilliseconds( TimeLimitConfig::kBugReportSceneLoadMilliseconds );
            /** @brief 같은 초에 만든 폴더에 붙이는 번호의 상한입니다. */
            static constexpr uint32 kMaxSameSecondSuffix = 1000;

            static constexpr const utf8* kKeyNote         = "note";
            static constexpr const utf8* kKeyScene        = "scene";
            static constexpr const utf8* kKeyRHI          = "rhi";
            static constexpr const utf8* kKeyBuild        = "build";
            static constexpr const utf8* kKeyGame         = "game";
            static constexpr const utf8* kKeyPosition     = "camera_position";
            static constexpr const utf8* kKeyRotation     = "camera_rotation";
            static constexpr const utf8* kKeyPlatform     = "platform";
            static constexpr const utf8* kKeyTarget       = "target";
            static constexpr const utf8* kKeySceneHash    = "scene_hash";
            static constexpr const utf8* kKeyConfigHash   = "config_hash";
            static constexpr const utf8* kKeyInputFrames  = "input_frames";
            static constexpr const utf8* kKeyInputSeconds = "input_seconds";

            /** @brief info.txt 의 글 칸 하나입니다. 쓰기 · 읽기 · 환경 대조가 이 표 하나를 돌아 칸을 더할 때 한 줄만 고친다. */
            struct TextField
            {
                const utf8* _pKey{ nullptr };
                string BugReport::* _pMember{ nullptr };
                bool                _bEnvironment{ false }; ///< 재생 전에 기록과 지금을 견주는 칸
            };
            static constexpr TextField kArrTextRow[] = {
                {      kKeyNote,               &BugReport::_note, false},
                {     kKeyScene,          &BugReport::_scenePath, false},
                {       kKeyRHI,         &BugReport::_rhiBackend,  true},
                {     kKeyBuild, &BugReport::_buildConfiguration,  true},
                {      kKeyGame,               &BugReport::_game, false},
                {  kKeyPlatform,           &BugReport::_platform,  true},
                {    kKeyTarget,             &BugReport::_target,  true},
                { kKeySceneHash,          &BugReport::_sceneHash,  true},
                {kKeyConfigHash,         &BugReport::_configHash,  true},
            };

            /** @brief 씬 원본 바이트의 해시입니다. 원본 경로는 에셋 id 이거나 절대 경로다(`Scene::getSourcePath`). 못 읽으면 빈 값. */
            static string computeSceneHash( string_view scenePath )
            {
                if ( scenePath.empty() )
                    return string{};
                vector<uint8> bytes;
                const bool    bRead = PathUtil::isAbsolutePath( scenePath ) ? AssetIO::readBinaryFile( FileUtil::toDiskPath( scenePath ), bytes ) : AssetIO::readBinaryAsset( AssetID( scenePath ), ByteRange::whole(), bytes );
                if ( bRead == false )
                    return string{};
                return HexUtil::encodeUint64( Hash::compute( bytes.data(), bytes.size() ) );
            }

            /** @brief 호스트 설정 폴더의 해시입니다. 못 읽으면 빈 값. */
            static string computeConfigHash()
            {
                uint64 hash = 0;
                if ( BugReport::tryComputeFolderHash( ProcessRoots::get()._project.join( config::kDirConfig ), hash ) == false )
                    return string{};
                return HexUtil::encodeUint64( hash );
            }

            /** @brief 값 셋을 공백으로 나눈 글로 씁니다. 소수 다섯 자리(C 로캘)입니다. */
            static fixed_string<constant::buffer::kMax128> formatFloat3( const float3& value )
            {
                fixed_string<constant::buffer::kMax128> text;
                formatstring( text, "%.5f %.5f %.5f", value._x, value._y,
                              value._z );
                return text;
            }

            /** @brief 공백으로 나뉜 값 셋을 읽습니다. */
            [[nodiscard]] static bool parseFloat3( string_view text, float3& outValue )
            {
                float32 arrValue[3]{};
                if ( StringUtil::parseExactFloats( text, " ", arrValue, 3 ) == false )
                    return false;
                outValue = float3{ arrValue[0], arrValue[1], arrValue[2] };
                return true;
            }

            /** @brief 보이는 시점의 카메라입니다 — 뷰포트 카메라(`CameraRole::Viewport`)가 있으면 그것, 없으면 활성 게임 카메라. */
            static CameraComponent* findViewCamera( Scene& scene )
            {
                if ( scene.getObjectManager() != nullptr )
                {
                    for ( CameraComponent* pCamera : scene.getObjectManager()->getCameraRegistry().getAll() )
                    {
                        const bool bViewportCamera = pCamera != nullptr && pCamera->getRole() == CameraRole::Viewport && CameraRegistry::isUsableCamera( pCamera );
                        if ( bViewportCamera )
                            return pCamera;
                    }
                }
                return scene.getActiveGameCamera();
            }

            /** @brief 읽은 기록 @p report 의 씬 · 카메라 자리로 옮깁니다(`BugReport::goTo` 의 본문). replay 는 환경 대조에 쓸 기록을 한 번만 읽고 이것을 부른다. */
            static DevCommandResult moveTo( SceneSubsystem& sceneManager, const AbsolutePath& folder, const BugReport& report )
            {
                Scene*     pScene      = sceneManager.getActiveScene();
                const bool bOtherScene = report._scenePath.empty() == false && ( pScene == nullptr || pScene->getSourcePath() != report._scenePath );
                if ( bOtherScene )
                {
                    // 다른 씬이면 원래 씬을 연다(사본은 그 순간의 기록일 뿐 — 열어서 저장하면 BugReport 폴더에 쓰게 된다). 로드는 워커가 하고 교체는 이 스레드가 여러 번에 나눠 한다.
                    // 답은 `updateTransitions` 가 교체를 끝낼 때 채운다 — 부르지 않고 기다리면 늘 시한까지 간다.
                    const TaskFuture<SceneHandle> future   = sceneManager.loadSceneAsync( report._scenePath, SceneLoadType::Tool );
                    const Deadline                deadline = Deadline::after( ClockReference::realTime(), kSceneLoadTimeout );
                    AssetStreamingQueueSubsystem* pQueue   = engine::EngineScopeUtil::findSubsystem<AssetStreamingQueueSubsystem>();
                    while ( sceneManager.readLoadProgress( future ) == SceneLoadProgress::Loading && deadline.isExpired() == false )
                    {
                        if ( pQueue != nullptr )
                            pQueue->update(); // 씬은 미리 읽기가 끝나야 등록한다 — 한 프레임 안의 루프라 엔진이 대신 돌리지 않는다
                        sceneManager.updateTransitions();
                        (void)future.waitFor( Duration::fromMilliseconds( 1 ) ); // 워커가 읽는 동안 돌며 태우지 않는다
                    }
                    if ( sceneManager.readLoadProgress( future ) != SceneLoadProgress::Active )
                        return DevCommandFailure::makeFormat( "bugreport.goto: the scene '%#' did not load in time", report._scenePath );
                    pScene = sceneManager.getActiveScene();
                }
                CameraComponent* pCamera = pScene != nullptr ? findViewCamera( *pScene ) : nullptr;
                if ( pCamera == nullptr )
                    return DevCommandFailure::make( "bugreport.goto: no camera to move in the active scene" );
                pCamera->setWorldPosition( report._cameraPosition );
                const float3& rotation = report._cameraRotationDegrees; // pitch 는 아래를 볼 때 양수다
                pCamera->lookAt( report._cameraPosition + OrientationUtil::computeLookDirection( MathUtil::toRadian( rotation._y ), -MathUtil::toRadian( rotation._x ) ) );
                SW_LOG_INFO_ID( "BugReport.GotoMoved", "bugreport.goto moved the view camera to %# from %#", formatFloat3( report._cameraPosition ), folder.str() );
                return DevCommandReply::okFormat( "bugreport.goto -> %# (camera %#)", folder.str(), formatFloat3( report._cameraPosition ) );
            }

            /** @brief `bugreport [메모…]` — 낱말을 공백으로 다시 이은 것이 메모다. */
            static DevCommandResult runBugReport( const vector<string>& listArgument )
            {
                const string note = StringUtil::join( listArgument, " " );
                AbsolutePath directory;
                if ( BugReport::capture( BugReport::makeInputs( note ), directory ) == false )
                    return DevCommandFailure::make( "bugreport failed (see the log)" );
                return DevCommandReply::okFormat( "bugreport -> %# (screenshot next frame)", directory.str() );
            }

            /** @brief `bugreport.input.start <프레임 수>` — 세션 입력 기록을 시작한다. 프레임 수는 1 ~ `kMaxInputFrameCount`(필수, 기본값을 두지 않는다). */
            static DevCommandResult runInputStart( const vector<string>& listArgument )
            {
                int32      frameCount = 0;
                const bool bValid     = DevCommandRegistrySubsystem::readIntArgument( listArgument[0], 1, static_cast<int32>( BugReport::kMaxInputFrameCount ), frameCount );
                if ( bValid == false )
                    return DevCommandFailure::makeFormat( "bugreport.input.start <frames 1..%#>", BugReport::kMaxInputFrameCount );
                ISubsystemLocator::getSubsystemFrom<DevToolsHostSubsystem>( engine::EngineScopeUtil::getEngineSubsystems() ).startSessionInputRecording( static_cast<uint32>( frameCount ) );
                return DevCommandReply::okFormat( "bugreport.input.start -> recording up to %# frames", frameCount );
            }

            /** @brief `bugreport.input.stop` — 세션 입력 기록을 멈춘다. 담은 프레임은 다음 bugreport 가 담는다. */
            static DevCommandResult runInputStop( const vector<string>& /*listArgument*/ )
            {
                DevToolsHostSubsystem& host = ISubsystemLocator::getSubsystemFrom<DevToolsHostSubsystem>( engine::EngineScopeUtil::getEngineSubsystems() );
                host.stopSessionInputRecording();
                return DevCommandReply::okFormat( "bugreport.input.stop -> %# frames", host.getSessionInput().getFrameCount() );
            }

            /**
             * @brief `bugreport.replay [폴더]` — goto 로 씬 · 카메라를 맞춘 뒤 그 폴더의 input.swreplay 를 배타 가상 입력으로 붙인다.
             * @details 환경이 다르면(빌드 · 플랫폼 · 타깃 · RHI · 씬 · 설정 해시) 다른 칸을 경고로 남기고 재생한다 — 같은 빌드 · 콘텐츠에서만 같은 결과를 기대한다.
             */
            static DevCommandResult runReplay( const vector<string>& listArgument )
            {
                DevToolsHostSubsystem& host   = ISubsystemLocator::getSubsystemFrom<DevToolsHostSubsystem>( engine::EngineScopeUtil::getEngineSubsystems() );
                const AbsolutePath     folder = listArgument.empty() ? TimeLabelFolder::findLatest( BugReport::getRoot() ) : FileUtil::toDiskPath( listArgument[0] );
                BugReport              recorded;
                if ( folder.empty() || BugReport::readInfo( folder, recorded ) == false )
                    return DevCommandFailure::make( "bugreport.replay: could not read the report info (see the log)" );
                DevCommandResult moved = BugReportInternal::moveTo( engine::EngineScopeUtil::getSubsystem<SceneSubsystem>(), folder, recorded );
                if ( moved.has_value() == false )
                    return moved;
                const BugReport::Inputs current = BugReport::makeInputs( string_view{} );
                for ( const string& line : BugReport::findEnvironmentMismatches( recorded, current._report ) )
                {
                    SW_LOG_WARNING_ID( "BugReport.ReplayEnvironmentDiffers", "bugreport.replay: environment differs - %#", line );
                }
                if ( host.playSessionInput( engine::EngineScopeUtil::getSubsystem<InputSubsystem>(), folder.join( BugReport::kInputFileName ) ) == false )
                    return DevCommandFailure::makeFormat( "bugreport.replay: no input recording in '%#'", folder.str() );
                SW_LOG_INFO_ID( "BugReport.ReplayStarted", "bugreport.replay: playing %# input frames from %#", host.getSessionInput().getFrameCount(), folder.str() );
                return DevCommandReply::okFormat( "bugreport.replay -> %#", folder.str() );
            }

            /** @brief `bugreport.goto [폴더]` — 폴더를 주지 않으면 가장 최근 BugReport 폴더다. */
            static DevCommandResult runBugReportGoto( const vector<string>& listArgument )
            {
                return BugReport::goTo( engine::EngineScopeUtil::getSubsystem<SceneSubsystem>(), listArgument.empty() ? string_view{} : string_view( listArgument[0] ) );
            }

            /**
             * @brief `<root>/<yyyyMMdd-HHmmss>` 폴더를 만들고 경로를 돌려줍니다. 같은 이름이 이미 있으면 `-2`, `-3` … 을 붙입니다.
             * @return 만든 폴더 경로. 만들지 못하면 빈 문자열입니다.
             */
            static AbsolutePath makeUniqueFolder( const AbsolutePath& root, const DateTime& localTime )
            {
                utf8 arrFileName[DateTime::kFileNameTextLength + 1];
                localTime.writeFileNameText( arrFileName );
                // 같은 초에 다른 프로세스(병렬 실행)가 같은 이름을 고를 수 있다 — 만들기가 곧 자리 잡기다.
                return FileUtil::reserveUniquePath( root.join( arrFileName ), {}, FileEntryType::Folder, BugReportInternal::kMaxSameSecondSuffix );
            }

            /** @brief 시선 벡터를 pitch 와 yaw(도, roll 0)로 바꿉니다. */
            static float3 computeRotationDegrees( const float3& forward )
            {
                const float32 length = forward.getLength();
                if ( length <= 0.0f )
                    return float3{};
                const float3  direction = forward / length;
                const float32 pitch     = MathUtil::asin( MathUtil::clamp( -direction._y, -1.0f, 1.0f ) );
                const float32 yaw       = OrientationUtil::computeYaw( direction );
                return float3{ MathUtil::toDegree( pitch ), MathUtil::toDegree( yaw ), 0.0f };
            }
        };
    } // namespace

    bool BugReport::writeInfo( const AbsolutePath& folder ) const
    {
        using Internal = BugReportInternal;
        StringBuilder<constant::buffer::kMax1024> text;
        for ( const Internal::TextField& field : Internal::kArrTextRow )
        {
            // info.txt 는 한 줄에 칸 하나다. 메모 칸(여러 줄 입력)의 줄 바꿈을 그대로 쓰면 둘째 줄부터 잃고, `scene = …` 같은 줄은 다른 칸을 덮는다.
            string value = this->*field._pMember;
            StringUtil::replaceChar( value, '\n', ' ' );
            StringUtil::replaceChar( value, '\r', ' ' );
            text.appendFormat( "%# = %#\n", field._pKey, value );
        }
        text.appendFormat( "%# = %#\n", Internal::kKeyPosition, Internal::formatFloat3( _cameraPosition ) );
        text.appendFormat( "%# = %#\n", Internal::kKeyRotation, Internal::formatFloat3( _cameraRotationDegrees ) );
        text.appendFormat( "%# = %#\n", Internal::kKeyInputFrames, _inputFrameCount );
        text.appendFormat( "%# = %.3f\n", Internal::kKeyInputSeconds, _inputSeconds );
        return FileUtil::writeFile( folder.join( kInfoFileName ), text.view() ).has_value();
    }

    bool BugReport::readInfo( const AbsolutePath& folder, BugReport& outReport )
    {
        string text;
        // 폴더는 언제든 사라질 수 있다(다른 프로세스의 보관 개수 정리 `OutputCleanup`). 없는 것은 오류가 아니라 "그 리포트가 없다" 다. 못 읽은 것은 읽기가 오류를 남긴다.
        if ( FileUtil::readOptionalTextFile( folder.join( kInfoFileName ), text ) != ReadResult::Read )
            return false;
        outReport = BugReport{};
        StringUtil::forEachLine( text, [&]( string_view line )
        {
            string_view key;
            string_view value;
            if ( StringUtil::trySplitKeyValue( line, key, value ) == false )
                return;
            for ( const BugReportInternal::TextField& field : BugReportInternal::kArrTextRow )
            {
                if ( key == field._pKey )
                {
                    outReport.*field._pMember = string( value );
                    return;
                }
            }
            if ( key == BugReportInternal::kKeyInputFrames )
            {
                int32 frameCount = 0;
                if ( StringUtil::parseInt( value, frameCount ) && frameCount >= 0 )
                    outReport._inputFrameCount = static_cast<uint32>( frameCount );
            }
            else if ( key == BugReportInternal::kKeyInputSeconds )
            {
                (void)StringUtil::parseExactFloats( value, " ", &outReport._inputSeconds, 1 ); // 틀리면 0 — 표시용 길이다
            }
            else if ( key == BugReportInternal::kKeyPosition || key == BugReportInternal::kKeyRotation )
            {
                // 틀린 값이면 0 자리 — 폴더의 나머지는 그래도 읽되, 카메라가 원점으로 보이는 이유를 남긴다.
                const bool bPosition = key == BugReportInternal::kKeyPosition;
                if ( BugReportInternal::parseFloat3( value, bPosition ? outReport._cameraPosition : outReport._cameraRotationDegrees ) == false )
                    SW_LOG_WARNING_ID( "BugReport.BugReportReportValueNot", "BugReport report: '%#' value '%#' is not three numbers - the camera keeps 0,0,0", string( key ).c_str(), string( value ).c_str() );
            }
        } );
        return true;
    }

    bool BugReport::tryComputeFolderHash( const AbsolutePath& folder, uint64& outHash )
    {
        vector<AbsolutePath> listFile;
        if ( FileUtil::collectFiles( folder, {}, listFile, ScanDepth::Recursive ) == false )
            return false;
        VectorUtil::sort( listFile );
        Hasher        hasher;
        vector<uint8> bytes;
        for ( const AbsolutePath& filePath : listFile )
        {
            // 상대 경로를 같이 접는다(같은 바이트의 파일이 이름만 바뀌어도 다른 설정이다). 칸마다 길이를 앞에 두어 경로 "a" + 내용 "bc" 와 "ab" + "c" 를 가른다.
            const string_view relative = string_view( filePath.str() ).substr( MathUtil::min( filePath.str().size(), folder.str().size() ) );
            hasher.add( relative, TextCase::Exact );
            if ( FileUtil::readFile( filePath, bytes ).has_value() == false )
                return false;
            hasher.add( static_cast<uint64>( bytes.size() ) );
            hasher.add( bytes.data(), bytes.size() );
        }
        outHash = hasher.finish();
        return true;
    }

    vector<string> BugReport::findEnvironmentMismatches( const BugReport& recorded, const BugReport& current )
    {
        vector<string> listLine;
        for ( const BugReportInternal::TextField& field : BugReportInternal::kArrTextRow )
        {
            const string& recordedValue = recorded.*field._pMember;
            const string& currentValue  = current.*field._pMember;
            const bool    bCompared     = field._bEnvironment && recordedValue.empty() == false && currentValue.empty() == false;
            if ( bCompared == false || recordedValue == currentValue )
                continue;
            StringBuilder<constant::buffer::kMax256>::emplaceFormatTo( listLine, "%#: %# -> %#", field._pKey, recordedValue, currentValue );
        }
        return listLine;
    }

    BugReport::Inputs BugReport::makeInputs( string_view note )
    {
        Inputs inputs;
        inputs._report._note               = string( note );
        inputs._report._buildConfiguration = build::kConfigName;
        inputs._report._platform           = build::kPlatformName;
        inputs._report._target             = build::kTargetName;
        inputs._report._configHash         = BugReportInternal::computeConfigHash();
        inputs._executableName             = string( PathUtil::getFileNamePart( FileUtil::getExecutablePath().str() ) );
        inputs._root                       = BugReport::getRoot();
        inputs._localTime                  = WallClock::getLocalCalendarNow();
        inputs._bRequestScreenshot         = true;

        // 로거는 비동기다 — 비우지 않으면 bugreport 직전 줄이 사본에 없다.
        Logger::flushGlobalForCrash();
        ILogBackend* pSink = Logger::getGlobalBackend();
        if ( pSink != nullptr )
            inputs._logFilePath = FileUtil::toDiskPath( pSink->getLogFilePath() );

        if ( engine::EngineScopeUtil::isEveryEngineSubsystemBound() == false )
            return inputs;
        inputs._report._game           = engine::EngineScopeUtil::getSubsystem<PackEngineSettings>()._windowTitle;
        const FrameRenderer* pRenderer = engine::EngineScopeUtil::findSubsystem<FrameRenderer>();
        if ( pRenderer != nullptr && pRenderer->getDevice() != nullptr )
        {
            inputs._report._rhiBackend = pRenderer->getDevice()->getBackendName();
            // 플래그는 장치 이름을 글로 맞춰 고르지 않고 백엔드 형식에서 읽는다 — 이름 표가 WebGPU 를 빠뜨렸다.
            const utf8* pFlag   = RHIBackendCommandLine::findName( pRenderer->getDevice()->getBackendType() );
            inputs._backendFlag = pFlag != nullptr ? pFlag : "";
        }
        SceneSubsystem& sceneManager = engine::EngineScopeUtil::getSubsystem<SceneSubsystem>();
        Scene*          pScene       = sceneManager.getActiveScene();
        if ( pScene != nullptr )
        {
            inputs._pSceneManager          = &sceneManager;
            inputs._report._scenePath      = pScene->getSourcePath();
            inputs._report._sceneHash      = BugReportInternal::computeSceneHash( pScene->getSourcePath() );
            const CameraComponent* pCamera = BugReportInternal::findViewCamera( *pScene );
            if ( pCamera != nullptr )
            {
                inputs._report._cameraPosition        = pCamera->getCameraPosition();
                inputs._report._cameraRotationDegrees = BugReportInternal::computeRotationDegrees( pCamera->getCameraForward() );
            }
        }
        inputs._pFrameProfiler                   = &engine::EngineScopeUtil::getSubsystem<FrameProfilerSubsystem>();
        const DevToolsHostSubsystem* const pHost = engine::EngineScopeUtil::findSubsystem<DevToolsHostSubsystem>();
        if ( pHost != nullptr && pHost->getSessionInput().getFrameCount() > 0 )
        {
            const ReplayRawInputTrack& recording = pHost->getSessionInput();
            inputs._pInputRecording              = &recording;
            inputs._report._inputFrameCount      = recording.getFrameCount();
            inputs._report._inputSeconds         = recording.getTotalDuration();
        }
        inputs._bEditor = engine::EngineScopeUtil::getSubsystem<CommandLine>().isFlagGiven( DevOnlyArguments::kEnableEditor );
        return inputs;
    }

    bool BugReport::capture( const Inputs& inputs, AbsolutePath& outFolder )
    {
        outFolder                    = {};
        const AbsolutePath directory = BugReportInternal::makeUniqueFolder( inputs._root, inputs._localTime );
        if ( directory.empty() )
        {
            SW_LOG_WARNING_ID( "BugReport.BugreportCouldNotCreate", "bugreport: could not create a folder under '%#'", inputs._root.str() );
            return false;
        }

        const BugReport& report = inputs._report;
        if ( report.writeInfo( directory ) == false )
        {
            SW_LOG_WARNING_ID( "BugReport.BugreportCouldNotWrite", "bugreport: could not write '%#'", directory.join( kInfoFileName ).str() );
            return false;
        }

        if ( inputs._bRequestScreenshot )
            ScreenshotRequestQueueSubsystem::requestScreenshot( directory.join( kScreenshotFileName ) );
        if ( inputs._logFilePath.empty() == false && FileUtil::copyFile( inputs._logFilePath, directory.join( kLogFileName ) ).has_value() == false )
            SW_LOG_WARNING_ID( "BugReport.BugreportLogFileCould", "bugreport: the log file could not be copied" );
        if ( inputs._pFrameProfiler != nullptr )
        {
            // 타임라인 기록이 켜져 있었으면 최근 프레임의 시간축을 같이 담는다(꺼져 있으면 조용히 건너뛴다).
            const DevCommandResult saved = ProfilerTraceFile::saveRecentFrames( *inputs._pFrameProfiler, ProfilerTimeline::kFrameCapacity - 1, directory.join( kTraceFileName ), ProfilerTraceMeta::makeCurrent( ProfilerTraceFile::getProcessName() ) );
            if ( saved.has_value() )
                SW_LOG_INFO_ID( "BugReport.BugreportTimelineTraceSaved", "bugreport: timeline trace saved (%#)", *saved );
        }
        if ( inputs._pInputRecording != nullptr && inputs._pInputRecording->getFrameCount() > 0 )
        {
            if ( inputs._pInputRecording->saveToFile( directory.join( kInputFileName ) ) == false )
                SW_LOG_WARNING_ID( "BugReport.BugreportInputCould", "bugreport: the input recording could not be saved" );
            else
                SW_LOG_INFO_ID( "BugReport.InputSaved", "bugreport: input recording saved (%# frames, %.3f s)", report._inputFrameCount, report._inputSeconds );
        }
        if ( inputs._pSceneManager != nullptr )
        {
            if ( inputs._pSceneManager->saveActiveSceneCopy( directory.join( kSceneFileName ) ) == false )
                SW_LOG_WARNING_ID( "BugReport.BugreportSceneCopyCould", "bugreport: the scene copy could not be saved" );
        }

        // 폴더는 콘솔 낱말 하나로 묶는다(안쪽 `\"`). 묶지 않으면 공백 든 경로가 낱말 여럿으로 갈려 goto 가 거절한다.
        StringBuilder<constant::buffer::kMax1024> repro;
        repro.appendFormat( "\"%#\"", inputs._executableName );
        if ( inputs._backendFlag.empty() == false )
            repro.appendFormat( " -%#", inputs._backendFlag );
        if ( inputs._bEditor )
            repro.append( " -EnableEditor" );
        repro.appendFormat( " -%#=\"bugreport.goto \\\"%#\\\"\"\n", SW_GLOBAL_VARIABLE_NAME( gv_devConsoleExec ), directory.str() );
        if ( FileUtil::writeFile( directory.join( kReproFileName ), repro.view() ).has_value() == false )
            SW_LOG_WARNING_ID( "BugReport.BugreportCouldNotWrite2", "bugreport: could not write the repro command" );

        SW_LOG_INFO_ID( "BugReport.Saved", "Bug report saved to %# (note: %#)", directory.str(), report._note );
        outFolder = directory;
        return true;
    }

    AbsolutePath BugReport::getRoot()
    {
        const ProcessRoots& roots = ProcessRoots::get();
        return ( roots._bRunFromParent == 1 ? roots._run : roots._output ).join( constant::path::kOutputFolders._pBugReports );
    }

    DevCommandResult BugReport::goTo( SceneSubsystem& sceneManager, string_view folderPath )
    {
        const AbsolutePath folder = folderPath.empty() ? TimeLabelFolder::findLatest( BugReport::getRoot() ) : FileUtil::toDiskPath( folderPath );
        BugReport          report;
        if ( folder.empty() || readInfo( folder, report ) == false )
            return DevCommandFailure::makeFormat( "bugreport.goto: no BugReport folder at '%#'", folder.str() );
        return BugReportInternal::moveTo( sceneManager, folder, report );
    }

    SW_DEV_COMMAND( BugReport, "bugreport", "bugreport [note...]", "Collect a bug report (info, screenshot, log, scene copy, repro) under BugReports/<time>",
                    &BugReportInternal::runBugReport );
    SW_DEV_COMMAND( BugReportInputStart, "bugreport.input.start", "bugreport.input.start <frames>",
                    "Start the session input recording that the next bugreport saves (fixed capacity; stops itself at <frames>)",
                    &BugReportInternal::runInputStart );
    SW_DEV_COMMAND( BugReportInputStop, "bugreport.input.stop", "bugreport.input.stop", "Stop the session input recording (the frames stay for the next bugreport)",
                    &BugReportInternal::runInputStop );
    SW_DEV_COMMAND( BugReportReplay, "bugreport.replay", "bugreport.replay [folder]",
                    "bugreport.goto, then play the folder's input.swreplay as exclusive virtual input (warns when the environment differs)",
                    &BugReportInternal::runReplay );
    SW_DEV_COMMAND( BugReportGoto, "bugreport.goto", "bugreport.goto [folder]", "Open the scene of a BugReport folder (default: the latest) and move the view camera there",
                    &BugReportInternal::runBugReportGoto );
} // namespace sw
