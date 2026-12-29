/**
 * @file NetMatchLink.h
 * @brief 판 하나의 메시지 처리기를 게임의 전역 넷 세션(`NetSessionSubsystem`)에 다는 연결입니다. 넷 세션이 없으면 혼자 하는 판입니다.
 * @details 복제 컴포넌트는 월드의 넷 링크(`NetSessionComponent`)를 씁니다. 이것은 디렉터가 세션을 직접 여는 판(결정적 판 · 판 상태 복제 · 2 인 대전)의 몫입니다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Delegate/Subscription.h"

namespace sw
{
    class INetMessageHandler;
    class INetPeers;
    class NetSessionSubsystem;

    /**
     * @class NetMatchLink
     * @brief 처리기 구독과 이 프로세스의 역할입니다. 구독은 처리기의 주소를 들므로 처리기 자신이나 그 뒤에 선언한 멤버로 둡니다.
     */
    class SW_GAME_API NetMatchLink
    {
    public:
        /**
         * @brief 앞 연결을 닫고, 넷 세션이 열려 있으면 @p handler 를 답니다. 넷 세션이 없으면 혼자 하는 판이라 `isOpen` 이 false 인 채 true 입니다.
         * @return 넷 세션은 열렸는데 이 영역을 다른 처리기가 쥐었으면 오류를 남기고 false 입니다(판을 열지 않는다).
         */
        [[nodiscard]] bool attach( INetMessageHandler& handler );
        void               close();

        /** @brief `attach` 가 세션에 달았고 아직 `close` 하지 않았으면 true 입니다. 그 사이 세션이 닫혔는지는 `isAttached` 가 말합니다. */
        bool isOpen() const { return _pNetSession != nullptr; }
        /** @brief 라우터가 이 처리기를 아직 들고 있으면 true 입니다(세션이 닫히면 라우터가 구독을 푼다). */
        bool isAttached() const { return _subscription.isActive(); }
        bool isServer() const;
        /** @brief 붙은 클라이언트이면 true 입니다. 혼자 하는 판은 서버도 클라이언트도 아닙니다. */
        bool isClient() const;

        /** @brief 열린 동안만 부릅니다. */
        INetPeers& getPeers() const;
        /** @brief 열린 동안만 부릅니다. */
        uint32 getWorldGeneration() const;

    private:
        NetSessionSubsystem* _pNetSession{ nullptr };
        Subscription         _subscription{};
    };
} // namespace sw
