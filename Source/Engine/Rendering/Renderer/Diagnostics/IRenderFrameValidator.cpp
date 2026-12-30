#include "pch.h"

#include "Engine/Rendering/Renderer/Diagnostics/IRenderFrameValidator.h"

#include "Core/Delegate/Subscription.h"
#include "Core/Registry/RegistrationUtil.h"

namespace sw
{
    namespace
    {
        struct IRenderFrameValidatorInternal
        {
            /** @brief 걸린 만들기 함수입니다(이미지에 하나 — 둘째는 거절). 함수 정적이라 등록자의 정적 초기화 순서와 무관하다. */
            static SW_DEFINE_SUBSCRIPTION_TARGET( getFactoryTarget, build::PresentInDev<unique_ptr<IRenderFrameValidator>()>, "RenderFrameValidator" )
        };
    } // namespace

    unique_ptr<IRenderFrameValidator> IRenderFrameValidator::create()
    {
        // 선택 창구라 getDevRequired 가 아니다. 전용 서버 개발 구성은 Dev/Tools/Client 를 짓지 않지만 렌더러는 짓고, 서버 단위 테스트(FailedRendererKeepsRequestedPipeline)도 FrameRenderer 를 만든다.
        const Factory factory = IRenderFrameValidatorInternal::getFactoryTarget().get();
        return factory != nullptr ? factory() : nullptr;
    }

    Subscription IRenderFrameValidator::subscribe( Factory factory )
    {
        return RegistrationUtil::bindOrLogError( IRenderFrameValidatorInternal::getFactoryTarget(), factory, "Render frame validator" );
    }
} // namespace sw
