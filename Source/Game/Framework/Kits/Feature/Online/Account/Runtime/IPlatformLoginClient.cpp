#include "pch.h"

#include "Game/Framework/Kits/Feature/Online/Account/Runtime/IPlatformLoginClient.h"

#include "Core/Algorithm/VectorUtil.h"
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
        Preset* pPreset = VectorUtil::findBy<&Preset::_provider>( _listPreset, provider );
        if ( pPreset != nullptr )
            pPreset->_ticketText = string( ticketText );
        else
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
            const Preset* pPreset = VectorUtil::findBy<&Preset::_provider>( _listPreset, result._provider );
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
        return static_cast<int32>( _resultBuffer.moveAllTo( outListResult ) );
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
