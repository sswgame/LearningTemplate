#include "pch.h"

#include "Dev/Tools/Reflection/Interface/DevEntryExtension.h"

#include "Engine/World/Object/GameObject/GameObject.h"

#include "Game/Framework/Kits/Genre/RPG/OpenWorldWestern/Client/WesternRiderViewComponent.h"
#include "Game/Framework/Kits/Genre/RPG/OpenWorldWestern/Component/WesternGameModeComponent.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    /**
     * @struct WesternRiderViewDevEntries
     * @brief `WesternRiderViewComponent` 의 감시 값입니다. 읽는 것은 개발 도구뿐이다.
     */
    REFLECT()
    struct WesternRiderViewDevEntries final : DevEntryExtension<WesternRiderViewDevEntries, WesternRiderViewComponent>
    {
        REFLECT_BODY();

        /** @brief 같은 오브젝트 디렉터의 무법자 글(현지화 메시지)입니다. 감시 값이 화면처럼 풀어 냅니다. 디렉터가 없으면 값이 없습니다. */
        FUNCTION( Watch = "Western.OutlawStatus", Tooltip = "Outlaw line the rider view on target writes to the HUD (empty when nothing happened)" )
        optional<string> findOutlawStatus() const
        {
            const WesternGameModeComponent* const pDirector = getTarget().getOwner().getComponent<WesternGameModeComponent>();
            if ( pDirector == nullptr )
                return nullopt;
            return getTarget().formatOutlawStatus( *pDirector );
        }
    };
} // namespace sw

#include "WesternRiderViewDevEntries.cpp.gen.inl"
