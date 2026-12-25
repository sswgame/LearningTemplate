/**
 * @file IStaffDirectory.h
 * @brief 계정이 GM 등급을 가졌는지 읽는 인터페이스입니다. GM 키트가 구현하고, 채널 운영자 조치가 GM 을 대상으로 하지 못하게 봅니다.
 */
#pragma once
#include "Core/Base/TypeAliases.h"

#include "Game/Framework/Runtime/Online/Identity/AccountIdentity.h"
#include "Game/Framework/Runtime/Online/Service/OnlineServerKitName.h"
#include "Game/Framework/Runtime/Online/Store/Server/ServiceStore.h"

namespace sw
{
    /**
     * @class IStaffDirectory
     * @brief GM 등급 확인입니다. 저장소 스레드에서 부릅니다(상태가 없어야 한다).
     */
    class IStaffDirectory
    {
    public:
        static constexpr const utf8* kProviderKit = OnlineServerKitName::kAdmin; ///< 이 인터페이스를 내는 키트다

        IStaffDirectory()          = default;
        virtual ~IStaffDirectory() = default;

        IStaffDirectory( const IStaffDirectory& )            = delete;
        IStaffDirectory& operator=( const IStaffDirectory& ) = delete;

        [[nodiscard]] virtual ServiceStoreResult readIsStaff( IServiceStoreConnection& connection, AccountID accountID, bool& outbStaff ) const = 0;
    };
} // namespace sw
