#include "pch.h"

#include "Dev/Tools/Client/Render/RenderTargetRegistrySubsystem.h"

#include "Core/Algorithm/VectorUtil.h"

#include "Engine/Base/Subsystem/EngineSubsystemRegistration.h"

namespace sw
{
    void RenderTargetRegistrySubsystem::publish( vector<RenderTargetInfo> listTarget )
    {
        {
            scoped_lock<mutex> lock{ _mutex };
            _listTarget = std::move( listTarget );
        }
        // 잠금을 푼 뒤에 세대를 증가시킨다. 읽는 쪽은 세대를 보고 목록을 다시 가져갈지 정한다.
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
    }

    bool RenderTargetRegistrySubsystem::isPublished( RHITextureHandle texture ) const
    {
        scoped_lock<mutex> lock{ _mutex };
        return VectorUtil::containsBy<&RenderTargetInfo::_texture>( _listTarget, texture );
    }

    uint32 RenderTargetRegistrySubsystem::requestReadback( RHITextureHandle texture, uint32 mip )
    {
        scoped_lock<mutex> lock{ _readbackMutex };
        ++_lastRequestSerial;
        _pendingReadbackTexture = texture;
        _pendingReadbackMip     = mip;
        _pendingReadbackSerial  = _lastRequestSerial;
        _bReadbackRecorded      = SW_FALSE;
        return _lastRequestSerial;
    }

    void RenderTargetRegistrySubsystem::setExtractedTarget( string_view name )
    {
        scoped_lock<mutex> lock{ _readbackMutex };
        _extractedTarget     = hashed_string( name );
        _extractedFrameCount = kExtractedTargetFrames;
    }

    hashed_string RenderTargetRegistrySubsystem::beginFrame()
    {
        scoped_lock<mutex> lock{ _readbackMutex };
        _bReadbackRecorded = SW_TRUE;
        if ( _extractedFrameCount == 0 )
            return {};
        --_extractedFrameCount;
        return _extractedTarget;
    }

    bool RenderTargetRegistrySubsystem::takeReadbackRequest( RHITextureHandle& outTexture, uint32& outMip, uint32& outSerial )
    {
        scoped_lock<mutex> lock{ _readbackMutex };
        if ( _pendingReadbackSerial == 0 || _bReadbackRecorded == SW_FALSE )
            return false;
        outTexture              = _pendingReadbackTexture;
        outMip                  = _pendingReadbackMip;
        outSerial               = _pendingReadbackSerial;
        _pendingReadbackTexture = nullptr;
        _pendingReadbackSerial  = 0;
        return true;
    }

    void RenderTargetRegistrySubsystem::publishReadback( RenderTargetReadback readback )
    {
        const uint32 serial = readback._serial;
        {
            scoped_lock<mutex> lock{ _readbackMutex };
            _readback = std::move( readback );
        }
        _readbackSerial.store( serial, std::memory_order_release );
    }

    bool RenderTargetRegistrySubsystem::copyReadback( RenderTargetReadback& outReadback ) const
    {
        scoped_lock<mutex> lock{ _readbackMutex };
        if ( _readback._serial == 0 )
            return false;
        outReadback = _readback;
        return true;
    }

    SW_ENGINE_SUBSYSTEM( RenderTargetRegistrySubsystem, Shared, engine::kDefaultSubsystemFactory );
} // namespace sw
