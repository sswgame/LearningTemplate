/**
 * @file AreaSurvivalViewComponent.h
 * @brief 구역 생존의 클라이언트 몫 — 입력 · 표지 · HUD 입니다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/vector.h"
#include "Core/String/Name/hashed_string.h"

#include "Engine/World/Object/GameObject/GameObjectHandle.h"

#include "Game/Framework/Client/View/GameModeViewComponent.h"

#include "sw/config/CommonInputActions.gen.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class AreaSurvivalGameModeComponent;
    class AreaSurvivalMatch;

    /**
     * @class AreaSurvivalViewComponent
     * @brief 구역 생존의 클라이언트 몫 — 입력 맵 액션을 플레이어 명령으로 바꾸고, 씬의 표지 오브젝트를 생존자 · 야생 동물 자리에 놓습니다.
     * @details 공격은 가장 가까운 적 · 야생, 상호 작용은 손 닿는 상자(없으면 채집), 제작은 지금 만들 수 있는 첫 장비(만들면 장착), 사용은 첫 음식이다.
     *          HUD 세 줄은 상태, 가방 · 지금 만들 수 있는 장비, 지역 지도(금지 `!`, 내 지역 `>`)다.
     */
    REFLECT( Category = "AreaSurvival", DisplayName = "Area Survival View", Tooltip = "Client side of an area survival match: sends input commands to the Area Survival Game Mode on the same object and places marker objects on the units" )
    class SW_KIT_CLIENT_API AreaSurvivalViewComponent : public GameModeViewComponent
    {
    public:
        REFLECT_BODY();

        static constexpr TickGroup kTickGroup = TickGroup::PostUpdate;

        explicit AreaSurvivalViewComponent( GameObject& owner );
        ~AreaSurvivalViewComponent() override = default;

    private:
        void updateView( GameObjectManager& manager, AreaSurvivalGameModeComponent& director );
        void submitInput( const GameModeInput& input, AreaSurvivalGameModeComponent& director ) const;
        void updateHUD( const AreaSurvivalMatch& match, int32 localPlayer );

    private:
        static constexpr float32 kHiddenHeight   = -10.0f; ///< 죽은 것의 표지를 두는 바닥 아래 높이
        static constexpr float32 kSurvivorHeight = 1.0f;
        static constexpr float32 kWildHeight     = 0.6f;
        static constexpr float32 kWildSize       = 1.2f;
        static constexpr float32 kMoveLead       = 3.0f;  ///< 이동 입력 방향 앞에 목적지를 둘 거리(m)
        static constexpr float32 kAimRange       = 12.0f; ///< 이 안의 가장 가까운 상대를 친다(m)

        PROPERTY( Category = "Input", DisplayName = "Move Action" )
        hashed_string _moveAction{ CommonInputActions::kMove };
        PROPERTY( Required, Category = "Input", DisplayName = "Attack Action" )
        hashed_string _attackAction{};
        PROPERTY( Required, Category = "Input", DisplayName = "Interact Action" )
        hashed_string _interactAction{};
        PROPERTY( Required, Category = "Input", DisplayName = "Craft Action" )
        hashed_string _craftAction{};
        PROPERTY( Required, Category = "Input", DisplayName = "Use Action" )
        hashed_string _useAction{};
        PROPERTY( Category = "Scene", DisplayName = "Survivor Markers", Tooltip = "Objects shown as the survivors, in survivor order" )
        vector<GameObjectHandle> _listSurvivorMarker{};
        PROPERTY( Category = "Scene", DisplayName = "Wild Markers", Tooltip = "Objects shown as the wild animals, in data order" )
        vector<GameObjectHandle> _listWildMarker{};
    };
} // namespace sw
