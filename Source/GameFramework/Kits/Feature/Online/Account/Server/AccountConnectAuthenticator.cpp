#include "pch.h"

#include "GameFramework/Kits/Feature/Online/Account/Server/AccountConnectAuthenticator.h"

#include "Core/Memory/Memory.h"

#include "GameFramework/Kits/Feature/Online/Account/Server/LoginTicketAuthority.h"
#include "GameFramework/Kits/Feature/Online/OnlineCore/Server/IConnectAdmission.h"

namespace sw
{
    AccountConnectAuthenticator::AccountConnectAuthenticator( const LoginTicketAuthority* pAuthority, const hashed_string& serverID, span<const IConnectAdmission* const> listAdmission )
        : _serverID{ serverID }
        , _pAuthority{ pAuthority }
        , _listAdmission( listAdmission.begin(), listAdmission.end() )
        , _nowCount{ 0 }
    {
    }

    bool AccountConnectAuthenticator::findSessionSecret( const uint8* pToken, int32 tokenSize, NetSessionSecret& outSecret, uint64& outPrincipalID )
    {
        NetGameTicketClaim claim;
        if ( _pAuthority == nullptr || _pAuthority->verifyTicket( pToken, tokenSize, _serverID, UnixMilliseconds{ _nowCount.load( std::memory_order_relaxed ) }, claim ) == false )
            return false;
        for ( const IConnectAdmission* pAdmission : _listAdmission )
        {
            if ( pAdmission->isAccepted( claim._accountID ) == false )
                return false; // 티켓은 맞지만 이 서버가 받지 않는 계정이다(매칭 배정 밖 · 점검 중)
        }
        static_assert( sizeof( outSecret._arrByte ) == NetGameTicket::kSecretSize );
        Memory::copy( outSecret._arrByte, claim._secret.reveal(), NetGameTicket::kSecretSize ); // claim 의 사본은 claim 이 사라질 때 지워진다
        outPrincipalID = claim._accountID;
        return true;
    }
} // namespace sw
