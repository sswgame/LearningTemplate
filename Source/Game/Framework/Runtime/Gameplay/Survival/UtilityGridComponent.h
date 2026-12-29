/**
 * @file UtilityGridComponent.h
 * @brief 시간이 지나면 끊기는 전기 · 수도입니다(Project Zomboid 의 utilities shutoff — 전기와 수도가 씨앗으로 고른 서로 다른 날에 끊긴다).
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/vector.h"
#include "Core/String/Name/hashed_string.h"

#include "Engine/World/Object/Component/Component.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class GameObjectManager;

    /** @brief 공급 하나(전기 · 수도)입니다. 끊기면 `_listTarget` 오브젝트의 상호작용과 빛이 꺼집니다(수도꼭지 · 전등). */
    REFLECT()
    struct SW_GAME_API UtilityDef
    {
        REFLECT_BODY();

        PROPERTY( Required )
        hashed_string _id{};
        PROPERTY( Min = 0 )
        int32 _minDay{ 0 };
        PROPERTY( Min = 0 )
        int32 _maxDay{ 30 };
        PROPERTY()
        vector<hashed_string> _listTarget{};
    };

    /**
     * @class UtilityGridComponent
     * @brief 판 시계(`GameStateComponent`)의 날이 공급마다 끊는 날에 이르면 끊습니다. 끊는 날은 씨앗과 줄 번호에서 다시 계산하므로 저장하지 않습니다.
     */
    REFLECT( Category = "Survival", DisplayName = "Utility Grid", Tooltip = "Power and water that fail for good on a seeded day" )
    class SW_GAME_API UtilityGridComponent : public Component
    {
    public:
        REFLECT_BODY();
        SW_REGISTERED_COMPONENT( UtilityGridComponent );

        explicit UtilityGridComponent( GameObject& owner );
        ~UtilityGridComponent() override = default;

        void onStateApplied( bool bRestored ) override;
        /** @brief 날이 바뀌었으면 대상의 상호작용과 빛을 지금 공급에 맞춥니다(프레임 시스템이 부른다, 게임 스레드 · 틱 밖). */
        void applyOutages( GameObjectManager& manager );

        FUNCTION( Watch = "Utility.Day", Tooltip = "World clock day the utility grid reads (0 without a clock)" )
        int32 getDay() const;
        /** @brief 공급 @p id 가 살아 있으면 1 입니다. 모르는 이름은 0 입니다. */
        FUNCTION( Watch = "Utility.On", Tooltip = "1 while the utility (key) still works" )
        int32 isOn( const hashed_string& id ) const;

    protected:
        void onRegister( GameObjectManager& manager ) override;
        void onUnregister( GameObjectManager& manager ) override;

    private:
        friend struct UtilityGridComponentTestAccess; ///< 테스트만 비공개 멤버를 본다

        /** @brief [`_minDay`, `_maxDay`] 안에서 씨앗 @p seed 와 줄 번호 @p index 가 정하는 끊는 날입니다. */
        [[nodiscard]] static int32 computeShutoffDay( uint32 seed, uint32 index, const UtilityDef& def );

    private:
        PROPERTY( Category = "Utility", DisplayName = "Utilities" )
        vector<UtilityDef> _listUtility{};
        PROPERTY( Category = "Utility", DisplayName = "Seed", Min = 1 )
        uint32 _seed{ 11 };
        PROPERTY( NoSave )
        int32 _appliedDay{ 0 }; ///< 대상을 마지막으로 맞춘 날
        PROPERTY( NoSave )
        uint8 _bApplied{ SW_FALSE }; ///< 대상을 한 번이라도 맞췄는지
    };
} // namespace sw
