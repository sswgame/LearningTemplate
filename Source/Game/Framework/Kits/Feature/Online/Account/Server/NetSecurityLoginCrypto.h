/**
 * @file NetSecurityLoginCrypto.h
 * @brief `ILoginCrypto` · `IPasswordHasher` 의 실제 구현입니다. 네트워크 보안 제공자(`INetSecurityProvider`, GameFramework 의 OpenSSL)로 난수, HKDF-SHA256, Argon2id 를 계산합니다.
 * @details 제공자가 스레드 안전하므로 이 클래스들도 스레드 안전하다. 다이제스트는 저장소 워커에서, 티켓 확인은 네트워크 스레드에서, Argon2id 는 해시 줄의 작업 풀 워커에서 부른다.
 *          둘을 한 클래스에 묶지 않는다 — 저장소 일이 받는 `ILoginCrypto` 로는 느린 해시를 부를 수 없게(감사 O-3).
 *          계정 키트의 `initialize` 가 `tryProbePasswordHash` 로 Argon2id 를 쓸 수 있는지 한 번 확인한다. 쓸 수 없으면(OpenSSL 3.2 미만) 기동 오류로 멈추며, 대체 해시는 없다.
 */
#pragma once
#include "Core/Base/Macros.h"

#include "Game/Framework/Kits/Feature/Online/Account/Server/LoginLogicDesc.h"

namespace sw
{
    class INetSecurityProvider;

    /**
     * @class NetSecurityLoginCrypto
     * @brief 제공자를 빌려 쓰는 로그인 암호 구현입니다.
     */
    class SW_KIT_SERVER_API NetSecurityLoginCrypto final : public ILoginCrypto
    {
    public:
        /** @brief @p pProvider 는 빌려 씁니다. 이 객체보다 오래 살아야 하며 `GameInstanceSubsystem::getSubsystem<INetSecurityProvider>()` 로 얻습니다(프로세스 범위의 모듈 서브시스템이라 키트 리로드보다 오래 산다). */
        explicit NetSecurityLoginCrypto( INetSecurityProvider* pProvider );

        [[nodiscard]] bool fillRandom( uint8* pOut, int32 size ) override;
        [[nodiscard]] bool tryComputeKeyedHash( const uint8* pKey, int32 keySize, const uint8* pInfo, int32 infoSize, uint8* pOut, int32 outSize ) override;

    private:
        INetSecurityProvider* _pProvider;
    };

    /**
     * @class NetSecurityPasswordHasher
     * @brief 제공자를 빌려 쓰는 Argon2id 입니다. 해시 줄(`PasswordHashQueue`)만 받는다.
     */
    class SW_KIT_SERVER_API NetSecurityPasswordHasher final : public IPasswordHasher
    {
    public:
        /** @brief @p pProvider 는 빌려 씁니다(`NetSecurityLoginCrypto` 와 같은 수명 규칙). */
        explicit NetSecurityPasswordHasher( INetSecurityProvider* pProvider );

        [[nodiscard]] bool tryComputePasswordHash( string_view password, const uint8* pSalt, int32 saltSize, const NetPasswordHashParams& params, uint8* pOut,
                                                   int32 outSize ) override;

        /** @brief @p params 로 Argon2id 를 한 번 실행해 봅니다. 제공자가 없어도 false 입니다. 서버가 기동할 때 부릅니다. */
        [[nodiscard]] bool tryProbePasswordHash( const NetPasswordHashParams& params );

    private:
        INetSecurityProvider* _pProvider;
    };
} // namespace sw
