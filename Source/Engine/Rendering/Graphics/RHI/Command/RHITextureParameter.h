/**
 * @file RHITextureParameter.h
 * @brief 셰이더가 읽는 텍스처 입력의 자리(`RHITextureParameter`)와, 그 입력을 건 뒤 셰이더에 넘길 번호(`RHIShaderTextureRef`)입니다.
 * @details 텍스처를 거는 호출은 `IRHIPassCommandList::bindTextureParameter` 하나다. 네이티브 bindless(DX12 · Vulkan · WebGPU)는 셰이더가 전역 번호로 고르고,
 *          에뮬(DX11 · GL)은 입력의 칸(t#)에 걸고 셰이더가 칸을 읽는다. 부르는 쪽은 어느 쪽인지 모르고 입력의 자리만 적는다(언리얼 셰이더 매개변수 자리).
 */
#pragma once
#include "Core/Base/TypeAliases.h"

#include "Engine/Base/RHIDescriptorIndex.h"
#include "Engine/Rendering/Graphics/Shader/Binding/ShaderBindingSlots.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    /**
     * @class RHITextureParameter
     * @brief 텍스처 입력의 자리입니다. 엔진 역할(`EngineTextureRole`) · 머티리얼 칸 서수 둘 중 하나입니다.
     * @details 셰이더에 넘길 번호의 규약은 자리 종류가 정한다(`getShaderIndex`). 엔진 역할은 에뮬에서 0(셰이더가 역할 칸을 읽는다),
     *          머티리얼 칸은 에뮬에서 서수(셰이더가 서수로 칸을 고른다)다. 규약을 한 형식에 두어 부르는 쪽이 백엔드 능력을 묻고 갈래를 쓰지 않게 한다.
     *          이름 바인딩 패스의 입력도 머티리얼 칸을 차례로 빌린다(`executeFullscreenPass`(NamedFullscreenPassExecutor.cpp)).
     */
    class RHITextureParameter
    {
    public:
        /** @brief 엔진 역할의 칸입니다. 암시 변환이라 `bindTextureParameter( EngineTextureRole::SourceColor, srv )` 로 쓴다. */
        constexpr RHITextureParameter( EngineTextureRole role ) noexcept // NOLINT(misc-explicit-constructor) — 위 주석의 암시 변환이 이 형식의 쓰는 꼴이다
            : _type{ Type::EngineRole }
            , _value{ static_cast<uint32>( role ) }
        {
        }
        /** @brief 머티리얼 텍스처 칸 @p ordinal(0..`shaderslot::kMaterialTextureCount`-1)입니다. 에뮬은 t(16 + @p ordinal) 에 건다. */
        [[nodiscard]] static constexpr RHITextureParameter makeMaterialSlot( uint32 ordinal ) noexcept { return RHITextureParameter{ Type::MaterialSlot, ordinal }; }

        /** @brief 에뮬 백엔드가 이 입력을 거는 레지스터(t#)입니다. */
        [[nodiscard]] constexpr uint32 getEmulatedRegister() const noexcept
        {
            return ( _type == Type::EngineRole ? shaderslot::kEngineTexture0 : shaderslot::kMaterialTexture0 ) + _value;
        }
        /** @brief 셰이더에 넘길 번호입니다. 네이티브 bindless 는 @p srv, 에뮬은 머티리얼 칸이면 서수, 엔진 역할이면 0 이다. */
        [[nodiscard]] constexpr uint32 getShaderIndex( bool bNativeBindless, RHITextureSRVIndex srv ) const noexcept
        {
            if ( bNativeBindless )
                return srv.getValue();
            return _type == Type::MaterialSlot ? _value : 0u;
        }

    private:
        ENUM()
        enum class Type : uint8
        {
            EngineRole,
            MaterialSlot,
        };

        constexpr RHITextureParameter( Type type, uint32 value ) noexcept
            : _type{ type }
            , _value{ value }
        {
        }

    private:
        Type   _type;
        uint32 _value; ///< 역할 번호 · 머티리얼 칸 서수
    };

    /**
     * @class RHIShaderTextureRef
     * @brief `bindTextureParameter` 가 돌려주는, 셰이더에 넘길 텍스처 번호입니다(루트 상수 · 상수 버퍼의 텍스처 번호 칸).
     * @details 버리면 경고다. 번호를 버리고 SRV 번호를 그대로 셰이더에 넘기면 에뮬 백엔드가 남의 칸을 읽는다. 밖으로는 `RHIDescriptorIndex` 처럼 암시 변환이다.
     */
    class [[nodiscard]] RHIShaderTextureRef
    {
    public:
        constexpr explicit RHIShaderTextureRef( uint32 shaderIndex ) noexcept
            : _shaderIndex{ shaderIndex }
        {
        }
        constexpr operator uint32() const noexcept { return _shaderIndex; } // NOLINT(misc-explicit-constructor) — 루트 상수 · 상수 버퍼의 uint32 칸에 그대로 대입한다(`RHIDescriptorIndex` 와 같은 꼴)

    private:
        uint32 _shaderIndex;
    };
} // namespace sw
