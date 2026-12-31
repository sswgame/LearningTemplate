#include "pch.h"

#include "Dev/Tools/Reflection/Interface/DevEntryExtension.h"
#include "Dev/Tools/Reflection/Interface/PrivateField.h"

#include "Game/Framework/Kits/Genre/Horror/AsymmetricHorror/Component/AsymmetricHorrorGameModeComponent.h"

#include "Foundation/Reflection/ReflectedMethod.h"
#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    namespace
    {
        template <typename TName>
        constexpr UnboundPrivateField kAsymmetricHorrorField{};
        template <>
        constexpr PrivateField<&AsymmetricHorrorGameModeComponent::_match> kAsymmetricHorrorField<struct Match>{};
        template <>
        constexpr PrivateField<&AsymmetricHorrorGameModeComponent::_bot> kAsymmetricHorrorField<struct Bot>{};
        template <>
        constexpr PrivateField<&AsymmetricHorrorGameModeComponent::_killerRelease> kAsymmetricHorrorField<struct KillerRelease>{};
        template <>
        constexpr PrivateField<&AsymmetricHorrorGameModeComponent::_bKillerFrozen> kAsymmetricHorrorField<struct KillerFrozen>{};
        template <>
        constexpr PrivateField<&AsymmetricHorrorGameModeComponent::_session> kAsymmetricHorrorField<struct NetSession>{};

        constexpr int32 kCompanion = 1;  ///< 감시 값이 동료로 읽는 생존자
        constexpr int32 kKiller    = -1; ///< 개발 명령이 살인마를 가리키는 번호(판의 이벤트와 같다)
    } // namespace

    /**
     * @struct AsymmetricHorrorGameModeDevEntries
     * @brief `AsymmetricHorrorGameModeComponent` 의 개발 명령 · 감시 값 가운데 개발 도구만 부르는 것입니다. 게임도 부르는 것은 그 형식에 있다.
     */
    REFLECT()
    struct AsymmetricHorrorGameModeDevEntries final : DevEntryExtension<AsymmetricHorrorGameModeDevEntries, AsymmetricHorrorGameModeComponent>
    {
        REFLECT_BODY();

        // 아래 읽기는 판을 연 뒤에만 부른다(열기 전이면 멈춘다). 감시 값(`find…`)은 열기 전에 값이 없다.
        FUNCTION( Watch = "AsymmetricHorror.Generators", Tooltip = "Generators repaired" )
        optional<int32> findCompletedGenerators() const { return getMatch().has_value() ? optional<int32>{ ReflectedMethod<int32()>::call( getTarget(), "getCompletedGenerators" ) } : nullopt; }
        FUNCTION( Watch = "AsymmetricHorror.OpenGates", Tooltip = "Exit gates that stand open" )
        optional<int32> findOpenGates() const { return getMatch().has_value() ? optional<int32>{ ReflectedMethod<int32()>::call( getTarget(), "countOpenGates" ) } : nullopt; }
        FUNCTION( Watch = "AsymmetricHorror.Escaped", Tooltip = "Survivors who escaped" )
        optional<int32> findEscaped() const { return getMatch().has_value() ? optional<int32>{ ReflectedMethod<int32()>::call( getTarget(), "countEscaped" ) } : nullopt; }
        FUNCTION( Watch = "AsymmetricHorror.Sacrificed", Tooltip = "Survivors who were sacrificed" )
        optional<int32> findSacrificed() const { return getMatch().has_value() ? optional<int32>{ ReflectedMethod<int32()>::call( getTarget(), "countSacrificed" ) } : nullopt; }
        FUNCTION( Watch = "AsymmetricHorror.GatesPowered", Tooltip = "1 when the exit gates have power" )
        optional<bool> findGatesPowered() const { return getMatch().has_value() ? optional<bool>{ ReflectedMethod<bool()>::call( getTarget(), "isEveryGatePowered" ) } : nullopt; }
        FUNCTION( Watch = "AsymmetricHorror.PlayerX", Tooltip = "Absolute X of survivor 0 (m)" )
        optional<float32> findPlayerX() const { return getMatch().transformWith( *this, &AsymmetricHorrorGameModeDevEntries::getPlayerX ); }
        FUNCTION( Watch = "AsymmetricHorror.PlayerActivity", Tooltip = "SurvivorActivity name of what the first survivor does" )
        optional<SurvivorActivity> findPlayerActivity() const { return getMatch().has_value() ? optional<SurvivorActivity>{ ReflectedMethod<SurvivorActivity()>::call( getTarget(), "getPlayerActivity" ) } : nullopt; }
        FUNCTION( Watch = "AsymmetricHorror.PlayerState", Tooltip = "SurvivorState name of the first survivor" )
        optional<SurvivorState> findPlayerState() const
        {
            const AsymmetricHorrorSurvivor* const pPlayer = ReflectedMethod<const AsymmetricHorrorSurvivor*( int32 )>::call( getTarget(), "findSurvivor", AsymmetricHorrorGameModeComponent::kPlayer );
            return pPlayer != nullptr ? optional<SurvivorState>{ pPlayer->_state } : nullopt;
        }
        FUNCTION( Watch = "AsymmetricHorror.CompanionState", Tooltip = "SurvivorState name of the second survivor" )
        optional<SurvivorState> findCompanionState() const
        {
            const AsymmetricHorrorSurvivor* const pCompanion = ReflectedMethod<const AsymmetricHorrorSurvivor*( int32 )>::call( getTarget(), "findSurvivor", kCompanion );
            return pCompanion != nullptr ? optional<SurvivorState>{ pCompanion->_state } : nullopt;
        }
        FUNCTION( Watch = "AsymmetricHorror.HookStage", Tooltip = "Hook stage the first survivor reached (0 when never hooked)" )
        optional<int32> findPlayerHookStage() const
        {
            const AsymmetricHorrorSurvivor* const pPlayer = ReflectedMethod<const AsymmetricHorrorSurvivor*( int32 )>::call( getTarget(), "findSurvivor", AsymmetricHorrorGameModeComponent::kPlayer );
            return pPlayer != nullptr ? optional<int32>{ pPlayer->_hookStage } : nullopt;
        }
        FUNCTION( Watch = "AsymmetricHorror.Score", Tooltip = "Bloodpoints of the first survivor over all categories" )
        optional<float32> findPlayerScore() const
        {
            const AsymmetricHorrorSurvivor* const pPlayer = ReflectedMethod<const AsymmetricHorrorSurvivor*( int32 )>::call( getTarget(), "findSurvivor", AsymmetricHorrorGameModeComponent::kPlayer );
            if ( pPlayer == nullptr )
                return nullopt;
            float32 total = 0.0f;
            for ( const StatValue& value : pPlayer->_score.getValues() )
            {
                total += value._value;
            }
            return total;
        }
        FUNCTION( Watch = "AsymmetricHorror.SkillCheckLeft", Tooltip = "Seconds until the open skill check of the first survivor is due; absent while no check is open" )
        optional<float32> findSkillCheckLeft() const
        {
            const InteractionProgress* const pProgress = getMatch().has_value() ? getMatch()->findActivityProgress( AsymmetricHorrorGameModeComponent::kPlayer ) : nullptr;
            const bool                       bOpen     = pProgress != nullptr && pProgress->hasPendingSkillCheck() && pProgress->getSkillCheckParticipant() == static_cast<uint32>( AsymmetricHorrorGameModeComponent::kPlayer );
            return bOpen ? optional<float32>{ pProgress->getSkillCheckTargetTime() - pProgress->getTime() } : nullopt;
        }
        FUNCTION( Watch = "AsymmetricHorror.PalletsDropped", Tooltip = "Pallets lying across the path (dropped and not broken yet)" )
        optional<int32> findDroppedPalletCount() const { return getMatch().transformWith( *this, &AsymmetricHorrorGameModeDevEntries::getDroppedPalletCount ); }
        FUNCTION( Watch = "AsymmetricHorror.KickedGenerators", Tooltip = "Generators losing progress after a kick" )
        optional<int32> findKickedGenerators() const { return getMatch().transformWith( *this, &AsymmetricHorrorGameModeDevEntries::countKickedGenerators ); }
        FUNCTION( Watch = "AsymmetricHorror.RepairProgress", Tooltip = "Repair progress of all generators added up (1 each)" )
        optional<float32> findRepairProgress() const { return getMatch().transformWith( *this, &AsymmetricHorrorGameModeDevEntries::sumRepairProgress ); }
        FUNCTION( Watch = "AsymmetricHorror.HatchOpen", Tooltip = "1 while the hatch stands open" )
        optional<bool> findHatchOpen() const { return getMatch().transformWith( *this, &AsymmetricHorrorGameModeDevEntries::isHatchOpen ); }
        FUNCTION( Watch = "AsymmetricHorror.CollapseLeft", Tooltip = "Seconds until the collapse sacrifices everyone still inside (0 before it starts)" )
        optional<float32> findCollapseLeft() const { return getMatch().transformWith( *this, &AsymmetricHorrorGameModeDevEntries::getCollapseLeft ); }
        FUNCTION( Watch = "AsymmetricHorror.KillerStunned", Tooltip = "1 while the killer is stunned" )
        optional<bool> findKillerStunned() const { return getMatch().transformWith( *this, &AsymmetricHorrorGameModeDevEntries::isKillerStunned ); }
        FUNCTION( Watch = "AsymmetricHorror.KillerTargets", Tooltip = "Survivors the killer remembers seeing or hearing" )
        int32 getKillerTargetCount() const { return kAsymmetricHorrorField<Bot>.read( getTarget() ).getPerceivedCount(); }
        /** @brief 서버가 보낸 마지막 스냅샷의 틱입니다. 받은 적이 없으면(서버 · 혼자 하는 판 포함) 값이 없습니다. */
        FUNCTION( Watch = "AsymmetricHorrorNet.SnapshotTick", Tooltip = "Tick of the last match snapshot received from the host (no value on the host or in a solo match)" )
        optional<int32> findNetSnapshotTick() const
        {
            const AsymmetricHorrorSnapshot* const pSnapshot = kAsymmetricHorrorField<NetSession>.read( getTarget() ).findRemote();
            return pSnapshot != nullptr ? optional<int32>{ static_cast<int32>( pSnapshot->_tick ) } : nullopt;
        }

        // ---- 판 만들기(시나리오 · 개발 명령) ----
        [[nodiscard]] FUNCTION( DevCommand = "asymhorror.freezekiller", Tooltip = "Stop (1) or release (0) the killer bot; releasing also ends its head start" )
        bool freezeKiller( float32 on )
        {
            kAsymmetricHorrorField<KillerFrozen>.edit( getTarget() ) = on != 0.0f ? SW_TRUE : SW_FALSE;
            if ( kAsymmetricHorrorField<KillerFrozen>.read( getTarget() ) == SW_FALSE )
                kAsymmetricHorrorField<KillerRelease>.edit( getTarget() ).clear();
            return true;
        }
        [[nodiscard]] FUNCTION( DevCommand = "asymhorror.hit", Tooltip = "Hurt a survivor by one step (healthy, injured, dying) as a killer attack does" )
        bool hitSurvivor( int32 survivor ) { return getMatch().has_value() && kAsymmetricHorrorField<Match>.edit( getTarget() )->hitSurvivor( survivor ) != KillerAttackResult::NotReady; }
        [[nodiscard]] FUNCTION( DevCommand = "asymhorror.place", Tooltip = "Put a survivor (0 is the player) or the killer (-1, facing the player) on a stage position" )
        bool place( int32 subject, float32 x, float32 z )
        {
            if ( getMatch().has_value() == false )
                return false;
            const float3 position{ x, 0.0f, z };
            if ( subject != kKiller )
                return kAsymmetricHorrorField<Match>.edit( getTarget() )->placeSurvivor( subject, position );
            kAsymmetricHorrorField<Match>.edit( getTarget() )->placeKiller( position, getMatch()->findSurvivor( AsymmetricHorrorGameModeComponent::kPlayer )->_position ); // 무대에는 생존자가 하나는 있다(`populate`)
            return true;
        }

    private:
        const optional<AsymmetricHorrorMatch>& getMatch() const { return kAsymmetricHorrorField<Match>.read( getTarget() ); }
        float32                                getPlayerX() const
        {
            const AsymmetricHorrorSurvivor* pPlayer = getTarget().getMatch().findSurvivor( AsymmetricHorrorGameModeComponent::kPlayer );
            return pPlayer != nullptr ? pPlayer->_position._x : 0.0f;
        }
        int32 getDroppedPalletCount() const
        {
            int32 count = 0;
            for ( size_t pallet = 0; pallet < getTarget().getStage()._listPallet.size(); ++pallet )
            {
                count += getTarget().getMatch().getPalletState( static_cast<int32>( pallet ) ) == PalletState::Dropped ? 1 : 0;
            }
            return count;
        }
        int32 countKickedGenerators() const
        {
            const AsymmetricHorrorMatch& match = getTarget().getMatch();
            int32                        count = 0;
            for ( int32 generator = 0; generator < match.getGeneratorCount(); ++generator )
            {
                count += match.findGenerator( generator )->_bKicked == SW_TRUE ? 1 : 0;
            }
            return count;
        }
        float32 sumRepairProgress() const
        {
            const AsymmetricHorrorMatch& match = getTarget().getMatch();
            float32                      sum   = 0.0f;
            for ( int32 generator = 0; generator < match.getGeneratorCount(); ++generator )
            {
                sum += match.findGenerator( generator )->_progress.getProgress();
            }
            return sum;
        }
        bool    isHatchOpen() const { return getTarget().getMatch().isHatchOpen(); }
        float32 getCollapseLeft() const { return getTarget().getMatch().getCollapseLeft(); }
        bool    isKillerStunned() const { return getTarget().getMatch().getKiller()._stunRemaining.isActive(); }
    };
} // namespace sw

#include "AsymmetricHorrorGameModeDevEntries.cpp.gen.inl"
