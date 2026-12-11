#include "pch.h"

#include "Engine/Graphics/RHI/Diagnostics/IBindlessIndexValidator.h"

#include "Core/Concurrency/mutex.h"
#include "Core/Container/unordered_map.h"

#include "Engine/Graphics/RHI/IRHIDevice.h"

namespace sw
{
    bool BindlessIndexValidatorBase::validateIndex( const IRHIDevice& device, RHIBindlessIndexSpace space, RHIDescriptorIndex index, const hashed_string& passName, const hashed_string& fieldName,
                                                    uint32 element )
    {
        (void)device;
        (void)space;
        (void)index;
        (void)passName;
        (void)fieldName;
        (void)element;
        return true;
    }

    void BindlessIndexValidatorBase::recordAbsent( const hashed_string& passName, const hashed_string& fieldName, uint32 element )
    {
        (void)passName;
        (void)fieldName;
        (void)element;
    }

    bool BindlessIndexValidatorBase::validateStride( const IRHIDevice& device, const hashed_string& passName, const hashed_string& fieldName, uint32 shaderStride, RHIBufferSRVIndex buffer )
    {
        (void)device;
        (void)passName;
        (void)fieldName;
        (void)shaderStride;
        (void)buffer;
        return true;
    }

    IBindlessIndexValidator* BindlessIndexCheckSite::findValidator() const
    {
        return _pDevice != nullptr ? _pDevice->findBindlessIndexValidator() : nullptr;
    }

    bool BindlessIndexCheckSite::isEnabled() const
    {
        const IBindlessIndexValidator* const pValidator = findValidator();
        return pValidator != nullptr && pValidator->isEnabled();
    }

    bool BindlessIndexCheckSite::validate( RHITextureSRVIndex index, const hashed_string& fieldName, uint32 element ) const
    {
        IBindlessIndexValidator* const pValidator = findValidator();
        return pValidator == nullptr || pValidator->validateIndex( *_pDevice, RHIBindlessIndexSpace::Texture, index, _passName, fieldName, element );
    }

    bool BindlessIndexCheckSite::validate( RHIBufferSRVIndex index, const hashed_string& fieldName, uint32 element ) const
    {
        IBindlessIndexValidator* const pValidator = findValidator();
        return pValidator == nullptr || pValidator->validateIndex( *_pDevice, RHIBindlessIndexSpace::Buffer, index, _passName, fieldName, element );
    }

    bool BindlessIndexCheckSite::validateStride( const hashed_string& fieldName, uint32 shaderStride, RHIBufferSRVIndex buffer ) const
    {
        IBindlessIndexValidator* const pValidator = findValidator();
        return pValidator == nullptr || pValidator->validateStride( *_pDevice, _passName, fieldName, shaderStride, buffer );
    }

    struct RHIBufferStrideTable::State
    {
        mutable shared_mutex                                _mutex;
        unordered_map<RHIBufferSRVIndex, uint32> _mapStride SW_GUARDED_BY( _mutex ); ///< 구조 버퍼 SRV → 원소 바이트 수
    };

    RHIBufferStrideTable::RHIBufferStrideTable()
        : _pState{ make_unique<State>() }
    {
    }

    RHIBufferStrideTable::~RHIBufferStrideTable() = default;

    void RHIBufferStrideTable::recordInternal( RHIBufferSRVIndex buffer, uint32 stride )
    {
        ScopedLock<shared_mutex> lock{ _pState->_mutex };
        _pState->_mapStride[buffer] = stride;
    }

    void RHIBufferStrideTable::removeInternal( RHIBufferSRVIndex buffer )
    {
        ScopedLock<shared_mutex> lock{ _pState->_mutex };
        _pState->_mapStride.erase( buffer );
    }

    uint32 RHIBufferStrideTable::find( RHIBufferSRVIndex buffer ) const
    {
        uint32 stride = 0;
        if constexpr ( kRecordsBufferStride )
        {
            ScopedSharedLock<shared_mutex> lock{ _pState->_mutex };
            const auto                     it = _pState->_mapStride.find( buffer );
            stride                            = it != _pState->_mapStride.end() ? it->second : 0u;
        }
        return stride;
    }
} // namespace sw
