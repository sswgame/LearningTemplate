#include "pch.h"

#include "Game/Framework/Kits/Feature/Online/Account/Runtime/IPlatformLoginClient.h"

#include "Core/Process/Process.h"

namespace sw
{
    FakePlatformLoginClient::FakePlatformLoginClient()
        : _listPreset{}
        , _listPending{}
        , _resultBuffer{}
        , _requestIDAllocator{}
    {
    }

    void FakePlatformLoginClient::setTicket( string_view provider, string_view ticketText )
    {
        for ( Preset& preset : _listPreset )
        {
            if ( preset._provider == provider )
            {
                preset._ticketText = string( ticketText );
                return;
            }
        }
        _listPreset.push_back( Preset{ string( provider ), string( ticketText ) } );
    }

    uint64 FakePlatformLoginClient::beginLogin( string_view provider, const LoginNonce& serverNonce, MonotonicMilliseconds now )
    {
        (void)serverNonce; // 정해 둔 티켓을 그대로 돌려준다(`setTicket`)
        (void)now;
        PlatformLoginClientResult& result = _listPending.emplace_back();
        result._requestID                 = _requestIDAllocator.allocate();
        result._provider                  = string( provider );
        return result._requestID;
    }

    void FakePlatformLoginClient::update( MonotonicMilliseconds now )
    {
        (void)now;
        for ( PlatformLoginClientResult& result : _listPending )
        {
            const Preset* pPreset = nullptr;
            for ( const Preset& preset : _listPreset )
            {
                if ( preset._provider == result._provider )
                    pPreset = &preset;
            }
            if ( pPreset == nullptr )
            {
                result._failureText = "no ticket for this provider";
            }
            else
            {
                result._ticket.assign( pPreset->_ticketText.data(), pPreset->_ticketText.size() );
                result._bSucceeded = SW_TRUE;
            }
            _resultBuffer.push( std::move( result ) );
        }
        _listPending.clear();
    }

    int32 FakePlatformLoginClient::pollResults( vector<PlatformLoginClientResult>& outListResult )
    {
        const int32 count = static_cast<int32>( _resultBuffer.getCount() );
        _resultBuffer.moveAllTo( outListResult );
        return count;
    }
} // namespace sw

namespace sw
{
    bool SystemExternalBrowser::openURL( string_view url )
    {
        if ( Process::launchURL( url ) == false ) // http(s) 가 아닌 주소는 `launchURL` 입구가 거절한다
        {
            SW_LOG_ERROR_ID( "SystemExternalBrowser.FailedLaunchSystemBrowser", "Failed to launch the system browser" );
            return false;
        }
        return true;
    }
} // namespace sw
