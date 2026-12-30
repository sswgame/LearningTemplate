#include "pch.h"

#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/Log/Logger.h"
#include "Core/String/FormatString.h"
#include "Core/Subsystem/Subsystem.h"

#include "Dev/Tools/Console/Interface/DevCommandRegistrySubsystem.h"
#include "Dev/Tools/RHI/Interface/BindlessIndexValidationLayer.h"

#include "Engine/Base/Module/ModuleSubsystemAutoRegister.h"

// RHI 검증 개발 기능 — bindless 바인드 검사를 켠다. 언리얼이 `-rhivalidation` 으로 검증 RHI 를 끼우는 자리를 DLL 로 붙였다 뗀다. 검사 객체(원소 크기 표 · 보고 기록)는
// DevTools 에 있고 이 DLL 은 켜고 끄기와 개발 명령을 든다. 켜고 끄기는 모듈 서브시스템의 올림 · 내림이다 — 핫 리로드는 앞 이미지를 내린 뒤에 새 이미지를 올린다.
// 리로드 시나리오(`dev/engine/automation/engine/dev_feature_reload.scenario.xml`)가 `module.reload` 앞뒤로 다시 붙는지 본다.
namespace sw
{
    namespace
    {
        /** @brief 모듈이 올라 있는 동안 검사를 켜는 서브시스템이고 `rhi.validation` 의 답입니다. 상태는 두지 않는다. */
        class RHIValidationDevFeatureSubsystem final : public Subsystem
        {
        public:
            SW_SUBSYSTEM_NAME( "RHIValidationDevFeatureSubsystem", MemoryTag::EngineMisc );

            SubsystemInitResult initializeSubsystem() override
            {
                BindlessIndexValidationLayer::get().setActive( true );
                SW_LOG_INFO_ID( "RHIValidationDevFeature.Attached", "bindless 색인 검사를 켰다" );
                return SubsystemInitResult::Succeeded;
            }

            void shutdownSubsystem() override
            {
                BindlessIndexValidationLayer::get().setActive( false );
                SW_LOG_INFO_ID( "RHIValidationDevFeature.Detached", "bindless 색인 검사를 껐다" );
            }

            /** @brief `rhi.validation` — 검사가 켜져 있는지 답합니다(리로드 뒤에도 켜져 있는지 시나리오가 부른다). */
            static DevCommandResult runValidation( const vector<string>& /*listArgument*/ )
            {
                return DevCommandReply::okFormat( "bindless validation active %#", BindlessIndexValidationLayer::get().isActive() ? 1 : 0 );
            }
        };
    } // namespace

    SW_MODULE_SUBSYSTEM( Engine, RHIValidationDevFeatureSubsystem, RHIValidationDevFeatureSubsystem );
    SW_DEV_COMMAND( RHIValidationDevFeature, "rhi.validation", "rhi.validation", "Report whether the RHI validation dev feature turned bindless validation on", &RHIValidationDevFeatureSubsystem::runValidation );
} // namespace sw
