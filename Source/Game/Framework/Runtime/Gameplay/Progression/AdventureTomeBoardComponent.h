/**
 * @file AdventureTomeBoardComponent.h
 * @brief 마을의 모험 도감 게시판입니다. 플레이어가 다가서면 그 지역의 모은 수와 찾은 이름을 자막으로 보입니다.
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
    /**
     * @class AdventureTomeBoardComponent
     * @brief 목록은 씬의 `CollectibleComponent` 에서, 찾은 여부는 플레이어 통계에서 읽습니다. 통계가 없는 호스트에서는 아무것도 하지 않습니다.
     */
    REFLECT( Category = "Gameplay", DisplayName = "Adventure Tome Board", Tooltip = "Shows the adventure tome page of one region when the player comes close" )
    class SW_GAME_API AdventureTomeBoardComponent : public TriggerComponent
    {
    public:
        REFLECT_BODY();
        SW_REGISTERED_COMPONENT( AdventureTomeBoardComponent );

        explicit AdventureTomeBoardComponent( GameObject& owner );
        ~AdventureTomeBoardComponent() override = default;

    protected:
        [[nodiscard]] bool onVolumeActivated( const GameObject& activator ) override;

    private:
        PROPERTY( Required, Category = "Tome", DisplayName = "Region Stat", Tooltip = "Max stat of the region this board lists" )
        hashed_string _regionStatID{};
        PROPERTY( Category = "Tome", DisplayName = "Region Name", Tooltip = "Region name shown at the head of the page", Meta = "Localizable" )
        string _regionName{};
        PROPERTY( Transient, ReadOnly, Watch = "Tome.Found", Tooltip = "Collectibles found, as of the last shown page" )
        uint32 _foundCount{ 0 };
        PROPERTY( Transient, ReadOnly, Watch = "Tome.PagesShown", Tooltip = "Times the page was shown this run" )
        uint32 _shownCount{ 0 };
    };
} // namespace sw
