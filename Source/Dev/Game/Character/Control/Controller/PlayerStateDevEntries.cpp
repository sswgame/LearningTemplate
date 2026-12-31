#include "pch.h"

#include "Dev/Tools/Reflection/Interface/DevEntryExtension.h"

#include "Game/Framework/Runtime/Character/Control/Controller/PlayerStateComponent.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    /**
     * @struct PlayerStateDevEntries
     * @brief `PlayerStateComponent` 의 감시 값 가운데 개발 도구만 부르는 것입니다. 게임도 부르는 것은 그 형식에 있다.
     */
    REFLECT()
    struct PlayerStateDevEntries final : DevEntryExtension<PlayerStateDevEntries, PlayerStateComponent>
    {
        REFLECT_BODY();

        /** @brief 진행 플래그 @p flag 의 값입니다(세운 적 없으면 0). 선언되지 않았거나(`*.flags.xml` 에 없음) 플레이어의 것이 아닌 플래그면 값이 없다. */
        FUNCTION( Watch = "Player.Flag", Tooltip = "Value of the progress flag named by key in the target's player state (0 when never set); no value for an undeclared or world flag" )
        optional<int32> findProgressFlag( string_view flag ) const { return getTarget().getProgressFlags().findDeclaredFlag( flag ); }
    };
} // namespace sw

#include "PlayerStateDevEntries.cpp.gen.inl"
