#include "pch.h"

#include "Dev/Engine/Data/Reflection/DevEntryExtension.h"
#include "Dev/Engine/Data/Reflection/PrivateField.h"

#include "Game/Framework/Kits/Genre/Action/Fighting/Component/FightingGameModeComponent.h"

#include "Foundation/Reflection/ReflectedMethod.h"
#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    namespace
    {
        template <typename TName>
        constexpr UnboundPrivateField kFightingField{};
        template <>
        constexpr PrivateField<&FightingGameModeComponent::_heldOpponentButtons> kFightingField<struct HeldOpponentButtons>{};
        template <>
        constexpr PrivateField<&FightingGameModeComponent::_heldOpponentDirection> kFightingField<struct HeldOpponentDirection>{};
        template <>
        constexpr PrivateField<&FightingGameModeComponent::_match> kFightingField<struct Match>{};
    } // namespace

    /**
     * @struct FightingGameModeDevEntries
     * @brief `FightingGameModeComponent` 의 개발 명령 · 감시 값 가운데 개발 도구만 부르는 것입니다. 게임도 부르는 것은 그 형식에 있다.
     */
    REFLECT()
    struct FightingGameModeDevEntries final : DevEntryExtension<FightingGameModeDevEntries, FightingGameModeComponent>
    {
        REFLECT_BODY();

        // ---- 개발 명령(시나리오 · 연습) ----
        /** @brief 상대를 @p opponentX(무대 밖이면 벽 앞)에, 플레이어를 그 왼쪽 @p distance 에 세웁니다. 대전 중이 아니면 false 입니다. */
        [[nodiscard]] FUNCTION( DevCommand = "fighting.place", Tooltip = "Put the opponent at x (clamped to the wall) and the player this far to its left" )
        bool placeFighters( float32 distance, float32 opponentX )
        {
            const bool bFighting = getTarget().isAcceptingInput() && getTarget().getSetup().isActive() == false;
            if ( bFighting == false )
                return false;
            FightingMatch& match = ReflectedMethod<FightingMatch&()>::call( getTarget(), "requireMatch" );
            match.setFighterPosition( FightingGameModeComponent::kOpponent, opponentX, 0.0f );
            match.setFighterPosition( FightingGameModeComponent::kPlayer, match.getFighter( FightingGameModeComponent::kOpponent )._x - distance, 0.0f );
            return true;
        }
        /** @brief @p player 의 체력을 정합니다. 0 이면 다음 걸음에 K.O. 입니다. */
        [[nodiscard]] FUNCTION( DevCommand = "fighting.health", Tooltip = "Set the health of a fighter (0 player, 1 opponent)" )
        bool setHealth( int32 player, int32 health ) { return getTarget().isAcceptingInput() && ReflectedMethod<FightingMatch&()>::call( getTarget(), "requireMatch" ).setFighterHealth( player, health ); }
        /**
         * @brief 상대의 손을 컴퓨터 대신 쥡니다. 넘패드 @p direction 을 계속 쥐고 @p buttons(비트)를 다음 걸음에 한 번 누릅니다. 방향 0 이면 컴퓨터에게 돌려줍니다.
         * @details 상대는 왼쪽을 본다. 5 는 서서 막기, 1 은 막지 않고 제자리에 앉기다(뒤가 아닌 아래라 가드가 없다).
         */
        [[nodiscard]] FUNCTION( DevCommand = "fighting.dummy", Tooltip = "Hold a numpad direction on the opponent and press these button bits once (direction 0 gives it back to the computer)" )
        bool holdOpponent( int32 direction, int32 buttons )
        {
            const bool bValid = 0 <= direction && direction <= FightingGameModeComponent::kLastDirection && 0 <= buttons;
            if ( bValid == false )
                return false;
            kFightingField<HeldOpponentDirection>.edit( getTarget() ) = static_cast<uint8>( direction );
            kFightingField<HeldOpponentButtons>.edit( getTarget() )   = static_cast<uint16>( buttons );
            return true;
        }
        FUNCTION( Watch = "Fighting.Drafting", Tooltip = "1 while the stage is voted, the fighters are banned and picked or the styles are chosen" )
        int32 getDrafting() const { return getTarget().getSetup().isActive() ? 1 : 0; }
        FUNCTION( Watch = "Fighting.StageVoting", Tooltip = "1 while the stage is banned and voted" )
        int32 getStageVoting() const { return getTarget().getSetup().isStagePhase() ? 1 : 0; }
        FUNCTION( Watch = "Fighting.StageHalfSize", Tooltip = "Half size of the stage of the open match" )
        optional<float32> findStageHalfSize() const
        {
            return getMatch().transform( []( const FightingMatch& match )
            { return match.getSettings()._stageHalfSize; } );
        }
        FUNCTION( Watch = "Fighting.DraftBans", Tooltip = "Choices banned in the open draft" )
        int32 getDraftBanCount() const { return getTarget().getSetup().isActive() ? static_cast<int32>( getTarget().getSetup().findDraft()->getBans().size() ) : 0; }
        FUNCTION( Watch = "Fighting.PlayerHeight", Tooltip = "Height of the player fighter above the floor in metres" )
        optional<float32> findPlayerHeight() const
        {
            return getMatch().transform( []( const FightingMatch& match )
            { return match.getFighter( FightingGameModeComponent::kPlayer )._y; } );
        }
        FUNCTION( Watch = "Fighting.PlayerProjectile", Tooltip = "Frames left of the projectile the player fighter fired (0 while none flies)" )
        optional<int32> findPlayerProjectile() const
        {
            return getMatch().transform( []( const FightingMatch& match )
            { return match.getFighter( FightingGameModeComponent::kPlayer )._projectile._framesLeft; } );
        }
        FUNCTION( Watch = "Fighting.PlayerMeter", Tooltip = "Power meter of the player fighter" )
        optional<int32> findPlayerMeter() const
        {
            return getMatch().transform( []( const FightingMatch& match )
            { return match.getFighter( FightingGameModeComponent::kPlayer )._meter; } );
        }
        /** @brief 대전이 열리지 않았으면 비어 있는 감시 값입니다. */
        FUNCTION( Watch = "Fighting.OpponentHealth", Tooltip = "Health of the opponent fighter" )
        optional<int32> findOpponentHealth() const
        {
            return getMatch().transform( []( const FightingMatch& match )
            { return match.getFighter( FightingGameModeComponent::kOpponent )._health; } );
        }
        FUNCTION( Watch = "Fighting.Round", Tooltip = "Fighting round number (1 = first)" )
        optional<int32> findRound() const { return getMatch().transform( &FightingMatch::getRound ); }
        FUNCTION( Watch = "Fighting.PlayerWeapon", Tooltip = "Combo id of the weapon the player fighter holds (no value for a fighter without weapons)" )
        optional<hashed_string> findPlayerWeapon() const
        {
            if ( getMatch().has_value() == false )
                return nullopt;
            const FighterInstance& fighter = getMatch()->getFighter( FightingGameModeComponent::kPlayer );
            if ( fighter._pDef == nullptr || fighter._pDef->_listWeapon.empty() )
                return nullopt;
            return fighter._pDef->_listWeapon[static_cast<size_t>( fighter._weaponIndex )]._id;
        }
        FUNCTION( Watch = "Fighting.Distance", Tooltip = "Ground distance between the two fighters in metres" )
        optional<float32> findDistance() const { return getMatch().transform( &FightingMatch::computeDistance ); }
        FUNCTION( Watch = "Fighting.PlayerState", Tooltip = "FighterState name of the player fighter" )
        optional<FighterState> findPlayerState() const
        {
            return getMatch().transform( []( const FightingMatch& match )
            { return match.getFighter( FightingGameModeComponent::kPlayer )._state; } );
        }
        FUNCTION( Watch = "Fighting.OpponentState", Tooltip = "FighterState name of the opponent fighter" )
        optional<FighterState> findOpponentState() const
        {
            return getMatch().transform( []( const FightingMatch& match )
            { return match.getFighter( FightingGameModeComponent::kOpponent )._state; } );
        }
        FUNCTION( Watch = "Fighting.PlayerHealth", Tooltip = "Health of the player fighter" )
        optional<int32> findPlayerHealth() const
        {
            return getMatch().transform( []( const FightingMatch& match )
            { return match.getFighter( FightingGameModeComponent::kPlayer )._health; } );
        }
        FUNCTION( Watch = "Fighting.PlayerRage", Tooltip = "1 while the player fighter is in rage" )
        optional<int32> findPlayerRage() const
        {
            return getMatch().transform( []( const FightingMatch& match )
            { return static_cast<int32>( match.getFighter( FightingGameModeComponent::kPlayer )._bRage ); } );
        }
        FUNCTION( Watch = "Fighting.PlayerHeat", Tooltip = "Frames of heat left on the player fighter" )
        optional<int32> findPlayerHeat() const
        {
            return getMatch().transform( []( const FightingMatch& match )
            { return match.getFighter( FightingGameModeComponent::kPlayer )._heatFrames; } );
        }
        FUNCTION( Watch = "Fighting.ComboHits", Tooltip = "Hits of the running combo on the opponent fighter" )
        optional<int32> findComboHits() const
        {
            return getMatch().transform( []( const FightingMatch& match )
            { return match.getFighter( FightingGameModeComponent::kOpponent )._comboHits; } );
        }
        FUNCTION( Watch = "Fighting.PlayerRounds", Tooltip = "Rounds the player has won" )
        optional<int32> findPlayerRounds() const
        {
            return getMatch().transform( []( const FightingMatch& match )
            { return match.getRoundWins( FightingGameModeComponent::kPlayer ); } );
        }

    private:
        const optional<FightingMatch>& getMatch() const { return kFightingField<Match>.read( getTarget() ); }
    };
} // namespace sw

#include "FightingGameModeDevEntries.cpp.gen.inl"
