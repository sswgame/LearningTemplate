#include "pch.h"

#include "Dev/Engine/Rendering/Graphics/RHI/BindlessIndexValidationLayer.h"

#include "Core/Concurrency/mutex.h"
#include "Core/Container/unordered_set.h"
#include "Core/Hash/Hash.h"
#include "Core/Log/Logger.h"

#include "Engine/Rendering/Graphics/Diagnostics/RenderDiagnostics.h"
#include "Engine/Rendering/Graphics/RHI/IRHIDevice.h"

#include "Foundation/Reflection/EnumNameCache.h"

namespace sw
{
    namespace
    {
        /**
         * @brief 보고한 위치의 키입니다 — 패스 · 필드 이름의 비교 인덱스(`hashed_string` 이 같은 이름을 가리는 값)와 원소 번호를 그대로 둡니다.
         * @details 해시 하나로 접으면 서로 다른 위치가 충돌했을 때 두 번째 위치의 오류가 조용히 사라진다. 해시는 버킷만 고르고 같은 위치인지는 세 값이 가린다.
         */
        struct BindlessSiteKey
        {
            uint32 _passIndex{ 0 };
            uint32 _fieldIndex{ 0 };
            uint32 _element{ 0 };

            [[nodiscard]] uint64 computeHash() const { return Hash::compute<HashAlgorithm::Local>( _passIndex, _fieldIndex, _element ); }
            [[nodiscard]] bool   operator==( const BindlessSiteKey& other ) const { return _passIndex == other._passIndex && _fieldIndex == other._fieldIndex && _element == other._element; }
        };

        struct BindlessIndexValidationLayerInternal
        {
            static BindlessSiteKey makeSiteKey( const hashed_string& passName, const hashed_string& fieldName, uint32 element )
            {
                return BindlessSiteKey{ passName.getIndex(), fieldName.getIndex(), element };
            }
            static const utf8*        getPassLabel( const hashed_string& passName ) { return passName.empty() ? "<no pass>" : passName.c_str(); }
            static const utf8*        getFieldLabel( const hashed_string& fieldName ) { return fieldName.empty() ? "<unnamed>" : fieldName.c_str(); }
            static BindlessIndexCheck getLevel() { return RenderDiagnostics::get()._bindlessIndexCheck; }
        };
    } // namespace

    struct BindlessIndexValidationLayer::State
    {
        mutable mutex                                      _mutex;
        unordered_set<BindlessSiteKey> _uniqueReportedSite SW_GUARDED_BY( _mutex );
        unordered_set<BindlessSiteKey> _uniqueAbsentSite   SW_GUARDED_BY( _mutex );
        unordered_set<BindlessSiteKey> _uniqueStrideSite   SW_GUARDED_BY( _mutex );
    };

    BindlessIndexValidationLayer::BindlessIndexValidationLayer( IBindlessIndexValidator& inner )
        : _pInner{ &inner }
        , _pState{ make_unique<State>() }
    {
    }

    BindlessIndexValidationLayer::~BindlessIndexValidationLayer() = default;

    bool BindlessIndexValidationLayer::isEnabled() const
    {
        return BindlessIndexValidationLayerInternal::getLevel() >= BindlessIndexCheck::DeadIndex || _pInner->isEnabled();
    }

    bool BindlessIndexValidationLayer::validateIndex( const IRHIDevice& device, RHIViewableType space, RHIDescriptorIndex index, const hashed_string& passName, const hashed_string& fieldName,
                                                      uint32 element )
    {
        using Internal         = BindlessIndexValidationLayerInternal;
        const bool bInnerValid = _pInner->validateIndex( device, space, index, passName, fieldName, element );
        if ( Internal::getLevel() < BindlessIndexCheck::DeadIndex )
            return bInnerValid;
        if ( index == kInvalidDescriptorIndex )
        {
            recordAbsent( passName, fieldName, element );
            return bInnerValid;
        }
        if ( device.isBindlessIndexLive( space, index ) )
            return bInnerValid;
        bool bFirst = false;
        {
            scoped_lock<mutex> lock{ _pState->_mutex };
            bFirst = _pState->_uniqueReportedSite.insert( Internal::makeSiteKey( passName, fieldName, element ) ).second;
        }
        if ( bFirst )
        {
            SW_LOG_ERROR_ID( "RHI.BindlessIndexDead", "[BindlessIndex] pass '%#' field '%#'[%#] = %# is not a live %# slot — the shader would read a freed or never-written descriptor",
                             Internal::getPassLabel( passName ), Internal::getFieldLabel( fieldName ), element, index.getValue(), EnumNameCache::getEnumName( space ) );
        }
        return false;
    }

    void BindlessIndexValidationLayer::recordAbsent( const hashed_string& passName, const hashed_string& fieldName, uint32 element )
    {
        using Internal = BindlessIndexValidationLayerInternal;
        _pInner->recordAbsent( passName, fieldName, element );
        if ( Internal::getLevel() < BindlessIndexCheck::TraceAbsent )
            return;
        bool bFirst = false;
        {
            scoped_lock<mutex> lock{ _pState->_mutex };
            bFirst = _pState->_uniqueAbsentSite.insert( Internal::makeSiteKey( passName, fieldName, element ) ).second;
        }
        if ( bFirst )
        {
            SW_LOG_INFO_ID( "BindlessIndexValidator.PassFieldAbsentKInvalidDescriptorIndex",
                            "[BindlessIndex] pass '%#' field '%#'[%#] = absent (kInvalidDescriptorIndex) — the shader must not form a descriptor address from it", Internal::getPassLabel( passName ),
                            Internal::getFieldLabel( fieldName ), element );
        }
    }

    bool BindlessIndexValidationLayer::validateStride( const IRHIDevice& device, const hashed_string& passName, const hashed_string& fieldName, uint32 shaderStride, RHIBufferSRVIndex buffer )
    {
        using Internal         = BindlessIndexValidationLayerInternal;
        const bool bInnerValid = _pInner->validateStride( device, passName, fieldName, shaderStride, buffer );
        if ( Internal::getLevel() < BindlessIndexCheck::DeadIndex || shaderStride == 0 )
            return bInnerValid;
        const uint32 bufferStride = device.getBufferStrideTable().find( buffer );
        if ( bufferStride == 0 || shaderStride == bufferStride )
            return bInnerValid;
        bool bFirst = false;
        {
            scoped_lock<mutex> lock{ _pState->_mutex };
            bFirst = _pState->_uniqueStrideSite.insert( Internal::makeSiteKey( passName, fieldName, 0 ) ).second;
        }
        if ( bFirst )
        {
            SW_LOG_ERROR_ID( "RHI.StructuredStrideMismatch", "[BindlessIndex] pass '%#' buffer '%#' was created with %#-byte elements but the shader declares %#-byte elements — element reads are misaligned",
                             Internal::getPassLabel( passName ), Internal::getFieldLabel( fieldName ), bufferStride, shaderStride );
        }
        return false;
    }

    uint32 BindlessIndexValidationLayer::getReportCount() const
    {
        scoped_lock<mutex> lock{ _pState->_mutex };
        return static_cast<uint32>( _pState->_uniqueReportedSite.size() );
    }

    uint32 BindlessIndexValidationLayer::getAbsentNoteCount() const
    {
        scoped_lock<mutex> lock{ _pState->_mutex };
        return static_cast<uint32>( _pState->_uniqueAbsentSite.size() );
    }

    uint32 BindlessIndexValidationLayer::getStrideReportCount() const
    {
        scoped_lock<mutex> lock{ _pState->_mutex };
        return static_cast<uint32>( _pState->_uniqueStrideSite.size() );
    }
} // namespace sw
