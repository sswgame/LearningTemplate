/**
 * @file PostProcessVolumeComponent.h
 * @brief 후처리 볼륨 — 카메라가 안에(또는 블렌드 반경 안에) 서면 덮어쓴 후처리 칸을 우선순위 순으로 카메라 값 위에 섞습니다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/vector.h"
#include "Core/Math/VectorMath.h"
#include "Core/String/Name/hashed_string.h"

#include "Engine/Rendering/Graphics/View/PostProcessSettings.h"
#include "Engine/World/Object/Component/BlendVolumeComponent.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class GameObjectManager;

    /**
     * @class PostProcessVolumeComponent
     * @brief 후처리 값(`PostProcessSettings`)과 그 가운데 덮어쓰는 칸의 이름 목록을 싣는 값 묶음 볼륨입니다.
     * @details 모양 · 무게 · 우선순위 · 섞는 차례는 바탕(`BlendVolumeComponent`)의 규칙이다. 이 볼륨은 이름을 적은 칸만 섞는다(`PostProcessSettings::blendOverrides`).
     *          표시가 칸 이름이라 값 칸과 어긋날 수 없다. 언리얼 `FPostProcessSettings` 는 칸마다 `bOverride_` 짝을 따로 두고, 유니티 `VolumeParameter` 는 값마다 깃발을 싣는다 —
     *          덮어쓰기가 뜻이 없는 카메라 값까지 깃발을 지지 않게 볼륨만 목록을 갖는다.
     *          바탕 값은 카메라 자신의 값이다(`resolveAt`, 렌더 뷰 수집 `RenderViewCollector` 가 뷰마다 부른다).
     */
    REFLECT( Category = "Rendering 3D", DisplayName = "Post Process Volume", Tooltip = "Overrides post-process settings for cameras inside (blended by priority and distance)", Meta = "Icon=Camera, IconColor=Light" )
    class SW_API PostProcessVolumeComponent : public BlendVolumeComponent
    {
    public:
        REFLECT_BODY();
        SW_REGISTERED_COMPONENT( PostProcessVolumeComponent );

        /** @brief 바탕의 기본 모양에 덮어쓴 칸 없이 만듭니다. */
        explicit PostProcessVolumeComponent( GameObject& owner )
            : BlendVolumeComponent{ owner }
        {
        }
        /** @brief 기본 소멸자입니다. */
        ~PostProcessVolumeComponent() override = default;

        /** @brief 칸 @p valueName(`SW_PROPERTY_NAME( PostProcessSettings, … )`)을 덮어쓰는지 나타냅니다. */
        bool isOverridden( const PropertyName& valueName ) const;
        /** @brief 값과 덮어쓰는 칸(`PostProcessSettings` 의 멤버 이름)을 정합니다. */
        void setSettings( const PostProcessSettings& values, const vector<PropertyName>& listOverride );
        /**
         * @brief 적은 색 보정에 곱할 실행 중 배율입니다(시간대 x 날씨). 게인 @p gain(rgb)은 `_colorGain`, @p saturation 은 `_saturation` 에 곱하고 저장하지 않습니다.
         * @details 그 칸을 켜지 않은 볼륨은 섞을 때 그 칸을 쓰지 않으므로 바뀌지 않는다 — 색조를 받을 볼륨은 두 칸을 켜 둔다.
         */
        void setGradeScale( const float3& gain, float32 saturation );

        /**
         * @brief @p base(카메라 자신의 값) 위에 @p position 에 닿는 볼륨들을 우선순위 순으로 섞은 값입니다(`BlendVolumeComponent::blendAt`).
         * @param manager 볼륨이 등록된 씬. 블렌드 시간은 그 세계 시계로 흐른다
         * @param inoutHistory 카메라가 드는 볼륨 무게(`CameraComponent::getVolumeHistory`)
         */
        static PostProcessSettings resolveAt( const GameObjectManager& manager, const float3& position, const PostProcessSettings& base, BlendVolumeHistory& inoutHistory );

    private:
        PROPERTY( Category = "Post Process", DisplayName = "Values", Tooltip = "Post-process values this volume applies (only the fields listed in Overrides)" )
        PostProcessSettings _values{};
        PROPERTY( Category = "Post Process", DisplayName = "Overrides", Tooltip = "Which value fields this volume overrides; the order does not matter and an empty entry overrides nothing", NameSource = PostProcessValue )
        vector<hashed_string> _listOverride;
        PROPERTY( NoSave )
        float3 _gainScale{ 1.0f, 1.0f, 1.0f }; ///< 색 보정 게인의 실행 중 배율(저장하지 않는다)
        PROPERTY( NoSave )
        float32 _saturationScale{ 1.0f }; ///< 채도의 실행 중 배율(저장하지 않는다)
    };
} // namespace sw
