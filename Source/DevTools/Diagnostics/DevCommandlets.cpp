#include "pch.h"

#include "Core/CommandLine/CommandLine.h"
#include "Core/Log/Logger.h"
#include "Core/String/StringUtil.h"

#include "DevTools/Diagnostics/ReflectionDocWriter.h"
#include "DevTools/Diagnostics/UnitTestRun.h"

#include "Engine/Animation/Retarget/PoseRetargeter.h"
#include "Engine/Content/AssetPaths.h"
#include "Engine/Foundation/CommandletRegistration.h"
#include "Engine/Foundation/EngineSubsystems.h"
#include "Engine/Reflection/TypeRegistry.h"

#include "EngineDev/Automation/IAutomationRuntime.h"

namespace sw
{
    namespace
    {
        /** @brief 쿠킹 밖의 개발 헤드리스 작업(단위 테스트 · 백엔드마다 시나리오 · 리플렉션 문서 · 리타깃 베이크)입니다. */
        struct DevCommandletsInternal
        {
            /** @brief bool 인자 @p argument 가 켜져 주어졌으면 true 입니다. */
            static bool isFlagGiven( const CommandLine& commandLine, CommandLineArgument argument )
            {
                bool bGiven = false;
                return commandLine.getArgument( argument, bGiven ) && bGiven;
            }

            /** @brief 글 인자 @p argument 가 비지 않게 주어졌으면 true 입니다. */
            static bool isTextGiven( const CommandLine& commandLine, CommandLineArgument argument )
            {
                string value;
                return commandLine.getArgument( argument, value ) && value.empty() == false;
            }

            static bool isUnitTestRequested( const CommandLine& commandLine ) { return isFlagGiven( commandLine, CommandLineArgument::TEST ); }

            /**
             * @brief `--test` — 엔진 안 단위 테스트(`Test/Unit/<모듈 경로>/` 의 `SW_TEST_CASE`)를 돌린다.
             * @details 모든 모듈이 올라온 뒤(ModuleLoadStage)라 엔진 · GameFramework · 키트 · 게임의 케이스가 다 등록돼 있고, 엔진 서비스가 서 있다.
             *          창 · RHI 는 세우지 않는다 — 그림이 필요한 확인은 시나리오다.
             */
            static bool runUnitTestTask( CommandletContext& context )
            {
                const bool bPassed = UnitTestRun::run( context._commandLine, {}, {} );
                // 이 실행의 "전부 통과" 를 에디터까지 통과한 것으로 읽지 않게 한다 - 에디터 모듈은 이 단계에 아직 올라오지 않았다.
                SW_LOG_INFO_ID( "Headless.EditorCasesRunElsewhere", "Editor cases are not in this run - they run with --test-editor (ctest UnitTests.Editor)" );
                return bPassed;
            }

            static bool isScenarioPerBackendRequested( const CommandLine& commandLine ) { return isTextGiven( commandLine, CommandLineArgument::SCENARIO_BACKENDS ); }

            /**
             * @brief `-scenario=<경로> -scenario-backends=all|dx11,vk` — 시나리오를 백엔드마다 자식 App 으로 동시에 돌리고 모은다(`AutomationPerBackend`).
             * @details 일은 자동화 실행기(`IAutomationRuntime::runPerBackend`)가 한다. 실행기를 짓지 않은 구성(Shipping · 전용 서버)은 찾는 것이 없어 이유를 남기고 실패로 끝낸다(폴백 없음).
             *          `-scenario-backends` 가 없으면 보통 시나리오 실행(이 프로세스가 직접 돈다)이다.
             */
            static bool runScenarioPerBackendTask( CommandletContext& context )
            {
                IAutomationRuntime* const pAutomation = engine::findSubsystem<IAutomationRuntime>();
                if ( pAutomation == nullptr )
                {
                    SW_LOG_ERROR_ID( "Headless.ScenarioBackendsNeedsBuild", "-scenario-backends needs a development build (Debug or Release) - Shipping has no automation runner" );
                    return false;
                }
                string backends;
                (void)context._commandLine.getArgument( CommandLineArgument::SCENARIO_BACKENDS, backends );
                pAutomation->runPerBackend( backends, context._commandLine, context._state );
                return context._state._bFailed == SW_FALSE;
            }

            static bool isReflectionDocsRequested( const CommandLine& commandLine ) { return isTextGiven( commandLine, CommandLineArgument::WRITE_REFLECTION_DOCS ); }

            /** @brief 리플렉션 문서도 같은 자리다 — 모든 타입 공급자가 등록을 끝낸 뒤(ModuleLoadStage)라 게임 · 킷의 타입까지 든다. */
            static bool runReflectionDocsTask( CommandletContext& context )
            {
                AbsolutePath reflectionDocsDir;
                (void)context._commandLine.getArgument( CommandLineArgument::WRITE_REFLECTION_DOCS, reflectionDocsDir );
                return ReflectionDocWriter::writeMarkdown( engine::getSubsystem<TypeRegistry>(), reflectionDocsDir ) != 0;
            }

            static bool isBakeRetargetRequested( const CommandLine& commandLine ) { return isTextGiven( commandLine, CommandLineArgument::BAKE_RETARGET ); }

            /** @brief 리타깃 베이크(`--bake-retarget=<프로필>,<원본 클립>,<출력 클립>`) — 클립 · 스켈레톤 · 코덱이 모두 엔진 것이라 여기서 한다. */
            static bool runBakeRetargetTask( CommandletContext& context )
            {
                string bakeRetarget;
                (void)context._commandLine.getArgument( CommandLineArgument::BAKE_RETARGET, bakeRetarget );
                const vector<string_view> listArgument = StringUtil::split( bakeRetarget, ",", { ._bDropEmpty = true } );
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
                const BakeStageKey<PoseRetargeter> key = BakeStageList<PoseRetargeter>::mixVersions( 0, bakeRetarget ).makeKey<PoseRetargeter>();
                return PoseRetargeter::bakeClipFile( key, AssetID{ StringUtil::trim( listArgument[0] ) }, AssetID{ StringUtil::trim( listArgument[1] ) }, outClipPath );
            }
        };
    } // namespace

    SW_COMMANDLET( unitTest, "UnitTest", CommandletPriority::kUnitTest, Any, Direct, &DevCommandletsInternal::isUnitTestRequested, &DevCommandletsInternal::runUnitTestTask );
    SW_COMMANDLET( scenarioPerBackend, "ScenarioPerBackend", CommandletPriority::kScenarioPerBackend, Any, ShadowCopy, &DevCommandletsInternal::isScenarioPerBackendRequested,
                   &DevCommandletsInternal::runScenarioPerBackendTask );
    SW_COMMANDLET( reflectionDocs, "ReflectionDocs", CommandletPriority::kReflectionDocs, Any, Direct, &DevCommandletsInternal::isReflectionDocsRequested, &DevCommandletsInternal::runReflectionDocsTask );
    SW_COMMANDLET( bakeRetarget, "BakeRetarget", CommandletPriority::kBakeRetarget, Any, Direct, &DevCommandletsInternal::isBakeRetargetRequested, &DevCommandletsInternal::runBakeRetargetTask );
} // namespace sw
