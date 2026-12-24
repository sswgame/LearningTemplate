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

    optional<CameraWindowView> SceneLinkViewComponent::computeView( const SceneLinkComponent& link, const float3& viewerEye )
    {
        if ( link.getBoundary() != SceneLinkBoundary::Rectangle )
            return nullopt;
        const optional<SceneLinkTransform> through = link.computeTransform();
        if ( through.has_value() == false )
            return nullopt;
        const float4x4 world   = link.getWorldMatrix();
        const float3   up      = float3{ world._21, world._22, world._23 }.normalize();
        const float3   front   = float3{ world._31, world._32, world._33 }.normalize();
        const float3&  extents = link.getHalfExtents(); // 링크 경계는 배율을 따르지 않는다
        // 눈은 문 앞에서 뒤(-front)를 본다 — 그 눈 · 사각형 · 방향을 넘기 변환으로 옮기면 건너편의 창이다
        return CameraWindowView::make( through->mapPoint( viewerEye ), through->mapPoint( link.getWorldPosition() ), through->mapDirection( front * -1.0f ),
                                       through->mapDirection( up ), 2.0f * extents._x, 2.0f * extents._y );
    }

    void SceneLinkViewComponent::onTick( TickContext& context )
    {
        CameraComponent*          pCamera             = getOwner().getComponent<CameraComponent>();
        const SceneLinkComponent* pLink               = context.readOther<SceneLinkComponent>( _linkObject );
        const CameraComponent*    pViewer             = context.getManager().getCameraRegistry().selectCamera( CameraRole::Game );
        const bool                bHasCameraAndViewer = pCamera != nullptr && pViewer != nullptr;
        if ( bHasCameraAndViewer == false || pLink == nullptr )
            return;
        const optional<CameraWindowView> view = computeView( *pLink, pViewer->getCameraPosition() );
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
