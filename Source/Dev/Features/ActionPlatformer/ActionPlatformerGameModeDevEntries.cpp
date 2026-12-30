#include "pch.h"

#include "Dev/Tools/Reflection/Interface/DevEntryExtension.h"
#include "Dev/Tools/Reflection/Interface/PrivateField.h"

#include "Game/Framework/Kits/Genre/Action/ActionPlatformer/Component/ActionPlatformerGameModeComponent.h"

#include "Foundation/Reflection/ReflectedMethod.h"
#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    namespace
    {
        template <typename TName>
        constexpr UnboundPrivateField kActionPlatformerField{};
        template <>
        constexpr PrivateField<&ActionPlatformerGameModeComponent::_run> kActionPlatformerField<struct Run>{};
        template <>
        constexpr PrivateField<&ActionPlatformerGameModeComponent::_body> kActionPlatformerField<struct Body>{};
        template <>
        constexpr PrivateField<&ActionPlatformerGameModeComponent::_respawn> kActionPlatformerField<struct Respawn>{};
        template <>
        constexpr PrivateField<&ActionPlatformerGameModeComponent::_lastRespawnPolicy> kActionPlatformerField<struct LastRespawnPolicy>{};
        template <>
        constexpr PrivateField<&ActionPlatformerGameModeComponent::_rogueSeed> kActionPlatformerField<struct RogueSeed>{};
        template <>
        constexpr PrivateField<&ActionPlatformerGameModeComponent::_rogue> kActionPlatformerField<struct Rogue>{};
        template <>
        constexpr PrivateField<&ActionPlatformerGameModeComponent::_rogueID> kActionPlatformerField<struct RogueID>{};
        template <>
        constexpr PrivateField<&ActionPlatformerGameModeComponent::_pCatalog> kActionPlatformerField<struct Catalog>{};
        template <>
        constexpr PrivateField<&ActionPlatformerGameModeComponent::_listEnemy> kActionPlatformerField<struct Enemy>{};
        template <>
        constexpr PrivateField<&ActionPlatformerGameModeComponent::_combat> kActionPlatformerField<struct Combat>{};
        template <>
        constexpr PrivateField<&ActionPlatformerGameModeComponent::_switchComboID> kActionPlatformerField<struct SwitchComboID>{};
    } // namespace

    /**
     * @struct ActionPlatformerGameModeDevEntries
     * @brief `ActionPlatformerGameModeComponent` 의 개발 명령 · 감시 값 가운데 개발 도구만 부르는 것입니다. 게임도 부르는 것은 그 형식에 있다.
     */
    REFLECT()
    struct ActionPlatformerGameModeDevEntries final : DevEntryExtension<ActionPlatformerGameModeDevEntries, ActionPlatformerGameModeComponent>
    {
        REFLECT_BODY();

        /** @brief 아래 감시 값 다섯은 판이 열리기 전이면 빈 값입니다(진행이 아직 없다). */
        FUNCTION( Watch = "ActionPlatformer.State", Tooltip = "ActionStageState name of the action platformer run" )
        optional<ActionStageState> findRunState() const { return getRun().transform( &ActionStageRun::getState ); }
        FUNCTION( Watch = "ActionPlatformer.Checkpoint", Tooltip = "Last checkpoint index passed (-1 = the stage start)" )
        optional<int32> findCheckpointIndex() const { return getRun().transform( &ActionStageRun::getCheckpointIndex ); }
        FUNCTION( Watch = "ActionPlatformer.Secrets", Tooltip = "Secrets picked up (committed and carried)" )
        optional<int32> findSecretCount() const
        {
            return getRun().transform( []( const ActionStageRun& run )
            { return run.getSecretCommittedCount() + run.getSecretPendingCount(); } );
        }
        FUNCTION( Watch = "ActionPlatformer.Lives", Tooltip = "Lives left" )
        optional<int32> findLives() const { return getRun().transform( &ActionStageRun::getLives ); }
        FUNCTION( Watch = "ActionPlatformer.Score", Tooltip = "Run score 0..100 (time, hits, secrets)" )
        optional<float32> findScore() const
        {
            return getRun().transform( []( const ActionStageRun& run )
            { return run.computeResult()._score; } );
        }
        FUNCTION( Watch = "ActionPlatformer.PlayerX", Tooltip = "Player body world X" )
        float32 getPlayerX() const { return getBody().getPosition()._x; }
        FUNCTION( Watch = "ActionPlatformer.PlayerY", Tooltip = "Player body world Y" )
        float32 getPlayerY() const { return getBody().getPosition()._y; }
        FUNCTION( Watch = "ActionPlatformer.RespawnPhase", Tooltip = "RespawnPhase name of the respawn flow" )
        RespawnPhase getRespawnPhase() const { return kActionPlatformerField<Respawn>.read( getTarget() ).getPhase(); }
        /** @brief 마지막 부활의 정책입니다. 아직 부활하지 않았으면 값이 없다. */
        FUNCTION( Watch = "ActionPlatformer.LastRespawnPolicy", Tooltip = "RespawnPolicyType name of the last respawn (no value before the first one)" )
        optional<RespawnPolicyType> findLastRespawnPolicy() const { return kActionPlatformerField<LastRespawnPolicy>.read( getTarget() ); }
        FUNCTION( Watch = "ActionPlatformer.InPlaceUses", Tooltip = "Respawns used by the in-place policy" )
        int32 getInPlaceUses() const { return kActionPlatformerField<Respawn>.read( getTarget() ).getPolicyUses( RespawnPolicyType::InPlace ); }
        FUNCTION( Watch = "ActionPlatformer.MoveMode", Tooltip = "ActionMoveMode name of the body (Normal, Glide, Grapple, Drill)" )
        ActionMoveMode getMoveMode() const { return getBody().getMode(); }
        FUNCTION( Watch = "ActionPlatformer.Hooked", Tooltip = "ActionGrapplingHookTarget name of what the chain holds (None, Enemy, Shot)" )
        ActionGrapplingHookTarget getHookTarget() const { return getTarget().getHook().getTarget(); }
        /** @brief 갈림길 판의 저장한 계정 진행을 지우고 준비 단계로 엽니다. */
        FUNCTION( DevCommand = "actionplatformer.reset_rogue", Tooltip = "Forget permanent upgrades and gold of the rogue run" )
        void resetRogueProgress()
        {
            const ActionRogueDef* const pRogue = getTarget().isStarted() && getTarget().isRogue() ? kActionPlatformerField<Catalog>.read( getTarget() )->findRogue( kActionPlatformerField<RogueID>.read( getTarget() ) ) : nullptr;
            if ( pRogue != nullptr )
                kActionPlatformerField<Rogue>.edit( getTarget() ).resetProgress( getTarget(), *pRogue, kActionPlatformerField<RogueSeed>.read( getTarget() ) );
        }
        /** @brief 지금 곳의 적을 모두 쓰러뜨립니다. 방의 모습을 씨앗이 정하는 판을 시나리오가 지나갈 때 쓴다. 진행 중이 아니면 아무것도 하지 않습니다. */
        FUNCTION( DevCommand = "actionplatformer.clear_room", Tooltip = "Defeat every enemy of the current room" )
        void defeatEnemies()
        {
            if ( getTarget().isAcceptingInput() == false )
                return;
            for ( ActionPlatformerGameModeComponent::Enemy& enemy : kActionPlatformerField<Enemy>.edit( getTarget() ) )
            {
                if ( enemy._bAlive == SW_TRUE )
                    ReflectedMethod<void( ActionPlatformerGameModeComponent::Enemy&, int32 )>::call( getTarget(), "hurtEnemy", enemy, enemy._health );
            }
        }
        FUNCTION( Watch = "ActionPlatformer.RoguePhase", Tooltip = "ActionRoguePhase name of the rogue run" )
        ActionRoguePhase getRoguePhase() const { return kActionPlatformerField<Rogue>.read( getTarget() ).getRun().getPhase(); }
        FUNCTION( Watch = "ActionPlatformer.Gold", Tooltip = "Gold of the rogue run (kept across runs)" )
        int32 getRogueGold() const { return kActionPlatformerField<Rogue>.read( getTarget() ).getRun().getGold(); }
        FUNCTION( Watch = "ActionPlatformer.Health", Tooltip = "Health of the rogue run" )
        int32 getRogueHealth() const { return kActionPlatformerField<Rogue>.read( getTarget() ).getRun().getHealth(); }
        FUNCTION( Watch = "ActionPlatformer.Mana", Tooltip = "Spell mana of the rogue run" )
        int32 getRogueMana() const { return kActionPlatformerField<Rogue>.read( getTarget() ).getRun().getMana(); }
        FUNCTION( Watch = "ActionPlatformer.Satiety", Tooltip = "How full the player of the rogue run is" )
        int32 getSatiety() const { return kActionPlatformerField<Rogue>.read( getTarget() ).getRun().getSatiety(); }
        FUNCTION( Watch = "ActionPlatformer.MaskRank", Tooltip = "Rank of the mask worn now (no value = no mask)" )
        optional<int32> findWornMaskRank() const { return getTarget().findMaskRank( 0 ); }
        FUNCTION( Watch = "ActionPlatformer.SpareMaskRank", Tooltip = "Rank of the spare mask (no value = no spare mask)" )
        optional<int32> findSpareMaskRank() const { return getTarget().findMaskRank( 1 ); }
        /** @brief 가면을 다시 바꿔 쓸 수 있기까지 남은 프레임 수입니다(콤보 전환의 쿨다운). 싸움이 없는 판이면 빈 값입니다. */
        FUNCTION( Watch = "ActionPlatformer.SwapWait", Tooltip = "Frames until the masks (or the two combos) can be swapped again" )
        optional<int32> findSwapWaitFrames() const { return getCombat().transform( &ActionPlatformerCombatSimulation::getSwitchCooldownFrames ); }
        FUNCTION( Watch = "ActionPlatformer.Chapter", Tooltip = "Chapter index of the rogue run (0 = the first map)" )
        int32 getRogueChapter() const { return kActionPlatformerField<Rogue>.read( getTarget() ).getRun().getChapterIndex(); }
        FUNCTION( Watch = "ActionPlatformer.TagBonuses", Tooltip = "Tag count bonuses the boons of this run reached" )
        int32 countTagBonuses() const { return kActionPlatformerField<Rogue>.read( getTarget() ).countTagBonuses(); }
        FUNCTION( Watch = "ActionPlatformer.Upgrades", Tooltip = "Permanent upgrades owned" )
        int32 getUpgradeCount() const { return static_cast<int32>( kActionPlatformerField<Rogue>.read( getTarget() ).getRun().getPermanent()._listRank.size() ); }
        /** @brief 눈앞에 걸 수 있는 적 탄이 있으면 1 입니다. */
        FUNCTION( Watch = "ActionPlatformer.ShotInReach", Tooltip = "1 while the chain could catch an enemy shot" )
        int32 getShotInReach() const { return ReflectedMethod<optional<ProjectileState>()>::call( getTarget(), "findShotInReach" ).has_value() ? 1 : 0; }
        /** @brief 아래 감시 값 둘은 판이 열리기 전이면 빈 값입니다. */
        FUNCTION( Watch = "ActionPlatformer.Hits", Tooltip = "Hits the player took (they cost grade points)" )
        optional<int32> findHitCount() const
        {
            return getRun().transform( []( const ActionStageRun& run )
            { return run.computeResult()._hitCount; } );
        }
        /** @brief 지금 든 콤보의 자리입니다(0 은 `Combo`, 1 은 `Switch Combo`). 싸움이 없는 판이면 빈 값입니다. */
        FUNCTION( Watch = "ActionPlatformer.ComboSlot", Tooltip = "0 = the Combo weapon, 1 = the Switch Combo weapon" )
        optional<int32> findComboSlot() const
        {
            if ( getCombat().has_value() == false )
                return nullopt;
            return getCombat()->getComboID() == kActionPlatformerField<SwitchComboID>.read( getTarget() ) ? 1 : 0;
        }

    private:
        const optional<ActionStageRun>&                   getRun() const { return kActionPlatformerField<Run>.read( getTarget() ); }
        const ActionPlatformerMotor&                      getBody() const { return kActionPlatformerField<Body>.read( getTarget() ); }
        const optional<ActionPlatformerCombatSimulation>& getCombat() const { return kActionPlatformerField<Combat>.read( getTarget() ); }
    };
} // namespace sw

#include "ActionPlatformerGameModeDevEntries.cpp.gen.inl"
