#include "pch.h"

#include "Engine/World/Object/GameObject/SceneViewSet.h"

#include "Core/Algorithm/VectorUtil.h"

#include "Engine/World/Object/Component/CameraComponent.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Object/GameObject/Registry/CameraRegistry.h"

namespace sw
{
    SceneViewSet::SceneViewSet( const GameObjectManager& manager )
        : _manager{ manager }
        , _listCamera{}
        , _pendingCamera{}
        , _position{}
        , _forward{}
        , _bHasPose{ SW_FALSE }
    {
    }

    void SceneViewSet::collect( const CameraComponent* pPrimary )
    {
        _listCamera.clear();
        if ( pPrimary == nullptr )
            return;
        static constexpr size_t                                    kInlineRectViewCount = 4; // 분할 화면 4 인까지 할당 없이
        small_vector<const CameraComponent*, kInlineRectViewCount> listRectView;
        for ( const CameraComponent* pCamera : _manager.getCameraRegistry().getAll() )
        {
            const bool bRectView = pCamera != pPrimary && CameraRegistry::isUsableCamera( pCamera ) && pCamera->getRole() != CameraRole::Viewport &&
                                   pCamera->getRenderOutput()._target == CameraOutputTarget::ScreenRect;
            if ( bRectView )
                listRectView.push_back( pCamera );
        }
        VectorUtil::sort( listRectView, []( const CameraComponent* pLeft, const CameraComponent* pRight )
        { return pLeft->getPriority() != pRight->getPriority() ? pLeft->getPriority() > pRight->getPriority() : pLeft->getComponentID() < pRight->getComponentID(); } );
        _listCamera.push_back( pPrimary->getHandle() );
        for ( const CameraComponent* pCamera : listRectView )
        {
            _listCamera.push_back( pCamera->getHandle() );
        }
    }

    const CameraComponent* SceneViewSet::findCamera( uint32 index ) const
    {
        return index < _listCamera.size() ? resolveCamera( _listCamera[index] ) : nullptr;
    }

    void SceneViewSet::setPendingCamera( const CameraComponent* pCamera )
    {
        _pendingCamera = pCamera != nullptr ? pCamera->getHandle() : ComponentHandle{};
    }

    const CameraComponent* SceneViewSet::findPendingCamera() const
    {
        return resolveCamera( _pendingCamera );
    }

    bool SceneViewSet::tryGetPose( float3& outPosition, float3& outForward ) const
    {
        if ( _bHasPose == SW_FALSE )
            return false;
        outPosition = _position;
        outForward  = _forward;
        return true;
    }

    void SceneViewSet::capturePose()
    {
        const CameraRegistry&  registry = _manager.getCameraRegistry();
        const CameraComponent* pCamera  = findPrimaryCamera(); // 시퀀서 컷 · 덮어쓰기를 포함해 화면이 그리는 카메라가 먼저다 — 다른 곳에서 LOD 를 고르면 컷마다 튄다
        if ( pCamera == nullptr )
            pCamera = registry.selectCamera( CameraRole::Game );
        if ( pCamera == nullptr && registry.getAll().empty() == false )
            pCamera = registry.getAll()[0];
        _bHasPose = pCamera != nullptr ? SW_TRUE : SW_FALSE;
        if ( pCamera == nullptr )
            return;
        _position = pCamera->getCameraPosition();
        _forward  = pCamera->getCameraForward();
    }

    const CameraComponent* SceneViewSet::resolveCamera( ComponentHandle camera ) const
    {
        return static_cast<const CameraComponent*>( _manager.resolveComponent( camera ) ); // 칸에는 카메라만 넣는다
    }
} // namespace sw
