#include "pch.h"

#include "Engine/World/Link/SceneLinkStraddleComponent.h"

#include "Core/Math/MathUtil.h"
#include "Core/String/StringBuilder.h"

#include "Engine/Animation/Component/SkeletalMeshComponent.h"
#include "Engine/World/Object/Component/SceneLinkComponent.h"
#include "Engine/World/Object/Component/SceneLinkTransform.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Object/GameObject/GameObjectManager.inl"

namespace sw
{
    namespace
    {
        /** @brief 행 벡터 월드 행렬의 세 축(길이 = 배율)과 자리를 링크 너머로 옮깁니다. */
        float4x4 transformMatrix( const SceneLinkTransform& through, const float4x4& world )
        {
            const float3 right    = through.transformDirection( float3{ world._11, world._12, world._13 } );
            const float3 up       = through.transformDirection( float3{ world._21, world._22, world._23 } );
            const float3 front    = through.transformDirection( float3{ world._31, world._32, world._33 } );
            const float3 position = through.transformPoint( float3{ world._41, world._42, world._43 } );
            float4x4     mapped   = world;
            mapped._11            = right._x;
            mapped._12            = right._y;
            mapped._13            = right._z;
            mapped._21            = up._x;
            mapped._22            = up._y;
            mapped._23            = up._z;
            mapped._31            = front._x;
            mapped._32            = front._y;
            mapped._33            = front._z;
            mapped._41            = position._x;
            mapped._42            = position._y;
            mapped._43            = position._z;
            return mapped;
        }
    } // namespace

    SceneLinkStraddleComponent::SceneLinkStraddleComponent( GameObject& owner )
        : Component{ owner }
        , _bMirrored{ SW_FALSE }
    {
    }

    void SceneLinkStraddleComponent::onEndPlay()
    {
        GameObjectManager* const pManager = findMutableManager();
        if ( pManager != nullptr )
            pManager->destroyGameObject( _copy );
        _copy      = {};
        _bMirrored = SW_FALSE;
        Component::onEndPlay();
    }

    bool SceneLinkStraddleComponent::isAcrossDoor( const SceneLinkComponent& link, const float3& position, const float32 halfDepth )
    {
        const float4x4 world   = link.getWorldMatrix();
        const float3   offset  = position - link.getWorldPosition();
        const float3&  extents = link.getHalfExtents();
        const float32  across  = offset.dot( float3{ world._11, world._12, world._13 }.normalized() );
        const float32  along   = offset.dot( float3{ world._21, world._22, world._23 }.normalized() );
        const float32  depth   = offset.dot( float3{ world._31, world._32, world._33 }.normalized() );
        const bool     bInside = MathUtil::abs( across ) <= extents._x && MathUtil::abs( along ) <= extents._y;
        return bInside && MathUtil::abs( depth ) <= halfDepth;
    }

    void SceneLinkStraddleComponent::showCopy( GameObjectManager& manager, const SceneLinkTransform& through )
    {
        GameObject&                  owner     = getOwner();
        MeshComponent* const         pSource   = owner.getComponent<MeshComponent>();
        SkeletalMeshComponent* const pSkeletal = owner.getComponent<SkeletalMeshComponent>();
        GameObject*                  pCopy     = manager.resolveGameObject( _copy );
        if ( pCopy == nullptr )
        {
            StringBuilder<constant::buffer::kMax128> name;
            name.appendFormat( "%#_Through", owner.getName().c_str() );
            pCopy = manager.createGameObject( hashed_string( name.view() ) );
            if ( pCopy == nullptr )
                return;
            pCopy->setTransient( true ); // 다시 세우는 파생 — 세이브 · 상태 해시에 넣지 않는다
            if ( pSkeletal != nullptr )
                (void)pCopy->addComponent<SkeletalMeshComponent>();
            else
                (void)pCopy->addComponent<MeshComponent>();
            _copy = pCopy->getHandle();
        }
        MeshComponent* const pMesh = pCopy->getComponent<MeshComponent>();
        if ( pMesh == nullptr )
            return;
        SkeletalMeshComponent* const pCopySkeletal = pCopy->getComponent<SkeletalMeshComponent>();
        const bool                   bSkinned      = pSkeletal != nullptr && pCopySkeletal != nullptr && pSkeletal->findSkinSourceMesh() != nullptr;
        if ( bSkinned && pCopySkeletal->findSkinSourceMesh() != pSkeletal->findSkinSourceMesh() )
        {
            pCopySkeletal->setSkeleton( pSkeletal->getSharedSkeleton().snapshot() );
            pCopySkeletal->setSkinSourceMesh( pSkeletal->findSkinSourceMesh() );
            pCopySkeletal->setLeaderPose( pSkeletal );
        }
        if ( pSource != nullptr )
        {
            if ( bSkinned == false && pMesh->getMesh() != pSource->getMesh() )
                pMesh->setMesh( pSource->getMesh() );
            if ( pMesh->getMaterialPath() != pSource->getMaterialPath() )
                pMesh->setMaterialPath( pSource->getMaterialPath().c_str() );
            if ( pMesh->getMaterialInstance() != pSource->getMaterialInstance() )
                pMesh->setMaterialInstance( pSource->getMaterialInstance() );
        }

        const SceneComponent* const pRoot = pSource != nullptr ? pSource : owner.getPrimarySceneComponent();
        if ( pRoot != nullptr )
            pMesh->setWorldTransform( transformMatrix( through, pRoot->getWorldMatrix() ) );
        pCopy->setActive( true );
        _bMirrored = SW_TRUE;
    }

    void SceneLinkStraddleComponent::hideCopy( GameObjectManager& manager )
    {
        GameObject* const pCopy = manager.resolveGameObject( _copy );
        if ( pCopy != nullptr )
            pCopy->setActive( false );
        _bMirrored = SW_FALSE;
    }
} // namespace sw
