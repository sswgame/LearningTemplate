/**
 * @file PostProcessVolumeComponent.h
 * @brief 후처리 볼륨 — 카메라가 안에(또는 블렌드 반경 안에) 서면 덮어쓴 후처리 칸을 우선순위 순으로 카메라 값 위에 섞습니다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Math/VectorMath.h"

#include "Engine/Rendering/Graphics/View/PostProcessSettings.h"
#include "Engine/World/Object/Component/BlendVolumeComponent.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class ComponentRegistry;

    /**
     * @class PostProcessVolumeComponent
     * @brief 후처리 값(`PostProcessSettings`)과 칸마다의 덮어쓰기 표시(`PostProcessOverrides`)를 싣는 값 묶음 볼륨입니다.
     * @details 모양 · 무게 · 우선순위 · 섞는 차례는 바탕(`BlendVolumeComponent`)의 규칙이다. 이 볼륨은 켠 칸만 섞는다(`PostProcessSettings::blendOverrides`).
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

        /** @brief 덮어쓰는 값입니다. */
        const PostProcessSettings& getValues() const { return _values; }
        /** @brief 덮어쓰는 칸 표시입니다. */
        const PostProcessOverrides& getOverrides() const { return _overrides; }
        /** @brief 값과 덮어쓰는 칸을 정합니다. */
        void setSettings( const PostProcessSettings& values, const PostProcessOverrides& overrides );

        /**
         * @brief @p base(카메라 자신의 값) 위에 @p position 에 닿는 볼륨들을 우선순위 순으로 섞은 값입니다(`BlendVolumeComponent::blendAt`).
         * @param registry 볼륨이 등록된 씬의 컴포넌트 레지스트리
         */
        static PostProcessSettings resolveAt( const ComponentRegistry& registry, const float3& position, const PostProcessSettings& base );

    private:
        PROPERTY( Category = "Post Process", DisplayName = "Values", Tooltip = "Post-process values this volume applies (only the fields switched on in Overrides)" )
        PostProcessSettings _values{};
        PROPERTY( Category = "Post Process", DisplayName = "Overrides", Tooltip = "Which value fields this volume overrides" )
        PostProcessOverrides _overrides{};
    };
} // namespace sw
