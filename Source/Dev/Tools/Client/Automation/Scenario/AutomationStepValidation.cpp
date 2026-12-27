#include "pch.h"

#include "Dev/Tools/Client/Automation/Scenario/AutomationStepValidation.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Container/EnumArray.h"
#include "Core/GlobalVariable/GlobalVariableManager.h"
#include "Core/String/StringBuilder.h"
#include "Core/String/StringUtil.h"

#include "Dev/Engine/Diagnostics/Automation/AutomationRunnerParams.h"
#include "Dev/Engine/Diagnostics/Automation/AutomationScenario.h"
#include "Dev/Engine/Diagnostics/Automation/AutomationStepParams.h"
#include "Dev/Engine/Diagnostics/Automation/AutomationStepRegistry.h"
#include "Dev/Engine/Diagnostics/Automation/AutomationWatchRegistry.h"
#include "Dev/Engine/System/Console/DevCommandRegistrySubsystem.h"

#include "Engine/Base/Subsystem/EngineSubsystems.h"

#include "Foundation/Reflection/EnumNameCache.h"
#include "Foundation/Reflection/ReflectionEnumMacros.h"
#include "Foundation/Reflection/TypeRegistry.h"

namespace sw
{
    namespace
    {
        struct AutomationStepValidationInternal
        {
            /** @brief 정착 차례의 한 칸 — 단계 이름과 앞 단계에서 몇 프레임 뒤에 도는지입니다. */
            struct StableOrderEntry
            {
                string _name;
                uint32 _frameDelta{ 0 };
            };

            /** @brief 사진을 쓰는 단계(`_bWritesImage`)의 `file` 칸입니다. 다른 단계이거나 적지 않았으면 비어 있습니다. */
            static optional<string> findImageFile( const AutomationStep& step )
            {
                const AutomationStepRegistration* pRegistration = AutomationStepRegistry::find( step._kind );
                if ( pRegistration == nullptr || pRegistration->_bWritesImage == false )
                    return {};
                const expected<AutomationFileStepParams> params = step.readPart<AutomationFileStepParams>();
                return params.has_value() ? optional<string>{ params->_file } : optional<string>{};
            }

            /** @brief 개발 명령 단계의 `line` 칸을 낱말로 가른 것입니다. 적지 않았으면 비어 있습니다. */
            static vector<string> readCommandTokens( const AutomationStep& step )
            {
                const expected<AutomationDevCommandParams> params = step.readPart<AutomationDevCommandParams>();
                return params.has_value() ? StringUtil::splitQuotedTokens( params->_line ) : vector<string>{};
            }

            /** @brief 정착 차례에서 단계 하나의 자리입니다. */
            ENUM()
            enum class StableStep : uint8
            {
                None,    ///< 정착 차례에 들지 않는다(사이에 있으면 견줄 차례가 없다)
                Wait,    ///< 렌더 정착을 기다리는 대기 단계 — 차례의 맨 앞이다(`WaitRenderStable`)
                Between, ///< 정착 뒤 사진 앞에서 TAA 상태를 다시 세우는 단계(정착 감시 값 대기 · 정착 개발 명령)
            };

            /**
             * @brief 사진 앞에서 TAA 상태를 바꾸는 단계의 자리와 보고에 적을 이름입니다. 이름이 아니라 등록의 속성으로 가린다 —
             *        정착 대기(`_pNeedsRenderStable` 인 대기 단계), 정착 감시 값(`_bRenderStableOrder`)을 기다리는 대기 단계, 정착 개발 명령(`_bRenderStableOrder`) 한 줄.
             */
            static StableStep classifyStableStep( const AutomationStep& step, string& outName )
            {
                const AutomationStepRegistration* pRegistration = AutomationStepRegistry::find( step._kind );
                if ( pRegistration == nullptr )
                    return StableStep::None;
                if ( pRegistration->isWaitOnly() && pRegistration->needsRenderStable( step ) )
                {
                    outName = step._kind;
                    return StableStep::Wait;
                }
                const AutomationWatchRegistration* pWatchEntry = pRegistration->isWaitOnly() ? AutomationWatchRegistry::findRegistrationForStep( step ) : nullptr;
                if ( pWatchEntry != nullptr && pWatchEntry->_bRenderStableOrder )
                {
                    StringBuilder<constant::buffer::kMax128> name;
                    name.appendFormat( "%#(%#)", step._kind, pWatchEntry->_pName );
                    outName = name.toString();
                    return StableStep::Between;
                }
                if ( pRegistration->_reference != AutomationStepReference::DevCommandLine )
                    return StableStep::None;
                const vector<string>                     listToken = readCommandTokens( step );
                const DevCommandRegistrySubsystem* const pCommands = engine::findSubsystem<DevCommandRegistrySubsystem>();
                const DevCommandRegistration*            pCommand  = listToken.size() == 1 && pCommands != nullptr ? pCommands->findCommand( listToken[0] ) : nullptr;
                if ( pCommand == nullptr || pCommand->_bRenderStableOrder == SW_FALSE )
                    return StableStep::None;
                outName = listToken[0];
                return StableStep::Between;
            }

            /**
             * @brief @p shotIndex 의 `<Screenshot>` 이 렌더 정착 뒤 찍히는 차례를 글로 씁니다(`+1 camera.cut +0 Screenshot(Assets)` — 칸마다 앞 칸과의 프레임 차이).
             * @return 정착하지 않는 사진이거나 속성을 못 읽으면(속성 검사가 따로 거절한다) false 입니다.
             * @details 프레임 차이는 읽을 때의 시나리오 프레임이다. `<AdvanceSimulation>` 은 차이로 들고, 붙잡는 프레임 수는 두 장 모두 같은 조건을 기다리므로 넣지 않는다.
             */
            static bool tryDescribeStableOrder( const vector<AutomationStep>& listStep, size_t shotIndex, string& outOrder )
            {
                const expected<AutomationScreenshotParams> read = listStep[shotIndex].readProperties<AutomationScreenshotParams>();
                if ( read.has_value() == false )
                    return false;
                const AutomationScreenshotParams& params = *read;
                if ( params._stability == AutomationScreenshotStability::Render )
                {
                    // 정착한 프레임을 붙잡고 다음 프레임부터 뒤 프레임을 센다 — `WaitRenderStable` 다음 프레임의 `Assets` 사진과 같은 프레임에 찍는다(`holdScreenshot`).
                    outOrder = "+1 Screenshot(Assets)";
                    return true;
                }
                StringBuilder<constant::buffer::kMax64> shotName;
                shotName.appendFormat( "Screenshot(%#)", getEnumName( params._stability ) );
                vector<StableOrderEntry> listEntry; // 사진에서 거꾸로
                string                   laterName = shotName.toString();
                for ( size_t index = shotIndex; index > 0; --index )
                {
                    const AutomationStep& earlier = listStep[index - 1];
                    string                earlierName;
                    const StableStep      place = classifyStableStep( earlier, earlierName );
                    if ( place == StableStep::None )
                        return false; // 정착 대기가 없거나 정착과 사진 사이에 다른 단계가 있다
                    listEntry.push_back( StableOrderEntry{ laterName, listStep[index]._frameIndex - earlier._frameIndex } );
                    if ( place == StableStep::Wait )
                    {
                        StringBuilder<constant::buffer::kMax256> order;
                        for ( size_t at = listEntry.size(); at > 0; --at )
                        {
                            order.appendFormat( at == listEntry.size() ? "+%# %#" : " +%# %#", listEntry[at - 1]._frameDelta, listEntry[at - 1]._name );
                        }
                        outOrder = order.toString();
                        return true;
                    }
                    laterName = std::move( earlierName );
                }
                return false;
            }
        };
    } // namespace

    AutomationStepDependency AutomationStepValidation::findUnresolvedDependency( const AutomationStep& step, string& outName )
    {
        outName                                         = step._kind;
        const AutomationStepRegistration* pRegistration = AutomationStepRegistry::find( step._kind );
        if ( pRegistration == nullptr )
            return AutomationStepDependency::StepKind;

        const expected<AutomationRecordParams> watch = step.readPart<AutomationRecordParams>();
        if ( watch.has_value() && AutomationWatchRegistry::find( watch->_watch ) == nullptr )
        {
            outName = watch->_watch;
            return AutomationStepDependency::Watch;
        }

        // 전역 변수를 가리키는 단계(`Variable`)의 검사 함수가 `name` 을 전역 변수 관리자에 묻는다. 엔진 서비스가 묶이지 않았으면 묻지 못하므로 모르는 것으로 센다.
        if ( pRegistration->_reference == AutomationStepReference::GlobalVariable )
        {
            const expected<AutomationVariableParams> variable   = step.readPart<AutomationVariableParams>();
            GlobalVariableManager* const             pVariables = engine::findSubsystem<GlobalVariableManager>();
            const bool                               bFound     = variable.has_value() && pVariables != nullptr && pVariables->findVariable( variable->_name ) != nullptr;
            if ( variable.has_value() && bFound == false )
            {
                outName = variable->_name;
                return AutomationStepDependency::GlobalVariable;
            }
        }

        // 입력 단계(`Tap` · `Press` · `Release`)의 검사 함수가 `slot` 의 키 · 버튼 이름을 리플렉션 enum 표(`findKeyByName` — 엔진 서비스의 TypeRegistry)에 묻는다.
        const expected<AutomationSlotParams> slot = step.readPart<AutomationSlotParams>();
        if ( slot.has_value() && engine::isEveryEngineSubsystemBound() == false )
        {
            outName = slot->_slot;
            return AutomationStepDependency::InputKey;
        }

        if ( pRegistration->_reference == AutomationStepReference::DevCommandLine )
        {
            const vector<string> listToken = AutomationStepValidationInternal::readCommandTokens( step );
            // line 이 없거나 비면 이름을 묻기 전에 검사 함수가 속성 오류로 거절한다 — 그 거절을 보려고 여기서는 모르는 것으로 세지 않는다.
            if ( listToken.empty() == false && engine::getSubsystem<DevCommandRegistrySubsystem>().findCommand( listToken[0] ) == nullptr )
            {
                outName = listToken[0];
                return AutomationStepDependency::DevCommand;
            }
        }
        outName = step._kind;
        return AutomationStepDependency::Resolved;
    }

    expected<void> AutomationStepValidation::validateDesktopSteps( const AutomationScenario& scenario )
    {
        if ( scenario.getInputMode() == VirtualInputMode::Mixed )
            return {};
        if ( scenario.getTestParams()._bRequiresForeground )
        {
            return unexpected( Error{ ErrorKind::InvalidArgument,
                                      "requireForeground=\"true\" takes the OS foreground (desktop-global state), so the scenario must declare input=\"mixed\" and run alone in the Desktop suite" } );
        }
        for ( const AutomationStep& step : scenario.getSteps() )
        {
            const AutomationStepRegistration* pRegistration = AutomationStepRegistry::find( step._kind );
            if ( pRegistration == nullptr || pRegistration->_bUsesDesktop == false )
                continue;
            return unexpected( Error{ ErrorKind::InvalidArgument,
                                      "this step reads or writes desktop-global state (OS cursor clip / foreground / screen), so the scenario must declare input=\"mixed\" and run alone in the Desktop suite",
                                      step.describe() } );
        }
        return {};
    }

    expected<void> AutomationStepValidation::validateScreenshotFiles( const AutomationScenario& scenario )
    {
        vector<string> listFile;
        for ( const AutomationStep& step : scenario.getSteps() )
        {
            const optional<string> file = AutomationStepValidationInternal::findImageFile( step );
            if ( file.has_value() == false )
                continue;
            if ( VectorUtil::contains( listFile, *file ) )
            {
                return unexpected( Error{ ErrorKind::AlreadyExists, "the file was already taken by an earlier <Screenshot> - <ExpectImage> is judged at the end, so give each shot its own file",
                                          step.describe() }
                                       .appendDetail( " " )
                                       .appendDetail( *file ) );
            }
            listFile.push_back( *file );
        }
        return {};
    }

    expected<void> AutomationStepValidation::validateStepPhaseOrder( const AutomationScenario& scenario )
    {
        const AutomationStep* pFrameEndStep = nullptr; // 지금 프레임에 앞서 적힌 틱 뒤 단계
        for ( const AutomationStep& step : scenario.getSteps() )
        {
            if ( pFrameEndStep != nullptr && pFrameEndStep->_frameIndex != step._frameIndex )
                pFrameEndStep = nullptr;
            const AutomationStepRegistration* pRegistration = AutomationStepRegistry::find( step._kind );
            // 모르는 단계 · 실행 없이 기다리기만 하는 단계(`WaitUntil` · `EditorWaitStable` — 제 프레임을 혼자 갖는다)는 건너뛴다.
            if ( pRegistration == nullptr || pRegistration->isWaitOnly() )
                continue;
            if ( pRegistration->isFrameStartStep() == false )
            {
                if ( pFrameEndStep == nullptr )
                    pFrameEndStep = &step;
                continue;
            }
            if ( pFrameEndStep != nullptr )
            {
                return unexpected( Error{ ErrorKind::InvalidArgument, "a frame-start step runs before the judging step written above it - put <AdvanceSimulation frames=\"1\"/> between them",
                                          step.describe() }
                                       .appendDetail( " before " )
                                       .appendDetail( pFrameEndStep->describe() ) );
            }
        }
        return {};
    }

    expected<void> AutomationStepValidation::validateComparedScreenshotStability( const AutomationScenario& scenario )
    {
        const vector<AutomationStep>& listStep = scenario.getSteps();
        const auto                    findShot = [&listStep]( const string& file )
        {
            for ( size_t index = 0; index < listStep.size(); ++index )
            {
                const optional<string> shotFile = AutomationStepValidationInternal::findImageFile( listStep[index] );
                if ( shotFile.has_value() && *shotFile == file )
                    return index;
            }
            return listStep.size(); // 다른 단계(편집기 캡처 등)가 쓴 파일 — 볼 차례가 없다
        };
        for ( const AutomationStep& step : listStep )
        {
            const AutomationStepRegistration* pRegistration = AutomationStepRegistry::find( step._kind );
            if ( pRegistration == nullptr || pRegistration->_bImageComparison == false )
                continue;
            const expected<AutomationExpectImagesDifferParams> compared = step.readPart<AutomationExpectImagesDifferParams>();
            if ( compared.has_value() == false )
                continue;
            const size_t firstIndex  = findShot( compared->_first );
            const size_t secondIndex = findShot( compared->_second );
            if ( firstIndex == listStep.size() || secondIndex == listStep.size() )
                continue;
            string     firstOrder;
            string     secondOrder;
            const bool bStable = AutomationStepValidationInternal::tryDescribeStableOrder( listStep, firstIndex, firstOrder ) &&
                                 AutomationStepValidationInternal::tryDescribeStableOrder( listStep, secondIndex, secondOrder );
            if ( bStable == false || firstOrder == secondOrder )
                continue;
            return unexpected( Error{ ErrorKind::InvalidArgument,
                                      "the two screenshots are taken in a different order after the render settles, so their TAA state differs - write the same steps before both",
                                      step.describe() }
                                   .appendDetail( ": first " )
                                   .appendDetail( firstOrder )
                                   .appendDetail( ", second " )
                                   .appendDetail( secondOrder ) );
        }
        return {};
    }

    const utf8* AutomationStepValidation::getDependencyLabel( AutomationStepDependency dependency )
    {
        static constexpr auto kArrLabel = EnumArray<AutomationStepDependency, const utf8*>::makeKeyed( {
            {      AutomationStepDependency::Resolved,                                                 "resolved"},
            {      AutomationStepDependency::StepKind,                 "step kind not registered in this process"},
            {         AutomationStepDependency::Watch,                     "watch not registered in this process"},
            {AutomationStepDependency::GlobalVariable,           "global variable not registered in this process"},
            {    AutomationStepDependency::DevCommand,               "dev command not registered in this process"},
            {      AutomationStepDependency::InputKey, "input slot names need the engine services (TypeRegistry)"},
        } );
        return dependency < AutomationStepDependency::Count ? kArrLabel[dependency] : "unknown";
    }
} // namespace sw

#include "AutomationStepValidation.cpp.gen.inl"
