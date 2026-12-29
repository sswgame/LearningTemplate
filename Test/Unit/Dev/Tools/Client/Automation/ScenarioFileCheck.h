/**
 * @file ScenarioFileCheck.h
 * @brief 시나리오 폴더 하나를 실행기와 같은 읽기 · 단계 검사에 넣는 테스트 도우미입니다(실행 없이). 엔진 · 편집기 단위 테스트가 함께 쓴다.
 * @details 편집기 단계(`EditorClick` …)는 편집기 모듈이 등록하므로 편집기 폴더는 편집기 단위 테스트(에디터 프레임 안의 `<EditorSelfTest>` 가 돌린다)가 검사한다.
 */
#pragma once
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/File/FileUtil.h"
#include "Core/File/PathUtil.h"
#include "Core/String/StringBuilder.h"

#include "Dev/Engine/Diagnostics/Automation/AutomationScenario.h"
#include "Dev/Tools/Client/Automation/Scenario/AutomationStepValidation.h"

#include "Engine/Data/Content/AssetIO.h"
#include "Engine/Data/Content/AssetPaths.h"
#include "Engine/System/Module/ModuleLoaderSubsystem.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Dev/Tools/Client/Automation/Scenario/AutomationStepValidationTestAccess.h"

namespace sw::test
{
    /** @brief 저장소의 시나리오 파일을 실행기와 같은 규칙으로 검사합니다. */
    struct ScenarioFileCheck
    {
        /**
         * @brief 도메인 @p domain 의 자동화 묶음마다(`dev/<도메인>/automation/<묶음>`) 그 아래 @p subFolder 의 에셋 폴더 id 입니다. 콘텐츠 루트는 엔진 · 편집기가 저마다의 창구로 찾아 넘긴다.
         * @details 이름으로 지은 폴더는 묶음을 나눈 뒤 없는 자리를 가리켰고, 그 폴더를 `(void)` 로 본 검사는 아무것도 보지 않고 통과했다. 폴더 목록을 못 읽으면 테스트 실패다.
         */
        static vector<string> listAutomationFolders( const AbsolutePath& contentRoot, string_view domain, string_view subFolder )
        {
            StringBuilder<constant::buffer::kMax64> automationID;
            automationID.appendFormat( "dev/%#/automation", domain );
            vector<AbsolutePath> listDiskFolder;
            SW_EXPECT_TRUE( FileUtil::collectFolders( AssetPaths::joinContentPath( contentRoot, automationID.view() ), listDiskFolder, ScanDepth::TopOnly ) );
            vector<string> listFolder;
            for ( const AbsolutePath& diskFolder : listDiskFolder )
            {
                const string folderID = AssetPaths::toContentAssetID( contentRoot, diskFolder.str() );
                listFolder.push_back( subFolder.empty() ? folderID : PathUtil::joinPath( folderID, subFolder ) );
            }
            return listFolder;
        }

        /** @brief 통과면 빈 글, 아니면 `<앞머리>: <오류>` 입니다 — 실패 글에 어느 파일 · 단계인지 쓴다. */
        static string makeFailureText( bool bPassed, string_view prefix, string_view error )
        {
            if ( bPassed )
                return string();
            StringBuilder<constant::buffer::kMax256> text;
            text.appendFormat( "%#: %#", prefix, error );
            return text.toString();
        }

        /** @brief `ScenarioFileCheck::makeFailureText` 의 결과 형식 판입니다. */
        static string makeFailureText( const expected<void>& result, string_view prefix )
        {
            return result.has_value() ? string() : makeFailureText( false, prefix, StringUtil::toString( result.error() ) );
        }

        /** @brief @p scenario 의 `needsModule` 이 모두 켜졌으면 true 입니다 — 실행기(`AutomationRunner::skipIfThisBuildCannotRun`)와 같은 판정이다. 호스트가 없으면(nullptr) 꺼짐으로 본다. */
        static bool isEveryRequiredModuleActive( const AutomationScenario& scenario, const ModuleLoaderSubsystem* pModuleLoader )
        {
            for ( const string& moduleName : scenario.getTestParams()._listRequiredModule )
            {
                if ( pModuleLoader == nullptr || pModuleLoader->isModuleActive( moduleName ) == false )
                    return false;
            }
            return true;
        }

        /** @brief @p scenario 가 스스로 끝나면 true 입니다(`<Pass/>` · 종료 대기 · `<Load>` 측정 창). 아니면 확인이 모두 맞아도 `timeoutFrames` 로 진다. */
        static bool isSelfEnding( const AutomationScenario& scenario )
        {
            if ( scenario.getTestParams()._load.has_value() )
                return true;
            for ( const AutomationStep& step : scenario.getSteps() )
            {
                if ( step._type == "ExpectExitWithin" || step._type == "CloseWindow" )
                    return true;
                const AutomationStepRegistration* pRegistration = AutomationStepRegistry::find( step._type );
                if ( pRegistration != nullptr && pRegistration->_bEndsWithPass )
                    return true;
            }
            return false;
        }

        /**
         * @brief 한 폴더의 시나리오를 실행기와 같은 읽기 · 단계 검사에 넣습니다. 폴더에 시나리오가 있으면 true 입니다.
         * @param pModuleLoader 호스트의 모듈 창구 — `needsModule` 의 모듈이 꺼진 시나리오는 이름 검사를 건너뛴다. 엔진 · 편집기가 저마다의 창구로 찾아 넘긴다.
         */
        static bool validateFolder( string_view folder, const ModuleLoaderSubsystem* pModuleLoader )
        {
            vector<AssetID> listScenario;
            if ( AssetIO::collectAssets( AssetID{ folder }, ".scenario.xml", listScenario ) != ReadResult::Read )
                return false;
            for ( const AssetID& scenarioID : listScenario )
            {
                const string path( scenarioID.view() );
                string       text;
                SW_EXPECT_TRUE( AssetIO::readTextAsset( scenarioID, text ) );
                AutomationScenario                       scenario;
                string                                   error;
                const expected<void>                     parsed  = scenario.parse( text, path );
                const bool                               bParsed = parsed.has_value();
                StringBuilder<constant::buffer::kMax256> parseError;
                if ( bParsed == false )
                    parseError.appendFormat( "%#", parsed.error() );
                SW_EXPECT_EQUAL( string(), makeFailureText( bParsed, path, parseError.view() ) );
                if ( bParsed == false )
                    continue;
                SW_EXPECT_EQUAL( string(), makeFailureText( isSelfEnding( scenario ), path, "the scenario never ends - add <Pass/>" ) );
                SW_EXPECT_EQUAL( string(), makeFailureText( AutomationStepValidation::validateDesktopSteps( scenario ), path ) );
                SW_EXPECT_EQUAL( string(), makeFailureText( AutomationStepValidation::validateScreenshotFiles( scenario ), path ) );
                SW_EXPECT_EQUAL( string(), makeFailureText( AutomationStepValidation::validateStepPhaseOrder( scenario ), path ) );
                SW_EXPECT_EQUAL( string(), makeFailureText( AutomationStepValidation::validateComparedScreenshotStability( scenario ), path ) );
                if ( isEveryRequiredModuleActive( scenario, pModuleLoader ) == false )
                    continue; // 그 모듈이 없는 빌드 — 이름은 그 모듈이 등록한다(실행기는 건너뜀으로 끝낸다)
                // 통과로 끝내는 단계가 없으면 실행이 판정 없이 단계를 다 쓰고 진다. 부하 시나리오는 측정 창이 끝낸다.
                bool bEndsWithPass = scenario.getTestParams()._load.has_value();
                for ( const AutomationStep& step : scenario.getSteps() )
                {
                    const AutomationStepRegistration* pEnding = AutomationStepRegistry::find( step._type );
                    bEndsWithPass                             = bEndsWithPass || ( pEnding != nullptr && pEnding->_bEndsWithPass );
                }
                SW_EXPECT_EQUAL( string(), makeFailureText( bEndsWithPass, path, "no step ends the scenario with a pass (<Pass/> or <ExpectExitWithin>)" ) );
                for ( const AutomationStep& step : scenario.getSteps() )
                {
                    // 엔진이 서 있고 모든 모듈(게임 · 키트)이 올라왔다 — 이름(단계 · 감시 값 · 전역 변수 · 개발 명령 · 입력 슬롯)을 모르면 그것이 오류다.
                    string                                    unresolvedName;
                    const AutomationStepDependency            dependency = sw::AutomationStepValidationTestAccess::findUnresolvedDependency( step, unresolvedName );
                    const bool                                bResolved  = dependency == &AutomationStepDependencies::_pResolved;
                    StringBuilder<constant::buffer::kMax1024> location;
                    location.appendFormat( "%# %#", path, step.describe() );
                    StringBuilder<constant::buffer::kMax256> dependencyError;
                    dependencyError.appendFormat( "%# '%#'", sw::AutomationStepValidationTestAccess::getDependencyLabel( dependency ), unresolvedName );
                    SW_EXPECT_EQUAL( string(), makeFailureText( bResolved, location.view(), dependencyError.view() ) );
                    if ( bResolved == false )
                        continue;
                    const AutomationStepRegistration* pRegistration = AutomationStepRegistry::find( step._type );
                    if ( pRegistration == nullptr )
                        continue;
                    SW_EXPECT_EQUAL( string(), makeFailureText( pRegistration->_schema.validate( step ), location.view() ) );
                }
            }
            return listScenario.empty() == false;
        }
    };

} // namespace sw::test
