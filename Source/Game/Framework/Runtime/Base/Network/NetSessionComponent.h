/**
 * @file NetSessionComponent.h
 * @brief 씬의 넷 링크(`SceneNetContextSubsystem`)가 있으면 플레이 시작에 복제를 여는 컴포넌트의 바탕입니다(파괴 · 페어드 애니메이션 · 시퀀스 복제 · 하우징).
 * @details 시작 훅 `onNetSessionBegin` 이 링크 · 매니저와 씬 순회 열쇠(`SceneIterationKey`)를 받는다. 열쇠는 씬 번호표 잡기(`NetObjectTableSubsystem::captureGameObjects`)에 쓴다.
 *          열쇠를 인자로만 받으므로 파생의 틱에는 열쇠가 없어 씬 전체를 도는 코드가 컴파일되지 않는다(`SceneIterationKey.h` 의 "틀이 인자로 넘긴다").
 *          런타임의 열쇠 목록(`GameFrameworkSceneIterationAccess`)은 이 바탕 하나만 알고 키트 이름을 모른다.
 *          링크가 없는 월드(혼자 하는 게임)는 훅을 부르지 않는다. 언리얼은 `BeginPlay` 에서 `GetNetMode()` 로 가르는 일을 액터마다 적는다. 여기서는 그 갈림과 열쇠 넘기기를 바탕에 한 번 둔다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/string.h"
#include "Core/Delegate/Subscription.h"

#include "Engine/World/Object/Component/Component.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class GameObjectManager;
    class INetMessageHandler;
    class INetPeers;
    struct SceneNetContext;
    class SceneIterationKey;

    /**
     * @class NetSessionComponent
     * @brief 넷 링크가 있는 월드에서 플레이를 시작할 때 파생의 `onNetSessionBegin` 을 한 번 부릅니다. 자세한 계약은 파일 머리말을 보세요.
     */
    REFLECT( Abstract, Category = "Network", DisplayName = "Net Session", Tooltip = "Base of the components that start replication when the scene has a network link" )
    class SW_GAME_API NetSessionComponent : public Component
    {
    public:
        REFLECT_BODY();

        explicit NetSessionComponent( GameObject& owner )
            : Component{ owner }
        {
        }

        /** @brief 링크를 찾아 있으면 `onNetSessionBegin` 을 부릅니다. 파생은 이 함수를 덮지 않고 훅에서 시작한다. */
        void onBeginPlay() final;
        /** @brief `startSession` 로 단 처리기 등록을 풉니다. 파생이 덮으면 이 함수를 먼저 부른다. */
        void onEndPlay() override;
        /**
         * @brief 세션이 돌고 있으면(`isNetSessionActive`) `updateNetSession` 하나를 틱 뒤 큐에 겁니다. 파생은 틱을 덮지 않고 `updateNetSession` 을 구현한다.
         * @details 복제는 연결 · 전역 복제 표 · 남의 컴포넌트를 쓰는 게임 스레드 일이라 틱 뒤에 돈다. 씬에 하나인 컴포넌트가 프레임에 한 일을 거는 것이므로 프레임 시스템을 두지 않는다
         *          (프레임 시스템은 `FrameSystems` 단계에서 일을 걸어, 마지막 틱 그룹(`PostUpdate`) 뒤에 보내던 것이 한 프레임 늦는다).
         */
        void onTick( TickContext& context ) final;

        /** @brief 이 월드의 넷 링크 역할이 서버입니다(`onNetSessionBegin` 부터 정해져 있다). */
        bool isServer() const { return _bServer == SW_TRUE; }
        /** @brief `startSession` 으로 처리기를 달고 아직 풀리지 않았습니다. */
        bool isStarted() const { return _routerSubscription.isActive(); }

    protected:
        /**
         * @brief 이 월드의 넷 링크 @p link 로 복제를 엽니다(게임 스레드 · 틱 밖, 플레이 시작에 한 번).
         * @param key 씬 순회 열쇠입니다. 이 호출 안에서만 쓰고 멤버에 두지 않는다(틱이 씬을 돌게 된다).
         */
        virtual void onNetSessionBegin( const SceneNetContext& link, GameObjectManager& manager, const SceneIterationKey& key ) = 0;
        /** @brief 이번 프레임의 복제 한 번입니다(게임 스레드, 틱 뒤 큐 — 틱 앞과 큐가 도는 때 모두 `isNetSessionActive` 일 때만 부른다). */
        virtual void updateNetSession( GameObjectManager& manager ) = 0;
        /** @brief 복제를 돌려야 하면 true 입니다. 기본은 `startSession` 으로 처리기가 달려 있는지(`isStarted`)이고, 자기 등록을 쥔 파생(파괴 · 하우징)이 덮는다. */
        virtual bool isNetSessionActive() const { return isStarted(); }

        /**
         * @brief 처리기 @p handler 를 링크의 라우터에 달고 시작 · 거절을 로그로 남깁니다(@p pSessionName 은 로그의 세션 이름). 메시지 영역을 다른 처리기가 쥐었으면 달리지 않아 `isStarted` 가 false 입니다.
         * @details 등록은 이 바탕이 쥐고 `onEndPlay` 에서 푼다. 파생의 처리기 멤버가 먼저 사라져도 `onEndPlay` 가 그보다 앞서 불린다.
         */
        void startSession( const SceneNetContext& link, INetMessageHandler& handler, const utf8* pSessionName );
        /**
         * @brief 서버 · 클라이언트 처리기 한 쌍을 역할에 맞게 `initialize( pPeers, &manager, key )` 하고 `startSession` 으로 답니다(페어드 애니메이션 · 시퀀스).
         * @details 두 처리기의 `initialize` 인자가 같아야 컴파일된다. 링크 안의 창구는 @p pPeers 로 받는다(이 헤더는 `SceneNetContext` 를 모른다).
         */
        template <class Server, class Client>
        void startReplicationSession( const SceneNetContext& link, INetPeers* pPeers, GameObjectManager& manager, const SceneIterationKey& key, Server& server, Client& client, const utf8* pSessionName )
        {
            if ( isServer() )
            {
                server.initialize( pPeers, &manager, key );
                startSession( link, server, pSessionName );
            }
            else
            {
                client.initialize( pPeers, &manager, key );
                startSession( link, client, pSessionName );
            }
        }
        /** @brief 누적 셈을 전역 세션의 복제 표(프로파일러의 `replicas=`)에 올립니다. 이 월드의 링크가 전역 세션의 창구가 아니면(가상 서버 하니스의 월드) 올리지 않는다. */
        void reportReplicaStats( string_view name, uint64 updateCount, uint64 byteCount ) const;

    private:
        Subscription _routerSubscription{}; ///< 라우터에 단 처리기의 등록
        PROPERTY( Transient )
        uint8 _bServer{ SW_FALSE }; ///< 이 월드의 링크 역할이 서버다(`onBeginPlay` 가 매번 다시 정한다)
    };
} // namespace sw
