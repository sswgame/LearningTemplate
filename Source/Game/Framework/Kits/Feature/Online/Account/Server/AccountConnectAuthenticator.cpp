#include "pch.h"

#include "Game/Framework/Kits/Feature/Online/Account/Server/AccountConnectAuthenticator.h"

#include "Core/Memory/Memory.h"

#include "Game/Framework/Kits/Feature/Online/Account/Server/LoginTicketAuthority.h"
#include "Game/Framework/Kits/Feature/Online/OnlineCore/Server/IConnectAdmission.h"

namespace sw
{
    AccountConnectAuthenticator::AccountConnectAuthenticator( const LoginTicketAuthority* pAuthority, const hashed_string& serverID, span<const IConnectAdmission* const> listAdmission )
        : _serverID{ serverID }
        , _pAuthority{ pAuthority }
        , _listAdmission( listAdmission.begin(), listAdmission.end() )
        , _now{}
    {
    }

    NetAuthenticationResult AccountConnectAuthenticator::authenticate( const uint8* pToken, int32 tokenSize, NetSessionSecret& outSecret, uint64& outPrincipalID )
    {
        LoginTicketAuthority::GameClaim claim;
        if ( _pAuthority == nullptr || _pAuthority->verifyTicket( pToken, tokenSize, _serverID, _now.load( std::memory_order_relaxed ), claim ) == false )
            return NetAuthenticationResult::Rejected;
        NetAuthenticationResult result = NetAuthenticationResult::Accepted;
        for ( const IConnectAdmission* pAdmission : _listAdmission )
        {
            const NetAuthenticationResult admission = pAdmission->evaluateAdmission( claim._accountID );
            if ( admission == NetAuthenticationResult::Rejected )
                return admission; // 티켓은 맞지만 이 서버가 받지 않는 계정이다(매칭 배정 밖 · 점검 중)
            if ( admission == NetAuthenticationResult::Pending )
                result = admission;
        }
        static_assert( sizeof( outSecret._arrByte ) == NetGameTicket::kSecretSize );
        Memory::copy( outSecret._arrByte, claim._secret.reveal(), NetGameTicket::kSecretSize ); // claim 의 사본은 claim 이 사라질 때 지워진다
        if ( result == NetAuthenticationResult::Accepted )
            outPrincipalID = claim._accountID;
        return result;
    }
} // namespace sw
