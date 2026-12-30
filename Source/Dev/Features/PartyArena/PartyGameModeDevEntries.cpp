#include "pch.h"

#include "Dev/Tools/Reflection/Interface/DevEntryExtension.h"
#include "Dev/Tools/Reflection/Interface/PrivateField.h"

#include "Engine/Base/WorldOrigin.h"

#include "Game/Framework/Kits/Genre/Casual/PartyArena/Component/PartyGameModeComponent.h"

#include "Foundation/Reflection/EnumNameCache.h"
#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    namespace
    {
        template <typename TName>
        constexpr UnboundPrivateField kPartyField{};
        template <>
        constexpr PrivateField<&PartyGameModeComponent::_arena> kPartyField<struct Arena>{};
        template <>
        constexpr PrivateField<&PartyGameModeComponent::_phase> kPartyField<struct Phase>{};
        template <>
        constexpr PrivateField<&PartyGameModeComponent::_series> kPartyField<struct Series>{};
        template <>
        constexpr PrivateField<&PartyGameModeComponent::_arrPlayerEventCount> kPartyField<struct PlayerEventCount>{};
    } // namespace

    /**
     * @struct PartyGameModeDevEntries
     * @brief `PartyGameModeComponent` 의 개발 명령 · 감시 값 가운데 개발 도구만 부르는 것입니다. 게임도 부르는 것은 그 형식에 있다.
     */
    REFLECT()
    struct PartyGameModeDevEntries final : DevEntryExtension<PartyGameModeDevEntries, PartyGameModeComponent>
    {
        REFLECT_BODY();

        /** @brief 개발 명령: 아이템 효과를 줍니다(`TrampolineArena::giveItem`). 라운드를 겨루는 중이 아니면 false 입니다. */
        [[nodiscard]] FUNCTION( DevCommand = "party.giveitem", Tooltip = "Give a party item to a player (0 is the local player)" )
        bool givePlayerItem( int32 player, const hashed_string& itemID ) { return getTarget().isAcceptingInput() && kPartyField<Arena>.edit( getTarget() ).giveItem( player, itemID ); }
        /** @brief 개발 명령: 사람을 그 자리의 공중에 멈춰 둡니다(`TrampolineArena::placePlayer`). 라운드를 겨루는 중이 아니면 false 입니다. */
        [[nodiscard]] FUNCTION( DevCommand = "party.place", Tooltip = "Put a player still in the air: player, x, y, z (m, arena centre is the origin)" )
        bool placePlayerAt( int32 player, float32 x, float32 y, float32 z ) { return getTarget().isAcceptingInput() && kPartyField<Arena>.edit( getTarget() ).placePlayer( player, float3{ x, y, z } ); }
        FUNCTION( Watch = "PartyArena.Phase", Tooltip = "RoundSeriesPhase name of the party game" )
        RoundSeriesPhase getPhase() const { return kPartyField<Phase>.read( getTarget() ); }
        /** @brief 감시 값: 판이 열리기 전이면 빈 값입니다(시리즈가 아직 없다). */
        FUNCTION( Watch = "PartyArena.Round", Tooltip = "Round number (0 = first)" )
        optional<int32> findRound() const { return kPartyField<Series>.read( getTarget() ).transform( &PartySeriesState::getRoundNumber ); }
        FUNCTION( Watch = "PartyArena.PlayerTotal", Tooltip = "Placement points of the local player" )
        optional<int32> findPlayerTotal() const { return kPartyField<Series>.read( getTarget() ).transformWith( getTarget(), &PartyGameModeComponent::getPlayerTotal ); }
        FUNCTION( Watch = "PartyArena.PlayerCombo", Tooltip = "Bounce combo of the local player" )
        int32 getPlayerCombo() const
        {
            const TrampolineArena::Player* const pPlayer = getTarget().getArena().findPlayer( PartyGameModeComponent::kLocalPlayer );
            return pPlayer != nullptr ? pPlayer->_combo : 0;
        }
        FUNCTION( Watch = "PartyArena.PlayerHeight", Tooltip = "Height of the local player above the trampoline (m)" )
        float32 getPlayerHeight() const { return getTarget().getPlayerPosition( PartyGameModeComponent::kLocalPlayer )._value._y; }
        FUNCTION( Watch = "PartyArena.Invulnerable", Tooltip = "1 while the local player cannot be hit after a respawn" )
        int32 getPlayerInvulnerable() const
        {
            const TrampolineArena::Player* const pPlayer = getTarget().getArena().findPlayer( PartyGameModeComponent::kLocalPlayer );
            return pPlayer != nullptr && pPlayer->_invulnerableTimer.isActive() ? 1 : 0;
        }
        FUNCTION( Watch = "PartyArena.PlayerEventCount", Tooltip = "Arena events of the local player so far; key: TrampolineEventType name (Hit counts being hit)" )
        optional<int32> findPlayerEventCount( const hashed_string& typeName ) const
        {
            const optional<TrampolineEventType> type = EnumNameCache::tryParseEnum<TrampolineEventType>( typeName.c_str() );
            return type.has_value() && *type != TrampolineEventType::Count ? optional<int32>{ kPartyField<PlayerEventCount>.read( getTarget() )[*type] } : nullopt;
        }
    };
} // namespace sw

#include "PartyGameModeDevEntries.cpp.gen.inl"
