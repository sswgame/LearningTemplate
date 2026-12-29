#include "pch.h"

#include "Engine/Rendering/Graphics/Shader/Reflection/ShaderReflectionData.h"

#include "Core/Container/EnumArray.h"
#include "Core/Math/MathUtil.h"
#include "Core/String/StringBuilder.h"

#include "Engine/Rendering/Graphics/Shader/Binding/ShaderBindingSlots.h"
#include "Engine/Rendering/Graphics/Shader/Compile/ShaderCompiler.h"
#include "Engine/Rendering/Graphics/Shader/Compile/WebGPUShaderContainer.h"
#include "Engine/Rendering/Graphics/Shader/Reflection/ShaderReflectionUtil.h"

#include "Foundation/Reflection/EnumNameCache.h"

namespace sw
{
    namespace
    {
        struct ShaderReflectionDataInternal
        {
            /** @brief WebGPU 바인드 그룹 0 의 번호를 레지스터 번호로 되돌립니다(`shaderslot::wgpu` 의 띠). 바인딩 검사 · 머티리얼 패커가 DX11 과 같은 레지스터 번호를 본다. */
            static uint32 toRegister( uint32 binding )
            {
                namespace wgpu          = shaderslot::wgpu;
                const uint32 arrShift[] = { wgpu::kUShift, wgpu::kSShift, wgpu::kTShift, wgpu::kBShift };
                for ( const uint32 shift : arrShift )
                {
                    if ( binding >= shift )
                        return binding - shift;
                }
                return binding;
            }

            /** @brief WebGPU 꾸러미 안의 SPIR-V 를 읽고 번호를 레지스터로 되돌립니다. 꾸러미가 아니면 오류입니다. */
            static expected<ShaderReflectionData> reflectWebGPU( const vector<uint8>& bytecode )
            {
                vector_reference<const uint8> spirv;
                if ( WebGPUShaderContainer::tryGetSPIRV( bytecode, spirv ) == false )
                    return unexpected( Error{ ErrorType::InvalidArgument, "the WebGPU bytecode is not a WebGPU shader container" } );
                expected<ShaderReflectionData> reflected = ShaderReflectionUtil::reflectSPIRV( vector<uint8>( spirv.begin(), spirv.end() ) );
                if ( reflected.has_value() == false )
                    return reflected;
                reflected->toRegisterNumbers( RHIBackend::WebGPU );
                return reflected;
            }
        };
    } // namespace

    void ShaderReflectionData::toRegisterNumbers( RHIBackend targetFormat )
    {
        if ( targetFormat == RHIBackend::WebGPU )
        {
            for ( ShaderBufferInfo& buffer : _listConstantBuffer )
            {
                buffer._bindPoint = ShaderReflectionDataInternal::toRegister( buffer._bindPoint );
            }
            for ( ShaderReflectedBinding& resource : _listResource )
            {
                // SPIR-V 는 읽기 · 쓰기 구조버퍼를 모두 StorageBuffer 로 보고한다. 번호를 되돌리면 띠가 사라져 읽기 t2 와 쓰기 u2 가 같은 2 가 되므로 종류를 먼저 정한다.
                if ( resource._type == ShaderBindingType::StructuredBuffer )
                    resource._type = resource._bindPoint >= shaderslot::wgpu::kUShift ? ShaderBindingType::RwStructuredBuffer : ShaderBindingType::StructuredBuffer;
                resource._bindPoint = ShaderReflectionDataInternal::toRegister( resource._bindPoint );
            }
            return;
        }

        const bool bVulkan = targetFormat == RHIBackend::Vulkan;
        const bool bOpenGL = targetFormat == RHIBackend::OpenGL;
        if ( bVulkan == false && bOpenGL == false )
            return;
        const uint32 uShift = bVulkan ? shaderslot::vk::kUShift : shaderslot::gl::kUAVBinding0;
        const uint32 tShift = bVulkan ? shaderslot::vk::kTShift : 0u;
        for ( ShaderReflectedBinding& resource : _listResource )
        {
            // GL 의 컴퓨트 RW 텍스처 칸은 이미지 유닛 번호다(common.hlsli 의 명시 binding). 컴퓨트 매개변수 표가 거는 레지스터 u4..u6 으로 되돌린다.
            const bool bImageUnitTexture = resource._type == ShaderBindingType::RwTexture && resource._registerSpace == 0 && resource._bindPoint >= shaderslot::gl::kImageUnit0;
            if ( bOpenGL && bImageUnitTexture )
            {
                resource._bindPoint = shaderslot::kComputeTextureUAV0 + ( resource._bindPoint - shaderslot::gl::kImageUnit0 );
                continue;
            }
            if ( resource._type != ShaderBindingType::StructuredBuffer || resource._registerSpace != 0 )
                continue;
            const bool bWritable = resource._bindPoint >= uShift;
            resource._type       = bWritable ? ShaderBindingType::RwStructuredBuffer : ShaderBindingType::StructuredBuffer;
            resource._bindPoint -= bWritable ? uShift : MathUtil::min( tShift, resource._bindPoint );
        }
    }

    expected<ShaderReflectionData> ShaderReflectionData::reflect( const vector<uint8>& bytecode, RHIBackend targetFormat )
    {
        if ( bytecode.empty() )
            return unexpected( Error{ ErrorType::InvalidArgument, "reflect called with empty bytecode" } );

        switch ( targetFormat )
        {
            case RHIBackend::DirectX11:
            case RHIBackend::DirectX12:
            {
#if defined( SW_PLATFORM_WINDOWS )
                return ShaderReflectionUtil::reflectDx( bytecode, targetFormat );
#elif defined( SW_PLATFORM_POSIX )
                return unexpected( Error{ ErrorType::Unsupported, "DX bytecode reflection needs Windows (D3DReflect · DXC reflection)" } );
#else
    #error "Unsupported platform"
#endif
            }
            case RHIBackend::Vulkan:
            case RHIBackend::OpenGL:
            {
                return ShaderReflectionUtil::reflectSPIRV( bytecode );
            }
            case RHIBackend::WebGPU:
            {
                return ShaderReflectionDataInternal::reflectWebGPU( bytecode );
            }
            case RHIBackend::Count:
            {
                break;
            }
        }
        return unexpected( Error{ ErrorType::InvalidArgument, "reflect called with an unknown shader target format" } );
    }

    string ShaderVariableInfo::describeType() const
    {
        const utf8* const pScalar = EnumNameCache::getEnumName( _scalar );

        StringBuilder<constant::buffer::kMax64> nameBuilder;
        if ( isMatrix() )
            nameBuilder.appendFormat( "%#%#x%#", pScalar, static_cast<uint32>( _rows ), static_cast<uint32>( _columns ) );
        else if ( _columns > 1 )
            nameBuilder.appendFormat( "%#%#", pScalar, static_cast<uint32>( _columns ) );
        else
            nameBuilder.appendFormat( "%#", pScalar );
        return nameBuilder.toString();
    }

    uint32 ShaderReflectionData::findRootConstantBytes() const
    {
        uint32 endBytes = _pushConstantBytes;
        for ( const ShaderBufferInfo& buffer : _listConstantBuffer )
        {
            if ( buffer._name != shaderslot::cbname::kRootConstants )
                continue;
            for ( const ShaderVariableInfo& variable : buffer._listVariable )
            {
                endBytes = MathUtil::max( endBytes, variable._offset + variable._size );
            }
        }
        return endBytes;
    }
} // namespace sw
