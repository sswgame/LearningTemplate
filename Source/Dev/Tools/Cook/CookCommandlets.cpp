#include "pch.h"

#include "Core/CommandLine/CommandLine.h"
#include "Core/Container/unordered_map.h"
#include "Core/Container/unordered_set.h"
#include "Core/Container/vector.h"
#include "Core/File/FileUtil.h"
#include "Core/File/ProcessRoots.h"
#include "Core/Log/Logger.h"
#include "Core/String/StringUtil.h"
#include "Core/Time/MonotonicClock.h"

#include "Dev/Engine/Diagnostics/Automation/IAutomationRuntime.h"
#include "Dev/Tools/Cook/CookCache.h"
#include "Dev/Tools/Cook/CookReflectionDigest.h"
#include "Dev/Tools/Cook/IShaderCookProvider.h"
#include "Dev/Tools/Cook/LocalizationCooker.h"
#include "Dev/Tools/Cook/PackCooker.h"
#include "Dev/Tools/Cook/PackPatchBuilder.h"
#include "Dev/Tools/Cook/PrefabCooker.h"
#include "Dev/Tools/Cook/SceneCooker.h"
#include "Dev/Tools/Cook/SceneNavigationCooker.h"
#include "Dev/Tools/Cook/VertexAnimationCooker.h"
#include "Dev/Tools/DevToolsArguments.h"

#include "Engine/Animation/Scene/AnimationCrowd.h"
#include "Engine/Base/CommandletRegistration.h"
#include "Engine/Base/Subsystem/EngineSubsystems.h"
#include "Engine/Data/Content/AssetPaths.h"
#include "Engine/Data/Content/ContentHash.h"
#include "Engine/Data/Content/Pack/PackPatchManifest.h"
#include "Engine/Data/Serialization/Compose/AssetTags.h"
#include "Engine/Platform/Input/Map/InputMapSourceList.h"
#include "Engine/Rendering/Graphics/RHI/RHI.h"
#include "Engine/Rendering/Graphics/RHI/RHIBackendInfo.h"
#include "Engine/Rendering/Graphics/Shader/Compile/ShaderCooker.h"
#include "Engine/Rendering/Graphics/Shader/Compile/ShaderRequestLog.h"
#include "Engine/System/Config/ConfigSubsystem.h"
#include "Engine/System/Config/EngineConfig.h"
#include "Engine/System/Config/EngineDefaultAssets.h"
#include "Engine/System/Config/GameConfig.h"
#include "Engine/System/Config/Pack/PackConfig.h"
#include "Engine/System/Config/Pack/PackStorageSettings.h"
#include "Engine/World/Scene/SceneSubsystem.h"

#include "Foundation/Network/Security/INetSecurityProvider.h"
#include "Foundation/Reflection/TypeInfo.h"
#include "Foundation/Reflection/TypeRegistry.h"

namespace sw
{
    namespace
    {
        /** @brief 쿠킹 명령줄(`--cook-*` · `--verify-shaders` · `-make-patch`)의 헤드리스 작업입니다. 배포 구성은 DevTools 를 짓지 않아 굽지 않는다 — 배포 팩은 호스트 개발 빌드가 굽는다(cmake/Modules/Build/CookTargets.cmake). */
        struct CookCommandletsInternal
        {
            /**
             * @brief 씬 · 프리팹 · VAT · 내비메시 · 이진 번역 표를 @p cookedDir 에 베이크합니다. 하나라도 실패하면 false 입니다. 모두 성공하면 이번 쿠킹이 요청하지 않은 옛 출력(사라진 소스의 것)을 스테이징에서 지웁니다.
             * @details 씬 오브젝트 상태를 바이너리로 구우려면 리플렉션이 필요하고, 그것은 엔진 안에만 있다. 형식과 규칙을 쓰는 곳이 엔진 하나다.
             *          @p bCrowdSettingsLoaded 가 거짓이면 코드 기본 프레임율로 베이크하지 않고 VAT 베이크를 실패로 센다(군중 표는 쿠킹 세션 전에 읽는다 — 작업 키의 설정이다).
             *          @p featureCheck 는 세션 밖에서 한 번 구한 렌더 기능 대조다(팩을 구우면 팩이 담는 원본으로 좁힌다). 씬 · 프리팹 쿠킹이 같은 값을 쓴다.
             */
            [[nodiscard]] static bool cookScenes( const AbsolutePath& cookedDir, const CookCache& cookStore, const uint64 reflectionDigest, const AnimationCrowdSettings& crowdSettings,
                                                  bool bCrowdSettingsLoaded, const ShippedRenderFeatureCheck& featureCheck )
            {
                const AbsolutePath contentRoot      = engine::EngineScopeUtil::getSubsystem<AssetPaths>().getRootFolderPath();
                uint32             sceneFailedCount = 0;
                // 쿠킹용 씬도 런타임 씬과 같은 엔진 서비스 묶음(씬 매니저의 것 — 의존 칸에 있다)으로 짓는다.
                const SceneEngineSubsystems& sceneServices = engine::EngineScopeUtil::getSubsystem<SceneSubsystem>().getSceneEngineSubsystems();
                // 쿠커별 시간(`Headless.CookStageTimes`) — 씬 쿠킹 병렬화가 빌드 시간을 줄일 수 있는지의 근거다.
                Stopwatch    stageStopwatch;
                const uint32 sceneCount        = SceneCooker::cookAllScenes( sceneServices, contentRoot, cookedDir, cookStore, reflectionDigest, featureCheck, sceneFailedCount );
                const int64  sceneMs           = stageStopwatch.getElapsed().toMilliseconds();
                uint32       prefabFailedCount = 0;
                stageStopwatch.restart();
                const uint32 prefabCount                = PrefabCooker::cookAll( contentRoot, cookedDir, cookStore, reflectionDigest, featureCheck, prefabFailedCount );
                const int64  prefabMs                   = stageStopwatch.getElapsed().toMilliseconds();
                uint32       vertexAnimationFailedCount = bCrowdSettingsLoaded ? 0u : 1u;
                stageStopwatch.restart();
                const uint32 vertexAnimationCount =
                    bCrowdSettingsLoaded
                        ? VertexAnimationCooker::cookAll( contentRoot, cookedDir, crowdSettings._vertexAnimationFramesPerSecond, cookStore, vertexAnimationFailedCount )
                        : 0u;
                const int64 vertexAnimationMs = stageStopwatch.getElapsed().toMilliseconds();
                // 내비메시 — 표면이 놓인 씬마다 런타임 베이크와 같은 함수로 `<씬>.navmesh` 를 쓴다.
                uint32 navMeshFailedCount = 0;
                stageStopwatch.restart();
                const uint32 navMeshCount = SceneNavigationCooker::cookAll( sceneServices, contentRoot, cookedDir, cookStore, reflectionDigest, navMeshFailedCount );
                const int64  navMeshMs    = stageStopwatch.getElapsed().toMilliseconds();
                // 이진 번역 표 — 배포본은 저작 XML 대신 조회 사슬의 표만 읽는다(감사 A-16).
                uint32 localizationFailedCount = 0;
                stageStopwatch.restart();
                const uint32 localizationCount = LocalizationCooker::cookAll( contentRoot, cookedDir, cookStore, localizationFailedCount );
                SW_LOG_INFO_ID( "Headless.CookStageTimes", "Cook stage times: scenes %# ms, prefabs %# ms, vertex animations %# ms, navmeshes %# ms, localization tables %# ms", sceneMs,
                                prefabMs, vertexAnimationMs, navMeshMs, stageStopwatch.getElapsed().toMilliseconds() );
                SW_LOG_INFO_ID( "Headless.CookedScenesFailuresPrefabs", "Cooked %# scenes (%# failures), %# prefabs (%# failures), %# vertex animations (%# failures), "
                                                                        "%# navmeshes (%# failures), %# localization tables (%# failures).",
                                sceneCount, sceneFailedCount, prefabCount, prefabFailedCount, vertexAnimationCount,
                                vertexAnimationFailedCount, navMeshCount, navMeshFailedCount, localizationCount, localizationFailedCount );
                const bool bFailed = sceneCount == 0 || sceneFailedCount > 0 || prefabFailedCount > 0 || vertexAnimationFailedCount > 0 ||
                                     navMeshFailedCount > 0 || localizationFailedCount > 0;
                if ( bFailed )
                    return false;
                // 사라진 소스의 옛 쿠킹본이 스테이징에 남으면 팩에 실린다 — 다섯 쿠커가 모두 성공한 뒤에만(돌지 않은 쿠커의 출력을 지우지 않게) 요청에 없는 출력을 치운다.
                uint32       removeFailedCount = 0;
                const uint32 removedCount      = cookStore.removeUnrequestedOutputs( cookedDir, removeFailedCount );
                SW_LOG_INFO_ID( "Headless.RemovedUnrequestedOutputs", "Removed %# unrequested cooked outputs (%# failures).", removedCount, removeFailedCount );
                return removeFailedCount == 0;
            }

            /** @brief 팩에 담을 셰이더 바이너리의 백엔드입니다 — 명령줄 백엔드(`-dx12` …), 없으면 엔진 설정의 `_defaultRHI` 입니다. */
            static RHIBackend resolveShaderTarget( const CommandLine& commandLine )
            {
                RHIBackend backend = engine::EngineScopeUtil::getSubsystem<EngineConfig>()._window._defaultRHI;
                RHIBackend commandLineBackend{};
                if ( RHI::tryGetCommandLineBackend( commandLine, commandLineBackend ) )
                    backend = commandLineBackend;
                return backend;
            }

            /**
             * @brief 명령줄 백엔드 플래그(`-dx12 -vk` …, 여럿 줄 수 있다)가 고른 셰이더 형식을 쿠킹 표 순서로 @p outListFormat 에 담습니다. 플래그가 없으면 `-gv_rhiBackend` 하나,
             *        그것도 없으면 쿠킹 표의 모든 백엔드를 담고 false 입니다.
             * @details 셰이더 굽기 · 판정은 형식 여럿을 한 프로세스에서 요청 열거 한 번으로 돈다(`IShaderCookProvider::cookAllShaders`). 백엔드 하나를 고르는 기동(`RHI::tryGetCommandLineBackend`)과 같은 플래그다.
             *          굽기와 판정이 기본 목록을 이 함수 하나에서 받는다. 굽기만 손으로 적은 넷(WebGPU 빠짐)을 쓰면 인자 없이 굽고 판정할 때 WebGPU 폴더가 없어 판정이 진다.
             */
            static bool collectShaderTargets( const CommandLine& commandLine, vector<RHIBackend>& outListFormat )
            {
                outListFormat.clear();
                for ( const RHIBackendInfo& info : RHIBackendInfoTable::kArrInfo )
                {
                    if ( commandLine.isFlagGiven( info._pCommandLineName ) )
                        outListFormat.push_back( info._backend );
                }
                RHIBackend commandLineBackend{};
                if ( outListFormat.empty() && RHI::tryGetCommandLineBackend( commandLine, commandLineBackend ) )
                    outListFormat.push_back( commandLineBackend );
                if ( outListFormat.empty() == false )
                    return true;
                for ( const RHIBackendInfo& info : RHIBackendInfoTable::kArrInfo )
                {
                    outListFormat.push_back( info._backend );
                }
                return false;
            }

            /** @brief 쿠킹 스테이징 폴더(`-cooked-dir`)입니다. 주지 않으면 빈 경로입니다. */
            static AbsolutePath readCookedDir( const CommandLine& commandLine )
            {
                AbsolutePath cookedDir;
                commandLine.overrideIfGiven( DevToolsArguments::kCookedDir, cookedDir );
                return cookedDir;
            }

            /** @brief 셰이더 쿠킹 창구입니다(렌더러). 렌더러를 짓지 않는 구성(전용 서버)에서 셰이더 작업을 청했으면 오류를 남기고 nullptr 입니다. */
            static IShaderCookProvider* requireShaderCookProvider( const utf8* pTask )
            {
                IShaderCookProvider* const pService = IShaderCookProvider::find();
                if ( pService == nullptr )
                    SW_LOG_ERROR_ID( "Headless.ShaderCookerNotBuilt", "%#: this build has no shader cooker (the renderer is not built - dedicated server target)", pTask );
                return pService;
            }

            /**
             * @brief 팩 쿠킹의 입력 가운데 명령줄 · 엔진 설정에서 오는 칸입니다. `_listStoredExtension` · `_mapRequestedShaderBinary` 는 부르는 쪽이 채운다.
             * @details 셰이더 굽기 앞의 리치(`PackCooker::collectReachedAssets`)와 팩 단계(`cookAllPacks`)가 이 값 하나를 본다 — 갈리면 굽지 않은 변형을 팩이 찾는다.
             *          빌드 타깃은 쿠킹하는 호스트다(`Engine::initialize` 의 `setHostTarget` 과 같은 규칙) — 전용 서버(`Server`)가 굽은 팩은 서버가 읽지 않는 종류를 뺀다.
             */
            static PackCooker::CookParams makePackCookParams( const CommandLine& commandLine, bool bDedicatedServer, const AbsolutePath& cookedDir )
            {
                PackCooker::CookParams params;
                params._projectRoot        = ProcessRoots::get()._project; // 참조 칸 표(`Config/Dev/AssetReferenceFields*.json`) — 쓰는 것만 담는 고르기가 읽는다
                params._contentRoot        = engine::EngineScopeUtil::getSubsystem<AssetPaths>().getRootFolderPath();
                params._listSearchPriority = engine::EngineScopeUtil::getSubsystem<AssetPaths>().getSearchPriority();
                params._cookedDir          = cookedDir;
                commandLine.overrideIfGiven( DevToolsArguments::kPackDir, params._packOutputDir ); // 비면 cookAllPacks 가 오류로 멈춘다
                commandLine.overrideIfGiven( DevToolsArguments::kCookDLC, params._onlyDLC );
                commandLine.overrideIfGiven( DevToolsArguments::kDLCBase, params._releasedBaseRecordPath ); // `-cook-dlc` 없이 주면 cookAllPacks 가 오류로 멈춘다
                params._shaderFolder = string( ShaderCooker::getSubfolderForFormat( resolveShaderTarget( commandLine ) ) );
                params._buildTarget  = bDedicatedServer ? BuildTarget::Server : BuildTarget::Client;
                // 실행기가 없는 구성(Shipping · 전용 서버)은 실행기가 스스로 등록하지 않는다 — 그 구성이 굽는 팩에는 시나리오를 담지 않는다.
                // 배포 대상의 팩(`-pack-for-shipping`)도 담지 않는다 — 교차 빌드(Android · 웹)는 호스트 개발 App(실행기가 있다)이 굽는다.
                const bool bShippingPack   = commandLine.isArgumentProvided( DevToolsArguments::kPackForShipping );
                const bool bHasAutomation  = engine::EngineScopeUtil::findSubsystem<IAutomationRuntime>() != nullptr;
                params._bIncludeAutomation = bHasAutomation && bShippingPack == false;
                // 청크 목록의 팩 SHA-256 은 GameFramework 가 공개한 제공자로 센다. 없으면 미루는 청크를 쓰는 쿠킹이 목록 단계에서 멈춘다(`PackCooker.ChunkDigestProviderMissing`).
                params._pDigestProvider = engine::EngineScopeUtil::findSubsystem<INetSecurityProvider>();
                return params;
            }

            /**
             * @brief 팩에 담을 셰이더를 쿠킹 스테이징에 굽고(바뀐 것만 — 내용 해시) 소스와 맞는지 판정합니다. 맞지 않으면 false 입니다.
             * @details 쿠킹본은 소스 트리가 아니라 스테이징에만 있으므로 팩을 구울 때 늘 굽는다 — 굽지 않은 채 팩을 만들면 셰이더 없는 팩이 된다.
             *          `CookSession` 을 열기 전에 부른다 — 셰이더 쿠커는 엔진 기본 에셋 같은 에셋을 `CookJob` 밖에서 읽는데, 세션 안에서는 그 읽기가 실패한다.
             *          팩이 담을 원본(@p uniqueReachedAsset — `PackCooker::collectReachedAssets`)에 출처가 하나도 닿지 않은 변형은 굽지 않는다(팩 단계의 `isStrippedShaderVariant` 와 같은 판정).
             *          쿠킹 요청이 만드는 바이너리와 그 출처도 같은 까닭으로 여기서 모아 @p outMapRequestedBinary 로 돌려준다(팩 단계는 받기만 한다).
             */
            [[nodiscard]] static bool cookShadersForPack( const CommandLine& commandLine, const unordered_set<string>& uniqueReachedAsset, const AbsolutePath& cookedDir,
                                                          PackShaderBinaryMap& outMapRequestedBinary )
            {
                // 셰이더 쿠커는 렌더러에 있다 — 렌더러를 짓지 않는 구성(전용 서버)의 팩에는 셰이더 바이너리가 없어 할 일이 없다.
                IShaderCookProvider* const pService = IShaderCookProvider::find();
                if ( pService == nullptr )
                    return true;
                if ( pService->cookShadersForPack( cookedDir, resolveShaderTarget( commandLine ), uniqueReachedAsset, outMapRequestedBinary ) == false )
                {
                    SW_LOG_ERROR_ID( "Headless.CookedShadersDoNot", "Cooked shaders do not match their sources - a Shipping build has no runtime compiler, so packing stops" );
                    return false;
                }
                return true;
            }

            /**
             * @brief 팩을 베이크합니다. 셰이더 굽기 · 판정은 세션 앞의 `cookShadersForPack` 이 끝냈고, @p params 는 그때와 같은 값에 요청 바이너리 · 저장 방식을 채운 것이다.
             */
            [[nodiscard]] static bool cookPacks( const CommandLine& commandLine, const PackConfig& packConfig, const PackCooker::CookParams& params, const CookCache& cookStore )
            {
                uint32 packCount = 0;
                if ( PackCooker::cookAllPacks( packConfig, params, cookStore, packCount ) == false )
                    return false;
                if ( params._onlyDLC.empty() == false )
                    return true; // 빌드 기록은 본편 빌드의 것이다 — DLC 팩은 패치 목록에 들지 않는다(`PackPatchBuilder`)
                // 설치된 빌드의 출처 — 시작 마운트가 패치를 적용할 때 이 빌드부터 이어지는 사슬을 찾는다. 빌드 번호를 안 주면 패치를 쓰지 않는 빌드이며, 기록을 남기지 않는 대신
                // `PackPatchMode::None` 을 명시한 기록을 남긴다(기록이 없는 폴더와 구별되고, 그 폴더에 패치 목록이 있으면 시작 마운트가 오류로 멈춘다).
                string build;
                commandLine.overrideIfGiven( DevToolsArguments::kPackBuild, build );
                if ( build.empty() )
                    return PackPatchBuilder::writeNoPatchingRecord( params._packOutputDir.join( PackBuildRecord::kFileName ) );
                return PackPatchBuilder::writeBuildRecord( params._packOutputDir, build, params._packOutputDir.join( PackBuildRecord::kFileName ) );
            }

            /** @brief 팩 쿠킹 설정을 읽습니다. 없거나 틀리면 오류를 남기고 false 입니다(팩 쿠킹 · 패치 만들기가 함께 쓴다). */
            [[nodiscard]] static bool readPackConfig( PackConfig& outConfig )
            {
                expected<PackConfig> config = ConfigSubsystem::readConfig( PackConfig::kConfigFile );
                if ( config.has_value() == false )
                {
                    SW_LOG_ERROR_ID( "Headless.PackConfigMissingInvalid", "Pack config: %#", config.error() );
                    return false;
                }
                outConfig = std::move( *config );
                return true;
            }

            /**
             * @brief 팩 목록 서명자를 `-patch-sign-key` 에서 만듭니다. 키를 주지 않으면 @p outSigner 를 비운 채(서명하지 않는다) true 입니다.
             * @details 개인 키는 저장소 밖 파일에서만 읽는다. 키를 줬는데 읽지 못하거나 제공자가 없으면 서명 없는 산출물로 대신 만들지 않고 false 로 멈춘다.
             *          제공자는 GameFramework 가 프로세스 범위에 공개한 모듈 서브시스템의 멤버다(`OpenSSLNetSecuritySubsystem` 이 든 `OpenSSLNetSecurityProvider`).
             *          패치 목록(`runMakePatch`)과 청크 목록(팩 쿠킹)이 같은 키로 서명한다 — 런타임은 둘 다 `PackPatchTrust` 하나로 확인한다.
             */
            [[nodiscard]] static bool tryReadSigner( const CommandLine& commandLine, optional<PackPatchSigner>& outSigner )
            {
                outSigner.reset();
                AbsolutePath signKeyPath;
                commandLine.overrideIfGiven( DevToolsArguments::kPatchSignKey, signKeyPath );
                if ( signKeyPath.empty() )
                    return true;
                INetSecurityProvider* const pProvider = engine::EngineScopeUtil::findSubsystem<INetSecurityProvider>();
                if ( pProvider == nullptr )
                {
                    SW_LOG_ERROR_ID( "Headless.PatchSignKeyGiven", "-patch-sign-key was given but no INetSecurityProvider is published (GameFramework is not loaded) - nothing is signed or written" );
                    return false;
                }
                string     keyPEM;
                const bool bKeyRead = FileUtil::readTextFile( signKeyPath, keyPEM ).has_value() && keyPEM.empty() == false;
                if ( bKeyRead )
                    outSigner.emplace( *pProvider, keyPEM );
                StringUtil::wipeSecret( keyPEM ); // 읽은 그릇은 비밀 형식으로 옮긴 뒤 지운다
                if ( bKeyRead == false )
                {
                    SW_LOG_ERROR_ID( "Headless.PatchSignKeyFile", "-patch-sign-key file '%#' could not be read or is empty - nothing is signed or written", signKeyPath.str() );
                    return false;
                }
                return true;
            }

            /**
             * @brief 새 빌드의 팩(`-pack-dir`)과 이전 빌드의 내용 목록(`-patch-base`)으로 패치를 `-patch-dir` 에 만듭니다. 패치 팩의 압축은 팩 쿠킹 설정과 같습니다.
             */
            [[nodiscard]] static bool runMakePatch( const CommandLine& commandLine )
            {
                PackPatchBuilder::BuildParams params;
                commandLine.overrideIfGiven( DevToolsArguments::kPackDir, params._packsFolder ); // 비면 makePatch 가 오류로 멈춘다
                commandLine.overrideIfGiven( DevToolsArguments::kPatchBase, params._previousRecordPath );
                commandLine.overrideIfGiven( DevToolsArguments::kPackBuild, params._newBuild );
                commandLine.overrideIfGiven( DevToolsArguments::kPatchDir, params._outputFolder );
                if ( tryReadSigner( commandLine, params._signer ) == false )
                    return false;
                PackConfig packConfig;
                if ( readPackConfig( packConfig ) == false )
                    return false;
                packConfig._compression.applyTo( params._writerDesc );
                return PackPatchBuilder::makePatch( params );
            }

            static bool isCookShadersRequested( const CommandLine& commandLine ) { return commandLine.isFlagGiven( DevToolsArguments::kCookShaders ); }

            /** @brief 셰이더 쿠킹은 렌더러의 일이다(`IShaderCookProvider`) — 렌더러를 짓지 않는 구성은 쿠커가 없다는 오류로 멈춘다. */
            static bool runCookShadersTask( CommandletRegistration::Context& context )
            {
                const CommandLine& commandLine = context._commandLine;
                const AbsolutePath cookedDir   = readCookedDir( commandLine );
                // `-shader-request-dir` 는 모든 퍼뮤테이션 대신 실행이 굽지 않아 진 요청의 기록만 컴파일해 셰이더 DDC 를 채운다 — 쿠킹본(스테이징 · 매니페스트 · 스탬프)은 쓰지 않는다.
                AbsolutePath requestDir;
                if ( commandLine.tryGetArgument( DevToolsArguments::kShaderRequestDir, requestDir ) )
                    return ShaderRequestLog::warmFromFolder( requestDir );
                // `-cook-development-shaders` 는 개발 실행이 쓰는 변형을 열거해 같은 DDC 를 채운다. 실행은 캐시 미스를 컴파일하지 않으므로 검증이 시작에 한 번 돌린다.
                if ( commandLine.isFlagGiven( DevToolsArguments::kCookDevelopmentShaders ) )
                {
                    IShaderCookProvider* const pDevelopmentService = requireShaderCookProvider( "--cook-shaders -cook-development-shaders" );
                    return pDevelopmentService != nullptr && pDevelopmentService->bakeDevelopmentShaders();
                }
                // `-shader-plan` 은 컴파일 계획만 쓴다 — 워크트리가 이 계획으로 셰이더를 dxc · fxc 에 넣어 본다(`py -3 -m Scripts shader-syntax-check`).
                AbsolutePath planFile;
                if ( commandLine.tryGetArgument( DevToolsArguments::kShaderPlan, planFile ) )
                {
                    IShaderCookProvider* const pPlanService = requireShaderCookProvider( "--cook-shaders -shader-plan" );
                    return pPlanService != nullptr && pPlanService->writeCompilePlan( planFile );
                }
                SW_LOG_INFO_ID( "Headless.StartingHeadlessCookShaders", "Starting Headless (CookShaders) -> '%#'...", cookedDir.str() );
                // 명령줄 백엔드(`-dx12 -vk` …)를 주면 그 형식들만, 주지 않으면 쿠킹 표의 모든 형식을 굽는다(판정과 같은 목록).
                vector<RHIBackend> listFormat;
                (void)collectShaderTargets( commandLine, listFormat );
                // `-cook-shaders-sample` 은 표본 규칙(`Config/Dev/DevConfig.json:_shaderCookSample`)이 고른 요청만 빈 스테이징에 굽는다(빈 캐시에서 다시 굽는 길의 테스트).
                const ShaderCookScope      scope    = commandLine.isFlagGiven( DevToolsArguments::kCookShadersSample ) ? ShaderCookScope::Sample : ShaderCookScope::All;
                IShaderCookProvider* const pService = requireShaderCookProvider( "--cook-shaders" );
                return pService != nullptr && pService->cookAllShaders( cookedDir, listFormat, scope ); // 비면 쿠커가 오류로 멈춘다. 팩 리치 없이 요청을 모두 굽는다
            }

            /** @brief 쿠킹 인자(씬 · 팩 · 전부) 중 하나라도 주어졌는지입니다. */
            static bool isCookRequested( const CommandLine& commandLine )
            {
                return commandLine.isFlagGiven( DevToolsArguments::kCookScenes ) || commandLine.isFlagGiven( DevToolsArguments::kCookPacks ) ||
                       commandLine.isFlagGiven( DevToolsArguments::kCookAll );
            }

            /** @brief 셰이더 판정만이다 — 쿠킹과 함께 주어지면 쿠킹이 판정을 포함하므로 청하지 않은 것으로 본다. */
            static bool isVerifyShadersRequested( const CommandLine& commandLine )
            {
                return commandLine.isFlagGiven( DevToolsArguments::kVerifyShaders ) && isCookRequested( commandLine ) == false;
            }

            /** @brief 셰이더 판정 — 쿠킹 스테이징(`-cooked-dir`)의 쿠킹 표 모든 백엔드를 본다. 고치지 않는다. */
            static bool runVerifyShadersTask( CommandletRegistration::Context& context )
            {
                const CommandLine& commandLine = context._commandLine;
                const AbsolutePath cookedDir   = readCookedDir( commandLine );
                // 굽기와 같은 규칙 — 명령줄 백엔드(`-dx12 -vk` …)를 주면 그 형식들만, 주지 않으면 모든 백엔드를 본다(그 형식만 구운 폴더를 다른 형식으로 판정하지 않는다).
                vector<RHIBackend>         listFormat;
                const bool                 bCommandLineBackend = collectShaderTargets( commandLine, listFormat );
                IShaderCookProvider* const pService            = requireShaderCookProvider( "--verify-shaders" );
                const bool                 bAllCurrent         = pService != nullptr && pService->validateCookedShaders( cookedDir, listFormat );
                if ( bAllCurrent )
                    SW_LOG_INFO_ID( "Headless.CookedShaderBinariesMatch", "Cooked shader binaries in '%#' match their sources for %#", cookedDir.str(), bCommandLineBackend ? "the command-line backends" : "every backend" );
                return bAllCurrent;
            }

            static bool isMakePatchRequested( const CommandLine& commandLine ) { return commandLine.isFlagGiven( DevToolsArguments::kMakePatch ); }

            /** @brief 패치 만들기(`-make-patch`) — 베이크한 팩끼리만 보므로 씬 쿠킹도 에셋 로드도 필요 없다. 로그와 명령줄이 있는 이 단계에서 한다. */
            static bool runMakePatchTask( CommandletRegistration::Context& context )
            {
                SW_LOG_INFO_ID( "Headless.StartingHeadlessMakePatch", "Starting Headless (MakePatch)..." );
                return runMakePatch( context._commandLine );
            }

            /** @brief 씬 · 팩 쿠킹도 같은 자리다. 씬 오브젝트 상태를 바이너리로 구우려면 리플렉션이 필요하고 그것은 엔진 안에만 있다. 팩은 그 산출물을 함께 담는다. */
            static bool runCookTask( CommandletRegistration::Context& context )
            {
                const CommandLine& commandLine = context._commandLine;
                const bool         bCookPacks  = commandLine.isFlagGiven( DevToolsArguments::kCookPacks );
                const bool         bCookAll    = commandLine.isFlagGiven( DevToolsArguments::kCookAll );
                const bool         bCookScenes = commandLine.isFlagGiven( DevToolsArguments::kCookScenes );
                const AbsolutePath cookedDir   = readCookedDir( commandLine );
                if ( cookedDir.empty() )
                {
                    SW_LOG_ERROR_ID( "Headless.CookingNeedsCookedDir", "Cooking needs -cooked-dir=<folder> (the staging folder of cooked scenes and prefabs)" );
                    return false;
                }
                // 교차 쿠킹(호스트 App 이 Android · 웹 팩을 굽는다)은 대상 플랫폼의 조건을 푼다 — 주지 않으면 이 기계의 플랫폼이다(`Engine` 기동). 쿠킹 입력을 읽기 전에 둔다.
                string cookPlatform;
                commandLine.overrideIfGiven( DevToolsArguments::kCookPlatform, cookPlatform );
                if ( cookPlatform.empty() == false && engine::EngineScopeUtil::getSubsystem<AssetTags>().setAxisValue( AssetTags::kPlatformAxis, cookPlatform ) == false )
                    return false; // 모르는 플랫폼 — 이유는 setAxisValue 가 남겼다
                SW_LOG_INFO_ID( "Headless.StartingHeadlessCook", "Starting Headless (Cook%#) -> '%#'...", bCookAll ? "All" : ( bCookPacks ? "Packs" : "Scenes" ), cookedDir.str() );
                AnimationCrowdSettings crowdSettings{};
                const bool             bCrowdSettingsLoaded = crowdSettings.loadFromAsset( AssetID{ engine::EngineScopeUtil::getSubsystem<EngineDefaultAssets>()._animationCrowdSettings.get() } );
                expected<CookCache>    localCookCache       = CookCache::makeLocal();
                if ( localCookCache.has_value() == false )
                {
                    SW_LOG_ERROR_ID( "Headless.CookCacheUnavailable", "Cooking stopped: %#", localCookCache.error() );
                    return false;
                }
                const CookCache& cookStore = *localCookCache;
                // 앞 쿠킹이 남긴 내용 해시를 싣는다 — 도장이 같은 입력은 읽지 않는다. 캐시라 못 읽어도 빈 채로 계속한다(다음 저장이 새로 쓴다).
                const ScopedLocalContentHashCache hashCacheScope{ LocalContentHashCacheUse::LoadAndSave };
                const ContentHashCacheSubsystem&  hashCache         = engine::EngineScopeUtil::getSubsystem<ContentHashCacheSubsystem>();
                const uint64                      hashedBytesBefore = hashCache.getHashedByteCount();
                // 입력 맵 묶음은 게임 시작의 검사와 같은 길로 먼저 본다 — 겹친 묶음은 배포본이 뜨지 않으므로 구울 까닭이 없다. 쿠킹 세션 밖이다(출력의 입력이 아니다).
                if ( InputMapSourceList::validatePack( engine::EngineScopeUtil::getSubsystem<GameConfig>()._packRoot.get() ) == false )
                {
                    SW_LOG_ERROR_ID( "Headless.InputMapSourceListRejected", "Cooking stopped: the input map bundle of the active game pack was rejected (listed above)" );
                    return false;
                }
                // 팩 설정 · 입력은 셰이더 굽기와 팩 단계가 함께 본다(`makePackCookParams`).
                const bool                bCooksPacks = bCookPacks || bCookAll;
                PackConfig                packConfig;
                optional<PackPatchSigner> chunkSigner; // 팩 단계가 끝날 때까지 산다 — `packParams._pSigner` 가 가리킨다
                PackCooker::CookParams    packParams;
                if ( bCooksPacks )
                {
                    if ( tryReadSigner( commandLine, chunkSigner ) == false )
                        return false;
                    if ( readPackConfig( packConfig ) == false )
                        return false;
                    packParams          = makePackCookParams( commandLine, context._host == EngineSubsystemHost::kServer, cookedDir );
                    packParams._pSigner = chunkSigner.findValue();
                }
                // 팩이 담을 원본은 세션 밖에서 한 번 모아 셰이더 굽기와 씬 · 프리팹 · 데이터 파일의 렌더 기능 대조가 함께 쓴다.
                unordered_set<string> uniqueReachedAsset;
                if ( bCooksPacks && PackCooker::collectReachedAssets( packConfig, packParams, uniqueReachedAsset ) == false )
                    return false;
                // 셰이더 굽기 · 판정은 세션 밖에서(`cookShadersForPack` 설명). 씬 단계보다 먼저 하므로 깨진 셰이더로 씬을 굽는 시간을 쓰지 않는다.
                // 모은 요청 바이너리는 셰이더 쿠커가 없는 구성(전용 서버)이면 빈 목록이다.
                if ( bCooksPacks && cookShadersForPack( commandLine, uniqueReachedAsset, cookedDir, packParams._mapRequestedShaderBinary ) == false )
                    return false;
                // 팩 저장 방식은 세션 밖에서 읽는다 — 모드 팩 빌더와 같은 파일(배포본에는 `Config/` 가 없어 엔진 데이터에 둔다)이고, 값은 팩 작업 키의 설정 해시에 든다(`PackCooker` computeSettingsHash).
                if ( bCooksPacks )
                {
                    PackStorageSettings storageSettings;
                    if ( storageSettings.loadFromAsset( AssetID{ engine::EngineScopeUtil::getSubsystem<EngineDefaultAssets>()._packStorage.get() } ) == false )
                        return false;
                    packParams._listStoredExtension = std::move( storageSettings._listStoredExtension );
                }
                // 리플렉션 지문은 세션 밖에서 한 번 구한다.
                const bool   bCooksScenes     = bCookScenes || bCookAll;
                const uint64 reflectionDigest = bCooksScenes ? CookReflectionDigest::compute( engine::EngineScopeUtil::getSubsystem<TypeRegistry>() ) : 0;
                // 렌더 기능 대조의 자리 · 범위도 세션 밖에서 한 번 — 설정 층 · 파이프라인을 읽는다. 데이터 파일 출처(카메라 프리셋 렌즈 …)는 구울 출력이 없어 여기서 바로 대조한다.
                ShippedRenderFeatureCheck featureCheck;
                const bool                bFeatureCheckFailed = bCooksScenes && ( featureCheck.collectShipped( bCooksPacks ? &uniqueReachedAsset : nullptr ) == false ||
                                                                                  featureCheck.validateDataSources( engine::EngineScopeUtil::getSubsystem<AssetPaths>().getRootFolderPath() ) == false );
                if ( bFeatureCheckFailed )
                    return false;
                // 세션 안에서는 작업(`CookJob`) 밖의 에셋 읽기가 실패한다 — 쿠커가 읽은 것이 모두 그 출력의 입력으로 기록된다.
                const CookSession cookSession{ engine::EngineScopeUtil::getSubsystem<AssetPaths>(), cookedDir };
                if ( cookSession.isOpen() == false )
                    return false; // 까닭은 세션이 남겼다
                bool bSucceeded = true;
                if ( bCooksScenes )
                    bSucceeded = cookScenes( cookedDir, cookStore, reflectionDigest, crowdSettings, bCrowdSettingsLoaded, featureCheck );
                // 씬 단계가 실패하면 팩을 베이크하지 않는다 — 빠진 산출물로 베이크한 팩은 배포본에서야 실패가 드러난다.
                if ( bSucceeded && bCooksPacks )
                    bSucceeded = cookPacks( commandLine, packConfig, packParams, cookStore );
                // 변경 없는 두 번째 쿠킹은 0 이어야 한다(도장만 본다 — `Pack.Scale` 측정의 입력 읽기 값).
                SW_LOG_INFO_ID( "Headless.CookHashedBytes", "Cook hashed %# input bytes", hashCache.getHashedByteCount() - hashedBytesBefore );
                return bSucceeded;
            }
        };
    } // namespace

    // 서버가 돌지 않는 작업(셰이더 쿠킹 · 판정)도 여기서 올린다 — 서버에 주면 조용히 넘어가지 않고 거절된다(`EngineSubsystemHost::kClient`).
    // 쿠킹 · 셰이더 판정은 소스를 읽는다(팩은 쿠킹의 산출물이라 자기 팩을 읽으면 순환이다). 패치 만들기는 구운 팩끼리만 본다.
    SW_COMMANDLET( cookShaders, "CookShaders", CommandletPriority::kCookShaders, EngineSubsystemHost::kClient, Direct, Source, &CookCommandletsInternal::isCookShadersRequested, &CookCommandletsInternal::runCookShadersTask );
    SW_COMMANDLET( verifyShaders, "VerifyShaders", CommandletPriority::kVerifyShaders, EngineSubsystemHost::kClient, Direct, Source, &CookCommandletsInternal::isVerifyShadersRequested,
                   &CookCommandletsInternal::runVerifyShadersTask );
    SW_COMMANDLET( makePatch, "MakePatch", CommandletPriority::kMakePatch, SubsystemHostMask::All, Direct, Any, &CookCommandletsInternal::isMakePatchRequested, &CookCommandletsInternal::runMakePatchTask );
    SW_COMMANDLET( cook, "Cook", CommandletPriority::kCook, SubsystemHostMask::All, Direct, Source, &CookCommandletsInternal::isCookRequested, &CookCommandletsInternal::runCookTask );
} // namespace sw
