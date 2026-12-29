#include "pch.h"

#include "Core/Base/Constants.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/Log/Logger.h"
#include "Core/Memory/Memory.h"
#include "Core/String/FormatString.h"

#include "Dev/Engine/Rendering/Graphics/RHI/BindlessIndexValidationLayer.h"
#include "Dev/Engine/System/Console/DevCommandRegistrySubsystem.h"
#include "Dev/Tools/Feature/DevFeatureRegistrySubsystem.h"

#include "Engine/Base/Subsystem/EngineSubsystems.h"
#include "Engine/Rendering/Graphics/RHI/IRHIDevice.h"
#include "Engine/Rendering/Graphics/RHI/RHI.h"
#include "Engine/Rendering/Renderer/RHISubsystem.h"

// RHI 검증 개발 기능 — bindless 바인드 검사 겹을 RHI 칸에 붙인다. 언리얼이 `-rhivalidation` 으로 검증 RHI 를 끼우는 자리를 DLL 로 붙였다 뗀다.
// 리로드 시나리오(`dev/engine/automation/engine/dev_feature_reload.scenario.xml`)가 `module.reload` 앞뒤로 다시 붙는지 본다.
namespace sw
{
    namespace
    {
        /** @brief RHI 검증 기능의 붙이기와 개발 명령입니다. 상태는 두지 않는다 — 붙인 것은 묶음(`DevFeatureCleanupList`)이 쥔다. */
        struct RHIValidationDevFeature
        {
            static bool attach( DevFeatureCleanupList& cleanupList )
            {
                RHI* const pRHI = findCurrentRHI();
                if ( pRHI == nullptr )
                {
                    SW_LOG_INFO_ID( "RHIValidationDevFeature.NoRHI", "RHI validation dev feature: no RHI (headless run), nothing to validate" );
                    return true;
                }
                cleanupList.addCleanup( pRHI->getBindlessIndexValidatorSlot().add( SW_DELEGATE_LAMBDA( DecoratorChain<IBindlessIndexValidator>::FactoryDelegate, []( IBindlessIndexValidator& inner )
                { return unique_ptr<IBindlessIndexValidator>{ make_unique<BindlessIndexValidationLayer>( inner ) }; } ) ) );
                // 묶음은 거꾸로 푼다: 이 비우기가 위 구독보다 먼저 돌아 기록 워커가 사슬을 다 읽은 뒤 칸이 허문다.
                // RHI 는 풀 때 다시 찾는다 — 붙인 뒤 백엔드를 바꾸면 장치가 바뀐다.
                cleanupList.addCleanup( SW_DELEGATE_LAMBDA( Delegate<void()>, []()
                {
                    RHI* const pCurrentRHI = findCurrentRHI();
                    if ( pCurrentRHI != nullptr && pCurrentRHI->hasDevice() )
                        pCurrentRHI->getDevice().flushRenderThread();
                } ) );
                return true;
            }

            /** @brief `rhi.validation` — 검사 칸의 지은 겹 수와 붙은 기능이 쥔 토큰 수를 답합니다(리로드 뒤에도 붙어 있는지 시나리오가 부른다). */
            static DevCommandResult runValidation( const vector<string>& /*listArgument*/ )
            {
                const DevFeatureRegistrySubsystem* const pRegistry = engine::EngineScopeUtil::findSubsystem<DevFeatureRegistrySubsystem>();
                RHI* const                               pRHI      = findCurrentRHI();
                if ( pRegistry == nullptr || pRHI == nullptr )
                    return DevCommandFailure::make( "no dev feature registry or RHI" );
                return DevCommandReply::okFormat( "bindless validator layers %#, held tokens %#", pRHI->getBindlessIndexValidatorSlot().getBuiltCount(), pRegistry->getCleanupCount() );
            }

        private:
            /** @brief 지금 RHI 입니다. 렌더러가 아직 서지 않았으면 nullptr 입니다. */
            static RHI* findCurrentRHI()
            {
                const RHISubsystem* const pRHISubsystem = engine::EngineScopeUtil::findSubsystem<RHISubsystem>();
                return pRHISubsystem != nullptr ? pRHISubsystem->findRHI() : nullptr;
            }
        };
    } // namespace

    SW_DEV_FEATURE( RHIValidation, &RHIValidationDevFeature::attach );
    SW_DEV_COMMAND( RHIValidationDevFeature, "rhi.validation", "rhi.validation", "Report the RHI validation layers the dev feature attached (bindless validator layers, held tokens)", &RHIValidationDevFeature::runValidation );
} // namespace sw
