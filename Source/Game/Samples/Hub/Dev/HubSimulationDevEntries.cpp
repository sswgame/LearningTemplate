#include "pch.h"

#include "Dev/Tools/Reflection/Interface/DevEntryExtension.h"
#include "Dev/Tools/Reflection/Interface/PrivateField.h"

#include "Game/Samples/Hub/Simulation/HubSimulationComponent.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    namespace
    {
        template <typename TName>
        constexpr UnboundPrivateField kHubSimulationField{};
        template <>
        constexpr PrivateField<&HubSimulationComponent::_bRulesValid> kHubSimulationField<struct RulesValid>{};
        template <>
        constexpr PrivateField<&HubSimulationComponent::_pServer> kHubSimulationField<struct Server>{};
    } // namespace

    /**
     * @struct HubSimulationDevEntries
     * @brief `HubSimulationComponent` 의 감시 값 가운데 개발 도구만 부르는 것입니다. 게임도 부르는 것은 그 형식에 있다.
     */
    REFLECT()
    struct HubSimulationDevEntries final : DevEntryExtension<HubSimulationDevEntries, HubSimulationComponent>
    {
        REFLECT_BODY();

        /** @brief 규칙 데이터가 허브를 세울 수 있으면 1 입니다(세션과 상관없이 시작할 때 본다). */
        FUNCTION( Watch = "Hub.RulesValid", Tooltip = "1 when the scene's hub rules build a valid hub" )
        int32 getRulesValid() const { return kHubSimulationField<RulesValid>.read( getTarget() ) != SW_FALSE ? 1 : 0; }
        FUNCTION( Watch = "Hub.NetRole", Tooltip = "NetSessionRole name of this process" )
        NetSessionRole getNetRole() const
        {
            if ( kHubSimulationField<Server>.read( getTarget() ) != nullptr )
                return NetSessionRole::Server;
            return getTarget().getClient().isActive() ? NetSessionRole::Client : NetSessionRole::None;
        }
        // 서버가 알린 값의 감시 값입니다. 접속 전 · 받기 전에는 값이 없다(0 과 구분한다).
        FUNCTION( Watch = "Hub.AvatarID", Tooltip = "Avatar id the server gave this client" )
        optional<uint32> findAvatarID() const { return findShown( &HubPlayerController::_avatarID ); }
        FUNCTION( Watch = "Hub.Level", Tooltip = "Level the server last sent" )
        optional<int32> findShownLevel() const { return findShown( &HubPlayerController::_shownLevel ); }
        FUNCTION( Watch = "Hub.Experience", Tooltip = "Experience the server last sent" )
        optional<int32> findShownExperience() const { return findShown( &HubPlayerController::_shownExperience ); }
        FUNCTION( Watch = "Hub.Coins", Tooltip = "Coins the server last sent" )
        optional<int32> findShownCoins() const { return findShown( &HubPlayerController::_shownCoins ); }
        FUNCTION( Watch = "Hub.Herbs", Tooltip = "Herbs gathered, as the server last sent" )
        optional<int32> findShownHerbCount() const { return findShown( &HubPlayerController::_shownHerbCount ); }
        FUNCTION( Watch = "Hub.Defeats", Tooltip = "Creatures felled, as the server last sent" )
        optional<int32> findShownDefeatCount() const { return findShown( &HubPlayerController::_shownDefeatCount ); }
        FUNCTION( Watch = "Hub.PartySize", Tooltip = "Party size the server last sent (1 alone)" )
        optional<int32> findShownPartySize() const { return findShown( &HubPlayerController::_shownPartySize ); }
        FUNCTION( Watch = "Hub.ResultCount", Tooltip = "Action results the server sent" )
        optional<int32> findResultCount() const { return getTarget().getClient().isActive() ? optional<int32>( getTarget().getClient().getPlayerController()._resultCount ) : nullopt; }
        FUNCTION( Watch = "Hub.LastResult", Tooltip = "HubActionResult name of the last action result the server sent" )
        optional<HubActionResult> findLastResult() const
        {
            return getTarget().getClient().isActive() && getTarget().getClient().getPlayerController()._resultCount > 0 ? optional<HubActionResult>( getTarget().getClient().getPlayerController()._lastResult ) : nullopt;
        }
        FUNCTION( Watch = "Hub.VisibleNetObjects", Tooltip = "Creatures, herbs and avatars the MMO replication shows this client" )
        optional<int32> countVisibleNetObjects() const { return getTarget().getClient().isActive() ? optional<int32>( getTarget().getClient().getView().getNetObjectCount() ) : nullopt; }

    private:
        /** @brief 접속해 서버의 진행을 받은 뒤(아바타 번호가 있다)에만 @p pField 의 값입니다. */
        template <typename T>
        optional<T> findShown( T HubPlayerController::* pField ) const
        {
            const HubClientLink&       client = getTarget().getClient();
            const HubPlayerController& agent  = client.getPlayerController();
            return client.isActive() && agent._avatarID != 0 ? optional<T>( agent.*pField ) : nullopt;
        }
    };
} // namespace sw

#include "HubSimulationDevEntries.cpp.gen.inl"
