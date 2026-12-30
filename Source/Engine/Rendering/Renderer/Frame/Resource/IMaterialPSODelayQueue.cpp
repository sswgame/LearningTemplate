#include "pch.h"

#include "Engine/Rendering/Renderer/Frame/Resource/IMaterialPSODelayQueue.h"

#include "Core/Delegate/Subscription.h"
#include "Core/Registry/RegistrationUtil.h"

namespace sw
{
    namespace
    {
        /** @brief 걸린 요청 붙잡기 만들기 함수입니다(이미지에 하나 — 둘째는 거절). 함수 정적이라 등록자의 정적 초기화 순서와 무관하다. */
        SW_DEFINE_SUBSCRIPTION_TARGET( getDelayTarget, build::PresentInDev<unique_ptr<IMaterialPSODelayQueue>()>, "MaterialPSODelay" )
    } // namespace

    unique_ptr<IMaterialPSODelayQueue> IMaterialPSODelayQueue::create()
    {
        // 선택 창구라 getDevRequired 가 아니다. 배포 구성 · 전용 서버 개발 구성은 Dev/Tools/Client 를 짓지 않지만 렌더러는 짓는다(`IRenderFrameValidator::create` 와 같다).
        const Factory factory = getDelayTarget().get();
        return factory != nullptr ? factory() : nullptr;
    }

    Subscription IMaterialPSODelayQueue::subscribe( Factory factory )
    {
        return RegistrationUtil::bindOrLogError( getDelayTarget(), factory, "Material PSO delay" );
    }
} // namespace sw
