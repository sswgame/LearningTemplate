/**
 * @file FrameResourceRegistry.h
 * @brief 패스 스코프 엔진 텍스처 역할 · 엔진 구조 버퍼에서 {텍스처 또는 버퍼, bindless 인덱스}로의 레지스트리입니다.
 * @details ShaderParameterBinder 가 엔진 CB 의 bindless 번호 칸(`shaderslot::BindlessIndexField::tryParse`)을 채울 때 씁니다.
 */
#pragma once
#include "Core/Container/EnumArray.h"

#include "Engine/Rendering/Graphics/RHI/RHIHandle.h"
#include "Engine/Rendering/Graphics/Shader/Binding/ShaderBindingSlots.h"

namespace sw
{
    struct RHIStructuredBuffer;

    /// @brief 등록된 버퍼입니다(핸들 + bindless 인덱스).
    struct RegisteredBuffer
    {
        RHIBufferHandle   _handle{ 0 };
        RHIBufferSRVIndex _index{ kInvalidDescriptorIndex };
    };

    /**
     * @class FrameResourceRegistry
     * @brief 패스 실행 동안만 유효한 역할 → 리소스 매핑입니다. 패스 시작마다 reset() 합니다.
     */
    class SW_API FrameResourceRegistry
    {
    public:
        /** @brief 등록된 텍스처와 버퍼를 모두 비웁니다. */
        void reset();

        /**
         * @brief 엔진 텍스처 @p role 자리에 등록합니다.
         * @details 번호 칸이 있는 텍스처는 엔진 텍스처 역할뿐이라 이름 표 대신 열거자 배열이다(`registerBuffer` 와 같은 꼴, 번호 칸이 역할 열거자를 든다).
         */
        void registerTexture( EngineTextureRole role, RHITextureHandle handle, RHITextureSRVIndex srv );
        /**
         * @brief 엔진 구조 버퍼 @p buffer 자리에 등록합니다. 원소 크기는 싣지 않는다 — 바인더가 SRV 와 셰이더 선언 크기를 알린다(`IShaderResourceSink::onShaderElementSize`).
         * @details 등록하는 쪽은 엔진 구조 버퍼뿐이라 이름 표 대신 열거자 배열이다(레이아웃이 선언 이름을 열거자로 미리 바꿔 둔다).
         */
        void registerBuffer( EngineStructuredBuffer buffer, RHIBufferHandle handle, RHIBufferSRVIndex index );
        /** @brief 구조 버퍼를 @p buffer 자리에 등록합니다(핸들 · SRV). */
        void registerBuffer( EngineStructuredBuffer buffer, const RHIStructuredBuffer& structuredBuffer );

        /**
         * @brief 등록 내용이 바뀔 때마다 증가하는 번호입니다(EngineConstantValues::getVersion 과 같은 용도).
         * @details 엔진 상수버퍼의 `g_<Name>Index` 멤버가 이 레지스트리에서 채워지므로, 등록이 그대로면
         *          상수버퍼도 그대로입니다.
         */
        uint32 getVersion() const { return _version; }
        /**
         * @brief 머티리얼 버퍼(`EngineStructuredBuffer::Materials`) 등록만 바뀌어서는 늘지 않는 번호입니다.
         * @details 머티리얼 버퍼는 배치마다 바뀐다. 그 번호 칸이 없는 PassCB(`ShaderEngineCbPlan::_bReadsMaterialIndex` == false)는 이 번호가 같으면 바이트가 같아 다시 채우지 않는다.
         *          리소스를 다시 걸지는 `getVersion` 이 정한다.
         */
        uint32 getNonMaterialVersion() const { return _nonMaterialVersion; }

        /** @brief 엔진 텍스처 @p role 의 등록입니다. 이번 패스에 등록하지 않았으면 빈 값(번호 `kInvalidDescriptorIndex`)입니다. */
        const RHIBindlessTexture& getTexture( EngineTextureRole role ) const { return _arrTexture[role]; }
        /** @brief 엔진 구조 버퍼 @p buffer 의 등록입니다. 이번 패스에 등록하지 않았으면 빈 값(번호 `kInvalidDescriptorIndex`)입니다. */
        const RegisteredBuffer& getBuffer( EngineStructuredBuffer buffer ) const { return _arrBuffer[buffer]; }

    private:
        EnumArray<EngineTextureRole, RHIBindlessTexture>    _arrTexture;
        EnumArray<EngineStructuredBuffer, RegisteredBuffer> _arrBuffer;
        uint32                                              _version{ 0 };
        uint32                                              _nonMaterialVersion{ 0 };
    };
} // namespace sw
