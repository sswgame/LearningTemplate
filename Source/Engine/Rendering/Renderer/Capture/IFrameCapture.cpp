#include "pch.h"

#include "Engine/Rendering/Renderer/Capture/IFrameCapture.h"

#include "Core/Delegate/Subscription.h"
#include "Core/Registry/RegistrationUtil.h"

namespace sw
{
    namespace
    {
        struct IFrameCaptureInternal
        {
            /** @brief 걸린 캡처 만들기 함수입니다(이미지에 하나 — 둘째는 거절). 함수 정적이라 등록자의 정적 초기화 순서와 무관하다. */
            static SW_DEFINE_SUBSCRIPTION_TARGET( getFactoryTarget, build::PresentInDev<unique_ptr<IFrameCapture>( IRHIDevice* const&, const TransientAttachmentPool&, const RenderPipelineAsset& )>, "FrameCapture" )
        };
    } // namespace

    unique_ptr<IFrameCapture> IFrameCapture::create( IRHIDevice* const& pDevice, const TransientAttachmentPool& mainPool, const RenderPipelineAsset& pipeline )
    {
        // 선택 창구라 getDevRequired 가 아니다. 전용 서버 개발 구성은 Dev/Tools/Client 를 짓지 않지만 렌더러는 짓는다(`IRenderFrameValidator::create` 와 같다).
        const Factory factory = IFrameCaptureInternal::getFactoryTarget().get();
        return factory != nullptr ? factory( pDevice, mainPool, pipeline ) : nullptr;
    }

    Subscription IFrameCapture::subscribe( Factory factory )
    {
        return RegistrationUtil::bindOrLogError( IFrameCaptureInternal::getFactoryTarget(), factory, "Frame capture" );
    }
} // namespace sw
