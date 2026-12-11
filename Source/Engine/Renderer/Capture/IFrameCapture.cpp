#include "pch.h"

#include "Engine/Renderer/Capture/IFrameCapture.h"

#include "Core/Registry/RegistrationSlot.h"

namespace sw
{
    namespace
    {
        struct FrameCaptureSlotInternal
        {
            /** @brief 걸린 캡처 만들기 함수입니다(이미지에 하나 — 둘째는 거절). 함수 정적이라 등록자의 정적 초기화 순서와 무관하다. */
            static SW_DEFINE_REGISTRATION_SLOT( getFactorySlot, const IFrameCapture::Factory, "FrameCapture" )
        };
    } // namespace

    unique_ptr<IFrameCapture> IFrameCapture::create( IRHIDevice* const& pDevice, const TransientAttachmentPool& mainPool, const RenderPipelineAsset& pipeline )
    {
        // 선택 창구라 getDevRequired 가 아니다. 전용 서버 개발 구성은 Dev/Tools/Client 를 짓지 않지만 렌더러는 짓는다(`IRenderDebugChecks::create` 와 같다).
        const Factory* const pFactory = FrameCaptureSlotInternal::getFactorySlot().get();
        return pFactory != nullptr ? pFactory->_pCreate( pDevice, mainPool, pipeline ) : nullptr;
    }

    bool IFrameCapture::attach( const Factory* pFactory )
    {
        return FrameCaptureSlotInternal::getFactorySlot().setLogged( pFactory, "Frame capture", "FrameCapture" ) == RegistrationResult::Added;
    }

    void IFrameCapture::detach( const Factory* pFactory )
    {
        (void)FrameCaptureSlotInternal::getFactorySlot().reset( pFactory );
    }
} // namespace sw
