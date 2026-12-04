/**
 * @file GameConnectSecurity.h
 * @brief 전용 서버 게임 포트(UDP)의 접속 보안 자리입니다 — 암호 제공자와 접속 인증기(접속 티켓 확인)를 서버 조립이 끼우는 곳입니다(OnlineKits F5).
 * @details 게임 포트는 게임 인스턴스가 설 때 열린다(`GameNetSessionSubsystem::openFromLaunch`). 그런데 티켓을 확인하는 인증기(계정 키트의 `AccountConnectAuthenticator`)는
 *          그 뒤에 서는 서버 서비스(온라인 키트)가 만든다. 그래서 세션은 이 객체를 인증기로 끼워 두고, 키트가 설 때 진짜 인증기를 묶는다(`registerAuthenticator`).
 *          - 서버 설정 세션은 묶이기 전에 접속을 받지 않는다(`GameNetSessionSubsystem::startListening` 이 묶인 뒤에만 받고, `ServerApp` 은 서비스 시작 뒤에 부른다).
 *            묶이지 않은 채 온 접속(내려가며 푼 뒤)은 거절한다(모르는 토큰과 같다).
 *          - 암호 제공자(OpenSSL)는 GameFramework 에 있어 Engine 이 모른다 — GameFramework 의 게임 인스턴스가 설 때 `setProvider` 로 넣는다.
 *          - 서버 설정 `ServerConfig::_bGameConnectTicket` 이 켜졌을 때만 세션이 이 자리를 쓴다(그때 게임 포트는 암호화 · 토큰 결속이다).
 * @warning `findSessionSecret` 은 네트워크 스레드에서 `NetEndpoint` 잠금을 쥔 채 불린다. 묶기 · 풀기와는 이 객체의 잠금 하나로 맞물린다
 *          (푼 뒤에는 옛 인증기를 부르지 않으므로, 푼 쪽이 바로 인증기를 내려도 된다).
 */
#pragma once
#include "Core/Base/TypeAliases.h"
#include "Core/Concurrency/atomic.h"
#include "Core/Concurrency/mutex.h"
#include "Core/Delegate/Subscription.h"

#include "Foundation/Network/Connection/NetSecurityDesc.h"

namespace sw
{
    class INetSecurityProvider;

    /**
     * @class GameConnectSecurity
     * @brief 세션마다 하나입니다(`GameNetSessionSubsystem::getConnectSecurity`). 세션의 인증기 자리에 끼워지고 묶인 인증기에 넘깁니다.
     */
    class SW_API GameConnectSecurity final : public INetConnectAuthenticator
    {
    public:
        GameConnectSecurity();

        /** @brief 암호 제공자를 넣습니다(GameFramework 의 게임 인스턴스가 서며 넣고, 내려갈 때 nullptr 로 뺍니다). 소유하지 않으며, 제공자가 내려가기 전에 저절로 빠집니다(`INetSecurityProvider::subscribeRetiring`). */
        void setProvider( INetSecurityProvider* pProvider );
        /** @brief 암호 제공자입니다. 넣지 않았으면 nullptr 입니다. */
        INetSecurityProvider* findProvider() const;

        /** @brief 접속 인증기를 묶습니다. 이미 다른 것이 묶였으면 오류를 남기고 false 입니다(조립이 둘이면 어느 쪽 티켓인지 모른다). */
        [[nodiscard]] bool registerAuthenticator( INetConnectAuthenticator* pAuthenticator );
        /** @brief @p pAuthenticator 가 묶여 있으면 풉니다. 돌아온 뒤에는 그 인증기를 부르지 않습니다. */
        void unregisterAuthenticator( INetConnectAuthenticator* pAuthenticator );
        bool isAuthenticatorBound() const;
        /** @brief 인증기가 묶이기 전에 와서 거절한 접속 수입니다(로그 · 지표). */
        uint64 getRefusedWhileUnboundCount() const { return _refusedWhileUnbound.load( std::memory_order_relaxed ); }

        [[nodiscard]] bool findSessionSecret( const uint8* pToken, int32 tokenSize, NetSessionSecret& outSecret, uint64& outPrincipalID ) override;

    private:
        mutable mutex                             _mutex;
        INetSecurityProvider* _pProvider          SW_GUARDED_BY( _mutex );
        INetConnectAuthenticator* _pAuthenticator SW_GUARDED_BY( _mutex );
        Subscription                              _providerRetiring; ///< 제공자가 내려가기 전에 칸을 비운다
        atomic<uint64>                            _refusedWhileUnbound;
    };
} // namespace sw
