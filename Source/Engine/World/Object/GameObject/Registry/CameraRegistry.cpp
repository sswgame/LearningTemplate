/**
 * @file CameraRegistry.cpp
 * @brief 카메라 레지스트리 구현입니다(등록 · 해제 · 역할별 선택).
 */
#include "pch.h"

#include "Engine/World/Object/GameObject/Registry/CameraRegistry.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Base/StdHeaders.h"
#include "Core/Math/MathUtil.h"

#include "Engine/World/Object/Component/CameraComponent.h"
#include "Engine/World/Object/GameObject/GameObject.h"

namespace sw
{
    ComponentRegistry::View<CameraComponent> CameraRegistry::getAll() const
    {
        return _components.getAll<CameraComponent>(); // 칸 키는 형식이 완전해야 셈한다 — 헤더는 카메라를 앞 선언만 한다
    }

    void CameraRegistry::recordCameraRemoved( const CameraComponent* pCamera )
    {
        ScopedLock<mutex> lock{ _mutex };
        _registrySerial.fetch_add( 1, std::memory_order_relaxed );
        for ( CutClaim& claim : _listCutClaim )
        {
            if ( claim._pCamera == pCamera )
                claim._pCamera = nullptr;
        }
    }

    void CameraRegistry::setCutCamera( Subscription& inoutClaim, CameraComponent* pCamera )
    {
        const uint64 id = _cutSubscriptions.findIssued( inoutClaim );
        if ( id == 0 )
        {
            uint64 issuedID = 0;
            {
                ScopedLock<mutex> lock{ _mutex };
                issuedID = ++_lastCutClaimID;
                _listCutClaim.push_back( CutClaim{ issuedID, pCamera } );
            }
            inoutClaim = _cutSubscriptions.issue( issuedID );
            return;
        }
        ScopedLock<mutex> lock{ _mutex };
        for ( CutClaim& claim : _listCutClaim )
        {
            if ( claim._id == id )
                claim._pCamera = pCamera;
        }
    }

    void CameraRegistry::releaseCutClaim( uint64 id )
    {
        ScopedLock<mutex> lock{ _mutex };
        (void)VectorUtil::removeIf( _listCutClaim, [id]( const CutClaim& claim )
        { return claim._id == id; } ); // 지운 수는 늘 하나다
    }

    CameraComponent* CameraRegistry::getCutCamera() const
    {
        ScopedLock<mutex> lock{ _mutex };
        for ( size_t index = _listCutClaim.size(); index > 0; --index )
        {
            CameraComponent* const pCamera = _listCutClaim[index - 1]._pCamera;
            if ( isUsableCamera( pCamera ) )
                return pCamera;
        }
        return nullptr;
    }

    bool CameraRegistry::isUsableCamera( const CameraComponent* pCamera )
    {
        // 소유 오브젝트의 삭제 대기는 다시 보지 않는다. 그 오브젝트의 컴포넌트는 항상 삭제 대기다(`GameObject::isPendingDestroy`).
        const bool bUnusableCamera = pCamera == nullptr || pCamera->isPendingDestroy() || pCamera->isActiveInHierarchy() == false;
        return bUnusableCamera == false && pCamera->getOwner() != nullptr;
    }

    CameraComponent* CameraRegistry::selectCamera( CameraRole role ) const
    {
        int32            bestPriority = MathUtil::kMinInt32;
        CameraComponent* pBest{ nullptr };
        for ( CameraComponent* pCamera : getAll() )
        {
            if ( isUsableCamera( pCamera ) == false || pCamera->getRole() != role )
                continue;
            // 화면 사각형 · 렌더 텍스처로 가는 카메라는 주 시점이 아니다(분할 화면의 둘째 플레이어 · PiP · CCTV) — 자기 출력으로만 그린다.
            if ( pCamera->getRenderOutput()._target != CameraOutputTarget::MainView )
                continue;
            const int32 priority = pCamera->getPriority();
            if ( pBest != nullptr )
            {
                if ( priority < bestPriority )
                    continue;
                // 우선순위가 같으면 컴포넌트 id 가 큰 쪽(나중에 만든 쪽)이 이긴다. 등록 순서로 가르면 되돌리기 · 플레이 종료 복원이
                // 카메라를 다시 등록할 때마다 순서가 바뀌어 활성 카메라가 편집 이력에 따라 뒤집힌다. id 는 그 복원이 복원한다.
                if ( priority == bestPriority && pCamera->getComponentID() < pBest->getComponentID() )
                    continue;
            }
            bestPriority = priority;
            pBest        = pCamera;
        }
        return pBest;
    }
} // namespace sw
