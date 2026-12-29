/**
 * @file HologramComponent.h
 * @brief 홀로그램 연출입니다. 보는 쪽이 가까이 오면 바닥에서 솟아올라 돌고, 떠나면 접혀 사라집니다.
 */
#pragma once
#include "Core/Base/Constants.h"
#include "Core/Base/Duration.h"
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Base/expected.h"
#include "Core/Container/vector.h"
#include "Core/Math/VectorMath.h"

#include "Engine/World/Object/Component/Component.h"
#include "Engine/World/Object/Component/TagContainer.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class GameObject;
    class GameObjectManager;

    /**
     * @class HologramComponent
     * @brief `_viewerTags` 를 가진 것이 `_radius` 안에 있으면 `_revealTime` 에 걸쳐 높이를 펴며 나타나고, 없으면 같은 시간에 접힙니다. 다 접히면 몸을 끕니다.
     * @details 모습(반투명 머티리얼)은 메시가 고르고, 이 컴포넌트는 크기 · 회전만 움직입니다. 저작 크기는 첫 스텝에 기억합니다.
     */
    REFLECT( Category = "Gimmick", DisplayName = "Hologram", Tooltip = "Projection that rises and spins while a viewer is near" )
    class SW_GAME_API HologramComponent : public Component
    {
    public:
        REFLECT_BODY();
        SW_REGISTERED_COMPONENT( HologramComponent );

        static constexpr Duration kTickInterval = kFixedStepTickInterval;

        explicit HologramComponent( GameObject& owner );
        ~HologramComponent() override = default;

        void onTick( TickContext& context ) override;
        /** @brief 몸의 켜짐은 상태에 싣지 않는다. 되돌린 보임 정도에서 다시 세웁니다. */
        void onStateApplied( bool bRestored ) override;

    private:
        friend struct HologramComponentTestAccess; ///< 테스트만 비공개 멤버를 본다

        void queueStep() { ++_pendingStepCount; }
        void advance( GameObjectManager& manager );
        /** @brief 보임 정도(0..1)를 목표 쪽으로 @p step 만큼 옮깁니다. */
        static float32 advanceReveal( float32 reveal, bool bShow, float32 step );

    private:
        PROPERTY( Category = "Hologram", DisplayName = "Viewer Tags" )
        TagContainer _viewerTags;
        PROPERTY( Category = "Hologram", DisplayName = "Radius", Min = 0.0, Units = m )
        float32 _radius{ 3.0f };
        PROPERTY( Category = "Hologram", DisplayName = "Reveal Time", Min = 0.0, Units = s )
        Duration _revealTime{ Duration::fromSeconds( 1 ) };
        PROPERTY( Category = "Hologram", DisplayName = "Spin Speed", Tooltip = "Degrees per second" )
        float32 _spinSpeed{ 45.0f };

        PROPERTY( RuntimeState, Watch = "Hologram.Reveal", Tooltip = "0 hidden, 1 fully shown" )
        float32 _reveal{ 0.0f };
        PROPERTY( RuntimeState )
        float3 _fullScale{ 1.0f, 1.0f, 1.0f };
        PROPERTY( Transient )
        vector<GameObject*> _foundList;
        PROPERTY( Transient )
        uint32 _pendingStepCount{ 0 };
        PROPERTY( RuntimeState )
        uint8 _bCaptured : 1;
    };
} // namespace sw
