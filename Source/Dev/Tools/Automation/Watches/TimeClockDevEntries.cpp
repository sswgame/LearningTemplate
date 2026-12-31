#include "pch.h"

#include "Dev/Tools/Reflection/Interface/DevEntryExtension.h"
#include "Dev/Tools/Reflection/Interface/PrivateField.h"

#include "Engine/Gameplay/Time/TimeClockComponent.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Object/GameObject/Tick/SceneTimeClocks.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    namespace
    {
        template <typename TName>
        constexpr UnboundPrivateField kTimeClockEntryField{};
        template <>
        constexpr PrivateField<&TimeClockComponent::_clock> kTimeClockEntryField<struct ClockIndex>{};
        template <>
        constexpr PrivateField<&TimeClockComponent::_localTime> kTimeClockEntryField<struct LocalTime>{};
    } // namespace

    /** @struct TimeClockDevEntries @brief 오브젝트 시계의 감시 값 · 개발 명령입니다. */
    REFLECT()
    struct TimeClockDevEntries final : DevEntryExtension<TimeClockDevEntries, TimeClockComponent>
    {
        REFLECT_BODY();

        [[nodiscard]] FUNCTION( DevCommand = "time.scale", Tooltip = "Set an object's time scale (negative rewinds)" )
        bool setTimeScale( float32 scale ) { return getTarget().setTimeScale( scale ); }
        FUNCTION( DevCommand = "time.stop", Tooltip = "Time stop: freeze everything except this object" )
        void setPauseOthers( bool bStopOthers ) { getTarget().setPauseOthers( bStopOthers ); }
        /** @brief 지금 실효 배속(조상 · 정지 요청의 곱)입니다. 시계를 아직 받지 않았으면 1 입니다. */
        FUNCTION( Watch = "Time.Scale", Tooltip = "Effective time scale of the target's clock (0 while paused, negative while rewinding)" )
        float32 getEffectiveScale() const
        {
            const uint16 clock = kTimeClockEntryField<ClockIndex>.read( getTarget() );
            return clock == SceneTimeClocks::kInheritClock ? 1.0f : getTarget().getOwner().getManager()->getTimeClocks().computeScale( clock );
        }
        FUNCTION( Watch = "Time.LocalSeconds", Tooltip = "Seconds that passed on the target's own clock since play began" )
        float32 getElapsedLocalSeconds() const { return kTimeClockEntryField<LocalTime>.read( getTarget() ).toSecondsFloat32(); }
    };
} // namespace sw

#include "TimeClockDevEntries.cpp.gen.inl"
