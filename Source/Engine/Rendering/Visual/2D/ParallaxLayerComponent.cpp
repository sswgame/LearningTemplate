#include "pch.h"

#include "Engine/Rendering/Visual/2D/ParallaxLayerComponent.h"

#include "Core/Math/MathUtil.h"

#include "Engine/Base/WorldOrigin.h"
#include "Engine/World/Object/Component/CameraComponent.h"
#include "Engine/World/Object/Component/SceneComponent.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Object/GameObject/Registry/CameraRegistry.h"
#include "Engine/World/Object/GameObject/Tick/TickContext.h"

namespace sw
{
    namespace
    {
        /**
         * @brief 한 축의 레이어 자리입니다. 카메라에 대한 상대 자리 `(O − R) − (C − R)·s` 에서 흐르는 몫 `(C − R)·s` 를 되풀이 길이로 감습니다.
         * @details 감은 값은 [−M/2, M/2) 라 레이어가 카메라에서 반 칸 넘게 벗어나지 않습니다. 내용이 M 마다 같으므로 M 만큼 튀는 것은 보이지 않습니다.
         */
        float32 computeAxis( float32 origin, float32 camera, float32 reference, float32 scroll, float32 repeatSize )
        {
            float32 flow = ( camera - reference ) * scroll;
            if ( repeatSize > 0.0f )
                flow -= repeatSize * MathUtil::floor( flow / repeatSize + 0.5f );
            return camera + ( origin - reference ) - flow;
        }
    } // namespace

    ParallaxLayerComponent::ParallaxLayerComponent( GameObject& owner )
        : Component{ owner }
        , _origin{ 0.0f, 0.0f, 0.0f }
        , _transform{}
        , _bHasOrigin{ SW_FALSE }
    {
    }

    void ParallaxLayerComponent::onBeginPlay()
    {
        Component::onBeginPlay();
        (void)captureOrigin(); // 자리를 잡을 장면 컴포넌트가 없으면 틱이 다시 묻는다
    }

    void ParallaxLayerComponent::onEndPlay()
    {
        SceneComponent* pRoot = findOwnerScene();
        if ( pRoot != nullptr && _bHasOrigin == SW_TRUE )
            pRoot->setZeroOriginPosition( _origin );
        _bHasOrigin = SW_FALSE;
        Component::onEndPlay();
    }

    void ParallaxLayerComponent::onTick( TickContext& context )
    {
        // 씬의 게임 카메라를 고르는 규칙과 같다(`Scene::resolveActiveGameCamera`).
        const CameraComponent* pCamera = context.getManager().getCameraRegistry().selectCamera( CameraRole::Game );
        if ( pCamera == nullptr )
            return;
        const float3 cameraPosition = context.getManager().getWorldOrigin().toAbsolute( pCamera->getCameraPosition() ); // 저작한 자리 · 기준점과 같은 원점 0 기준
        applyCamera( float2{ cameraPosition._x, cameraPosition._y } );
    }

    float2 ParallaxLayerComponent::computeLayerPosition( const float2& origin, const float2& camera, const float2& reference, const float2& scroll,
                                                         const float2& repeatSize )
    {
        return float2{ computeAxis( origin._x, camera._x, reference._x, scroll._x, repeatSize._x ),
                       computeAxis( origin._y, camera._y, reference._y, scroll._y, repeatSize._y ) };
    }

    void ParallaxLayerComponent::applyCamera( const float2& camera )
    {
        // 저작한 자리를 잡았고 칸이 살아 있으면 루트를 다시 찾지 않는다.
        const bool bNeedsRoot = _bHasOrigin == SW_FALSE || _transform.isTargetAlive() == false;
        if ( bNeedsRoot && _transform.tryLink( captureOrigin() ) == false )
            return;
        const float2 position = computeLayerPosition( float2{ _origin._x, _origin._y }, camera, _referencePoint, _scrollFactor, _repeatSize );
        _transform.setZeroOriginPosition( float3{ position._x, position._y, _origin._z } );
    }

    SceneComponent* ParallaxLayerComponent::captureOrigin()
    {
        SceneComponent* pRoot = findOwnerScene();
        if ( pRoot == nullptr || _bHasOrigin == SW_TRUE )
            return pRoot;
        _origin     = pRoot->getZeroOriginPosition();
        _bHasOrigin = SW_TRUE;
        return pRoot;
    }
} // namespace sw
