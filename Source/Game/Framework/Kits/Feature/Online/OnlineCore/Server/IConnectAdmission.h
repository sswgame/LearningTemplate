/**
 * @file IConnectAdmission.h
 * @brief 게임 서버(UDP)가 접속 티켓을 확인한 뒤 그 계정을 받아들일지 정하는 인터페이스입니다. 계정 키트의 접속 인증기(`AccountConnectAuthenticator`)가 부릅니다.
 * @details - 여러 키트가 저마다 하나씩 냅니다(`kArrProviderKit`). 매칭 키트의 `MatchServerRoster` 는 배정받은 사람만, 서버 디렉터리 키트의 점검 정책은 이 서버 종류의
 *            점검 창 허용 계정만 받습니다. 접속 인증기는 설정에 있는 키트가 낸 정책을 모두 묻고, 하나라도 거절하면 거절합니다(정책이 없으면 티켓이 맞는 계정은 모두 받는다).
 *            언리얼 `AGameModeBase::PreLogin` 의 거절 사유들을 키트마다 나눠 둔 자리다.
 *          - 네트워크 스레드에서 `NetEndpoint` 락을 잡은 채 불리므로 구현은 스레드 안전하고 빨라야 하며 `NetEndpoint` 를 부르지 않습니다.
 */
#pragma once
#include "Core/Base/TypeAliases.h"

#include "Game/Framework/Runtime/Online/Identity/AccountIdentity.h"
#include "Game/Framework/Runtime/Online/Service/OnlineServerKitName.h"

#include "Foundation/Network/Connection/NetSecurityDesc.h"

namespace sw
{
    /**
     * @class IConnectAdmission
     * @brief 접속 받아들이기 정책입니다.
     */
    class IConnectAdmission
    {
    public:
        /// 이 인터페이스를 내는 키트들이다. 받는 키트는 구현 목록(`OnlineKitImplementationList`)으로 받고, 의존 이름이 여기서 나온다(`OnlineServerKit`)
        static constexpr const utf8* kArrProviderKit[] = { OnlineServerKitName::kMatchmaking, OnlineServerKitName::kServerDirectory };

        IConnectAdmission()          = default;
        virtual ~IConnectAdmission() = default;

        IConnectAdmission( const IConnectAdmission& )            = delete;
        IConnectAdmission& operator=( const IConnectAdmission& ) = delete;

        /** @brief 티켓이 맞는 @p accountID 를 이 서버가 받아들일지입니다. 아직 모르면 `Pending` 이고 클라이언트가 응답을 되풀이할 때 다시 불립니다. 아무 스레드에서나 불립니다. */
        virtual NetAuthenticationResult evaluateAdmission( AccountID accountID ) const = 0;
        /** @brief 지금 @p accountID 를 받아들이면 true 입니다(보류는 false). */
        bool isAccepted( AccountID accountID ) const { return evaluateAdmission( accountID ) == NetAuthenticationResult::Accepted; }
        /** @brief 클라이언트가 이 서버의 id 만 알고 접속하는 정책(매칭 배정)이면 true 입니다. 그때 티켓 이름은 서버 id 여야 하므로 조립이 기동 때 확인합니다. */
        virtual bool needsServerIDTicketName() const { return false; }
    };
} // namespace sw
