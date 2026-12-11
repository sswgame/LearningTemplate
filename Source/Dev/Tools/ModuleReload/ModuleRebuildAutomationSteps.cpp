/**
 * @file ModuleRebuildAutomationSteps.cpp
 * @brief 시나리오 단계 `<RebuildModule name="SWGame" variant="…"/>` — 판 머리를 판 글로 덮고(원본은 실행기에 맡긴다) 모듈을 다시 지어 갈아 끼웁니다.
 * @details 모듈 리로드 폴더라 정적 모듈 구성은 짓지 않는다(그 구성에는 이 단계가 없다). 판 표 읽기는 `AutomationHotReloadSteps::parseVariant`, 빌드와 교체 예약은
 *          `ModuleHotReloadController::queueRebuild`, 끝 기다리기는 감시 값 `Module.ReloadPending` 이다. 빌드 도구를 부르는 단계라 단위 테스트는 판 표 읽기만 본다.
 */
#include "pch.h"

#include "Core/File/FileUtil.h"
#include "Core/File/ProcessRoots.h"
#include "Core/Registry/RegistrationList.h"
#include "Core/String/fixed_string.h"
#include "Core/String/formatString.h"

#include "Dev/Engine/Automation/AutomationScenario.h"
#include "Dev/Engine/Automation/AutomationStepParams.h"
#include "Dev/Engine/Automation/AutomationStepRegistry.h"
#include "Dev/Engine/Automation/IAutomationStepContext.h"
#include "Dev/Tools/AssetReload/AutomationHotReloadSteps.h"
#include "Dev/Tools/ModuleReload/ModuleHotReloadController.h"

#include "Engine/Base/EngineSubsystems.h"
#include "Engine/Config/ConfigSubsystem.h"

namespace sw
{
    namespace
    {
        struct ModuleRebuildStepInternal
        {
            /** @brief 빌드 트리(바이너리 폴더의 부모 — `ModuleCompiler` 가 `cmake --build` 를 부르는 자리)입니다. 없으면(패키지 · 복사한 바이너리) 빈 글입니다. */
            static AbsolutePath findBuildFolder()
            {
                const AbsolutePath parentDir  = ProcessRoots::get()._binary.getParent();
                const bool         bBuildTree = FileUtil::isRegularFile( parentDir.join( "build.ninja" ) ) || FileUtil::isRegularFile( parentDir.join( "CMakeCache.txt" ) );
                return bBuildTree ? parentDir : AbsolutePath{};
            }

            /** @brief 판 머리를 판 글로 덮습니다(시나리오 끝에 실행기가 표의 기본 글로 되돌린다). 실패하면 그 까닭입니다. */
            static expected<void> applyVariant( IAutomationStepContext& context, string_view variantName )
            {
                const expected<ModuleRebuildVariantTable> table = ConfigSubsystem::readConfig( ModuleRebuildVariantTable::kConfigFile );
                if ( table.has_value() == false )
                    return unexpected( table.error() );
                const expected<ModuleRebuildVariant> variant = table->find( variantName );
                if ( variant.has_value() == false )
                    return unexpected( variant.error() );
                const AbsolutePath buildDir = findBuildFolder();
                if ( buildDir.empty() )
                    return unexpected( Error{ ErrorKind::Unsupported, "no CMake build tree next to the binary folder - this run cannot rebuild modules", ProcessRoots::get()._binary.str() } );
                // 판 머리는 CMake 가 기본 글로 만든다(추적 소스를 고치지 않으려고 빌드 트리에 둔다) — 없으면 판을 받는 소스가 없는 빌드다. 지어낸 자리에 쓰지 않는다.
                const AbsolutePath headerPath = buildDir.join( "generated" ).join( variant->_header );
                if ( FileUtil::isRegularFile( headerPath ) == false )
                    return unexpected( Error{ ErrorKind::NotFound, "the variant header is not in the build tree (does CMake generate it for this module?)", headerPath.str() } );
                // 디스크 글이 아니라 표의 기본 글로 되돌린다 — 앞 실행이 죽어 남긴 판도 이 실행 끝에 풀린다(validate 가 머리가 같음을 봤다).
                context.restoreFileAtEnd( headerPath, table->_baseline._text );
                if ( FileUtil::writeFile( headerPath, variant->_text ).has_value() == false )
                    return unexpected( Error{ ErrorKind::ExternalFailure, "could not write the variant header", headerPath.str() } );
                return {};
            }

            static bool runRebuildModule( IAutomationStepContext& context, const AutomationStep& step )
            {
                const AutomationRebuildModuleParams params      = step.readValidatedProperties<AutomationRebuildModuleParams>();
                ModuleHotReloadController* const    pController = engine::findSubsystem<ModuleHotReloadController>();
                if ( pController == nullptr || pController->getModuleHotReloadManager() == nullptr )
                {
                    context.recordFailure( step, "this host has no module hot reload controller - RebuildModule needs a dynamic-module dev build" );
                    return true;
                }
                if ( params._variant.empty() == false )
                {
                    const expected<void> applied = applyVariant( context, params._variant );
                    if ( applied.has_value() == false )
                    {
                        fixed_string<constant::buffer::kMax1024> message;
                        message.assignFormatTruncated( "%#: %#", applied.error().message(), applied.error().detail() );
                        context.recordFailure( step, message.view() );
                        return true;
                    }
                }
                // 빌드는 컴파일러 스레드가 돌고, 끝은 `Module.ReloadPending`(벽시계 감시 값)으로 기다린다 — 빌드 시간은 구성 · 기계에 달려 프레임으로 셀 수 없다.
                if ( pController->queueRebuild( params._name.c_str() ) == false )
                {
                    fixed_string<constant::buffer::kMax256> message;
                    message.assignFormatTruncated( "module '%#' is not loaded, or a module build is already running", params._name );
                    context.recordFailure( step, message.view() );
                }
                return true;
            }
        };
    } // namespace

    SW_AUTOMATION_STEP( reloadRebuildModule, "RebuildModule", &ModuleRebuildStepInternal::runRebuildModule, &AutomationStep::validateProperties<AutomationRebuildModuleParams>,
                        AutomationStepDesc{}, Simulation );
} // namespace sw
