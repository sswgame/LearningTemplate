#include "pch.h"

#include "Dev/Tools/Reflection/Interface/DevEntryExtension.h"
#include "Dev/Tools/Reflection/Interface/PrivateField.h"

#include "Game/Framework/Kits/Genre/Action/BattleRoyale/Component/BattleRoyaleGameModeComponent.h"

#include "Foundation/Reflection/ReflectedMethod.h"
#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    namespace
    {
        template <typename TName>
        constexpr UnboundPrivateField kBattleRoyaleField{};
        template <>
        constexpr PrivateField<&BattleRoyaleGameModeComponent::_listPerson> kBattleRoyaleField<struct Person>{};
        template <>
        constexpr PrivateField<&BattleRoyaleGameModeComponent::_pWeaponCatalog> kBattleRoyaleField<struct WeaponCatalogValue>{};
        template <>
        constexpr PrivateField<&BattleRoyaleGameModeComponent::_pItemCatalog> kBattleRoyaleField<struct ItemCatalogValue>{};
        template <>
        constexpr PrivateField<&BattleRoyaleGameModeComponent::_match> kBattleRoyaleField<struct Match>{};
        template <>
        constexpr PrivateField<&BattleRoyaleGameModeComponent::_listVehicle> kBattleRoyaleField<struct Vehicle>{};
        template <>
        constexpr PrivateField<&BattleRoyaleGameModeComponent::_viewPolicy> kBattleRoyaleField<struct ViewPolicy>{};
        template <>
        constexpr PrivateField<&BattleRoyaleGameModeComponent::_groundHeight> kBattleRoyaleField<struct GroundHeight>{};
        template <>
        constexpr PrivateField<&BattleRoyaleGameModeComponent::_playerSpeed> kBattleRoyaleField<struct PlayerSpeed>{};
        template <>
        constexpr PrivateField<&BattleRoyaleGameModeComponent::_squadSize> kBattleRoyaleField<struct SquadSize>{};
        template <>
        constexpr PrivateField<&BattleRoyaleGameModeComponent::_session> kBattleRoyaleField<struct NetSession>{};
    } // namespace

    /**
     * @struct BattleRoyaleGameModeDevEntries
     * @brief `BattleRoyaleGameModeComponent` 의 개발 명령 · 감시 값 가운데 개발 도구만 부르는 것입니다. 게임도 부르는 것은 그 형식에 있다.
     */
    REFLECT()
    struct BattleRoyaleGameModeDevEntries final : DevEntryExtension<BattleRoyaleGameModeDevEntries, BattleRoyaleGameModeComponent>
    {
        REFLECT_BODY();

        // ---- 개발 명령(자동화 시나리오가 상황을 만든다) ----
        [[nodiscard]] FUNCTION( DevCommand = "br.give", Tooltip = "Give an item to the player inventory or weapon" )
        bool giveItem( const hashed_string& itemID, int32 count )
        {
            const bool bAccepted = getTarget().isAcceptingInput() && count > 0;
            if ( bAccepted == false || kBattleRoyaleField<ItemCatalogValue>.read( getTarget() )->find( itemID ) == nullptr )
                return false;
            if ( kBattleRoyaleField<WeaponCatalogValue>.read( getTarget() )->findAttachment( itemID ) != nullptr )
                return ReflectedMethod<bool( BattleRoyaleGameModeComponent::Person&, const hashed_string& )>::call( getTarget(), "attachItem", kBattleRoyaleField<Person>.edit( getTarget() )[BattleRoyaleGameModeComponent::kPlayer], itemID );
            const optional<int32> weaponIndex = ReflectedMethod<optional<int32>( const hashed_string& )>::call( getTarget(), "findWeaponIndex", itemID );
            if ( weaponIndex.has_value() )
                return ReflectedMethod<bool( BattleRoyaleGameModeComponent::Person&, int32 )>::call( getTarget(), "equipWeapon", kBattleRoyaleField<Person>.edit( getTarget() )[BattleRoyaleGameModeComponent::kPlayer], *weaponIndex );
            // 나머지는 바닥 무더기를 줍는 길 그대로다(방어구 · 가방은 입고, 자리가 없으면 거절).
            BattleRoyaleGroundItem item;
            item._itemID = itemID;
            item._count  = count;
            return ReflectedMethod<bool( int32, const BattleRoyaleGroundItem& )>::call( getTarget(), "tryTakeItem", BattleRoyaleGameModeComponent::kPlayer, item );
        }
        [[nodiscard]] FUNCTION( DevCommand = "br.place", Tooltip = "Move a landed person to a map position" )
        bool placePerson( int32 person, float32 x, float32 y )
        {
            const bool bValidPerson = 0 <= person && person < ReflectedMethod<int32()>::call( getTarget(), "getPersonCount" );
            if ( getTarget().getPhase() != BattleRoyalePhase::Battle || bValidPerson == false )
                return false;
            kBattleRoyaleField<Match>.edit( getTarget() ).value( SW_FUNCTION_SIGNATURE ).setPlayerPosition( person, float2{ x, y } );
            return true;
        }
        [[nodiscard]] FUNCTION( DevCommand = "br.hurt", Tooltip = "Damage a person from another person (-1 = the environment)" )
        bool hurtPerson( int32 victim, int32 attacker, float32 damage )
        {
            const BattleRoyalePlayer* const pVictim = getMatch().has_value() ? kBattleRoyaleField<Match>.edit( getTarget() ).value( SW_FUNCTION_SIGNATURE ).findPlayer( victim ) : nullptr;
            if ( pVictim == nullptr )
                return false;
            // 이미 죽었으면 바라는 상태다. 시나리오는 기절 · 사망을 가리지 않고 두 번 때린다.
            if ( pVictim->isDead() )
                return true;
            return getTarget().isAcceptingInput() && kBattleRoyaleField<Match>.edit( getTarget() ).value( SW_FUNCTION_SIGNATURE ).applyDamage( victim, attacker, damage, BattleRoyaleHitZone::Body ) > 0.0f;
        }
        [[nodiscard]] FUNCTION( DevCommand = "br.park", Tooltip = "Move a vehicle to a map position (may be outside the safe zone)" )
        bool parkVehicle( int32 vehicle, float32 x, float32 y )
        {
            if ( VectorUtil::isValidIndex( kBattleRoyaleField<Vehicle>.edit( getTarget() ), vehicle ) == false )
                return false;
            kBattleRoyaleField<Vehicle>.edit( getTarget() )[static_cast<size_t>( vehicle )]._position = float2{ x, y };
            return true;
        }
        [[nodiscard]] FUNCTION( DevCommand = "br.view_policy", Tooltip = "Change the view the match allows: 0 any, 1 first person only, 2 third person only" )
        bool setViewPolicy( int32 policy )
        {
            const bool bValid = getTarget().isAcceptingInput() && 0 <= policy && policy < static_cast<int32>( BattleRoyaleViewPolicy::Count );
            if ( bValid == false )
                return false;
            kBattleRoyaleField<ViewPolicy>.edit( getTarget() ) = static_cast<BattleRoyaleViewPolicy>( policy );
            ReflectedMethod<void()>::call( getTarget(), "applyViewPolicy" );
            return true;
        }
        FUNCTION( Watch = "BattleRoyale.PlayerHealth", Tooltip = "Player health ratio, 0 to 1 (0 while downed)" )
        optional<float32> findPlayerHealth() const { return getMatch().has_value() ? optional<float32>{ getTarget().computePlayerHealthRatio() } : nullopt; }
        FUNCTION( Watch = "BattleRoyale.PlayerArmor", Tooltip = "Durability left on the player helmet and vest" )
        optional<float32> findPlayerArmor() const
        {
            const BattleRoyalePlayer* const pPlayer = getMatch().has_value() ? getTarget().getMatch().findPlayer( BattleRoyaleGameModeComponent::kPlayer ) : nullptr;
            if ( pPlayer == nullptr )
                return nullopt;
            return pPlayer->_loadout.getHelmet()._durability + pPlayer->_loadout.getVest()._durability;
        }
        FUNCTION( Watch = "BattleRoyale.PlayerBagFree", Tooltip = "Empty inventory slots of the player" )
        optional<int32> findPlayerBagFree() const
        {
            const BattleRoyalePlayer* const pPlayer = getMatch().has_value() ? getTarget().getMatch().findPlayer( BattleRoyaleGameModeComponent::kPlayer ) : nullptr;
            if ( pPlayer == nullptr )
                return nullopt;
            int32 count = 0;
            for ( int32 slot = 0; slot < pPlayer->_inventory.getSlotCount(); ++slot )
            {
                count += pPlayer->_inventory.getSlot( slot ).isEmpty() ? 1 : 0;
            }
            return count;
        }
        FUNCTION( Watch = "BattleRoyale.PlayerAltitude", Tooltip = "Height of the player over the ground (m)" )
        optional<float32> findPlayerAltitude() const
        {
            return getPerson().empty() ? nullopt : optional<float32>{ getTarget().getPersonPosition( BattleRoyaleGameModeComponent::kPlayer )._value._y - kBattleRoyaleField<GroundHeight>.read( getTarget() ) };
        }
        FUNCTION( Watch = "BattleRoyale.Parachute", Tooltip = "1 while the player hangs under an open parachute" )
        optional<int32> findParachute() const
        {
            if ( getPerson().empty() )
                return nullopt;
            const BattleRoyaleGameModeComponent::Person& player = getPerson()[BattleRoyaleGameModeComponent::kPlayer];
            return player._bJumped == SW_TRUE && player._skydiver.getStage() == SkydivePhase::Parachute ? 1 : 0;
        }
        FUNCTION( Watch = "BattleRoyale.Blinded", Tooltip = "Seconds of flash blindness left on the player" )
        optional<float32> findPlayerBlind() const { return getPerson().empty() ? nullopt : optional<float32>{ getPerson()[BattleRoyaleGameModeComponent::kPlayer]._blind }; }
        FUNCTION( Watch = "BattleRoyale.Boost", Tooltip = "Seconds of energy drink left on the player" )
        optional<float32> findPlayerBoost() const { return getPerson().empty() ? nullopt : optional<float32>{ getPerson()[BattleRoyaleGameModeComponent::kPlayer]._boost }; }
        FUNCTION( Watch = "BattleRoyale.MoveSpeed", Tooltip = "Walking speed of the player with stance and drink (m/s)" )
        optional<float32> findPlayerMoveSpeed() const
        {
            return getPerson().empty() ? nullopt : optional<float32>{ ReflectedMethod<float32( int32, float32 )>::call( getTarget(), "computeMoveSpeed", BattleRoyaleGameModeComponent::kPlayer, kBattleRoyaleField<PlayerSpeed>.read( getTarget() ) ) };
        }
        FUNCTION( Watch = "BattleRoyale.EnemyVisible", Tooltip = "1 when the player can see the first enemy (person after the player squad)" )
        optional<int32> findEnemyVisible() const
        {
            const BattleRoyalePlayer* const pEnemy = getMatch().has_value() ? getTarget().getMatch().findPlayer( getSquadSize() ) : nullptr;
            if ( pEnemy == nullptr )
                return nullopt;
            return ReflectedMethod<bool( int32, const float2&, const BattleRoyalePlayer&, int32 )>::call( getTarget(), "canSee", BattleRoyaleGameModeComponent::kPlayer, getTarget().getMatch().findPlayer( BattleRoyaleGameModeComponent::kPlayer )->_position, *pEnemy, getSquadSize() ) ? 1 : 0;
        }
        FUNCTION( Watch = "BattleRoyale.EnemyHealth", Tooltip = "Health ratio of the first enemy, 0 to 1" )
        optional<float32> findEnemyHealth() const
        {
            const BattleRoyalePlayer* const pEnemy = getMatch().has_value() ? getTarget().getMatch().findPlayer( getSquadSize() ) : nullptr;
            return pEnemy != nullptr ? optional<float32>{ pEnemy->_healthStateMachine.getHealthRatio() } : nullopt;
        }
        FUNCTION( Watch = "BattleRoyale.FirstPerson", Tooltip = "1 while the player looks in first person" )
        int32 getFirstPersonWatch() const { return getTarget().isFirstPerson() ? 1 : 0; }
        FUNCTION( Watch = "BattleRoyale.Prone", Tooltip = "1 while the player is prone" )
        int32 getProneWatch() const { return getTarget().isPersonProne( BattleRoyaleGameModeComponent::kPlayer ) ? 1 : 0; }
        FUNCTION( Watch = "BattleRoyale.Lean", Tooltip = "Lean of the player, -1 left to 1 right" )
        float32 getLeanWatch() const { return getPerson().empty() ? 0.0f : getPerson()[BattleRoyaleGameModeComponent::kPlayer]._handling.getLeanBlend(); }
        FUNCTION( Watch = "BattleRoyale.Hazards", Tooltip = "Thrown, burning, smoking and bombing areas" )
        int32 getHazardCount() const { return static_cast<int32>( getTarget().getHazards().size() ); }
        FUNCTION( Watch = "BattleRoyale.Vehicle", Tooltip = "Vehicle index the player sits in, -1 on foot" )
        int32 getPlayerVehicle() const
        { return ReflectedMethod<optional<int32>( int32 )>::call( getTarget(), "findVehicleOf", BattleRoyaleGameModeComponent::kPlayer ).value_or( constant::InvalidIndex::kInt32 ); }
        FUNCTION( Watch = "BattleRoyale.Driving", Tooltip = "1 while the player is the driver" )
        int32 getDrivingWatch() const { return ReflectedMethod<bool( int32 )>::call( getTarget(), "isDriver", BattleRoyaleGameModeComponent::kPlayer ) ? 1 : 0; }
        FUNCTION( Watch = "BattleRoyale.Fuel", Tooltip = "Fuel of the first vehicle" )
        float32 getFirstVehicleFuel() const { return getTarget().getVehicles().empty() ? 0.0f : getTarget().getVehicles().front()._fuel; }
        FUNCTION( Watch = "BattleRoyale.VehicleDamage", Tooltip = "Engine and tire damage of the first vehicle" )
        float32 getFirstVehicleDamage() const
        {
            if ( getTarget().getVehicles().empty() )
                return 0.0f;
            float32 damage = getTarget().getVehicles().front()._engineDamage;
            for ( const float32 tireDamage : getTarget().getVehicles().front()._listTireDamage )
            {
                damage += tireDamage;
            }
            return damage;
        }
        FUNCTION( Watch = "BattleRoyale.Attachments", Tooltip = "Attachments on the player weapon" )
        int32 getAttachmentCount() const { return getPerson().empty() ? 0 : static_cast<int32>( getPerson()[BattleRoyaleGameModeComponent::kPlayer]._listAttachmentID.size() ); }
        FUNCTION( Watch = "BattleRoyale.CrateItems", Tooltip = "Item piles left in death crates" )
        int32 countCrateItems() const
        {
            int32 count = 0;
            for ( const BattleRoyaleGroundItem& item : getTarget().getGroundItems() )
            {
                count += item._crate >= 0 ? 1 : 0;
            }
            return count;
        }
        FUNCTION( Watch = "BattleRoyale.Remaining", Tooltip = "People not dead (downed included)" )
        optional<int32> findRemaining() const { return getMatch().transform( &BattleRoyaleMatch::countRemainingPlayers ); }
        FUNCTION( Watch = "BattleRoyale.ZoneRadius", Tooltip = "Radius of the safe zone (m)" )
        optional<float32> findZoneRadius() const
        {
            return getMatch().transform( []( const BattleRoyaleMatch& match )
            { return match.getZone().getRadius(); } );
        }
        FUNCTION( Watch = "BattleRoyale.ZoneCenterX", Tooltip = "X of the current safe zone centre" )
        optional<float32> findZoneCenterX() const
        {
            return getMatch().transform( []( const BattleRoyaleMatch& match )
            { return match.getZone().getCenter()._x; } );
        }
        /** @brief 다음 안전 구역의 중심입니다. 판을 열 때 판 씨앗으로 고르므로 씨앗이 같으면 판마다 같다(`WorldSeed`). */
        FUNCTION( Watch = "BattleRoyale.NextZoneX", Tooltip = "X of the next safe zone centre (the same every match opened with the same seed)" )
        optional<float32> findNextZoneX() const
        {
            return getMatch().transform( []( const BattleRoyaleMatch& match )
            { return match.getZone().getNextCenter()._x; } );
        }
        FUNCTION( Watch = "BattleRoyale.NextZoneY", Tooltip = "Y of the next safe zone centre (the same every match opened with the same seed)" )
        optional<float32> findNextZoneY() const
        {
            return getMatch().transform( []( const BattleRoyaleMatch& match )
            { return match.getZone().getNextCenter()._y; } );
        }
        /** @brief 서버가 보낸 마지막 자기장의 반지름(m)입니다. 받은 적이 없으면(서버 · 혼자 하는 판 포함) 값이 없습니다. */
        FUNCTION( Watch = "BattleRoyaleNet.ZoneRadius", Tooltip = "Radius of the zone last received from the host (m; no value on the host or in a solo match)" )
        optional<float32> findNetZoneRadius() const
        {
            const BattleRoyaleZoneState* const pState = kBattleRoyaleField<NetSession>.read( getTarget() ).findRemote();
            return pState != nullptr ? optional<float32>{ pState->_radius } : nullopt;
        }

    private:
        const vector<BattleRoyaleGameModeComponent::Person>& getPerson() const { return kBattleRoyaleField<Person>.read( getTarget() ); }
        const optional<BattleRoyaleMatch>&                   getMatch() const { return kBattleRoyaleField<Match>.read( getTarget() ); }
        int32                                                getSquadSize() const { return kBattleRoyaleField<SquadSize>.read( getTarget() ); }
    };
} // namespace sw

#include "BattleRoyaleGameModeDevEntries.cpp.gen.inl"
