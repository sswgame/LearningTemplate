#include "pch.h"

#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/Delegate/Delegate.h"
#include "Core/String/FormatString.h"

#include "Dev/Tools/Console/Interface/DevCommandRegistrySubsystem.h"
#include "Dev/Tools/Feature/Interface/DevFeatureRegistrySubsystem.h"
#include "Dev/Tools/RHI/Interface/BindlessIndexValidationLayer.h"

#include "Engine/Base/Subsystem/EngineSubsystems.h"

// RHI 검증 개발 기능 — bindless 바인드 검사를 켠다. 언리얼이 `-rhivalidation` 으로 검증 RHI 를 끼우는 자리를 DLL 로 붙였다 뗀다. 검사 객체(원소 크기 표 · 보고 기록)는
// DevTools 에 있고 이 DLL 은 켜고 끄기와 개발 명령을 든다. 리로드 시나리오(`dev/engine/automation/engine/dev_feature_reload.scenario.xml`)가 `module.reload` 앞뒤로 다시 붙는지 본다.
namespace sw
{
    namespace
    {
        /** @brief RHI 검증 기능의 붙이기와 개발 명령입니다. 상태는 두지 않는다 — 되돌리기는 묶음(`DevFeatureCleanupList`)이 쥔다. */
        struct RHIValidationDevFeature
        {
            static bool attach( DevFeatureCleanupList& cleanupList )
            {
                BindlessIndexValidationLayer::get().setActive( true );
                cleanupList.addCleanup( SW_DELEGATE_LAMBDA( Delegate<void()>, []()
                { BindlessIndexValidationLayer::get().setActive( false ); } ) );
                return true;
            }

            /** @brief `rhi.validation` — 검사가 켜져 있는지와 붙은 기능이 쥔 토큰 수를 답합니다(리로드 뒤에도 켜져 있는지 시나리오가 부른다). */
            static DevCommandResult runValidation( const vector<string>& /*listArgument*/ )
            {
                const DevFeatureRegistrySubsystem* const pRegistry = engine::EngineScopeUtil::findSubsystem<DevFeatureRegistrySubsystem>();
                if ( pRegistry == nullptr )
                    return DevCommandFailure::make( "no dev feature registry" );
                return DevCommandReply::okFormat( "bindless validation active %#, held tokens %#", BindlessIndexValidationLayer::get().isActive() ? 1 : 0, pRegistry->getCleanupCount() );
            }
        };
    } // namespace

    SW_STATIC_REGISTRATION( DevFeatureEntry, RHIValidation, "RHIValidation", &RHIValidationDevFeature::attach );
    SW_DEV_COMMAND( RHIValidationDevFeature, "rhi.validation", "rhi.validation", "Report whether the RHI validation dev feature turned bindless validation on, and the held token count", &RHIValidationDevFeature::runValidation );
} // namespace sw
