/**
 * @file HostNameResolver.h
 * @brief 호스트 이름을 주소로 푸는 전용 스레드 하나입니다(`PlatformSocketUtil::resolveAddress`, getaddrinfo). HTTP 클라이언트(`HTTPClient`)와 키트의 HTTP/2 클라이언트가 같이 쓴다.
 * @details DNS 왕복은 OS 에서 막히는 호출이라 요청 경로(주인 스레드 · 잠금)와 TaskSubsystem 워커에서 하지 않는다. libcurl 의 스레드 해석기 자리다.
 *          스레드 열쇠(`GameFrameworkThreadAccess`)의 친구는 이 해석기다. 이름을 푸는 클라이언트는 열쇠 없이 이 형식을 멤버로 둔다(키트 이름이 런타임 열쇠 목록에 오르지 않는다).
 *          받는 일은 호스트 글과 포트뿐이라 이 스레드에서 다른 코드는 결과 알림 하나만 돈다. 결과는 해석 스레드에서 `ResolvedDelegate` 로 알린다.
 */
#pragma once
#include "Core/Base/TypeAliases.h"
#include "Core/Container/string.h"
#include "Core/Delegate/Delegate.h"
#include "Core/Task/DedicatedWorker.h"

#include "Game/Framework/GameFrameworkExports.h"

#include "Foundation/Network/NetAddress.h"

namespace sw
{
    /**
     * @class HostNameResolver
     * @brief 맡긴 이름을 받은 순서대로 하나씩 풉니다. 처음 이름을 받을 때 스레드를 띄우고, 주인이 `stop` 을 부릅니다.
     */
    class SW_GAME_API HostNameResolver
    {
    public:
        /** @brief 해석 결과입니다(해석 스레드). @p bResolved 가 거짓이면 @p address 는 맡긴 포트의 빈 주소입니다. */
        using ResolvedDelegate = Delegate<void( uint64 ticket, const NetAddress& address, bool bResolved )>;

        /**
         * @param pThreadName 디버거 · 프로파일러에 보일 스레드 이름(이 객체보다 오래 사는 글).
         * @param onResolved 결과를 받는 주인의 함수입니다. 주인은 자기가 사라지기 전에 `stop` 을 부른다(이 객체의 소멸자도 부른다).
         */
        HostNameResolver( const utf8* pThreadName, const ResolvedDelegate& onResolved );
        ~HostNameResolver();

        HostNameResolver( const HostNameResolver& )            = delete;
        HostNameResolver& operator=( const HostNameResolver& ) = delete;

        /**
         * @brief @p host 를 푸는 일을 맡깁니다. @p ticket 은 결과에 그대로 돌아오는 주인의 번호입니다. 멈춘 뒤면 다시 띄운다.
         * @details `stop` 과 같은 스레드(주인)에서 부른다. 받지 못하면 false 이고 주인은 시한으로 끝낸다.
         */
        [[nodiscard]] bool submit( uint64 ticket, string_view host, uint16 port );
        /** @brief 새 일을 막고 풀던 이름 하나를 기다린 뒤 스레드를 합류합니다. 남은 이름은 풀지 않는다. 두 번 불러도 됩니다. */
        void stop();

    private:
        struct Job
        {
            string _host{};
            uint64 _ticket{ 0 };
            uint16 _port{ 0 };
        };

        void resolveJob( Job& job, bool bStopping );

    private:
        DedicatedWorker<Job> _worker;
        ResolvedDelegate     _onResolved;
        const utf8*          _pThreadName;
    };
} // namespace sw
