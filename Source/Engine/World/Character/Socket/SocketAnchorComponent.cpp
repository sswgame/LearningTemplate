#include "pch.h"

#include "Engine/World/Character/Socket/SocketAnchorComponent.h"

#include "Core/Log/Logger.h"
#include "Core/Math/Math.h"

#include "Engine/Animation/Component/SkeletalMeshComponent.h"
#include "Engine/World/Character/Socket/SocketSetComponent.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/Tick/TickContext.h"

namespace sw
{
    void SocketAnchorComponent::onBeginPlay()
    {
        SceneComponent::onBeginPlay();
        (void)snapToSocket(); // 스켈레톤을 받기 전이면 못 찾는다 — 틱이 맞추고, 끝내 없으면 틱이 알린다
    }

    void SocketAnchorComponent::onTick( TickContext& context )
    {
        SceneComponent::onTick( context );
        if ( hasBegunPlay() == false )
            return; // 편집 중인 씬도 틱한다 — 소켓 표는 시작할 때 읽고, 포즈를 따라가면 저장할 자리가 바뀐다
        const bool bFollowing = _socketName.empty() || snapToSocket();
        if ( bFollowing || _bMissingReported == SW_TRUE )
            return;
        // 데이터 스켈레톤을 받기 전(암묵 스켈레톤)에는 뼈 이름이 없는 것이 정상이다
        const SkeletalMeshComponent* const pUnit = getOwner().getComponent<SkeletalMeshComponent>();
        if ( pUnit != nullptr && pUnit->hasDataSkeleton() == false )
            return;
        _bMissingReported = SW_TRUE;
        SW_LOG_ERROR_ID( "SocketAnchor.SocketMissing", "'%#': 따라갈 소켓 · 뼈 '%#' 가 이 오브젝트의 소켓 표와 스켈레톤에 없다", getOwnerName().c_str(), _socketName.c_str() );
    }

    bool SocketAnchorComponent::snapToSocket()
    {
        float4x4 socketWorld;
        if ( _socketName.empty() || SocketSetComponent::tryGetSocketWorldTransform( getOwner(), _socketName, socketWorld ) == false )
            return false;
        const SceneComponent* const pParent = getParent();
        const float4x4              local   = pParent != nullptr ? socketWorld * pParent->getWorldMatrix().inverse() : socketWorld;
        float3                      scale;
        quaternion                  rotation;
        float3                      translation;
        (void)local.decomposeLossy( scale, rotation, translation ); // 뼈의 배율은 버린다
        setLocalPosition( translation );
        setLocalRotation( rotation.getEulerAngles() );
        return true;
    }
} // namespace sw
