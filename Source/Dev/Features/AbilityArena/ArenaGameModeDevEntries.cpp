#include "pch.h"

#include "Dev/Tools/Reflection/Interface/DevEntryExtension.h"
#include "Dev/Tools/Reflection/Interface/PrivateField.h"

#include "Game/Framework/Kits/Genre/Action/AbilityArena/Component/ArenaGameModeComponent.h"

#include "Foundation/Reflection/ReflectedMethod.h"
#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    namespace
    {
        template <typename TName>
        constexpr UnboundPrivateField kArenaField{};
        template <>
        constexpr PrivateField<&ArenaGameModeComponent::_playerObject> kArenaField<struct PlayerObject>{};
    } // namespace

    /**
     * @struct ArenaGameModeDevEntries
     * @brief `ArenaGameModeComponent` 의 감시 값 가운데 개발 도구만 부르는 것입니다. 게임도 부르는 것은 그 형식에 있다.
     */
    REFLECT()
    struct ArenaGameModeDevEntries final : DevEntryExtension<ArenaGameModeDevEntries, ArenaGameModeComponent>
    {
        REFLECT_BODY();

        /** @brief 플레이어 폰을 쥔 조종자의 종류입니다(`ControlSystem::findControllerType`). 폰이 없으면 값이 없다. */
        FUNCTION( Watch = "Arena.PlayerControllerType", Tooltip = "PawnControllerType name of who holds the player (AI is the auto battle AI)" )
        optional<PawnControllerType> findPlayerControllerType() const { return ControlSystem::findControllerType( ReflectedMethod<const PawnComponent*()>::call( getTarget(), "findPlayerPawn" ) ); }
        /** @brief 플레이어 몸의 월드 X · Z 입니다(`tryGetUnitPosition`). 몸이 없으면 값이 없다. */
        FUNCTION( Watch = "Arena.PlayerX", Tooltip = "World X of the arena player" )
        optional<float32> findPlayerX() const
        {
            float3 position{};
            if ( getTarget().tryGetUnitPosition( kArenaField<PlayerObject>.read( getTarget() ), position ) == false )
                return nullopt;
            return position._x;
        }
        FUNCTION( Watch = "Arena.PlayerZ", Tooltip = "World Z of the arena player" )
        optional<float32> findPlayerZ() const
        {
            float3 position{};
            if ( getTarget().tryGetUnitPosition( kArenaField<PlayerObject>.read( getTarget() ), position ) == false )
                return nullopt;
            return position._z;
        }
    };
} // namespace sw

#include "ArenaGameModeDevEntries.cpp.gen.inl"
