#include "pch.h"

#include "Dev/Tools/Reflection/Interface/DevEntryExtension.h"
#include "Dev/Tools/Reflection/Interface/PrivateField.h"

#include "Game/Framework/Runtime/Gameplay/Survival/HordeSpawnerComponent.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    namespace
    {
        template <typename TName>
        constexpr UnboundPrivateField kHordeSpawnerField{};
        template <>
        constexpr PrivateField<&HordeSpawnerComponent::_director> kHordeSpawnerField<struct Director>{};
    } // namespace

    /**
     * @struct HordeSpawnerDevEntries
     * @brief `HordeSpawnerComponent` 의 감시 값 가운데 개발 도구만 부르는 것입니다. 게임도 부르는 것은 그 형식에 있다.
     */
    REFLECT()
    struct HordeSpawnerDevEntries final : DevEntryExtension<HordeSpawnerDevEntries, HordeSpawnerComponent>
    {
        REFLECT_BODY();

        /** @brief 감독의 지금 단계 이름입니다. 프로필이 없으면 빕니다. */
        FUNCTION( Watch = "Horde.Phase", Tooltip = "Pacing phase of the horde spawner on target" )
        string describePhase() const { return string( kHordeSpawnerField<Director>.read( getTarget() ).getPhase().c_str() ); }
    };
} // namespace sw

#include "HordeSpawnerDevEntries.cpp.gen.inl"
