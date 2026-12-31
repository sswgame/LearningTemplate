#include "pch.h"

#include "Dev/Tools/Client/Render/RenderTargetRegistrySubsystem.h"

#include "Core/Algorithm/VectorUtil.h"

#include "Engine/Base/Subsystem/EngineSubsystemRegistration.h"

namespace sw
{
    void RenderTargetRegistrySubsystem::WatchedName::watch( string_view name )
    {
        _name       = hashed_string( name );
        _frameCount = kExtractedTargetFrames;
    }

    hashed_string RenderTargetRegistrySubsystem::WatchedName::consumeFrame()
    {
        if ( _frameCount == 0 )
            return {};
        --_frameCount;
        return _name;
    }

    string RenderTargetRegistrySubsystem::CaptureName::makeText() const
    {
        string text{ _attachment };
        text += kCaptureSeparator;
        text += _pass;
        return text;
    }

    RenderTargetRegistrySubsystem::CaptureName RenderTargetRegistrySubsystem::CaptureName::parse( string_view name )
    {
        const size_t separator = name.find( kCaptureSeparator );
        if ( separator == string_view::npos )
            return CaptureName{ name, {} };
        return CaptureName{ name.substr( 0, separator ), name.substr( separator + 1 ) };
    }

    void RenderTargetRegistrySubsystem::publish( vector<RenderTargetInfo> listTarget, vector<string> listPass )
    {
        {
            scoped_lock<mutex> lock{ _mutex };
            _listTarget = std::move( listTarget );
            _listPass   = std::move( listPass );
        }
        // 잠금을 푼 뒤에 세대를 증가시킨다. 읽는 쪽은 세대를 보고 목록을 다시 가져갈지 정한다.
        _generation.fetch_add( 1, std::memory_order_release );
    }

    void RenderTargetRegistrySubsystem::publishCaptures( vector<RenderTargetInfo> listCapture )
    {
        {
            scoped_lock<mutex> lock{ _mutex };
            _listCapture = std::move( listCapture );
        }
        _generation.fetch_add( 1, std::memory_order_release );
    }

    void RenderTargetRegistrySubsystem::clear()
    {
        {
            scoped_lock<mutex> lock{ _mutex };
            _listTarget.clear();
        }
        _generation.fetch_add( 1, std::memory_order_release );
    }

    void RenderTargetRegistrySubsystem::snapshot( vector<RenderTargetInfo>& outList ) const
    {
        scoped_lock<mutex> lock{ _mutex };
        outList = _listTarget;
        outList.insert( outList.end(), _listCapture.begin(), _listCapture.end() );
    }

    void RenderTargetRegistrySubsystem::snapshotPasses( vector<string>& outList ) const
    {
        scoped_lock<mutex> lock{ _mutex };
        outList = _listPass;
    }

    bool RenderTargetRegistrySubsystem::isPublished( RHITextureHandle texture ) const
    {
        scoped_lock<mutex> lock{ _mutex };
        return VectorUtil::containsBy<&RenderTargetInfo::_texture>( _listTarget, texture ) || VectorUtil::containsBy<&RenderTargetInfo::_texture>( _listCapture, texture );
    }

    uint32 RenderTargetRegistrySubsystem::requestReadback( RHITextureHandle texture, uint32 mip )
    {
        scoped_lock<mutex> lock{ _requestMutex };
        ++_lastRequestSerial;
        ReadbackRequest& request = _listRequest.emplace_back();
        request._texture         = texture;
        request._mip             = mip;
        request._serial          = _lastRequestSerial;
        return _lastRequestSerial;
    }

    void RenderTargetRegistrySubsystem::setExtractedTarget( string_view name )
    {
        scoped_lock<mutex> lock{ _requestMutex };
        _extractedTarget.watch( name );
    }

    void RenderTargetRegistrySubsystem::setCapturedPass( string_view name )
    {
        scoped_lock<mutex> lock{ _requestMutex };
        _capturedPass.watch( name );
    }

    string RenderTargetRegistrySubsystem::getCapturedPass() const
    {
        scoped_lock<mutex> lock{ _requestMutex };
        return _capturedPass._frameCount > 0 ? string{ _capturedPass._name.view() } : string{};
    }

    RenderTargetRegistrySubsystem::FrameRequest RenderTargetRegistrySubsystem::beginFrame()
    {
        scoped_lock<mutex> lock{ _requestMutex };
        for ( ReadbackRequest& request : _listRequest )
        {
            request._bRecorded = SW_TRUE;
        }
        for ( ReadbackResult& result : _listResult )
        {
            --result._frameCount;
        }
        VectorUtil::removeIf( _listResult, []( const ReadbackResult& result )
        { return result._frameCount == 0; } );
        return FrameRequest{ _extractedTarget.consumeFrame(), _capturedPass.consumeFrame() };
    }

    bool RenderTargetRegistrySubsystem::takeReadbackRequest( RHITextureHandle& outTexture, uint32& outMip, uint32& outSerial )
    {
        scoped_lock<mutex>     lock{ _requestMutex };
        ReadbackRequest* const pRequest = VectorUtil::findIf( _listRequest, []( const ReadbackRequest& request )
        { return request._bRecorded == SW_TRUE && request._bTaken == SW_FALSE; } );
        if ( pRequest == nullptr )
            return false;
        pRequest->_bTaken = SW_TRUE;
        outTexture        = pRequest->_texture;
        outMip            = pRequest->_mip;
        outSerial         = pRequest->_serial;
        return true;
    }

    void RenderTargetRegistrySubsystem::publishReadback( RenderTargetReadback readback )
    {
        scoped_lock<mutex> lock{ _requestMutex };
        const uint32       serial = readback._serial;
        VectorUtil::removeIf( _listRequest, [serial]( const ReadbackRequest& request )
        { return request._serial == serial; } );
        _listResult.push_back( ReadbackResult{ std::move( readback ), kExtractedTargetFrames } );
    }

    AsyncLoadState RenderTargetRegistrySubsystem::takeReadback( uint32 serial, RenderTargetReadback& outReadback )
    {
        scoped_lock<mutex> lock{ _requestMutex };
        if ( VectorUtil::containsBy<&ReadbackRequest::_serial>( _listRequest, serial ) )
            return AsyncLoadState::Pending;
        const auto isMine = [serial]( const ReadbackResult& result )
        { return result._readback._serial == serial; };
        ReadbackResult* const pResult = VectorUtil::findIf( _listResult, isMine );
        if ( pResult == nullptr )
            return AsyncLoadState::Failed;
        outReadback = std::move( pResult->_readback );
        VectorUtil::removeIf( _listResult, isMine );
        return AsyncLoadState::Ready;
    }

    SW_ENGINE_SUBSYSTEM( RenderTargetRegistrySubsystem, Shared, engine::kDefaultSubsystemFactory );
} // namespace sw
