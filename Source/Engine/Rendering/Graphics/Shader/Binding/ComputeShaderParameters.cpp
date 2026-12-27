#include "pch.h"

#include "Engine/Rendering/Graphics/Shader/Binding/ComputeShaderParameters.h"

#include "Core/Registry/RegistrationList.h"

#include "Engine/Rendering/Graphics/RHI/Command/IRHICommandList.h"
#include "Engine/Rendering/Graphics/Shader/Binding/ShaderBindingLayout.h"
#include "Engine/Rendering/Graphics/Shader/Binding/ShaderBindingSlots.h"

namespace sw
{
    namespace
    {
        /** @brief 매개변수 종류가 받는 리플렉션 종류인지입니다(UAV 는 버퍼 · 텍스처 둘 다). */
        bool isAcceptedBindingType( ComputeShaderParameterType parameterType, ShaderBindingType bindingType )
        {
            switch ( parameterType )
            {
                case ComputeShaderParameterType::ConstantBuffer:
                    return bindingType == ShaderBindingType::ConstantBuffer;
                case ComputeShaderParameterType::Buffer:
                    return bindingType == ShaderBindingType::StructuredBuffer;
                case ComputeShaderParameterType::UAV:
                    return bindingType == ShaderBindingType::RwStructuredBuffer || bindingType == ShaderBindingType::RwTexture;
            }
            return false;
        }

        /**
         * @brief 표가 이름으로 걸어야 하는 셰이더 자원인지입니다.
         * @details 표 밖인 것: 텍스처 · 샘플러(컴퓨트는 bindless 번호나 RW 칸으로 읽는다), space 0 밖과 크기 없는 배열(bindless 표 — 번호로 고른다),
         *          루트 상수 블록(`SwRootConstants` — DX11 · GL 은 상수 버퍼로 흉내 낸다, `setComputeRootConstants` 가 채운다).
         */
        bool isNamedParameterSlot( const ShaderBindingSlot& slot )
        {
            const bool bParameterType = slot._type == ShaderBindingType::ConstantBuffer || slot._type == ShaderBindingType::StructuredBuffer ||
                                        slot._type == ShaderBindingType::RwStructuredBuffer || slot._type == ShaderBindingType::RwTexture;
            return bParameterType && slot._space == 0 && slot._arrayCount != 0 && slot._name.view() != string_view( shaderslot::cbname::kRootConstants );
        }
    } // namespace

    SW_DEFINE_REGISTRATION_LIST( ComputeShaderRegistration::getEntries, const ComputeShaderRegistration, "ComputeShaderRegistry", RegistrationOrder::Insertion )

    ComputeShaderBindings::ComputeShaderBindings()
        : _pParameter{ nullptr }
        , _count{ 0 }
        , _arrSlot{}
    {
        for ( uint8& slot : _arrSlot )
        {
            slot = kAbsentSlot;
        }
    }

    bool ComputeShaderBindings::resolve( const ShaderBindingLayout& layout, const ComputeShaderParameterTable& table, string_view label, ComputeShaderBindings& outBindings )
    {
        outBindings = ComputeShaderBindings{};
        if ( table._count > kMaxParameters )
        {
            SW_LOG_ERROR_ID( "ComputeShaderBindings.TableTooLarge", "Compute shader '%#' has %# parameters (max %#) - the PSO is not used", label, table._count, kMaxParameters );
            return false;
        }
        bool bResolved{ true };
        for ( const ShaderBindingSlot& slot : layout.getSlots() )
        {
            if ( isNamedParameterSlot( slot ) == false )
                continue;
            uint32 found = table._count;
            for ( uint32 index = 0; index < table._count; ++index )
            {
                if ( slot._name.view() == string_view( table._pParameter[index]._pName ) )
                {
                    found = index;
                    break;
                }
            }
            // 에뮬 RW 칸(g_SwRWSlot0..2)은 공용 도우미(`Bindless::loadRwTexture2D` · `storeRwTexture2D`)가 셋 모두 선언하고, 패스가 `bindComputeRWTexture` 로 칸 서수와 번호를 함께 건다.
            // 표 밖이고 걸지 않은 칸은 빈 채로 둔다(에뮬 백엔드의 빈 UAV 는 0 을 읽고 쓰기를 버린다). 다른 자원은 표가 모르면 거절한다.
            if ( found == table._count && shaderslot::ShaderFieldNameUtil::isRWTextureName( slot._name.view() ) )
                continue;
            // 셰이더 메시지 링은 컨텍스트가 PSO 를 걸 때 건다(`IRHICommandContext::bindGPUMessageRing`). 메시지를 쓰는 셰이더마다 표에 적지 않는다.
            if ( found == table._count && slot._name.view() == string_view( shaderslot::resname::kGPUMessageRing ) )
                continue;
            if ( found == table._count )
            {
                SW_LOG_ERROR_ID( "ComputeShaderBindings.UndeclaredParameter", "Compute shader '%#' declares '%#' (register %#) but its C++ parameter table does not - the PSO is not used",
                                 label, slot._name.c_str(), slot._registerIndex );
                bResolved = false;
                continue;
            }
            if ( isAcceptedBindingType( table._pParameter[found]._type, slot._type ) == false || slot._registerIndex >= kAbsentSlot )
            {
                SW_LOG_ERROR_ID( "ComputeShaderBindings.ParameterTypeMismatch", "Compute shader '%#' declares '%#' as kind %# register %# - the C++ parameter table disagrees, the PSO is not used",
                                 label, slot._name.c_str(), static_cast<uint32>( slot._type ), slot._registerIndex );
                bResolved = false;
                continue;
            }
            // UAV 서수는 RW 버퍼와 RW 텍스처를 다 받는다. 같은 이름이 두 자리에 오면 뒤 것이 앞 레지스터를 덮어 한쪽이 걸리지 않는다.
            if ( outBindings._arrSlot[found] != kAbsentSlot )
            {
                SW_LOG_ERROR_ID( "ComputeShaderBindings.DuplicateParameter", "Compute shader '%#' declares '%#' at register %# and %# - one table entry cannot bind both, the PSO is not used",
                                 label, slot._name.c_str(), static_cast<uint32>( outBindings._arrSlot[found] ), slot._registerIndex );
                bResolved = false;
                continue;
            }
            outBindings._arrSlot[found] = static_cast<uint8>( slot._registerIndex );
        }
        if ( bResolved == false )
        {
            outBindings = ComputeShaderBindings{};
            return false;
        }
        outBindings._pParameter = table._pParameter;
        outBindings._count      = table._count;
        return true;
    }

    bool ComputeShaderBindings::isResolvedFor( const ComputeShaderParameterTable& table ) const
    {
        if ( _pParameter == table._pParameter )
            return true;
        const bool bBothFilled = _pParameter != nullptr && table._pParameter != nullptr;
        if ( bBothFilled == false || _count != table._count )
            return false;
        for ( uint32 ordinal = 0; ordinal < _count; ++ordinal )
        {
            const bool bSameRow = _pParameter[ordinal]._type == table._pParameter[ordinal]._type && string_view( _pParameter[ordinal]._pName ) == string_view( table._pParameter[ordinal]._pName );
            if ( bSameRow == false )
                return false;
        }
        return true;
    }

    bool ComputeShaderBindings::apply( IRHIPassCommandList& commands, RHIPipelineStateHandle pso, const ComputeShaderParameterTable& declaration, const ComputeShaderParameter* pValue ) const
    {
        if ( pso == nullptr || isResolvedFor( declaration ) == false )
        {
            SW_LOG_ERROR_ID( "ComputeShaderBindings.PipelineTableMismatch", "A compute pipeline was applied with another shader's parameter table (or without a PSO) - the dispatch is skipped" );
            return false;
        }
        commands.setComputePipelineState( pso );
        for ( uint32 ordinal = 0; ordinal < _count; ++ordinal )
        {
            const uint8  slot  = _arrSlot[ordinal];
            const uint32 value = pValue[ordinal]._value;
            if ( slot == kAbsentSlot || value == static_cast<uint32>( kInvalidDescriptorIndex ) )
                continue;
            switch ( _pParameter[ordinal]._type )
            {
                case ComputeShaderParameterType::ConstantBuffer:
                    commands.bindComputeConstantBuffer( RHIBufferSRVIndex{ value }, slot );
                    break;
                case ComputeShaderParameterType::Buffer:
                    commands.bindComputeStructuredBuffer( RHIBufferSRVIndex{ value }, slot );
                    break;
                case ComputeShaderParameterType::UAV:
                    commands.bindComputeUAV( RHIUnorderedAccessIndex{ value }, slot );
                    break;
            }
        }
        return true;
    }
} // namespace sw
