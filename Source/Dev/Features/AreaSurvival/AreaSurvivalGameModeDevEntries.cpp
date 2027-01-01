#include "pch.h"

#include "Dev/Tools/Reflection/Interface/DevEntryExtension.h"
#include "Dev/Tools/Reflection/Interface/PrivateField.h"

#include "Game/Framework/Kits/Genre/Action/AreaSurvival/Component/AreaSurvivalGameModeComponent.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    namespace
    {
        template <typename TName>
        constexpr UnboundPrivateField kAreaSurvivalField{};
        template <>
        constexpr PrivateField<&AreaSurvivalGameModeComponent::_match> kAreaSurvivalField<struct Match>{};
    } // namespace

    /**
     * @struct AreaSurvivalGameModeDevEntries
     * @brief `AreaSurvivalGameModeComponent` 의 개발 명령 · 감시 값 가운데 개발 도구만 부르는 것입니다. 게임도 부르는 것은 그 형식에 있다.
     */
    REFLECT()
    struct AreaSurvivalGameModeDevEntries final : DevEntryExtension<AreaSurvivalGameModeDevEntries, AreaSurvivalGameModeComponent>
    {
        REFLECT_BODY();

        /** @brief 넷 판에서 원격 플레이어의 명령이 판에 들어간 수입니다(서버 · 클라이언트 같다). */
        FUNCTION( Watch = "AreaSurvivalNet.RemoteCommands", Tooltip = "Commands of the remote players the match accepted" )
        int32 countRemoteCommands() const { return AreaSurvivalNetSession::countRemoteCommands( getTarget().getMatch() ); }
        FUNCTION( Watch = "AreaSurvival.Alive", Tooltip = "Living survivors" )
        int32 getAliveCount() const { return getTarget().getMatch().countLiving(); }
        FUNCTION( Watch = "AreaSurvival.Restricted", Tooltip = "Areas that are restricted now" )
        int32 getRestrictedCount() const { return getTarget().getMatch().countRestricted(); }
        FUNCTION( Watch = "AreaSurvival.PlayerItems", Tooltip = "Items in the player survivor's bag" )
        int32 getPlayerItemCount() const
        { return getTarget().getMatch().getSurvivors().empty() ? 0 : getTarget().getMatch().getSurvivors()[static_cast<size_t>( getTarget().getLocalPlayer() )]._bag.getTotalCount(); }
        FUNCTION( Watch = "AreaSurvival.PlayerHealth", Tooltip = "Health of the player survivor" )
        float32 getPlayerHealth() const
        { return getTarget().getMatch().getSurvivors().empty() ? 0.0f : getTarget().getMatch().getSurvivors()[static_cast<size_t>( getTarget().getLocalPlayer() )]._health; }
        FUNCTION( Watch = "AreaSurvival.PlayerAttack", Tooltip = "Damage of one player hit with the worn weapon and its mastery" )
        float32 getPlayerAttack() const { return getTarget().getMatch().getSurvivors().empty() ? 0.0f : getTarget().getMatch().computeAttack( getTarget().getLocalPlayer() ); }
        FUNCTION( Watch = "AreaSurvival.WildHealth", Tooltip = "Health of the wild animal given as key, 0 while it is down" )
        optional<float32> findWildHealth( const hashed_string& wildID ) const
        {
            for ( const AreaSurvivalMatch::Wildlife& wild : getTarget().getMatch().getWildlife() )
            {
                if ( wild._pDef->_id == wildID )
                    return optional<float32>{ wild._health };
            }
            return nullopt;
        }

        // ---- 개발 명령(자동화 시나리오가 상황을 만든다) ----
        [[nodiscard]] FUNCTION( DevCommand = "areasurvival.give", Tooltip = "Put items in the player survivor's bag" )
        bool devGive( const hashed_string& itemID, int32 count ) { return kAreaSurvivalField<Match>.edit( getTarget() ).giveItem( getTarget().getLocalPlayer(), itemID, count ); }
        [[nodiscard]] FUNCTION( DevCommand = "areasurvival.place", Tooltip = "Move a survivor to a map position" )
        bool devPlace( int32 survivor, float32 x, float32 y ) { return kAreaSurvivalField<Match>.edit( getTarget() ).placeSurvivor( survivor, float2{ x, y } ); }
        [[nodiscard]] FUNCTION( DevCommand = "areasurvival.hurt", Tooltip = "Take health from a survivor" )
        bool devHurt( int32 survivor, float32 damage ) { return kAreaSurvivalField<Match>.edit( getTarget() ).hurtSurvivor( survivor, damage ); }
        [[nodiscard]] FUNCTION( DevCommand = "areasurvival.bots", Tooltip = "Let the computer play the other survivors (1) or leave them standing (0)" )
        bool devSetBots( int32 enabled )
        {
            bool bAccepted = getTarget().getMatch().getSurvivors().empty() == false;
            for ( int32 index = 0; index < static_cast<int32>( getTarget().getMatch().getSurvivors().size() ); ++index )
            {
                if ( index == getTarget().getLocalPlayer() )
                    continue; // 플레이어 자리는 자동 플레이 설정이 정한다(`applyPlayerBot`)
                SurvivalCommand command;
                command._type     = SurvivalCommandType::SetBot;
                command._survivor = index;
                command._value    = enabled != 0 ? 1 : 0;
                bAccepted         = kAreaSurvivalField<Match>.edit( getTarget() ).submit( command ) && bAccepted;
            }
            return bAccepted;
        }
    };
} // namespace sw

#include "AreaSurvivalGameModeDevEntries.cpp.gen.inl"
