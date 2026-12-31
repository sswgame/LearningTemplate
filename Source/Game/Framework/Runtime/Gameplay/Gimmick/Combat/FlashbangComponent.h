/**
 * @file FlashbangComponent.h
 * @brief 섬광탄입니다 — 신관이 다 타면 한 번 터져, 거리 · 시선 각 · 가림으로 정한 세기를 `FlashReactionComponent` 에 겁니다.
 */
#pragma once
#include "Core/Base/Constants.h"
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Time/Duration.h"

#include "Engine/World/Object/Component/Component.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class GameObjectManager;

    /**
     * @class FlashbangComponent
     * @brief `_fuseTime` 뒤에 터집니다. 섬광 · 굉음을 걸고(카메라 흔들림은 맞은 쪽 `FlashReactionComponent` 가 낸다),소음을 내고, 근처 연막에 폭발 구멍을 냅니다.
     * @details 던지는 일(투사체)은 이 컴포넌트 밖이다 — 이 컴포넌트를 가진 오브젝트가 있는 자리에서 터진다. 남의 오브젝트에 쓰는 일은 틱 뒤 게임 스레드에서 한다.
     */
    REFLECT( Category = "Gimmick", DisplayName = "Flashbang", Tooltip = "Blinds and deafens everyone who can see it when the fuse burns down" )
    class SW_GAME_API FlashbangComponent : public Component
    {
    public:
        REFLECT_BODY();
        SW_REGISTERED_COMPONENT( FlashbangComponent );

        static constexpr Duration kTickInterval = kFixedStepTickInterval;

        explicit FlashbangComponent( GameObject& owner );
        ~FlashbangComponent() override = default;

        void onTick( TickContext& context ) override;
        bool hasExploded() const { return _bExploded; }

        /**
         * @brief 화면 섬광의 세기(0..1)입니다. 벽에 가렸거나 @p maxRadius 밖이면 0 입니다.
         * @param cosViewAngle 시선과 섬광 방향 사이 각의 코사인(1 = 정면으로 봄).
         * @param transmittance 사이의 연막을 지난 투과율.
         */
        static float32 computeScreenIntensity( float32 distance, float32 cosViewAngle, bool bBlocked, float32 transmittance, float32 fullRadius, float32 maxRadius );

    private:
        void detonate( GameObjectManager& manager );
        FUNCTION( TestCallable )
        void stepOnce();
        /** @brief 굉음의 세기(0..1)입니다. 보는 방향과 연막은 상관없고, 벽 뒤에서는 절반입니다. */
        FUNCTION( TestCallable )
        static float32 computeDeafness( float32 distance, bool bBlocked, float32 fullRadius, float32 maxRadius );

    private:
        PROPERTY( Category = "Flashbang", DisplayName = "Fuse Time", Min = 0.0, Units = s )
        Duration _fuseTime{ Duration::fromMilliseconds( 1500 ) };
        PROPERTY( Category = "Flashbang", DisplayName = "Full Radius", Min = 0.0, Units = m, Tooltip = "Full strength inside this distance", Meta = "Shape=Sphere" )
        float32 _fullRadius{ 4.0f };
        PROPERTY( Category = "Flashbang", DisplayName = "Max Radius", Min = 0.0, Units = m, Tooltip = "No effect beyond this distance", Meta = "Shape=Sphere" )
        float32 _maxRadius{ 15.0f };
        PROPERTY( Category = "Flashbang", DisplayName = "Smoke Radius", Min = 0.0, Units = m, Tooltip = "Radius of the hole blown into smoke", Meta = "Shape=Sphere" )
        float32 _smokeRadius{ 3.0f };
        PROPERTY( Category = "Flashbang", DisplayName = "Noise Radius", Min = 0.0, Units = m, Tooltip = "Reported to AI hearing through this object's stimulus source", Meta = "Shape=Sphere" )
        float32 _noiseRadius{ 30.0f };

        PROPERTY( RuntimeState, Category = "Flashbang", DisplayName = "Exploded" )
        uint8 _bExploded{ SW_FALSE };
        PROPERTY( RuntimeState )
        int32 _fuseStepsLeft{ constant::InvalidIndex::kInt32 };
    };
} // namespace sw
