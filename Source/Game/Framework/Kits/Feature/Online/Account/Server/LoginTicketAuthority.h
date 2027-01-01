/**
 * @file LoginTicketAuthority.h
 * @brief 게임(UDP) 접속 티켓입니다. 로그인 서버가 서명해 발급하고, 게임 서버가 저장소 없이 확인합니다. 티켓 비밀은 UDP 세션 키를 유도할 때 솔트가 됩니다.
 * @details 티켓(64 B)은 본문 48 B 뒤에 태그 16 B 를 붙인 것이다. 본문은 계정 id, 세션 id, 시한(ms), 서버 id 해시를 각각 리틀 엔디언 8 B 로 담고 난수 16 B 를 더한 것이다.
 *          태그는 HKDF(마스터 키, 정보 = "sw-ticket-tag-v1" ‖ 본문)이고, 티켓 비밀은 HKDF(마스터 키, 정보 = "sw-ticket-secret-v1" ‖ 본문)이다.
 *          마스터 키(32 B)는 로그인 서버와 게임 서버가 나눠 가진다. 서버 설정으로 정하며, 같은 프로세스이면 시작할 때 난수로 만든다.
 *          티켓은 시한 안에서 여러 번 쓸 수 있다(UDP 재접속). 가로챈 티켓만으로는 접속할 수 없다. 핸드셰이크에서 티켓 비밀을 아는지 증명해야 하기 때문이다.
 *          세션이 밀려나도 이미 발급한 티켓은 시한까지 유효하다. 그래서 시한을 짧게(기본 60초) 두고, 이미 접속한 UDP 연결은 게임이 `LoginEvent::Revoked` 로 끊는다.
 *          netcode.io 의 connect token 과 같은 구조이다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/string.h"
#include "Core/String/Name/hashed_string.h"

#include "Game/Framework/Kits/Feature/Online/Account/Runtime/AccountTypes.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class ILoginCrypto;

    static_assert( Secret32::kSize == NetGameTicket::kSecretSize );

    /**
     * @class LoginTicketAuthority
     * @brief 티켓을 발급하고 확인합니다. `initialize` 뒤에는 읽기만 하므로 암호 인터페이스가 스레드 안전이면 여러 스레드가 동시에 `verifyTicket` 을 불러도 됩니다.
     */
    REFLECT( DevReflect )
    class SW_KIT_SERVER_API LoginTicketAuthority
    {
    public:
        /** @brief 게임 서버가 테이블에서 읽은 것입니다. 티켓 비밀은 사라질 때 지우는 `Secret32` 라 스택 · 사본에 남지 않는다. */
        struct GameClaim
        {
            uint64           _accountID{ 0 };
            uint64           _sessionID{ 0 };
            UnixMilliseconds _expiresAt{};
            Secret32         _secret{};
        };

        REFLECT_BODY( DevReflect );
        static constexpr int32 kMasterKeySize = 32;

        /**
         * @brief @p environment 변수(서버 비밀)에서 주 키(32 B)를 읽습니다. 로그인 서버(`account`)와 게임 서버(`gameConnect`)가 같은 키를 나눠 가집니다.
         * @details 변수 이름이 비면 개발 키(경고 — 개발 기능 DLL `DevFeature_Server_Account` 가 확장점 `AccountDevExtension` 에 올린다)이고, 그 DLL 이 없는 구성(배포)은 실패다. 값은 16 진수 64 자다.
         *          읽은 비밀 글은 바로 지운다. 실패하면 그 까닭입니다.
         */
        [[nodiscard]] static expected<void> readMasterKey( const string& environment, uint8 ( &outArrKey )[kMasterKeySize] );

        LoginTicketAuthority();

        void initialize( ILoginCrypto* pCrypto, const uint8 ( &arrMasterKey )[kMasterKeySize] );
        void shutdown();

        /** @brief @p serverID 로만 들어갈 수 있는 티켓을 만듭니다. 클라이언트가 보낸 글이라 `hashed_string` 으로 받지 않는다 — 이름 표에 넣은 글은 지워지지 않는다. */
        [[nodiscard]] bool issueTicket( uint64 accountID, uint64 sessionID, string_view serverID, UnixMilliseconds expiresAt, NetGameTicket& outTicket ) const;
        /** @brief 태그, 서버, 시한을 확인합니다. 틀리면 false 를 반환하고 @p outClaim 은 그대로 둡니다. */
        [[nodiscard]] bool verifyTicket( const uint8* pToken, int32 tokenSize, const hashed_string& serverID, UnixMilliseconds now, GameClaim& outClaim ) const;

    private:
        [[nodiscard]] bool tryComputeTag( const uint8* pBody, uint8 ( &outTag )[NetGameTicket::kTagSize] ) const;
        [[nodiscard]] bool tryComputeSecret( const uint8* pBody, uint8 ( &outSecret )[NetGameTicket::kSecretSize] ) const;
        /** @brief 16 진수 64 자를 32 바이트로 읽습니다(앞이 높은 자리). 형식이 틀리면 false 입니다. */
        [[nodiscard]] FUNCTION( TestCallable )
        static bool parseMasterKeyHex( string_view text, uint8 ( &outArrKey )[kMasterKeySize] );

    private:
        ILoginCrypto* _pCrypto;
        uint8         _arrMasterKey[kMasterKeySize];
    };
} // namespace sw
