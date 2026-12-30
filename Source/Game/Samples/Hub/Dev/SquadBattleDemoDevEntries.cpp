#include "pch.h"

#include "Dev/Tools/Reflection/Interface/DevEntryExtension.h"
#include "Dev/Tools/Reflection/Interface/PrivateField.h"

#include "Game/Framework/Runtime/Base/Network/SeatNetSessionComponent.h"
#include "Game/Samples/Hub/FeatureDemo/SquadBattleDemoComponent.h"
#include "Game/Samples/Hub/FeatureDemo/SquadGuildNetSessionComponent.h"

#include "Foundation/Reflection/ReflectedMethod.h"
#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    namespace
    {
        template <typename TName>
        constexpr UnboundPrivateField kSquadBattleDemoField{};
        template <>
        constexpr PrivateField<&SquadBattleDemoComponent::_guildRules> kSquadBattleDemoField<struct GuildRules>{};
        template <>
        constexpr PrivateField<&SquadBattleDemoComponent::_guild> kSquadBattleDemoField<struct Guild>{};
        template <>
        constexpr PrivateField<&SquadBattleDemoComponent::_mode> kSquadBattleDemoField<struct Mode>{};
        template <>
        constexpr PrivateField<&SquadBattleDemoComponent::_trial> kSquadBattleDemoField<struct Trial>{};
        template <>
        constexpr PrivateField<&SquadBattleDemoComponent::_setup> kSquadBattleDemoField<struct Setup>{};
        template <>
        constexpr PrivateField<&SquadBattleDemoComponent::_listSpringOffset> kSquadBattleDemoField<struct SpringOffset>{};
        template <>
        constexpr PrivateField<&SquadBattleDemoComponent::_listChoice> kSquadBattleDemoField<struct Choice>{};
        template <>
        constexpr PrivateField<&SquadBattleDemoComponent::_guildAllowance> kSquadBattleDemoField<struct GuildAllowance>{};
        template <>
        constexpr PrivateField<&SquadBattleDemoComponent::_guildBest> kSquadBattleDemoField<struct GuildBest>{};
        template <>
        constexpr PrivateField<&SquadBattleDemoComponent::_listGuildDamage> kSquadBattleDemoField<struct GuildDamage>{};

        constexpr int32   kNoPart              = -1; ///< 감시 값이 "없는 부위" 를 알리는 수
        constexpr float32 kMillimetersPerMeter = 1000.0f;
    } // namespace

    /**
     * @struct SquadBattleDemoDevEntries
     * @brief `SquadBattleDemoComponent` 의 개발 명령 · 감시 값 가운데 개발 도구만 부르는 것입니다. 게임도 부르는 것은 그 형식에 있다.
     */
    REFLECT()
    struct SquadBattleDemoDevEntries final : DevEntryExtension<SquadBattleDemoDevEntries, SquadBattleDemoComponent>
    {
        REFLECT_BODY();

        FUNCTION( DevCommand = "squad.day", Tooltip = "Advance the guild boss daily reset to a day number" )
        void advanceDay( int32 day ) { kSquadBattleDemoField<Guild>.edit( getTarget() ).advanceDay( kSquadBattleDemoField<GuildRules>.edit( getTarget() ), day ); }
        FUNCTION( Watch = "Squad.Mode", Tooltip = "Mode number: 0 boss, 1 tower, 2 dungeon, 3 guild boss" )
        int32 getMode() const { return static_cast<int32>( kSquadBattleDemoField<Mode>.read( getTarget() ) ); }
        FUNCTION( Watch = "Squad.Running", Tooltip = "1 while a round is being fought" )
        int32 getRunning() const { return getTrial().isRunning() ? 1 : 0; }
        FUNCTION( Watch = "Squad.Result", Tooltip = "0 ongoing, 1 win, 2 lose" )
        int32 getResult() const { return static_cast<int32>( getTrial().getBattle().getResult() ); }
        FUNCTION( Watch = "Squad.Controlled", Tooltip = "Index of the controlled member" )
        int32 getControlled() const { return getTrial().getBattle().getControlled(); }
        FUNCTION( Watch = "Squad.ManualAim", Tooltip = "1 while aiming by hand" )
        int32 getManualAim() const { return getTrial().getBattle().isManualAim() ? 1 : 0; }
        FUNCTION( Watch = "Squad.AimedPart", Tooltip = "Index of the part a shot would hit" )
        int32 getAimedPart() const
        {
            const optional<int32> part = getTrial().getBattle().findAimedPart( getSetup() );
            return part.has_value() ? *part : kNoPart;
        }
        FUNCTION( Watch = "Squad.PartHP", Tooltip = "Hit points of a boss part" )
        int32 getPartHP( const hashed_string& partID ) const
        {
            for ( size_t part = 0; part < getSetup()._listPart.size(); ++part )
            {
                if ( getSetup()._listPart[part]._id == partID )
                    return getTrial().getBattle().getPartHP( static_cast<int32>( part ) );
            }
            return kNoPart;
        }
        FUNCTION( Watch = "Squad.BrokenParts", Tooltip = "Boss parts broken in this round" )
        int32 getBrokenParts() const { return getTrial().getBattle().countBrokenParts(); }
        FUNCTION( Watch = "Squad.BossAttack", Tooltip = "Damage of the next boss attack; broken parts lower it" )
        int32 getBossAttack() const { return getTrial().getBattle().computeBossAttack( getSetup() ); }
        FUNCTION( Watch = "Squad.Reactions", Tooltip = "Element reactions triggered in this round" )
        int32 getReactions() const { return getTrial().getBattle().getReactionCount(); }
        FUNCTION( Watch = "Squad.BurstStage", Tooltip = "Current burst stage" )
        int32 getBurstPhase() const { return getTrial().getBattle().getBurstPhase(); }
        FUNCTION( Watch = "Squad.FullBurst", Tooltip = "1 while full burst is on" )
        int32 getFullBurst() const { return getTrial().getBattle().isFullBurst() ? 1 : 0; }
        FUNCTION( Watch = "Squad.Ammo", Tooltip = "Magazine of the controlled member" )
        int32 getAmmo() const
        {
            const SquadMemberState* const pState = getTrial().getBattle().findMember( getControlled() );
            return pState != nullptr ? pState->_weapon.getMagazineAmmo() : 0;
        }
        FUNCTION( Watch = "Squad.Posture", Tooltip = "1 while the controlled member is out of cover" )
        int32 getPosture() const
        {
            const SquadMemberState* const pState = getTrial().getBattle().findMember( getControlled() );
            return pState != nullptr && pState->_cover._bFiring ? 1 : 0;
        }
        FUNCTION( Watch = "Squad.Sway", Tooltip = "Largest spring offset of the models in millimetres" )
        int32 getSway() const
        {
            float32 largest = 0.0f;
            for ( const float32 offset : kSquadBattleDemoField<SpringOffset>.read( getTarget() ) )
            {
                largest = MathUtil::max( largest, MathUtil::abs( offset ) );
            }
            return MathUtil::roundToIntClamped<int32>( largest * kMillimetersPerMeter );
        }
        FUNCTION( Watch = "Squad.Choices", Tooltip = "Blessings offered and not yet picked" )
        int32 getChoiceCount() const { return static_cast<int32>( kSquadBattleDemoField<Choice>.read( getTarget() ).size() ); }
        FUNCTION( Watch = "Squad.GuildTries", Tooltip = "Guild boss entries left today" )
        int32 getGuildTries() const
        {
            const SquadGuildNetSessionComponent* const pGuildNet = ReflectedMethod<SquadGuildNetSessionComponent*()>::call( getTarget(), "findGuildSession" );
            return pGuildNet != nullptr && pGuildNet->isReplica() ? pGuildNet->getTryCount() : kSquadBattleDemoField<Guild>.read( getTarget() ).getRemaining( kSquadBattleDemoField<GuildRules>.read( getTarget() ), kSquadBattleDemoField<GuildAllowance>.read( getTarget() ) );
        }
        FUNCTION( Watch = "Squad.GuildRank", Tooltip = "Rank of the best guild boss damage, 0 before the first run" )
        int32 getGuildRank() const
        {
            const SquadGuildNetSessionComponent* const pGuildNet = ReflectedMethod<SquadGuildNetSessionComponent*()>::call( getTarget(), "findGuildSession" );
            if ( pGuildNet != nullptr )
                return pGuildNet->getRank();
            if ( kSquadBattleDemoField<GuildBest>.read( getTarget() ) <= 0 )
                return 0;
            int32 rank = 1;
            for ( const int32 damage : kSquadBattleDemoField<GuildDamage>.read( getTarget() ) )
            {
                if ( damage > kSquadBattleDemoField<GuildBest>.read( getTarget() ) )
                    ++rank;
            }
            return rank;
        }
        FUNCTION( Watch = "Squad.GuildBest", Tooltip = "Best guild boss damage; the server decides it in a network session" )
        int32 getGuildBest() const
        {
            const SquadGuildNetSessionComponent* const pGuildNet = ReflectedMethod<SquadGuildNetSessionComponent*()>::call( getTarget(), "findGuildSession" );
            return pGuildNet != nullptr ? pGuildNet->getBestDamage() : kSquadBattleDemoField<GuildBest>.read( getTarget() );
        }

    private:
        const SquadTrial&     getTrial() const { return kSquadBattleDemoField<Trial>.read( getTarget() ); }
        const SquadBattleDef& getSetup() const { return kSquadBattleDemoField<Setup>.read( getTarget() ); }
    };
} // namespace sw

#include "SquadBattleDemoDevEntries.cpp.gen.inl"
