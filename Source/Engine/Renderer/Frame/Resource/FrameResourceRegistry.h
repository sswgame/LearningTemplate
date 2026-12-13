/**
 * @file FrameResourceRegistry.h
 * @brief 패스 스코프 이름에서 {텍스처 또는 버퍼, bindless 인덱스}로의 레지스트리입니다.
 * @details ShaderParameterBinder 가 엔진 CB 의 bindless 번호 칸(`shaderslot::tryParseBindlessIndexField`)을 채울 때 씁니다.
 */
#pragma once
#include "Core/Container/EnumArray.h"
#include "Core/Container/unordered_map.h"
#include "Core/String/Name/hashed_string.h"

#include "Engine/Graphics/RHI/RHIHandle.h"
#include "Engine/Graphics/Shader/Binding/ShaderBindingSlots.h"

namespace sw
{
    /// @brief 등록된 텍스처입니다(핸들 + SRV bindless 인덱스).
    struct RegisteredTexture
    {
        RHITextureHandle   _handle{ 0 };
        RHITextureSRVIndex _srv{ kInvalidDescriptorIndex };
    };
} // namespace sw

namespace sw
{
    struct RHIStructuredBuffer;

    /// @brief 등록된 버퍼입니다(핸들 + bindless 인덱스).
    struct RegisteredBuffer
    {
        RHIBufferHandle   _handle{ 0 };
        RHIBufferSRVIndex _index{ kInvalidDescriptorIndex };
    };
} // namespace sw

namespace sw
{
    /// @brief 엔진이 예약한 프레임 리소스 이름입니다(registerPassTexture 호출용 상수).
    namespace frameresource
    {
        inline constexpr const utf8* kSceneColor    = "SceneColor";
        inline constexpr const utf8* kSceneDepth    = "SceneDepth";
        inline constexpr const utf8* kShadowMap     = "ShadowMap";
        inline constexpr const utf8* kGBufferAlbedo = "GBufferAlbedo";
        inline constexpr const utf8* kGBufferNormal = "GBufferNormal";
    } // namespace frameresource

    /**
     * @class FrameResourceRegistry
     * @brief 패스 실행 동안만 유효한 이름 → 리소스 매핑입니다. 패스 시작마다 reset() 합니다.
     */
    class SW_API FrameResourceRegistry
    {
    public:
        /** @brief 등록된 텍스처와 버퍼를 모두 비웁니다. */
        void reset();

        /** @brief 텍스처를 이름으로 등록합니다. */
        void registerTexture( hashed_string name, RHITextureHandle handle, RHITextureSRVIndex srv );
        /**
         * @brief 엔진 구조 버퍼 @p buffer 자리에 등록합니다. 원소 크기는 싣지 않는다 — 바인더가 SRV 로 물어 셰이더 선언과 견준다(`IBindlessIndexValidator::validateStride`).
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

        /** @brief 이름으로 텍스처를 찾습니다(없으면 nullptr). */
        const RegisteredTexture* findTexture( hashed_string name ) const;
        /** @brief 엔진 구조 버퍼 @p buffer 의 등록입니다. 이번 패스에 등록하지 않았으면 빈 값(번호 `kInvalidDescriptorIndex`)입니다. */
        const RegisteredBuffer& getBuffer( EngineStructuredBuffer buffer ) const { return _arrBuffer[buffer]; }

    private:
        unordered_map<hashed_string, RegisteredTexture>     _mapTexture;
        EnumArray<EngineStructuredBuffer, RegisteredBuffer> _arrBuffer;
        uint32                                              _version{ 0 };
    };
} // namespace sw
