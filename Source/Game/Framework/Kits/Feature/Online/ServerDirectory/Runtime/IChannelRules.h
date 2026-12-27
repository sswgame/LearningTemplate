/**
 * @file IChannelRules.h
 * @brief 전용 게임 서버가 채널 규칙을 묻는 창구입니다. 게임 모듈이 include 하므로 공유 키트(Runtime)에 둡니다 — 구현은 서버 디렉터리 키트입니다.
 * @details 게임 서버 코드는 `IServerKitLocator`(`Engine/Base/Module`)로 이 인터페이스를 찾는다(`ServerKitDependencies<…, ServerKitOptional<IChannelRules>>`). 디렉터리 키트가 선 전용 서버에만 있다.
 *          메이플스토리의 PK 채널처럼 채널마다 규칙이 다르고 판정은 서버가 한다.
 */
#pragma once
#include "Core/Base/TypeAliases.h"

#include "Game/Framework/Runtime/Online/Identity/AccountIdentity.h"
#include "Game/Framework/Runtime/Online/Service/OnlineServerKitName.h"

namespace sw
{
    /**
     * @class IChannelRules
     * @brief 채널 규칙 조회 인터페이스입니다. 서비스 스레드(서버 루프)에서 부릅니다.
     */
    class IChannelRules
    {
    public:
        static constexpr const utf8* kProviderKit = OnlineServerKitName::kServerDirectory; ///< 이 인터페이스를 내는 키트다

        IChannelRules()          = default;
        virtual ~IChannelRules() = default;

        IChannelRules( const IChannelRules& )            = delete;
        IChannelRules& operator=( const IChannelRules& ) = delete;

        /** @brief @p attackerID 가 @p victimID 에게 피해를 줄 수 있으면 true 입니다. 채널을 켠 서버에서는 둘이 같은 PK 채널에 앉아 있어야 합니다. */
        virtual bool isPlayerKillAllowed( AccountID attackerID, AccountID victimID ) const = 0;
    };
} // namespace sw
