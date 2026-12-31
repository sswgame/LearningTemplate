#include "pch.h"

#include "Dev/Tools/Reflection/Interface/DevEntryExtension.h"
#include "Dev/Tools/Reflection/Interface/PrivateField.h"

#include "Game/Framework/Kits/Genre/Strategy/LaneBattle/Component/LaneBattleGameModeComponent.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    namespace
    {
        template <typename TName>
        constexpr UnboundPrivateField kLaneBattleField{};
        template <>
        constexpr PrivateField<&LaneBattleGameModeComponent::_match> kLaneBattleField<struct Match>{};
    } // namespace

    /**
     * @struct LaneBattleGameModeDevEntries
     * @brief `LaneBattleGameModeComponent` 의 개발 명령 · 감시 값 가운데 개발 도구만 부르는 것입니다. 게임도 부르는 것은 그 형식에 있다.
     */
    REFLECT()
    struct LaneBattleGameModeDevEntries final : DevEntryExtension<LaneBattleGameModeDevEntries, LaneBattleGameModeComponent>
    {
        REFLECT_BODY();

        FUNCTION( Watch = "LaneBattle.Phase", Tooltip = "LanePhase of the lane battle" )
        int32 getPhaseIndex() const { return static_cast<int32>( getTarget().getMatch().getPhase() ); }
        FUNCTION( Watch = "LaneBattle.Units", Tooltip = "Living units on the field" )
        int32 countLivingUnits() const
        {
            int32 count = 0;
            for ( const LaneUnit& unit : getTarget().getMatch().getUnits() )
            {
                count += unit.isAlive() ? 1 : 0;
            }
            return count;
        }
        FUNCTION( Watch = "LaneBattle.PlayerLevel", Tooltip = "Level of the player champion" )
        int32 getPlayerLevel() const
        { return getTarget().getMatch().getChampions().empty() ? 0 : getTarget().getMatch().getChampions()[static_cast<size_t>( getTarget().getLocalPlayer() )]._progress.getLevel(); }
        FUNCTION( Watch = "LaneBattle.PlayerItems", Tooltip = "Items the player champion holds" )
        int32 getPlayerItemCount() const
        { return getTarget().getMatch().getChampions().empty() ? 0 : getTarget().getMatch().getChampions()[static_cast<size_t>( getTarget().getLocalPlayer() )]._items.getTotalCount(); }
        FUNCTION( Watch = "LaneBattle.Kills", Tooltip = "Champion kills of both teams" )
        int32 countKills() const
        {
            int32 count = 0;
            for ( const LaneChampion& champion : getTarget().getMatch().getChampions() )
            {
                count += champion._kills;
            }
            return count;
        }
        FUNCTION( Watch = "LaneBattle.PlayerPick", Tooltip = "Catalog index of the champion on the player's draft seat, -1 before the pick" )
        int32 findPlayerPickIndex() const
        {
            const LaneBattleCatalog* const pCatalog = getTarget().getMatch().getCatalog();
            if ( pCatalog == nullptr || getTarget().getMatch().getChampions().empty() )
                return kNoLaneIndex;
            const int32                    player  = getTarget().getLocalPlayer();
            const LaneChampion&            self    = getTarget().getMatch().getChampions()[static_cast<size_t>( player )];
            const hashed_string            pick    = getTarget().getMatch().getDraft().findPick( self._team, self._team, player % pCatalog->getRules()._teamSize );
            const vector<LaneChampionDef>& listDef = pCatalog->getChampions().getAll();
            for ( int32 index = 0; index < static_cast<int32>( listDef.size() ); ++index )
            {
                if ( listDef[static_cast<size_t>( index )]._id == pick )
                    return index;
            }
            return kNoLaneIndex;
        }
        FUNCTION( Watch = "LaneBattle.DraftPicked", Tooltip = "1 once every seat is picked (the swap time runs)" )
        int32 getDraftPicked() const { return getTarget().getMatch().getDraft().isPicked() ? 1 : 0; }
        FUNCTION( Watch = "LaneBattle.DraftSwaps", Tooltip = "Seat swaps the match accepted from the local player" )
        int32 countPlayerSwaps() const { return countPlayerCommands( LaneCommandType::DraftSwap ); }
        FUNCTION( Watch = "LaneBattle.PlayerCasts", Tooltip = "Casts the match accepted from the local player's commands" )
        int32 countPlayerCasts() const { return countPlayerCommands( LaneCommandType::Cast ); }
        FUNCTION( Watch = "LaneBattle.PlayerGuards", Tooltip = "Guards the match accepted from the local player" )
        int32 countPlayerGuards() const { return countPlayerCommands( LaneCommandType::Guard ); }
        FUNCTION( Watch = "LaneBattle.LastCastX", Tooltip = "Board x of the local player's last accepted cast, -1 before the first" )
        float32 findLastCastX() const
        {
            const vector<LaneCommand>& listCommand = getTarget().getMatch().getCommandLog();
            for ( size_t index = listCommand.size(); index > 0; --index )
            {
                const LaneCommand& command = listCommand[index - 1];
                if ( command._type == LaneCommandType::Cast && command._champion == getTarget().getLocalPlayer() )
                    return command._point._x;
            }
            return -1.0f;
        }
        FUNCTION( Watch = "LaneBattle.PlayerZ", Tooltip = "Board y (scene z) of the player champion's body" )
        optional<float32> findPlayerZ() const
        {
            const LaneUnit* const pUnit = findPlayerUnit();
            return pUnit != nullptr ? optional<float32>{ pUnit->_position._y } : nullopt;
        }
        FUNCTION( Watch = "LaneBattle.PlayerRespawn", Tooltip = "Seconds until the dead player champion stands up again, 0 while alive" )
        optional<float32> findPlayerRespawn() const
        {
            const LaneUnit* const pUnit = findPlayerUnit();
            if ( pUnit == nullptr )
                return nullopt;
            return pUnit->isAlive() ? 0.0f : findPlayerChampion()->_respawn;
        }
        FUNCTION( Watch = "LaneBattle.PlayerGold", Tooltip = "Gold of the player champion" )
        optional<float32> findPlayerGold() const
        {
            const LaneChampion* const pPlayer = findPlayerChampion();
            return pPlayer != nullptr ? optional<float32>{ pPlayer->_gold } : nullopt;
        }
        FUNCTION( Watch = "LaneBattle.PlayerAssists", Tooltip = "Assists of the player champion" )
        optional<int32> findPlayerAssists() const
        {
            const LaneChampion* const pPlayer = findPlayerChampion();
            return pPlayer != nullptr ? optional<int32>{ pPlayer->_assists } : nullopt;
        }
        FUNCTION( Watch = "LaneBattle.PlayerLastHits", Tooltip = "Minions and monsters the player champion finished" )
        optional<int32> findPlayerLastHits() const
        {
            const LaneChampion* const pPlayer = findPlayerChampion();
            return pPlayer != nullptr ? optional<int32>{ pPlayer->_lastHits } : nullopt;
        }
        FUNCTION( Watch = "LaneBattle.ItemPrice", Tooltip = "Gold the player pays now for the item key (its parts make it cheaper), -1 for an unknown item" )
        optional<int32> findItemPrice( const hashed_string& item ) const
        {
            if ( findPlayerChampion() == nullptr )
                return nullopt;
            return getTarget().getMatch().computePrice( getTarget().getLocalPlayer(), item );
        }
        FUNCTION( Watch = "LaneBattle.EnemySeen", Tooltip = "Living enemy champions the player's team sees (fog, brush, wards)" )
        int32 countSeenEnemies() const
        {
            const LaneUnit* const pPlayer = findPlayerUnit();
            if ( pPlayer == nullptr )
                return 0;
            int32 count = 0;
            for ( const LaneChampion& champion : getTarget().getMatch().getChampions() )
            {
                const bool bEnemy = champion._team != pPlayer->_team && getTarget().getMatch().getUnits()[static_cast<size_t>( champion._unit )].isAlive();
                count += bEnemy && getTarget().getMatch().isVisible( pPlayer->_team, champion._unit ) ? 1 : 0;
            }
            return count;
        }
        FUNCTION( Watch = "LaneBattle.UnitTarget", Tooltip = "Unit index the unit key attacks, -1 for none" )
        optional<int32> findUnitTarget( int32 unit ) const
        {
            if ( unit < 0 || unit >= static_cast<int32>( getTarget().getMatch().getUnits().size() ) )
                return nullopt;
            return getTarget().getMatch().getUnits()[static_cast<size_t>( unit )]._target;
        }
        /** @brief 넷 판에서 원격 플레이어의 명령이 판에 들어간 수입니다(서버 · 클라이언트 같다). */
        FUNCTION( Watch = "LaneBattleNet.RemoteCommands", Tooltip = "Commands of the remote player the match accepted" )
        int32 countRemoteCommands() const { return LaneBattleNetSession::countRemoteCommands( getTarget().getMatch() ); }
        FUNCTION( DevCommand = "lanebattle.hold", Tooltip = "Stop every bot and hold the minion waves" )
        [[nodiscard]] bool holdBots() { return kLaneBattleField<Match>.edit( getTarget() ).holdBots(); }
        FUNCTION( DevCommand = "lanebattle.wave", Tooltip = "Send one minion wave for both teams on the next step" )
        [[nodiscard]] bool spawnWave() { return kLaneBattleField<Match>.edit( getTarget() ).spawnWave(); }
        FUNCTION( DevCommand = "lanebattle.place", Tooltip = "Move the unit index (champions come first, team 0 before team 1) to a board point" )
        [[nodiscard]] bool placeUnit( int32 unit, float32 x, float32 z ) { return kLaneBattleField<Match>.edit( getTarget() ).placeUnit( unit, float2{ x, z } ); }
        FUNCTION( DevCommand = "lanebattle.damage", Tooltip = "Damage the unit as a hit by the attacker unit; refused when the attacker's team cannot hit it" )
        [[nodiscard]] bool applyDamage( int32 unit, float32 amount, int32 attacker ) { return kLaneBattleField<Match>.edit( getTarget() ).applyDamage( unit, amount, attacker ); }
        FUNCTION( DevCommand = "lanebattle.gold", Tooltip = "Set the player champion's gold" )
        [[nodiscard]] bool setPlayerGold( int32 gold ) { return kLaneBattleField<Match>.edit( getTarget() ).setGold( getTarget().getLocalPlayer(), gold ); }
        FUNCTION( DevCommand = "lanebattle.buy", Tooltip = "Submit a buy command of the player champion" )
        [[nodiscard]] bool buyItem( const hashed_string& item )
        {
            LaneCommand command;
            command._type = LaneCommandType::Buy;
            command._id   = item;
            return getTarget().submitPlayerCommand( command );
        }
        FUNCTION( DevCommand = "lanebattle.cast", Tooltip = "Submit a cast command of the player champion: ability slot (4 spell, 5 ward) at a board point" )
        [[nodiscard]] bool castAt( int32 slot, float32 x, float32 z )
        {
            LaneCommand command;
            command._type  = LaneCommandType::Cast;
            command._slot  = slot;
            command._point = float2{ x, z };
            return getTarget().submitPlayerCommand( command );
        }

    private:
        int32 countPlayerCommands( LaneCommandType type ) const
        {
            int32 count = 0;
            for ( const LaneCommand& command : getTarget().getMatch().getCommandLog() )
            {
                count += command._type == type && command._champion == getTarget().getLocalPlayer() ? 1 : 0;
            }
            return count;
        }
        /** @brief 플레이어 챔피언의 몸입니다. 전투 전이면 nullptr 입니다. */
        const LaneUnit* findPlayerUnit() const
        {
            const LaneChampion* const pPlayer = findPlayerChampion();
            return pPlayer == nullptr || pPlayer->_unit == kNoLaneIndex ? nullptr : &getTarget().getMatch().getUnits()[static_cast<size_t>( pPlayer->_unit )];
        }
        /** @brief 플레이어의 챔피언입니다. 판이 열리지 않았으면 nullptr 입니다. */
        const LaneChampion* findPlayerChampion() const
        {
            return getTarget().getMatch().getChampions().empty() ? nullptr : &getTarget().getMatch().getChampions()[static_cast<size_t>( getTarget().getLocalPlayer() )];
        }
    };
} // namespace sw

#include "LaneBattleGameModeDevEntries.cpp.gen.inl"
