#include "pch.h"

#include "Game/Framework/Runtime/Character/AI/Schedule/IScheduleDebugText.h"

#include "Core/Base/BuildConfig.h"
#include "Core/Delegate/Subscription.h"
#include "Core/Registry/RegistrationUtil.h"

namespace sw
{
    namespace
    {
        /** @brief 걸린 창구입니다(하나 — 둘째는 거절). 함수 정적이라 등록자의 정적 초기화 순서와 무관하다. */
        SW_DEFINE_SUBSCRIPTION_TARGET( getScheduleDebugTextTarget, build::PresentInDev<const IScheduleDebugText>, "ScheduleDebugText" )
    } // namespace

    const IScheduleDebugText* IScheduleDebugText::find()
    {
        return getScheduleDebugTextTarget().get();
    }

    Subscription IScheduleDebugText::subscribe( const IScheduleDebugText* pDebugText )
    {
        return RegistrationUtil::bindOrLogError( getScheduleDebugTextTarget(), pDebugText, "Schedule debug text" );
    }
} // namespace sw
