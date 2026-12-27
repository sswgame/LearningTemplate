/**
 * @file CollectibleComponent.h
 * @brief 세계에 놓인 수집품입니다(로스트아크의 모코코 씨앗 자리). 플레이어가 처음 닿으면 모험 도감에 적고 모습을 숨깁니다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/string.h"
#include "Core/String/Name/hashed_string.h"

#include "Game/Framework/Runtime/Base/Trigger/TriggerComponent.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class GameObjectManager;
    struct CollectionCodex;

    /**
     * @class CollectibleComponent
     * @brief 주웠는지는 플레이어 통계가 가집니다. 주운 것은 지우지 않고 숨겨 도감이 씬에서 전체 목록을 셉니다(목록을 데이터에 따로 두지 않는다).
     * @details 통계를 갖지 않는 호스트(전용 서버)에서는 아무것도 하지 않습니다.
     */
    REFLECT( Category = "Gameplay", DisplayName = "Collectible", Tooltip = "A collectible recorded in the adventure tome when the player first touches it" )
    class SW_GAME_API CollectibleComponent : public TriggerComponent
    {
    public:
        REFLECT_BODY();
        SW_REGISTERED_COMPONENT( CollectibleComponent );

        explicit CollectibleComponent( GameObject& owner );
        ~CollectibleComponent() override = default;

        /** @brief 지난 실행에서 주운 것이면 모습을 숨깁니다. */
        void onBeginPlay() override;

        /** @brief 씬의 @p regionStatID 지역 수집품을 모두 담습니다. */
        static void collectRegion( GameObjectManager& manager, const hashed_string& regionStatID, CollectionCodex& outTome );

    protected:
        /** @brief 처음 닿으면 도감에 적고 저장한 뒤 자막을 냅니다. */
        [[nodiscard]] bool onVolumeActivated( const GameObject& activator ) override;

    private:
        void hideVisuals();

    private:
        PROPERTY( Required, Category = "Tome", DisplayName = "Stat", Tooltip = "Counter stat that records this collectible as found" )
        hashed_string _statID{};
        PROPERTY( Required, Category = "Tome", DisplayName = "Region Stat", Tooltip = "Max stat holding how many collectibles of this region are found" )
        hashed_string _regionStatID{};
        PROPERTY( Category = "Tome", DisplayName = "Name", Tooltip = "Name shown in the adventure tome", Meta = "Localizable" )
        string _displayName{};
    };
} // namespace sw
