#include "pch.h"

#include "Game/Framework/Kits/Feature/Online/Account/Server/AccountDevExtension.h"

#include "Foundation/Network/DevOnlineExtension.h"

namespace sw
{
    namespace
    {
        struct AccountDevExtensionInternal
        {
            static constexpr uint32 kLightHashMemoryKiB  = 256; ///< 테스트용 가벼운 Argon2id
            static constexpr uint32 kLightHashIterations = 1;
            static constexpr uint8  kDevTicketKeyByte    = 0x5A; ///< 개발 티켓 주 키의 바이트(모든 바이트 같은 값) — 로그인 서버와 게임 서버가 같은 값을 본다

            static constexpr AccountDevExtension kDevExtension{
                NetPasswordHashParams{ kLightHashMemoryKiB, kLightHashIterations },
                kDevTicketKeyByte
            };
        };
    } // namespace
} // namespace sw

namespace sw
{
    // 개발 기능 DLL 이 올라올 때 키트의 확장점에 개발 티켓 키와 가벼운 해시 값을 건다. DLL 이 내려가면 등록자 소멸이 칸을 비운다. 배포는 이 DLL 이 없어 칸이 비고, 개발 설정은 키트가 기동 오류로 거절한다.
    // shortcut: 키트가 기동 때 읽어 간 키는 사본이라 이 DLL 만 따로 리로드해도 뜬 서버의 키는 안 바뀐다, 서버 재기동으로만 바뀐다.
    SW_REGISTER_DEV_ONLINE_EXTENSION( AccountDevExtension, AccountDevExtensionInternal::kDevExtension );
} // namespace sw
