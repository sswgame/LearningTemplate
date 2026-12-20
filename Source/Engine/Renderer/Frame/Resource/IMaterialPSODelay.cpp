#include "pch.h"

#include "Engine/Renderer/Frame/Resource/IMaterialPSODelay.h"

#include "Core/Delegate/Subscription.h"
#include "Core/Registry/RegistrationSlot.h"

namespace sw
{
    namespace
    {
        /** @brief 걸린 요청 붙잡기 만들기 함수입니다(이미지에 하나 — 둘째는 거절). 함수 정적이라 등록자의 정적 초기화 순서와 무관하다. */
        SW_DEFINE_REGISTRATION_SLOT( getDelaySlot, const IMaterialPSODelay::Factory, "MaterialPSODelay" )
    } // namespace

    unique_ptr<IMaterialPSODelay> IMaterialPSODelay::create()
    {
        // 선택 창구라 getDevRequired 가 아니다. 배포 구성 · 전용 서버 개발 구성은 Dev/Tools/Client 를 짓지 않지만 렌더러는 짓는다(`IRenderDebugChecks::create` 와 같다).
        const Factory* const pFactory = getDelaySlot().get();
        return pFactory != nullptr ? pFactory->_pCreate() : nullptr;
    }

    Subscription IMaterialPSODelay::subscribe( const Factory* pFactory )
    {
        return getDelaySlot().bind( pFactory, "Material PSO delay" );
    }
} // namespace sw
