/**
 * @file GameObjectEvents.h
 * @brief 오브젝트 하나에 오는 사건(겹침 · 접촉 · 맞음 · 애니메이션 알림)을 듣는 쪽이 구독하는 멀티캐스트 델리게이트 묶음입니다.
 * @details 듣는 컴포넌트가 등록 자리(`onRegister`)에서 `GameObjectEvents::listen` 으로 구독하고 `Subscription` 을 멤버로 든다 — 컴포넌트가 사라지면 풀린다.
 *          묶음은 첫 구독 때 오브젝트에 한 번 할당한다. 듣는 쪽이 없는 오브젝트는 포인터 하나(8 B)뿐이고 사건은 그 포인터만 보고 끝난다.
 *          언리얼 액터 델리게이트(`OnActorBeginOverlap` · `OnActorHit` · `OnTakeAnyDamage`)와 같은 자리다 — 유니티처럼 모든 컴포넌트에 가상 호출을 훑지 않는다.
 *          부르는 차례는 구독 차례다. 사건 안에서 구독 · 해지 · 스폰 · 파괴를 해도 된다(`MulticastDelegate::broadcast` — 해지는 즉시 무효, 새 구독은 다음 사건부터).
 */
#pragma once
#include "Core/Algorithm/VectorUtil.h"
#include "Core/Base/Macros.h"
#include "Core/Base/PassKey.h"
#include "Core/Base/StdHeaders.h"
#include "Core/Container/span.h"
#include "Core/Delegate/Delegate.h"
#include "Core/Delegate/Subscription.h"

#include "Engine/World/Object/Component/Component.h"
#include "Engine/World/Object/GameObject/GameObject.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class SkeletalMeshComponent;
    class TagContainer;

    /** @brief 씬의 일부(스트리밍 셀 · 데이터 레이어 묶음)가 상태를 남기고 내려가며 함께 내려가는 오브젝트들입니다. 알림 동안만 삽니다. */
    REFLECT( DevReflect )
    struct GameObjectUnloadInfo
    {
        REFLECT_BODY( DevReflect );
        vector_reference<const uint64> _listObjectID; ///< 함께 내려가는 오브젝트 id

        /** @brief @p objectID 와 @p partnerID 중 한쪽만 내려가면 true 입니다. 관계(탑승 · 쥠)를 지금 풀어야 하는 경우다. 둘 다 내려가거나 둘 다 남으면 관계를 떠 둔 채 함께 돌아온다. */
        bool isPairSplit( uint64 objectID, uint64 partnerID ) const { return contains( objectID ) != contains( partnerID ); }

    private:
        /** @brief @p objectID 도 함께 내려가면 true 입니다 — 다시 오를 때 함께 돌아온다. */
        FUNCTION( TestCallable )
        bool contains( uint64 objectID ) const
        {
            return VectorUtil::contains( _listObjectID, objectID );
        }
    };

    /**
     * @struct GameObjectEvents
     * @brief 오브젝트의 사건 델리게이트입니다. 칸 하나가 사건 하나이고, 내는 곳은 칸 설명에 적힌 시스템 하나다.
     */
    struct GameObjectEvents
    {
        /**
         * @brief 이 오브젝트의 강체가 다른 바디와 막는 접촉을 시작했다(언리얼 `OnActorHit`, 유니티 `OnCollisionEnter`). `ScenePhysicsSubsystem` 가 낸다.
         * @details 물리 스텝이 끝나고 보간한 위치를 기록한 뒤 게임 스레드에서 온다. 한 프레임에 스텝이 여러 개이면 스텝 순서대로 온다.
         */
        MulticastDelegate<void( const CollisionInfo& )> _collisionBegin;
        /** @brief 막는 접촉이 끝났다(떨어짐, 바디 사라짐). `ScenePhysicsSubsystem` 가 낸다. */
        MulticastDelegate<void( const CollisionInfo& )> _collisionEnd;
        /**
         * @brief 이 오브젝트가 맞았다(언리얼 `OnTakeAnyDamage`). 근접 판정이나 무기 레이캐스트가 `CharacterHitResult::deliverHit` 로 낸다.
         * @details 틱 밖이면 바로, 틱 중이면 틱이 끝난 뒤로 미뤄서 온다.
         */
        MulticastDelegate<void( const HitInfo& )> _hitReceived;
        /**
         * @brief 이 오브젝트가 쓰러졌다. 인자는 쓰러지게 한 맞음이다(주기 피해처럼 맞힌 자리가 없으면 바디 없는 맞음). 쓰러짐을 정한 쪽(체력 원천 · 개발 명령)이 `CharacterHitResult::deliverFatalHit` 로 낸다.
         * @details 래그돌 전환 · 절단이 듣는다. 같은 맞음은 `_hitReceived` 로도 한 번 오므로(체력 원천이 피해를 미루면 이 칸보다 먼저) 맞음 반응(데칼 · 몸 흔들림 · 래그돌 충격)은 이 칸을 듣지 않는다.
         *          언리얼에서 `OnTakeAnyDamage` 와 체력 컴포넌트의 죽음 델리게이트(Lyra `OnDeathStarted`)가 따로인 것과 같다. 한 칸에 치명 표시를 단 사본을 다시 내면 듣는 곳마다 사본을 걸러야 했다.
         */
        MulticastDelegate<void( const HitInfo& )> _fatalHitReceived;
        /** @brief 이 오브젝트의 애니메이션이 게임플레이 이벤트 알림을 울렸다(알림 테이블의 `AbilityEvent`). 애니메이션 알림 처리기가 낸다. */
        MulticastDelegate<void( const AnimationNotifyInfo& )> _animationNotify;
        /**
         * @brief 이 오브젝트의 스킨드 유닛이 스킨 원본 메시를 바꿨다(외형 조립 · 메시 id · 로드 도착 · `setMesh`). `SkeletalMeshComponent::onMeshAssigned` 가 게임 스레드에서 낸다.
         * @details 유닛의 메시를 고쳐 쓰는 쪽(절단)이 새 메시에 다시 적용하는 자리다 — 한 번 건 메시는 다음 조립이 덮는다.
         */
        MulticastDelegate<void( const SkeletalMeshComponent& )> _skinnedMeshResolved;
        /**
         * @brief 이 오브젝트가 셀 · 데이터 레이어 묶음과 함께 내려간다 — 상태를 뜨기 앞이다(`Scene::captureNodesForUnload`, 게임 스레드의 틱 밖). 세이브에 싣는 뜨기는 내지 않는다.
         * @details 함께 내려가지 않는 오브젝트와 맺은 관계(탑승 · 쥠)를 여기서 푼다 — 뜬 뒤에 풀면 떠 둔 상태는 "맺어져 있다" 로 남아, 다시 오를 때 그 사이 떠난 상대를 되잡는다.
         */
        MulticastDelegate<void( const GameObjectUnloadInfo& )> _unloading;
        /** @brief 이 오브젝트의 태그가 바뀌었다(인자는 바뀐 뒤의 태그). `TagComponent` 가 게임 스레드의 틱 밖에서 낸다. */
        MulticastDelegate<void( const TagContainer& )> _tagsChanged;
        /**
         * @brief 이 오브젝트를 1인칭으로 보게 되었거나 그만두었다(인자는 지금 1인칭인지, 언리얼 `BecomeViewTarget` 자리). `MeshComponent::setFirstPersonViewOnObject` 가 게임 스레드의 틱 밖에서 낸다.
         * @details 메시 컴포넌트는 내는 쪽이 직접 맞추므로 메시가 아닌 것을 함께 바꾸는 컴포넌트(외형의 머리 칸 부품)만 듣는다. 같은 값이 다시 올 수 있다.
         */
        MulticastDelegate<void( const bool& )> _firstPersonViewChanged;

        /**
         * @brief @p listener 의 멤버 함수 @p Method 를 소유 오브젝트의 사건 @p pEvent 에 겁니다. 돌려받은 구독을 @p listener 의 멤버로 듭니다.
         * @details 켜지지 않았거나 파괴 대기 중인 컴포넌트에는 부르지 않는다(가상 디스패치 때의 규칙). 소유 오브젝트가 없으면 결함이다.
         *          예: `_hitSubscription = GameObjectEvents::listen<&MyComponent::handleHit>( *this, &GameObjectEvents::_hitReceived );`
         */
        template <auto Method, typename TComponent, typename TInfo>
        [[nodiscard]] static Subscription listen( TComponent& listener, MulticastDelegate<void( const TInfo& )> GameObjectEvents::* pEvent )
        {
            static_assert( std::is_base_of_v<Component, TComponent>, "the listener must be a component" );
            GameObject&       owner     = listener.getOwner();
            TComponent* const pListener = &listener;
            return ( owner.getOrCreateEvents().*pEvent ).add( [pListener]( const TInfo& info )
            {
                const bool bCannotReceive = pListener->isPendingDestroy() || pListener->isActiveSelf() == false;
                if ( bCannotReceive )
                    return;
                std::invoke( Method, pListener, info );
            } );
        }

        /** @brief @p target 의 사건 @p pEvent 를 냅니다. 듣는 쪽이 없으면(묶음이 없으면) 아무것도 하지 않습니다. 대상의 활성 · 파괴 대기는 내는 쪽이 봅니다. */
        template <typename TInfo>
        static void broadcast( const GameObject& target, MulticastDelegate<void( const TInfo& )> GameObjectEvents::* pEvent, const TInfo& info )
        {
            GameObjectEvents* const pEvents = target.findEvents();
            if ( pEvents != nullptr )
                ( pEvents->*pEvent ).broadcast( info );
        }

        /** @brief @p target 에 겹침 진입(@p bBegin 참) 또는 이탈을 냅니다. 물리와 테스트가 부른다(겹침 칸을 듣는 쪽은 `OverlapListenKey` 로 좁혔다). */
        static void broadcastOverlap( const GameObject& target, bool bBegin, const OverlapInfo& info )
        {
            broadcast( target, bBegin ? &GameObjectEvents::_overlapBegin : &GameObjectEvents::_overlapEnd, info );
        }

        /**
         * @brief 겹침 칸을 듣는 열쇠입니다. 게임플레이 볼륨은 진입 거름(상대 트리거 · 태그 · 한 번 · 나타남 · 판정 자리)을 한 벌 가진 `TriggerComponent` 를 잇는다.
         * @details 컴포넌트마다 구독을 열어 두면 볼륨마다 같은 거름을 다시 적게 된다. 언리얼 · Godot 도 신호는 하나고 거름은 트리거 볼륨(`Area3D`) 쪽에 있다.
         *          어느 볼륨이 듣는지는 `PassKeyAccess<OverlapListenKey>` 를 물려받은 위 층 접근 형식(`GameFrameworkOverlapAccess`)과 테스트가 정한다.
         */
        class OverlapListenKey : public PassKey
        {
            friend class PassKeyAccess<OverlapListenKey>;
            explicit OverlapListenKey() = default;
        };
        using OverlapEvent = MulticastDelegate<void( const OverlapInfo& )> GameObjectEvents::*;
        /** @brief 겹침 진입(@p bBegin 참) 또는 이탈 칸입니다. `listen` 에 넘긴다. */
        static OverlapEvent getOverlapEvent( const OverlapListenKey&, bool bBegin ) { return bBegin ? &GameObjectEvents::_overlapBegin : &GameObjectEvents::_overlapEnd; }

    private:
        /**
         * @brief 이 오브젝트의 콜라이더가 다른 오브젝트의 콜라이더와 겹치기 시작했다(언리얼 `OnActorBeginOverlap`, 유니티 `OnTriggerEnter`). `ScenePhysicsSubsystem` 가 낸다.
         * @details 틱과 트랜스폼 적용 뒤에 게임 스레드에서 온다. 한 프레임 안에서는 이탈이 먼저, 진입이 다음이다. 트리거 안에서 생긴 것은 다음 물리 스텝에 진입하고,
         *          파괴 · 비활성은 이탈을 받는다(docs/agents/Gameplay.md "트리거 · 물리"). 유지(Stay)는 `ScenePhysicsSubsystem::registerContactStayListener` 다.
         */
        MulticastDelegate<void( const OverlapInfo& )> _overlapBegin;
        /** @brief 겹침이 끝났다(떨어짐, 꺼짐, 사라짐). 상대가 이미 사라졌으면 `OverlapInfo::_pOther` 는 nullptr 다. `ScenePhysicsSubsystem` 가 낸다. */
        MulticastDelegate<void( const OverlapInfo& )> _overlapEnd;
    };
} // namespace sw
