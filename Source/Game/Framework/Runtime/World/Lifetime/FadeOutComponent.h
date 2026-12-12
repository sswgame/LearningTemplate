#pragma once
#include "Core/Base/Duration.h"
#include "Core/Container/vector.h"
#include "Core/Math/Math.h"

#include "Engine/Object/Component/Component.h"

#include "Game/Framework/GameFrameworkExports.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    /**
     * @class FadeOutComponent
     * @brief `_durationSeconds` 동안 흐려지다가 오브젝트를 지우는 이펙트입니다. 흐림(`_currentAlpha`)을 같은 오브젝트 스프라이트들의 색 알파에 곱합니다.
     * @details 스프라이트의 알파는 시작할 때의 값을 기준으로 둔다. 반투명으로 만든 이펙트는 그 반투명에서 0 으로 흐려진다.
     *          머티리얼 인스턴스가 아니라 스프라이트 색(`SpriteComponent::setTint`, GPU 인스턴스)으로 넣으므로,
     *          같은 텍스처의 이펙트 백 개가 각자 다른 알파여도 한 배치로 그려진다.
     *
     *          페이드 중에 상태를 다시 읽어도 이어 간다. 플레이 중 되돌리기나 핫 리로드가 그 경우이다.
     *          다시 만든 컴포넌트에 `onBeginPlay` 가 다시 오는데, 흐른 시간(`_currentTimer`)과 기준 알파(`_listBaseAlpha`)를 상태에 싣고,
     *          흐른 시간이 있으면 처음으로 되돌리지 않는다.
     *          이미 흐려진 스프라이트 알파를 기준으로 다시 잡으면 그 알파에서 처음부터 다시 흐려지기 때문이다.
     */
    REFLECT( Category = "VFX", DisplayName = "Fade Out Component", Tooltip = "Fades the object's sprites out over its duration, then destroys the object" )
    class SW_GAME_API FadeOutComponent : public Component
    {
    public:
        REFLECT_BODY();

        static constexpr TickGroup kTickGroup = TickGroup::PostPhysics;
        FadeOutComponent()                    = default;
        ~FadeOutComponent() override          = default;

        /**
         * @brief 타이머와 알파를 처음으로 두고, 스프라이트들의 지금 알파를 기준으로 적어 둡니다.
         * @details 흐른 시간이 있으면(읽어 들인 상태) 타이머, 알파, 기준 알파를 그대로 두고 스프라이트에 다시 넣기만 한다.
         */
        void onBeginPlay() override;
        /** @brief 흐림을 진행해 스프라이트에 넣고, 흐른 시간이 `_durationSeconds` 에 닿는 걸음에 오브젝트를 지웁니다. */
        void onTick( TickContext& context ) override;

        Duration getDuration() const;
        float32  getCurrentTimer() const;
        float32  getCurrentAlpha() const;
        /** @brief 흐림을 정하고 스프라이트들에 바로 넣습니다. */
        void setCurrentAlpha( float32 alpha );

    private:
        /** @brief 같은 오브젝트의 스프라이트마다 색 알파를 기준 알파에 `_currentAlpha` 를 곱한 값으로 둡니다. */
        void applyAlphaToSprites();

    private:
        PROPERTY( Category = "Effect", DisplayName = "Duration", Tooltip = "Seconds until the effect has faded out; 0 keeps it", Min = 0.0, Units = s )
        Duration _durationSeconds{};
        PROPERTY( Category = "Effect", DisplayName = "Current Timer", Tooltip = "Seconds since the effect started", ReadOnly, Units = s )
        float32 _currentTimer{ 0.0f };
        PROPERTY( Category = "Effect", DisplayName = "Current Alpha", Tooltip = "Fade multiplied into the sprites' alpha (1 to 0)", Min = 0.0, Max = 1.0 )
        float32 _currentAlpha{ 0.0f };
        /** @brief 시작할 때 스프라이트마다의 색 알파입니다. 컴포넌트 순서대로 담으며, 페이드 중에 다시 읽은 상태가 같은 기준으로 이어 가도록 저장합니다. */
        PROPERTY( HideInInspector )
        vector<float32> _listBaseAlpha{};
    };
} // namespace sw
