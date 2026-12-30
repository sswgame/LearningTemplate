/**
 * @file Collider2DSweep.h
 * @brief 씬의 2D 콜라이더 목록과, 연속 콜라이더가 한 프레임에 지나친 것을 찾는 쓸기입니다(`ScenePhysicsSubsystem` 이 하나 든다).
 * @details 모든 콜라이더의 `onPhysicsFrameBegin` 뒤에 돈다 — 콜라이더 하나의 `onPhysicsFrameBegin` 안에서 쓸면 상대가 아직 지난 자리인지 이번 자리인지가
 *          목록 순서로 갈리고, 함께 움직인 상대의 이동을 뺄 수 없다(길을 가로질러 건너간 유닛을 놓친다).
 */
#pragma once
#include "Core/Base/TypeAliases.h"
#include "Core/Container/vector.h"

#include "Engine/World/Physics/Collision/PhysicsCastHit.h"
#include "Engine/World/Physics/Component/BoxCollider2DComponent.h"
#include "Engine/World/Physics/IPhysicsSceneFwd.h"
#include "Engine/World/Physics/PhysicsBodyType.h"
#include "Engine/World/Physics/Scene/ScenePhysicsSubsystem.h"

namespace sw
{
    class Collider2DSweep
    {
    public:
        Collider2DSweep();

        /** @brief 콜라이더 @p collider 를 목록 끝에 넣습니다(`BoxCollider2DComponent::onRegister`). */
        void registerCollider( BoxCollider2DComponent& collider );
        /** @brief 콜라이더 @p collider 를 빼고 끝 콜라이더를 그 자리로 옮깁니다(`BoxCollider2DComponent::onUnregister`). */
        void unregisterCollider( const BoxCollider2DComponent& collider );
        /** @brief 등록된 콜라이더입니다(편집 중에도 있다). 차례는 넣고 뺀 이력만 따른다 — 쓸린 겹침을 이 차례로 알리므로 실행마다 같아야 한다. */
        const vector<BoxCollider2DComponent*>& getColliders() const { return _listCollider; }

        /** @brief 이번 프레임에 움직인 콜라이더를 모으고, 그 가운데 연속 콜라이더가 @p pScene 에서 지나친 것을 @p inoutContacts 에 더합니다(콜라이더마다 닿은 시점 순서). */
        void sweep( const IPhysicsScene2D* pScene, PhysicsContactEvents& inoutContacts );

    private:
        /**
         * @brief 연속 콜라이더 하나 — 이번 프레임의 출발점에서 도착점까지 상자를 쓸어 지나친 것을 @p inoutContacts 에 더합니다.
         * @details 가만히 있던 바디는 Box2D 쓸기로, 이번 프레임에 움직인 콜라이더(`_listMove`)는 두 이동의 차이로 측정한다. 움직인 바디를 Box2D
         *          쓸기로 측정하면 상대가 이번 자리에 선 채로 측정돼 길을 가로질러 건너간 상대를 놓친다. 출발점에서 이미 겹친 것(닿은 시점 0)과 도착점에서도
         *          겹친 것은 뺀다 — 앞은 지난 프레임의 센서가, 뒤는 이번 프레임의 센서가 시작을 낸다.
         */
        void sweepMove( const BoxCollider2DComponent::FrameMove& move, const IPhysicsScene2D& scene, PhysicsContactEvents& inoutContacts );

    private:
        vector<BoxCollider2DComponent*>           _listCollider;
        vector<BoxCollider2DComponent::FrameMove> _listMove;      ///< 이번 프레임에 움직인 콜라이더의 이동. 아래 버퍼와 함께 용량을 프레임마다 다시 쓴다
        vector<uint64>                            _listMovedBody; ///< `_listMove` 의 바디(`packed`, 오름차순) — 쓸기마다 움직인 목록을 선형으로 찾지 않는다
        vector<PhysicsCastHit2D>                  _listHit;       ///< `shapeCastAll` 결과
        vector<PhysicsBodyHandle>                 _listAtEnd;     ///< 도착 자리에서 겹친 바디
        vector<SweptOverlap2D>                    _listSwept;     ///< 콜라이더 하나가 모은 쓸린 겹침
    };
} // namespace sw
