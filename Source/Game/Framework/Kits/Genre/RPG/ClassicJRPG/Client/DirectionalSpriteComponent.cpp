#include "pch.h"

#include "Game/Framework/Kits/Genre/RPG/ClassicJRPG/Client/DirectionalSpriteComponent.h"

#include "Core/Math/MathUtil.h"
#include "Core/Math/OrientationUtil.h"

#include "Engine/Animation/Component/SpriteAnimatorComponent.h"
#include "Engine/Rendering/Visual/2D/SpriteComponent.h"
#include "Engine/World/Object/Component/CameraComponent.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Object/GameObject/GameObjectManagerResolve.inl"
#include "Engine/World/Object/GameObject/Registry/CameraRegistry.h"
#include "Engine/World/Object/GameObject/Tick/TickContext.h"

#include "Foundation/Reflection/EnumNameCache.h"

namespace sw
{
    DirectionalSpriteComponent::DirectionalSpriteComponent( GameObject& owner )
        : Component{ owner }
        , _playingKey{ kNoPlayingKey }
    {
    }

    void DirectionalSpriteComponent::onBeginPlay()
    {
        Component::onBeginPlay();
        _playingKey = kNoPlayingKey;
    }

    void DirectionalSpriteComponent::onTick( TickContext& context )
    {
        Component::onTick( context );
        // 카메라는 남의 오브젝트다 — 다른 워커가 그것을 틱하는 동안 읽지 않고 틱 뒤에 읽는다.
        context.deferPostTickOnComponent( *this, []( DirectionalSpriteComponent& self, GameObjectManager& manager )
        { self.apply( manager ); } );
    }

    void DirectionalSpriteComponent::face( const GameObjectManager& manager, float32 worldYaw, bool bMoving )
    {
        _facingYaw = worldYaw;
        _bMoving   = bMoving ? SW_TRUE : SW_FALSE;
        apply( manager );
    }

    FacingDirection DirectionalSpriteComponent::pickDirection( float32 facingYaw, float32 cameraYaw )
    {
        // 몸의 앞( sin, 0, cos )을 카메라의 오른쪽( cos, 0, -sin )과 앞에 비추면 sin · cos( 몸 - 카메라 )다. 화면은 아래가 +y 라 카메라에서 멀어지는 쪽이 위다.
        const float32 relativeYaw = facingYaw - cameraYaw;
        return FacingDirectionInfo::fromOffset( MathUtil::sin( relativeYaw ), -MathUtil::cos( relativeYaw ) );
    }

    void DirectionalSpriteComponent::apply( const GameObjectManager& manager )
    {
        GameObject&                  owner   = getOwner();
        const CameraComponent* const pCamera = manager.getCameraRegistry().selectCamera( CameraRole::Game );
        SpriteComponent* const       pSprite = owner.getComponent<SpriteComponent>();
        if ( pCamera == nullptr || pSprite == nullptr )
            return; // 카메라가 서기 전이면 프리팹이 적은 시작 애니메이션 그대로 둔다
        const float32 cameraYaw = OrientationUtil::computeYawFromWorld( pCamera->getWorldMatrix() );
        pSprite->setLocalRotation( float3{ 0.0f, cameraYaw, 0.0f } );

        SpriteAnimatorComponent* const pAnimator  = owner.getComponent<SpriteAnimatorComponent>();
        const FacingDirection          direction  = pickDirection( _facingYaw, cameraYaw );
        const int32                    playingKey = FacingDirectionInfo::makeAnimationKey( direction, _bMoving == SW_TRUE );
        if ( pAnimator == nullptr || playingKey == _playingKey )
            return;
        string animation = _bMoving == SW_TRUE ? _moveClip : _idleClip;
        FacingDirectionInfo::appendAnimationSuffix( animation, direction );
        pAnimator->play( animation );
        _playingKey = playingKey;
    }
} // namespace sw
