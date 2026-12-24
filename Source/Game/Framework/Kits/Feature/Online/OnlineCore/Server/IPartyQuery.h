/**
 * @file IPartyQuery.h
 * @brief 계정의 파티를 묻는 인터페이스입니다. 매칭 키트가 구현해 서버 조립 문맥에 내놓고, 서버 디렉터리 키트가 채널 이동의 파티 따라가기에 씁니다.
 */
#pragma once
#include "Core/Base/TypeAliases.h"
#include "Core/Container/vector.h"
#include "Core/Delegate/Delegate.h"

#include "Game/Framework/Runtime/Online/Identity/AccountIdentity.h"
#include "Game/Framework/Runtime/Online/Service/OnlineServerKitName.h"

namespace sw
{
    /** @brief 파티 조회의 답입니다. 파티가 없으면 `_leaderID` 가 0 이고, 읽지 못하면 `_bFailed` 입니다. */
    struct PartyQueryAnswer
    {
        vector<AccountID> _listMemberID{};
        AccountID         _leaderID{ 0 };
        uint8             _bFailed{ SW_FALSE };
    };
} // namespace sw

namespace sw
{
    SW_DECLARE_DELEGATE( PartyQueryDelegate, void( uint64, const PartyQueryAnswer& ) );

    /**
     * @class IPartyQuery
     * @brief 파티 조회입니다. 답은 서비스 스레드에서 옵니다.
     */
    class IPartyQuery
    {
    public:
        static constexpr const utf8* kProviderKit = OnlineServerKitName::kMatchmaking; ///< 이 인터페이스를 내는 키트다

        IPartyQuery()          = default;
        virtual ~IPartyQuery() = default;

        IPartyQuery( const IPartyQuery& )            = delete;
        IPartyQuery& operator=( const IPartyQuery& ) = delete;

        virtual void requestParty( AccountID accountID, uint64 tag, const PartyQueryDelegate& onFound ) = 0;
    };
} // namespace sw
