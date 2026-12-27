#include "pch.h"

#include "Unit/Game/Framework/Kits/Feature/Online/Account/Server/FakePlatformLoginProvider.h"

namespace sw
{
    namespace
    {
        struct FakePlatformLoginProviderInternal
        {
            static constexpr utf8 kSubjectPrefix[] = "subject:";
        };
    } // namespace
} // namespace sw

namespace sw::test
{
    FakePlatformLoginProvider::FakePlatformLoginProvider( string_view name )
        : _pendingList{}
        , _verificationBuffer{}
        , _pendingRevocations{}
        , _revokedSecrets{}
        , _name{ name }
        , _linkSecret{}
        , _verificationIDAllocator{}
        , _revocationIDAllocator{}
        , _submittedCount{ 0 }
        , _bRevocationEnabled{ SW_FALSE }
        , _bRevocationUnavailable{ SW_FALSE }
        , _bRequireServerNonce{ SW_FALSE }
    {
    }

    bool FakePlatformLoginProvider::tryGetServerNonce( const SecretBytes& ticketBytes, string& outNonce ) const
    {
        if ( _bRequireServerNonce == SW_FALSE )
            return false;
        const string_view text = ticketBytes.revealText();
        const size_t      bar  = text.find( '|' );
        outNonce               = bar == string_view::npos ? string{} : string( text.substr( bar + 1 ) );
        return true;
    }

    uint64 FakePlatformLoginProvider::submitVerification( const SecretBytes& ticketBytes, UnixMilliseconds now )
    {
        (void)now;
        PendingTicket&    pending = _pendingList.emplace_back();
        const string_view text    = ticketBytes.revealText();
        pending._text             = string( text.substr( 0, text.find( '|' ) ) ); // nonce 는 로그인 서비스가 이미 소비했다
        pending._verificationID   = _verificationIDAllocator.allocate();
        ++_submittedCount;
        return pending._verificationID;
    }

    int32 FakePlatformLoginProvider::pollVerifications( vector<PlatformLoginVerification>& outVerifications )
    {
        return static_cast<int32>( _verificationBuffer.takeAll( outVerifications ) );
    }

    void FakePlatformLoginProvider::update( UnixMilliseconds now )
    {
        (void)now;
        const string_view prefix{ FakePlatformLoginProviderInternal::kSubjectPrefix };
        for ( const PendingTicket& pending : _pendingList )
        {
            _verificationBuffer.push( PlatformLoginVerification{} );
            PlatformLoginVerification& verification = _verificationBuffer.getLast();
            verification._verificationID            = pending._verificationID;
            const string_view text{ pending._text };
            if ( text == "down" )
            {
                verification._bUnavailable = SW_TRUE;
                continue;
            }
            if ( text.size() <= prefix.size() || text.substr( 0, prefix.size() ) != prefix )
            {
                verification._bRejected = SW_TRUE;
                continue;
            }
            const string_view rest  = text.substr( prefix.size() );
            const size_t      colon = rest.find( ':' );
            verification._subject   = string( rest.substr( 0, colon ) );
            if ( colon != string_view::npos )
                verification._displayName = string( rest.substr( colon + 1 ) );
            if ( verification._subject.empty() )
                verification._bRejected = SW_TRUE;
            else if ( _bRevocationEnabled == SW_TRUE )
                verification._linkSecret = SecretText( _linkSecret );
        }
        _pendingList.clear();
    }

    uint64 FakePlatformLoginProvider::submitRevocation( string_view linkSecret, UnixMilliseconds now )
    {
        (void)now;
        PendingRevocation& pending = _pendingRevocations.emplace_back();
        pending._secret            = string( linkSecret );
        pending._revocationID      = _revocationIDAllocator.allocate();
        return pending._revocationID;
    }

    int32 FakePlatformLoginProvider::pollRevocations( vector<PlatformLoginRevocation>& outRevocations )
    {
        const int32 count = static_cast<int32>( _pendingRevocations.size() );
        for ( const PendingRevocation& pending : _pendingRevocations )
        {
            PlatformLoginRevocation& done = outRevocations.emplace_back();
            done._revocationID            = pending._revocationID;
            done._bUnavailable            = _bRevocationUnavailable;
            if ( _bRevocationUnavailable == SW_FALSE )
                _revokedSecrets.push_back( pending._secret );
        }
        _pendingRevocations.clear();
        return count;
    }
} // namespace sw::test
