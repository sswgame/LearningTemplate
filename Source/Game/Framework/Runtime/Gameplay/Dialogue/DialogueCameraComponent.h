/**
 * @file DialogueCameraComponent.h
 * @brief 대화가 줄을 보이는 동안 화자를 잡는 카메라 연출입니다(발더스 게이트 3 · 매스 이펙트의 어깨 너머 샷).
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Math/Math.h"

#include "Engine/Rendering/Graphics/View/CameraFieldOfView.h"
#include "Engine/World/Object/Component/Component.h"

#include "Game/Framework/Runtime/Character/Camera/CameraDirectorComponent.h"

#include "Foundation/Base/GameObjectHandle.h"
#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class DialogueRunnerComponent;

    /**
     * @class DialogueCameraComponent
     * @brief 같은 오브젝트의 `DialogueRunnerComponent` 가 줄 · 선택지를 보이는 동안, 화면 시점을 모는 카메라 디렉터에 프레임마다 시점을 요청합니다.
     * @details 화자를 상대의 어깨 너머로 잡는다. 상대는 앞 화자, 없으면 그래프의 다른 화자, 그것도 없으면 `_listener` 다. 상대가 없는 혼잣말 · 지문은 시점을 그대로 둔다.
     *          대화선의 한쪽에만 머문다(180 도 규칙) — 첫 줄의 쪽은 보던 카메라가 있던 쪽이다. 대화가 끝나 요청이 끊기면 디렉터가 스스로 원래 프리셋으로 돌아간다.
     */
    REFLECT( Category = "Dialogue", DisplayName = "Dialogue Camera", Tooltip = "Frames the current speaker over the shoulder while the dialogue runner on this object shows a line" )
    class SW_GAME_API DialogueCameraComponent : public Component
    {
    public:
        REFLECT_BODY();

        explicit DialogueCameraComponent( GameObject& owner );
        ~DialogueCameraComponent() override = default;

        void onTick( TickContext& context ) override;

    private:
        friend struct DialogueCameraComponentTestAccess; ///< 테스트만 비공개 멤버를 본다

        /** @brief 틱 뒤에 화자 · 상대를 풀고 디렉터에 시점을 요청합니다. */
        void update( GameObjectManager& manager );
        /** @brief 화자의 상대 오브젝트입니다. 없으면 nullptr 입니다. */
        const GameObject* findCounterpart( const DialogueRunnerComponent& runner, const GameObjectManager& manager, const GameObject& speaker ) const;
        /**
         * @brief 샷 하나를 셈합니다. 두 머리가 수평으로 겹치면 false 입니다.
         * @param inoutSide 카메라가 머무는 쪽(수평)입니다. 이번 샷의 오른쪽 벡터로 바꿔 돌려준다 — 화자와 상대가 바뀌어도 선을 넘지 않는다.
         */
        [[nodiscard]] bool tryComputeShot( const float3& speakerHead, const float3& listenerHead, float3& inoutSide, CameraViewOverride& outShot ) const;

    private:
        PROPERTY( Category = "Shot", DisplayName = "Listener", Tooltip = "Object the speaker talks to when the graph has no other bound speaker" )
        GameObjectHandle _listener{};
        PROPERTY( Category = "Shot", DisplayName = "Local Player", Tooltip = "Local player whose view director frames the dialogue (split screen)" )
        uint32 _localPlayerIndex{ 0 };
        PROPERTY( Category = "Shot", DisplayName = "Distance", Tooltip = "Camera distance from the speaker along the conversation line", Min = 0.3, Units = m )
        float32 _distance{ 1.7f };
        PROPERTY( Category = "Shot", DisplayName = "Shoulder Offset", Tooltip = "Sideways offset from the conversation line", Min = 0.0, Units = m )
        float32 _shoulderOffset{ 0.7f };
        PROPERTY( Category = "Shot", DisplayName = "Head Height", Tooltip = "Height of the framed point above the object origin", Min = 0.0, Units = m )
        float32 _headHeight{ 1.55f };
        PROPERTY( Category = "Shot", DisplayName = "Field Of View", Min = CameraFieldOfView::kMinDegrees, Max = CameraFieldOfView::kMaxDegrees )
        Radians _fieldOfView{ Radians::fromDegrees( 35.0f ) };
        PROPERTY( Category = "Shot", DisplayName = "Far Plane", Tooltip = "Far clip distance of the shot", Min = 1.0, Units = m )
        float32 _farPlane{ 200.0f };

        PROPERTY( RuntimeState )
        float3 _side{}; ///< 180 도 규칙의 쪽. 대화가 끝나면 비운다
        PROPERTY( RuntimeState )
        GameObjectHandle _currentSpeaker{}; ///< 지금 줄의 화자
        PROPERTY( RuntimeState )
        GameObjectHandle _previousSpeaker{}; ///< 앞 화자(다음 줄의 상대)
        PROPERTY( Transient, ReadOnly, Watch = "DialogueCamera.Speaker", Tooltip = "Speaker id the dialogue camera frames, 0 while it leaves the view alone" )
        uint32 _framedSpeaker{ 0 };
    };
} // namespace sw
