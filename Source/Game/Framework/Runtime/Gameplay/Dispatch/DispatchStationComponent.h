/**
 * @file DispatchStationComponent.h
 * @brief 출동하는 사람이 떠나고 돌아오는 거점(병원 · 경찰서)입니다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Container/vector.h"
#include "Core/String/Name/hashed_string.h"

#include "Engine/World/Object/Component/Component.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class GameObject;

    /**
     * @class DispatchStationComponent
     * @brief 자기 오브젝트의 장면 루트 자리에서 `_listService` 의 사람을 내보냅니다. 사건마다 가장 가까운 거점이 맡습니다(`DispatchComponent`).
     */
    REFLECT( Category = "Gameplay", DisplayName = "Dispatch Station", Tooltip = "Place the responders of the listed dispatch services leave from and return to" )
    class SW_GAME_API DispatchStationComponent : public Component
    {
    public:
        REFLECT_BODY();
        SW_REGISTERED_COMPONENT( DispatchStationComponent );

        explicit DispatchStationComponent( GameObject& owner );
        ~DispatchStationComponent() override = default;

        const vector<hashed_string>& getServices() const { return _listService; }

    private:
        PROPERTY( Category = "Dispatch", DisplayName = "Services", Tooltip = "Service ids of the dispatch catalog this station answers" )
        vector<hashed_string> _listService{};
    };
} // namespace sw
