#include "pch.h"

#include "Core/CommandLine/CommandLine.h"
#include "Core/Log/Logger.h"
#include "Core/Registry/RegistrationList.h"
#include "Core/String/StringUtil.h"

#include "Dev/Tools/Asset/RetargetClipBaker.h"
#include "Dev/Tools/Automation/IAutomationRuntime.h"
#include "Dev/Tools/DevToolsArguments.h"
#include "Dev/Tools/Diagnostics/ReflectionDocWriter.h"
#include "Dev/Tools/Diagnostics/UnitTestRun.h"

#include "Engine/Base/CommandletRegistration.h"
#include "Engine/Base/Subsystem/EngineSubsystems.h"
#include "Engine/Data/Content/AssetID.h"
#include "Engine/Data/Content/AssetPaths.h"

#include "Foundation/Reflection/TypeRegistry.h"
#include "Framework/TestRunner.h"

namespace sw
{
    namespace
    {
        /** @brief 쿠킹 밖의 개발 헤드리스 작업(단위 테스트 · 백엔드마다 시나리오 · 리플렉션 문서 · 리타깃 베이크)입니다. */
        struct DevCommandletsInternal
        {
            static bool isUnitTestRequested( const CommandLine& commandLine ) { return commandLine.isFlagGiven( DevToolsArguments::kTest ); }

            /**
             * @brief `--test` — 엔진 안 단위 테스트(`Test/Unit/<모듈 경로>/` 의 `SW_TEST_CASE`)를 돌린다.
             * @details 모든 모듈이 올라온 뒤(ModuleLoadStage)라 엔진 · GameFramework · 키트 · 게임의 케이스가 다 등록돼 있고, 엔진 서비스가 서 있다.
             *          창 · RHI 는 세우지 않는다 — 그림이 필요한 확인은 시나리오다.
             */
            static bool runUnitTestTask( CommandletRegistration::Context& context )
            {
                const bool bPassed = UnitTestRun::run( context._commandLine, {}, {} );
                // 이 실행의 "전부 통과" 를 에디터까지 통과한 것으로 읽지 않게 한다 - 에디터 모듈은 이 단계에 아직 올라오지 않았다.
                SW_LOG_INFO_ID( "Headless.EditorCasesRunElsewhere", "Editor cases are not in this run - they run with --test-editor (ctest UnitTests.Editor)" );
                return bPassed;
            }

            /** @brief Core 자식 역할 실행인지입니다 — 코어 범위만 선 자리에서 `runUnitTestTask` 가 돈다(엔진 기동은 자식마다 몇 초다). */
            static bool isCoreChildRoleRequested( const CommandLine& commandLine )
            {
                string roleName;
                return isUnitTestRequested( commandLine ) && commandLine.readText( DevToolsArguments::kTestChildRole, roleName ) && test::TestRunner::isCoreChildRole( roleName );
            }

            static bool isScenarioPerBackendRequested( const CommandLine& commandLine ) { return commandLine.isTextGiven( DevToolsArguments::kScenarioBackends ); }

            /**
             * @brief `-scenario=<경로> -scenario-backends=all|dx11,vk` — 시나리오를 백엔드마다 자식 App 으로 동시에 돌리고 모은다(`AutomationPerBackend`).
             * @details 일은 자동화 실행기(`IAutomationRuntime::runPerBackend`)가 한다. 실행기를 짓지 않은 구성(Shipping · 전용 서버)은 찾는 것이 없어 이유를 남기고 실패로 끝낸다(폴백 없음).
             *          `-scenario-backends` 가 없으면 보통 시나리오 실행(이 프로세스가 직접 돈다)이다.
             */
            static bool runScenarioPerBackendTask( CommandletRegistration::Context& context )
            {
                IAutomationRuntime* const pAutomation = engine::EngineScopeUtil::findSubsystem<IAutomationRuntime>();
                if ( pAutomation == nullptr )
                {
                    SW_LOG_ERROR_ID( "Headless.ScenarioBackendsNeedsBuild", "-scenario-backends needs a development build (Debug or Release) - Shipping has no automation runner" );
                    return false;
                }
                string backends;
                context._commandLine.overrideIfGiven( DevToolsArguments::kScenarioBackends, backends );
                pAutomation->runPerBackend( backends, context._commandLine, context._state );
                return context._state._bFailed == SW_FALSE;
            }

            static bool isReflectionDocsRequested( const CommandLine& commandLine ) { return commandLine.isTextGiven( DevToolsArguments::kWriteReflectionDocs ); }

            /** @brief 리플렉션 문서도 같은 자리다 — 모든 타입 공급자가 등록을 끝낸 뒤(ModuleLoadStage)라 게임 · 킷의 타입까지 든다. */
            static bool runReflectionDocsTask( CommandletRegistration::Context& context )
            {
                AbsolutePath reflectionDocsDir;
                context._commandLine.overrideIfGiven( DevToolsArguments::kWriteReflectionDocs, reflectionDocsDir );
                return ReflectionDocWriter::writeMarkdown( engine::EngineScopeUtil::getSubsystem<TypeRegistry>(), reflectionDocsDir ) != 0;
            }

            static bool isBakeRetargetRequested( const CommandLine& commandLine ) { return commandLine.isTextGiven( DevToolsArguments::kBakeRetarget ); }

            /** @brief 리타깃 베이크(`--bake-retarget=<프로필>,<원본 클립>,<출력 클립>`) — 클립 · 스켈레톤 · 코덱이 모두 엔진 것이라 여기서 한다. */
            static bool runBakeRetargetTask( CommandletRegistration::Context& context )
            {
                string bakeRetarget;
                context._commandLine.overrideIfGiven( DevToolsArguments::kBakeRetarget, bakeRetarget );
                const vector<string_view> listArgument = StringUtil::split( bakeRetarget, ",", StringUtil::kSplitDropEmpty );
                if ( listArgument.size() != 3 )
                {
                    SW_LOG_ERROR_ID( "Headless.BakeRetargetExpectsProfile", "--bake-retarget expects <profile>,<source clip>,<output clip>" );
                    return false;
                }
                // 스탬프가 없는 출력이라 버전 관리 트리에 쓰지 않는다. 콘텐츠의 리타깃 클립은 모델 임포트 규칙의 리타깃 줄(`--import-models`)이 스탬프 · 판과 함께 굽는다.
                const string_view outClipPath = StringUtil::trim( listArgument[2] );
                if ( AssetPaths::isUnderSourceControl( outClipPath ) )
                {
                    SW_LOG_ERROR_ID( "Headless.BakeRetargetIntoContent", "--bake-retarget writes '%#' inside the versioned content tree - bake content clips through the retarget lines of ModelImportConfig (--import-models), and point this tool at a build or temp folder", outClipPath );
                    return false;
                }
                // 출력이 부르는 쪽이 고른 자리라 스탬프가 없다. 섞은 해시는 버리고 키만 쓴다.
                const BakeStepKey<RetargetClipBaker> key = BakeStepList<RetargetClipBaker>::mixVersions( 0, bakeRetarget ).makeKey<RetargetClipBaker>();
                return RetargetClipBaker::bakeClipFile( key, AssetID{ StringUtil::trim( listArgument[0] ) }, AssetID{ StringUtil::trim( listArgument[1] ) }, outClipPath );
            }
        };
    } // namespace

    SW_STATIC_REGISTRATION( CommandletRegistration, unitTestCoreChild, "UnitTestCoreChild", CommandletPriority::kUnitTestCoreChild, SubsystemHostMask::All, ModuleOpenMode::Direct, CommandletContent::Any, &DevCommandletsInternal::isCoreChildRoleRequested, &DevCommandletsInternal::runUnitTestTask, CommandletStage::CoreScope );
    SW_STATIC_REGISTRATION( CommandletRegistration, unitTest, "UnitTest", CommandletPriority::kUnitTest, SubsystemHostMask::All, ModuleOpenMode::Direct, CommandletContent::Any, &DevCommandletsInternal::isUnitTestRequested, &DevCommandletsInternal::runUnitTestTask );
    SW_STATIC_REGISTRATION( CommandletRegistration, scenarioPerBackend, "ScenarioPerBackend", CommandletPriority::kScenarioPerBackend, SubsystemHostMask::All, ModuleOpenMode::ShadowCopy, CommandletContent::Any, &DevCommandletsInternal::isScenarioPerBackendRequested, &DevCommandletsInternal::runScenarioPerBackendTask );
    SW_STATIC_REGISTRATION( CommandletRegistration, reflectionDocs, "ReflectionDocs", CommandletPriority::kReflectionDocs, SubsystemHostMask::All, ModuleOpenMode::Direct, CommandletContent::Any, &DevCommandletsInternal::isReflectionDocsRequested, &DevCommandletsInternal::runReflectionDocsTask );
    SW_STATIC_REGISTRATION( CommandletRegistration, bakeRetarget, "BakeRetarget", CommandletPriority::kBakeRetarget, SubsystemHostMask::All, ModuleOpenMode::Direct, CommandletContent::Source, &DevCommandletsInternal::isBakeRetargetRequested, &DevCommandletsInternal::runBakeRetargetTask );
} // namespace sw
