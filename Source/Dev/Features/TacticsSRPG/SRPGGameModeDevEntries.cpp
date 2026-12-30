#include "pch.h"

#include "Dev/Tools/Reflection/Interface/DevEntryExtension.h"
#include "Dev/Tools/Reflection/Interface/PrivateField.h"

#include "Game/Framework/Kits/Genre/Strategy/TacticsSRPG/Component/SRPGGameModeComponent.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    namespace
    {
        template <typename TName>
        constexpr UnboundPrivateField kSRPGField{};
        template <>
        constexpr PrivateField<&SRPGGameModeComponent::_growthLog> kSRPGField<struct LevelUpLog>{};
        template <>
        constexpr PrivateField<&SRPGGameModeComponent::_field> kSRPGField<struct Field>{};
    } // namespace

    /**
     * @struct SRPGGameModeDevEntries
     * @brief `SRPGGameModeComponent` 의 감시 값 가운데 개발 도구만 부르는 것입니다. 게임도 부르는 것은 그 형식에 있다.
     */
    REFLECT()
    struct SRPGGameModeDevEntries final : DevEntryExtension<SRPGGameModeDevEntries, SRPGGameModeComponent>
    {
        REFLECT_BODY();

        FUNCTION( Watch = "SRPG.TimeScale", Tooltip = "Time scale of the AI step pacing (1 = normal speed)" )
        float32 getTimeScale() const { return getTarget().getSpeed().getTimeScale(); }

        // ---- 캠페인의 감시 값(판을 열기 전에는 0) ----
        FUNCTION( Watch = "SRPG.Funds", Tooltip = "Campaign funds: challenge rewards earned minus draws paid" )
        int32 getFunds() const { return getTarget().getCampaign().getFunds(); }
        FUNCTION( Watch = "SRPG.RosterSize", Tooltip = "Roster entries of the campaign (start roster, captured and drawn units; lost ones stay listed)" )
        int32 getRosterSize() const { return static_cast<int32>( getTarget().getCampaign().getRoster().size() ); }
        FUNCTION( Watch = "SRPG.Challenges", Tooltip = "Challenge conditions met in the missions won so far" )
        int32 getChallengeCount() const { return getTarget().getCampaign().getChallengeCount(); }
        FUNCTION( Watch = "SRPG.Captures", Tooltip = "Enemy units captured into the roster so far" )
        int32 getCaptureCount() const { return getTarget().getCampaign().getCaptureCount(); }
        /** @brief 고른 유닛의 사기 단계(0 = 단계 없음)입니다. 고른 유닛이 없으면 빈 값입니다. */
        FUNCTION( Watch = "SRPG.SelectedMoraleTier", Tooltip = "Morale tier of the selected unit (0 = none); empty without a selection" )
        optional<int32> findSelectedMoraleTier() const
        {
            const SRPGBattlefield::Unit* const pUnit = getField().has_value() ? getField()->findUnit( getTarget().getSelectedUnit() ) : nullptr;
            return pUnit != nullptr ? optional<int32>( getField()->getSettings().countMoraleTier( pUnit->_morale ) ) : nullopt;
        }
        /** @brief 아래 감시 값은 판이 열리기 전이면 빈 값입니다(전장이 아직 없다). */
        FUNCTION( Watch = "SRPG.PhaseTeam", Tooltip = "Team number whose phase it is (0 player, 1 enemy, 2 third)" )
        optional<int32> findPhaseTeam() const { return getField().transform( &SRPGBattlefield::getPhaseTeam ); }
        FUNCTION( Watch = "SRPG.Turn", Tooltip = "Battle turn (1 = first)" )
        optional<int32> findTurn() const { return getField().transform( &SRPGBattlefield::getTurn ); }
        FUNCTION( Watch = "SRPG.EnemiesAlive", Tooltip = "Living enemy units" )
        optional<int32> findEnemiesAlive() const
        {
            return getField().transform( []( const SRPGBattlefield& field )
            { return field.countAlive( kEnemyTeam ); } );
        }
        FUNCTION( Watch = "SRPG.PlayersAlive", Tooltip = "Living player units" )
        optional<int32> findPlayersAlive() const
        {
            return getField().transform( []( const SRPGBattlefield& field )
            { return field.countAlive( kPlayerTeam ); } );
        }
        FUNCTION( Watch = "SRPG.EnemyHP", Tooltip = "Total HP of the living enemy units" )
        optional<int32> findEnemyHP() const
        {
            return getField().transform( []( const SRPGBattlefield& field )
            {
                int32 total = 0;
                for ( const SRPGBattlefield::Unit& unit : field.getUnits() )
                {
                    total += unit._team == kEnemyTeam && unit._bAlive == SW_TRUE ? unit._hp : 0;
                }
                return total;
            } );
        }
        FUNCTION( Watch = "SRPG.BurningCells", Tooltip = "Cells of the battlefield that are on fire" )
        optional<int32> findBurningCells() const { return getField().transform( &SRPGBattlefield::countBurningCells ); }
        /** @brief 성장 기록에 남은 레벨 오름 수입니다. */
        FUNCTION( Watch = "SRPG.LevelUps", Tooltip = "Level-ups left in the battle growth log (pilot and unit)" )
        int32 getLevelUps() const { return static_cast<int32>( kSRPGField<LevelUpLog>.read( getTarget() ).countOfType( GrowthEventType::LevelUp ) ); }

    private:
        const optional<SRPGBattlefield>& getField() const { return kSRPGField<Field>.read( getTarget() ); }
    };
} // namespace sw

#include "SRPGGameModeDevEntries.cpp.gen.inl"
