#include "pch.h"

#include "Dev/Tools/Reflection/Interface/DevEntryExtension.h"
#include "Dev/Tools/Reflection/Interface/PrivateField.h"

#include "Engine/Base/WorldOrigin.h"
#include "Engine/World/Character/PoseModifier/PoseModifierComponent.h"
#include "Engine/World/Object/Component/SceneComponent.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"

#include "Game/Framework/Kits/Genre/Action/SeaVoyage/Client/SeaVoyageViewComponent.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    namespace
    {
        template <typename TName>
        constexpr UnboundPrivateField kSeaVoyageViewField{};
        template <>
        constexpr PrivateField<&SeaVoyageViewComponent::_playerObject> kSeaVoyageViewField<struct PlayerObject>{};
        template <>
        constexpr PrivateField<&SeaVoyageViewComponent::_feetNode> kSeaVoyageViewField<struct FeetNode>{};
        template <>
        constexpr PrivateField<&SeaVoyageViewComponent::_groundHitsOutput> kSeaVoyageViewField<struct GroundHitsOutput>{};
    } // namespace

    /**
     * @struct SeaVoyageViewDevEntries
     * @brief `SeaVoyageViewComponent` 의 감시 값입니다. 읽는 것은 개발 도구뿐이다.
     */
    REFLECT()
    struct SeaVoyageViewDevEntries final : DevEntryExtension<SeaVoyageViewDevEntries, SeaVoyageViewComponent>
    {
        REFLECT_BODY();

        FUNCTION( Watch = "SeaVoyage.GroundedFeet", Tooltip = "Feet of the player's deck body whose foot IK ray hits the deck" )
        optional<int32> findGroundedFeet() const
        {
            const SeaVoyageViewComponent&      view      = getTarget();
            const GameObject* const            pObject   = findPlayerObject();
            const PoseModifierComponent* const pModifier = pObject != nullptr ? pObject->getComponent<PoseModifierComponent>() : nullptr;
            float32                            hits      = 0.0f;
            const bool                         bRead     = pModifier != nullptr && pModifier->tryGetNodeOutputValue( kSeaVoyageViewField<FeetNode>.read( view ), kSeaVoyageViewField<GroundHitsOutput>.read( view ), hits );
            return bRead ? optional<int32>{ static_cast<int32>( hits ) } : nullopt;
        }
        /** @brief 플레이어의 갑판 몸이 지금 배의 갑판 자리에서 벗어난 거리(m)입니다 — 0 이어야 몸이 이번 프레임의 배에 얹혀 있다(`SeaVoyageViewComponent::kTickGroup`). 몸이 없으면(잠수) 없다. */
        FUNCTION( Watch = "SeaVoyage.DeckBodyDrift", Tooltip = "Distance (m) between the player's deck body and its place on the ship's deck now (0 = the body rides this frame's ship); absent while no deck body is shown" )
        optional<float32> findDeckBodyDrift() const
        {
            const GameObjectManager* const          pManager  = getTarget().getOwner().getManager();
            const SeaVoyageGameModeComponent* const pDirector = getTarget().getOwner().getComponent<SeaVoyageGameModeComponent>();
            const GameObject* const                 pObject   = findPlayerObject();
            const SceneComponent* const             pRoot     = pObject != nullptr ? pObject->getPrimarySceneComponent() : nullptr;
            if ( pDirector == nullptr || pRoot == nullptr )
                return nullopt;
            const optional<SeaVoyageGameModeComponent::ShipFrame> frame = pDirector->findShipFrame( *pManager, pDirector->getSimulation().getPlayerDeck() );
            if ( frame.has_value() == false )
                return nullopt;
            const float3 deckPlace = frame->toWorld( pDirector->makeShownPlayer()._deck, SeaVoyageViewComponent::kDeckHeight );
            const float3 bodyPlace = pManager->getWorldOrigin().toAbsolute( pRoot->getWorldPosition() );
            return optional<float32>{ float3::getDistance( bodyPlace, deckPlace ) };
        }

    private:
        /** @brief 지금 보이는 플레이어의 갑판 몸입니다. 없으면 nullptr 입니다. */
        const GameObject* findPlayerObject() const
        {
            const GameObjectManager* const pManager = getTarget().getOwner().getManager();
            return pManager != nullptr ? pManager->resolveGameObject( kSeaVoyageViewField<PlayerObject>.read( getTarget() ) ) : nullptr;
        }
    };
} // namespace sw

#include "SeaVoyageViewDevEntries.cpp.gen.inl"
