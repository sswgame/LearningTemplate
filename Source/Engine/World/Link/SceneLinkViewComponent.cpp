#include "pch.h"

#include "Engine/World/Link/SceneLinkViewComponent.h"

#include "Core/Log/LogOnce.h"

#include "Engine/World/Object/Component/CameraComponent.h"
#include "Engine/World/Object/Component/SceneLinkComponent.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Object/GameObject/GameObjectManager.inl"
#include "Engine/World/Object/GameObject/Registry/CameraRegistry.h"
#include "Engine/World/Object/GameObject/Tick/TickContext.h"

namespace sw
{
    SceneLinkViewComponent::SceneLinkViewComponent( GameObject& owner )
        : Component{ owner }
        , _bShown{ SW_FALSE }
    {
    }

    optional<CameraWindowView> SceneLinkViewComponent::computeView( const SceneLinkComponent& link, const float3& viewerEye, const SceneLinkViewFace face )
    {
        const optional<SceneLinkTransform> through = link.computeTransform();
        if ( through.has_value() == false )
            return nullopt;
        const float4x4 world   = link.getWorldMatrix();
        const float3   right   = float3{ world._11, world._12, world._13 }.normalized();
        const float3   up      = float3{ world._21, world._22, world._23 }.normalized();
        const float3   front   = float3{ world._31, world._32, world._33 }.normalized();
        const float3&  extents = link.getHalfExtents(); // 링크 경계는 배율을 따르지 않는다
        // 창의 바깥 법선 · 반 폭. 사각형은 앞면이 링크 자리에 있고, 상자의 옆면은 가운데에서 반 깊이만큼 나가 있다
        float3  normal    = front;
        float32 halfWidth = extents._x;
        float32 offset    = 0.0f;
        if ( link.getBoundary() == SceneLinkBoundary::Box )
        {
            const bool bSide    = face == SceneLinkViewFace::Right || face == SceneLinkViewFace::Left;
            const bool bNegated = face == SceneLinkViewFace::Back || face == SceneLinkViewFace::Left;
            normal              = ( bSide ? right : front ) * ( bNegated ? -1.0f : 1.0f );
            halfWidth           = bSide ? extents._z : extents._x;
            offset              = bSide ? extents._x : extents._z;
        }
        // 눈은 창 앞에서 뒤(-normal)를 본다 — 그 눈 · 사각형 · 방향을 넘기 변환으로 옮기면 건너편의 창이다
        return CameraWindowView::make( through->transformPoint( viewerEye ), through->transformPoint( link.getWorldPosition() + normal * offset ),
                                       through->transformDirection( normal * -1.0f ), through->transformDirection( up ), 2.0f * halfWidth, 2.0f * extents._y );
    }

    void SceneLinkViewComponent::onTick( TickContext& context )
    {
        CameraComponent*          pCamera             = getOwner().getComponent<CameraComponent>();
        const SceneLinkComponent* pLink               = context.readOther<SceneLinkComponent>( _linkObject );
        const CameraComponent*    pViewer             = context.getManager().getCameraRegistry().selectCamera( CameraRole::Game );
        const bool                bHasCameraAndViewer = pCamera != nullptr && pViewer != nullptr;
        if ( bHasCameraAndViewer == false || pLink == nullptr )
            return;
        const optional<CameraWindowView> view = computeView( *pLink, pViewer->getCameraPosition(), _face );
        if ( view.has_value() == false )
            return;
        if ( view->isMatchingTexture( pCamera->getRenderOutput() ) == false )
        {
            SW_LOG_ERROR_ONCE_ID( "SceneLinkView.AspectMismatch", "'%#': 렌더 텍스처의 가로세로 비가 링크 사각형의 비 %# 와 다르다 - 렌더 텍스처 크기를 사각형 비율로 맞춘다",
                                  getOwner().getName().c_str(), view->_aspect );
            return;
        }
        view->apply( *pCamera, pViewer->getFarPlane() );
    }
} // namespace sw
