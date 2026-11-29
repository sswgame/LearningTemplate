#include "pch.h"

#include "Engine/Graphics/RHI/RHITextureSlot.h"

#include "Engine/Graphics/RHI/IRHIDevice.h"
#include "Engine/Graphics/RHI/IRHIResourceFactory.h"
#include "Engine/Graphics/RHI/RHITextureDesc.h"

namespace sw
{
    RHITextureEnsureResult RHITextureSlot::ensure( IRHIDevice& device, const RHITextureDesc& desc, const utf8* pDebugName )
    {
        const bool bWantsSRV  = desc._bIsShaderResource != 0;
        const bool bWantsUAV  = desc._bIsUnorderedAccess != 0;
        const bool bSameViews = ( _srv != kInvalidDescriptorIndex ) == bWantsSRV && ( _uav != kInvalidDescriptorIndex ) == bWantsUAV;
        if ( isValid() && bSameViews && _format == desc._format && _width == desc._width && _height == desc._height )
            return RHITextureEnsureResult::Kept;
        release( &device );
        IRHIResourceFactory& factory = *device.getResourceFactory();
        _texture                     = factory.createTexture2D( RHIResourceCreateKey{}, desc );
        if ( _texture == nullptr )
            return RHITextureEnsureResult::Failed;
        factory.setTextureDebugName( _texture, pDebugName );
        if ( bWantsSRV )
            _srv = factory.registerBindlessTexture( _texture );
        if ( bWantsUAV )
            _uav = factory.registerBindlessTextureUAV( _texture );
        if ( ( bWantsSRV && _srv == kInvalidDescriptorIndex ) || ( bWantsUAV && _uav == kInvalidDescriptorIndex ) )
        {
            release( &device );
            return RHITextureEnsureResult::Failed;
        }
        _format = desc._format;
        _width  = desc._width;
        _height = desc._height;
        return RHITextureEnsureResult::Created;
    }

    void RHITextureSlot::swap( RHITextureSlot& other ) noexcept
    {
        std::swap( _texture, other._texture );
        std::swap( _srv, other._srv );
        std::swap( _uav, other._uav );
        std::swap( _format, other._format );
        std::swap( _width, other._width );
        std::swap( _height, other._height );
    }

    void RHITextureSlot::release( IRHIDevice* pDevice )
    {
        if ( pDevice != nullptr )
        {
            if ( _srv != kInvalidDescriptorIndex )
                pDevice->getResourceFactory()->unregisterBindlessTexture( _srv );
            if ( _uav != kInvalidDescriptorIndex )
                pDevice->getResourceFactory()->unregisterBindlessUAV( _uav );
            if ( _texture != nullptr )
                pDevice->releaseHandle( _texture );
        }
        *this = RHITextureSlot{};
    }
} // namespace sw
