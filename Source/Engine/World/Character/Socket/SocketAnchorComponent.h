/**
 * @file SocketAnchorComponent.h
 * @brief 같은 오브젝트의 애니메이션 유닛(`SkeletalMeshComponent`)의 소켓 · 뼈를 따라가는 씬 컴포넌트입니다. 여기에 붙인 자식(안장 · 짐 · 장식)이 뼈와 함께 움직입니다.
 * @details Godot `BoneAttachment3D` · 언리얼 `AttachToComponent( Parent, SocketName )` 자리다. 트랜스폼 계층에 소켓을 넣지 않고(계층의 핫 패스는 뼈를 모른다)
 *          이번 프레임 포즈가 나온 뒤(`PostPhysics`) 자기 로컬 자리 · 회전만 고쳐 쓴다. 뼈의 배율은 물려주지 않는다 — 임포트한 스켈레톤의 루트 배율(예: 100)이 자식에 곱해지지 않는다.
 *          소켓 이름은 `SocketSetComponent::tryGetSocketWorldTransform` 이 푼다(소켓 표 → 스켈레톤 소켓 → 뼈 이름). 다른 오브젝트를 소켓에 붙이는 것은 `SocketAttachmentComponent` 다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/String/Name/hashed_string.h"

#include "Engine/World/Object/Component/SceneComponent.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    /**
     * @class SocketAnchorComponent
     * @brief 소켓 하나를 따라가는 붙임 자리입니다. 자식은 씬 데이터의 `_attachComponent` 로 여기에 붙고, 로컬 변환은 소켓 기준입니다.
     */
    REFLECT( Category = "Character", DisplayName = "Socket Anchor", Tooltip = "Scene component that follows a socket or bone of this object's skeletal mesh; children attached to it move with the bone" )
    class SW_API SocketAnchorComponent : public SceneComponent
    {
    public:
        REFLECT_BODY();

        static constexpr TickGroup kTickGroup = TickGroup::PostPhysics; ///< 이번 프레임 포즈가 나온 뒤에 읽는다

        explicit SocketAnchorComponent( GameObject& owner )
            : SceneComponent{ owner }
            , _bMissingReported{ SW_FALSE }
        {
        }
        ~SocketAnchorComponent() override = default;

        /**
         * @brief 소켓 자리로 갑니다. 스켈레톤을 받은 뒤에도 소켓을 찾지 못하면 오류를 한 번 남깁니다.
         * @details 시작할 때(`onBeginPlay`)는 맞추지 않는다 — 아직 평가하지 않은 기본 자세의 자리로 가, 리플레이 키가 되돌린 자리를 덮는다. 첫 그리기보다 첫 틱이 먼저다.
         */
        void onTick( TickContext& context ) override;

        const hashed_string& getSocketName() const { return _socketName; }
        void                 setSocketName( const hashed_string& socketName ) { _socketName = socketName; }
        /** @brief 지금 포즈의 소켓 자리 · 회전으로 로컬 변환을 맞춥니다(배율은 그대로). 소켓을 찾지 못하면 false 이고 그대로입니다. */
        bool snapToSocket();
        /** @brief 부모 기준 높이입니다(m). 걸음새로 오르내리는 뼈를 따라가는지 시나리오가 본다. */
        FUNCTION( Watch = "SocketAnchor.Height", Tooltip = "Height of the socket anchor on target above its parent (m)" )
        float32 getHeight() const { return getLocalPosition()._y; }

    private:
        PROPERTY( Category = "Socket", DisplayName = "Socket", Tooltip = "Socket (of this object's socket set or skeleton) or bone name to follow" )
        hashed_string _socketName{};
        PROPERTY( Transient )
        uint8 _bMissingReported : 1; ///< 소켓을 찾지 못한 오류를 이미 남겼다
    };
} // namespace sw
