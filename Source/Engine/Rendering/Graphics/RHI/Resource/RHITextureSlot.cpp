#include "pch.h"

#include "Engine/Rendering/Graphics/RHI/Resource/RHITextureSlot.h"

#include "Engine/Rendering/Graphics/RHI/IRHIDevice.h"
#include "Engine/Rendering/Graphics/RHI/Resource/RHITextureDesc.h"

namespace sw
{
    RHITextureEnsureResult RHITextureSlot::ensure( IRHIDevice& device, const RHITextureDesc& desc, const utf8* pDebugName )
    {
        const bool bWantsSRV = desc._bIsShaderResource != 0;
        const bool bWantsUAV = desc._bIsUnorderedAccess != 0;
        if ( isValid() && _desc == desc )
            return RHITextureEnsureResult::Kept;
        release( &device );
        _texture = device.createTexture( RHIResourceCreateKey{}, desc );
        if ( _texture == nullptr )
            return RHITextureEnsureResult::Failed;
        device.setTextureDebugName( _texture, pDebugName );
        if ( bWantsSRV )
            _srv = device.registerBindlessTexture( _texture );
        if ( bWantsUAV )
            _uav = device.registerBindlessTextureUAV( _texture );
        const bool bSRVMissing = bWantsSRV && _srv == kInvalidDescriptorIndex;
        const bool bUAVMissing = bWantsUAV && _uav == kInvalidDescriptorIndex;
        if ( bSRVMissing || bUAVMissing )
        {
            release( &device );
            return RHITextureEnsureResult::Failed;
        }
        _desc = desc;
        return RHITextureEnsureResult::Created;
    }

    void RHITextureSlot::swap( RHITextureSlot& other ) noexcept
    {
        std::swap( _texture, other._texture );
        std::swap( _srv, other._srv );
        std::swap( _uav, other._uav );
        std::swap( _desc, other._desc );
    }

    void RHITextureSlot::release( IRHIDevice* pDevice )
    {
        if ( pDevice != nullptr )
        {
            if ( _srv != kInvalidDescriptorIndex )
                pDevice->unregisterBindlessTexture( _srv );
            if ( _uav != kInvalidDescriptorIndex )
                pDevice->unregisterBindlessUAV( _uav );
            if ( _texture != nullptr )
                pDevice->releaseHandle( _texture );
        }
        *this = RHITextureSlot{};
    }
} // namespace sw
