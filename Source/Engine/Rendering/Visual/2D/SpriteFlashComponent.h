/**
 * @file SpriteFlashComponent.h
 * @brief 같은 오브젝트의 스프라이트를 한 색으로 번쩍였다가 되돌리는 타격 번쩍임입니다.
 */
#pragma once
#include "Core/Base/Duration.h"
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Math/VectorMath.h"

#include "Engine/World/Object/Component/Component.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    /**
     * @class SpriteFlashComponent
     * @brief `flash()` 를 부르면 `_color` 로 덮었다가 `_duration` 동안 선형으로 돌아옵니다(Hollow Knight 의 피격 흰색 번쩍임).
     * @details 값은 스프라이트 인스턴스 사용자 값 1(`MeshComponent::setCustomData`, rgb 색 · a 세기)에 실려 머티리얼 인스턴스를 만들지 않고 배치도 갈리지 않는다.
     *          사용자 값 0 은 잔상(`PoseAfterimageComponent`)이 쓴다. 읽는 셰이더는 sprite_2d.hlsl · sprite_2d_lit.hlsl 이고 조명을 받는 스프라이트는 빛 뒤에 덮는다.
     */
    REFLECT( Category = "Rendering 2D", DisplayName = "Sprite Flash", Tooltip = "Flashes this object's sprites a solid color and fades back" )
    class SW_API SpriteFlashComponent : public Component
    {
    public:
        REFLECT_BODY();
        SW_REGISTERED_COMPONENT( SpriteFlashComponent ); ///< 오버월드가 타격 표적을 모은다

        static constexpr TickGroup kTickGroup = TickGroup::PrePhysics;
        explicit SpriteFlashComponent( GameObject& owner );
        ~SpriteFlashComponent() override = default;

        /** @brief `_bFlashOnBeginPlay` 면 번쩍입니다. */
        void onBeginPlay() override;
        /** @brief 번쩍임을 진행해 스프라이트에 넣습니다. */
        void onTick( TickContext& context ) override;

        /** @brief 처음부터 다시 번쩍입니다. 곧바로 스프라이트에 넣습니다. */
        void flash();

        /** @brief 지금 세기입니다(0..1). */
        FUNCTION( Watch = "SpriteFlash.Amount", Tooltip = "Strength (0..1) of the target object's sprite hit flash" )
        float32 getAmount() const;

    private:
        friend struct SpriteFlashComponentTestAccess; ///< 테스트만 비공개 멤버를 본다

        /** @brief 같은 오브젝트의 스프라이트마다 사용자 값 1 을 둡니다. */
        void applyToSprites() const;
        /** @brief 지난 시간 @p elapsed 초의 세기입니다. @p duration 이 0 이하면 계속 1 입니다(순수 함수 — 테스트가 직접 부릅니다). */
        static float32 computeAmount( float32 elapsed, Duration duration );

    private:
        PROPERTY( Category = "Flash", DisplayName = "Color", Tooltip = "Linear color the sprites flash" )
        float3 _color{ 1.0f, 1.0f, 1.0f };
        PROPERTY( Category = "Flash", DisplayName = "Duration", Tooltip = "Seconds until the flash has faded out; 0 keeps it", Min = 0.0, Units = s )
        Duration _duration{ Duration::fromSeconds( 0.12f ) };
        PROPERTY( Category = "Flash", DisplayName = "Flash On Begin Play", Tooltip = "Flash when play starts" )
        uint8 _bFlashOnBeginPlay : 1;
        PROPERTY( Transient )
        uint8 _bPlaying : 1;
        PROPERTY( Transient )
        float32 _elapsed{ 0.0f };
    };
} // namespace sw
