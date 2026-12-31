#include "pch.h"

#include "Dev/Tools/Reflection/Interface/DevEntryExtension.h"
#include "Dev/Tools/Reflection/Interface/PrivateField.h"

#include "Game/Framework/Kits/Genre/Action/Survivors/Component/SurvivorsGameModeComponent.h"
#include "Game/Framework/Runtime/Base/GameData/DepletionUtil.h"
#include "Game/Framework/Runtime/Gameplay/Progression/PlayerStatsSubsystem.h"
#include "Game/Framework/Runtime/Gameplay/Progression/RunAccountProgress.h"

#include "Foundation/Reflection/ReflectedMethod.h"
#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    namespace
    {
        template <typename TName>
        constexpr UnboundPrivateField kSurvivorsField{};
        template <>
        constexpr PrivateField<&MatchGameModeComponent::_seed> kSurvivorsField<struct Seed>{};
        template <>
        constexpr PrivateField<&SurvivorsGameModeComponent::_rules> kSurvivorsField<struct Rules>{};
        template <>
        constexpr PrivateField<&SurvivorsGameModeComponent::_pCatalog> kSurvivorsField<struct Catalog>{};
        template <>
        constexpr PrivateField<&SurvivorsGameModeComponent::_run> kSurvivorsField<struct Run>{};
        template <>
        constexpr PrivateField<&SurvivorsRun::_gold> kSurvivorsField<struct Gold>{};
        template <>
        constexpr PrivateField<&SurvivorsRun::_segmentElapsed> kSurvivorsField<struct SegmentElapsed>{};
        template <>
        constexpr PrivateField<&SurvivorsRun::_playerHP> kSurvivorsField<struct PlayerHP>{};
    } // namespace

    /**
     * @struct SurvivorsGameModeDevEntries
     * @brief `SurvivorsGameModeComponent` 의 개발 명령 · 감시 값 가운데 개발 도구만 부르는 것입니다. 게임도 부르는 것은 그 형식에 있다.
     */
    REFLECT()
    struct SurvivorsGameModeDevEntries final : DevEntryExtension<SurvivorsGameModeDevEntries, SurvivorsGameModeComponent>
    {
        REFLECT_BODY();

        /** @brief 저장한 계정 진행을 지우고 준비 화면을 새로 엽니다. */
        FUNCTION( DevCommand = "survivors.reset_progress", Tooltip = "Forget permanent upgrades, conditions, gold and deaths" )
        void resetProgress()
        {
            if ( getTarget().isStarted() == false || kSurvivorsField<Run>.edit( getTarget() ).initialize( *getCatalog(), kSurvivorsField<Rules>.edit( getTarget() ), kSurvivorsField<Seed>.read( getTarget() ) ) == false )
                return;
            PlayerStatsSubsystem::resetProgress( getTarget(), getTarget().getRun().captureProgress() );
        }
        /** @brief 지금 판을 버리고 저장한 계정 진행을 다시 읽어 준비 화면을 엽니다. */
        FUNCTION( DevCommand = "survivors.reload_progress", Tooltip = "Reopen the preparation from the saved account progress" )
        void reloadProgress()
        {
            if ( getTarget().isStarted() == false || kSurvivorsField<Run>.edit( getTarget() ).initialize( *getCatalog(), kSurvivorsField<Rules>.edit( getTarget() ), kSurvivorsField<Seed>.read( getTarget() ) ) == false )
                return;
            (void)ReflectedMethod<bool()>::call( getTarget(), "openProgress" ); // 이름은 판을 열 때 보았다
        }
        /** @brief 금화를 더해 저장합니다(시나리오 · 확인용). */
        FUNCTION( DevCommand = "survivors.grant_gold", Tooltip = "Add gold to the account progress" )
        void grantGold( int32 amount )
        {
            if ( getTarget().isStarted() == false )
                return;
            int32& gold = kSurvivorsField<Gold>.edit( kSurvivorsField<Run>.edit( getTarget() ) );
            gold        = MathUtil::max( 0, gold + amount );
            ReflectedMethod<void()>::call( getTarget(), "saveProgress" );
        }
        [[nodiscard]] FUNCTION( DevCommand = "survivors.seed", Tooltip = "Reopen the preparation with another run seed (picks the branching map)" )
        bool devSetSeed( int32 seed )
        {
            if ( getTarget().isStarted() == false || seed <= 0 )
                return false;
            ReflectedMethod<void( uint32 )>::call( getTarget(), "setSeed", static_cast<uint32>( seed ) );
            reloadProgress();
            return true;
        }
        [[nodiscard]] FUNCTION( DevCommand = "survivors.take", Tooltip = "Take an upgrade a number of times without a level up" )
        bool devTake( const hashed_string& upgradeID, int32 rankCount )
        {
            return getTarget().isStarted() && kSurvivorsField<Run>.edit( getTarget() ).takeUpgrade( *getCatalog(), kSurvivorsField<Rules>.edit( getTarget() ), upgradeID, rankCount );
        }
        /** @brief 지금 구간의 시간을 다 채웁니다. 다음 걸음이 구간을 끝낸다. */
        [[nodiscard]] FUNCTION( DevCommand = "survivors.end_segment", Tooltip = "Fill the time of the current segment" )
        bool devEndSegment()
        {
            if ( isPlaying() == false )
                return false;
            kSurvivorsField<SegmentElapsed>.edit( kSurvivorsField<Run>.edit( getTarget() ) ) = kSurvivorsField<Rules>.read( getTarget() )._segmentTime;
            return true;
        }
        /** @brief 플레이어의 체력을 깎습니다. 0 이하면 다음 걸음이 판을 끝낸다. */
        [[nodiscard]] FUNCTION( DevCommand = "survivors.hurt", Tooltip = "Take health from the player" )
        bool devHurt( float32 damage )
        {
            if ( isPlaying() == false )
                return false;
            (void)DepletionUtil::take( kSurvivorsField<PlayerHP>.edit( kSurvivorsField<Run>.edit( getTarget() ) ), damage );
            return true;
        }
        [[nodiscard]] FUNCTION( DevCommand = "survivors.spawn", Tooltip = "Put a ring of enemies around the player at a distance (m)" )
        bool devSpawn( int32 count, float32 distance )
        {
            if ( getTarget().isStarted() == false || count <= 0 )
                return false;
            const float2 player = getTarget().getRun().getPlayerPosition();
            for ( int32 index = 0; index < count; ++index )
            {
                const float32 angle = MathUtil::kTwoPi * static_cast<float32>( index ) / static_cast<float32>( count );
                const float2  position{ player._x + MathUtil::cos( angle ) * distance, player._y + MathUtil::sin( angle ) * distance };
                if ( kSurvivorsField<Run>.edit( getTarget() ).spawnEnemy( kSurvivorsField<Rules>.edit( getTarget() ), position, false ) == false )
                    return false;
            }
            return true;
        }
        FUNCTION( Watch = "Survivors.Phase", Tooltip = "SurvivorsPhase name of the run" )
        optional<SurvivorsPhase> findPhase() const
        {
            if ( getTarget().isStarted() == false )
                return nullopt;
            return optional<SurvivorsPhase>{ getTarget().getRun().getPhase() };
        }
        FUNCTION( Watch = "Survivors.Level", Tooltip = "Level in this run" )
        optional<int32> findLevel() const
        {
            if ( getTarget().isStarted() == false )
                return nullopt;
            return optional<int32>{ getTarget().getRun().getLevel() };
        }
        FUNCTION( Watch = "Survivors.Kills", Tooltip = "Kills in this run" )
        optional<int32> findKillCount() const
        {
            if ( getTarget().isStarted() == false )
                return nullopt;
            return optional<int32>{ getTarget().getRun().getKillCount() };
        }
        FUNCTION( Watch = "Survivors.Enemies", Tooltip = "Enemies alive" )
        optional<int32> findEnemyCount() const
        {
            if ( getTarget().isStarted() == false )
                return nullopt;
            return optional<int32>{ getTarget().getRun().getEnemyCount() };
        }
        FUNCTION( Watch = "Survivors.Deaths", Tooltip = "Deaths since the director started" )
        optional<int32> findDeathCount() const
        {
            if ( getTarget().isStarted() == false )
                return nullopt;
            return optional<int32>{ getTarget().getRun().getDeathCount() };
        }
        FUNCTION( Watch = "Survivors.Keepsake", Tooltip = "Rank of the equipped keepsake, 0 when none" )
        optional<int32> findKeepsakeRank() const
        {
            if ( getTarget().isStarted() == false )
                return nullopt;
            return optional<int32>{ getTarget().getRun().getKeepsakeRank() };
        }
        FUNCTION( Watch = "Survivors.Gold", Tooltip = "Gold of the account" )
        optional<int32> findGold() const
        {
            if ( getTarget().isStarted() == false )
                return nullopt;
            return optional<int32>{ getTarget().getRun().getGold() };
        }
        FUNCTION( Watch = "Survivors.Heat", Tooltip = "Heat of the difficulty conditions that are on" )
        optional<int32> findHeat() const
        {
            if ( getTarget().isStarted() == false )
                return nullopt;
            return optional<int32>{ getTarget().getRun().getHeat( *getCatalog() ) };
        }
        FUNCTION( Watch = "Survivors.Choices", Tooltip = "Choices in the current phase" )
        optional<int32> findChoiceCount() const
        {
            if ( getTarget().isStarted() == false )
                return nullopt;
            return optional<int32>{ static_cast<int32>( getTarget().getRun().getChoices().size() ) };
        }
        FUNCTION( Watch = "Survivors.PlayerHealth", Tooltip = "Health of the player" )
        optional<float32> findPlayerHealth() const
        {
            if ( getTarget().isStarted() == false )
                return nullopt;
            return optional<float32>{ getTarget().getRun().getPlayerHP() };
        }
        FUNCTION( Watch = "Survivors.EnemyHealth", Tooltip = "Health of the oldest enemy alive, none without enemies" )
        optional<float32> findEnemyHealth() const
        {
            if ( getTarget().isStarted() == false || getTarget().getRun().getEnemies().empty() )
                return nullopt;
            return optional<float32>{ getTarget().getRun().getEnemies().front()._hp };
        }
        FUNCTION( Watch = "Survivors.Floor", Tooltip = "Floor of the current segment (0 = first)" )
        optional<int32> findFloor() const
        {
            if ( getTarget().isStarted() == false )
                return nullopt;
            return optional<int32>{ getTarget().getRun().getFloor() };
        }
        FUNCTION( Watch = "Survivors.NodeType", Tooltip = "Branch type of the current segment" )
        optional<hashed_string> findNodeType() const
        {
            if ( getTarget().isStarted() == false )
                return nullopt;
            return optional<hashed_string>{ getTarget().getRun().getNodeType() };
        }
        FUNCTION( Watch = "Survivors.Rerolls", Tooltip = "Rerolls left in this run" )
        optional<int32> findRerollCount() const
        {
            if ( getTarget().isStarted() == false )
                return nullopt;
            return optional<int32>{ getTarget().getRun().getRerollLeft() };
        }
        FUNCTION( Watch = "Survivors.Banishes", Tooltip = "Banishes left in this run" )
        optional<int32> findBanishCount() const
        {
            if ( getTarget().isStarted() == false )
                return nullopt;
            return optional<int32>{ getTarget().getRun().getBanishLeft() };
        }
        FUNCTION( Watch = "Survivors.Rank", Tooltip = "Rank in this run of the upgrade given as key" )
        optional<int32> findRank( const hashed_string& upgradeID ) const
        {
            if ( getTarget().isStarted() == false )
                return nullopt;
            return optional<int32>{ getTarget().getRun().getBuild().getRank( upgradeID ) };
        }

    private:
        bool                                    isPlaying() const { return getTarget().isStarted() && getTarget().getRun().getPhase() == SurvivorsPhase::Playing; }
        const BoundAssetRef<RunUpgradeCatalog>& getCatalog() const { return kSurvivorsField<Catalog>.read( getTarget() ); }
    };
} // namespace sw

#include "SurvivorsGameModeDevEntries.cpp.gen.inl"
