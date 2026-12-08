/**
 * @file MaterialPacking.h
 * @brief 머티리얼 프로퍼티 타입 · 크기 · 정렬, 셰이더 리플렉션 타입 대응, 불리언 글 읽기, 프로퍼티 값을 상수 버퍼 바이트로 묶기를 담당합니다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"

#include "Engine/Graphics/Material/MaterialDef.h"

namespace sw
{
    struct ShaderVariableInfo;
} // namespace sw

namespace sw
{
    /** @brief 머티리얼 프로퍼티 타입 · 크기 · 정렬, 셰이더 리플렉션 타입 대응, 불리언 글 읽기, 프로퍼티 값을 상수 버퍼 바이트로 묶기를 담당합니다. */
    struct SW_API MaterialPacking
    {
        static MaterialPropertyKind stringToType( string_view str, uint32& outSize );

        static const utf8* typeToString( MaterialPropertyKind type );

        static uint32 computePackedSizeOf( MaterialPropertyKind type );

        static bool isTextureType( MaterialPropertyKind type );

        static bool isNonBufferType( MaterialPropertyKind type );

        static MaterialPropertyKind getDefaultShaderTypeFor( MaterialPropertyKind cpuType );

        /**
         * @brief 리플렉션 멤버의 셰이더 타입입니다. 행 하나짜리 32 비트 성분은 종류 · 열 수로, float 4 × 4 는 `Float4x4` 로 고릅니다(불리언은 uint 칸).
         *        성분을 모르거나 다른 꼴의 행렬이면 크기(4 · 8 · 12 · 16 · 64)로 고르고, 맞는 크기가 없으면 `Unknown` 입니다.
         */
        static MaterialPropertyKind shaderTypeFromReflection( const ShaderVariableInfo& variable );

        static uint32 alignOffset( uint32 offset, uint32 typeSize );

        /// @brief 셰이더 머티리얼 원소(`SW_MATERIAL_BEGIN`)에서 텍스처 인덱스 필드 이름의 접미사입니다(`albedoMap`, `normalMap`).
        static constexpr const utf8* kTextureIndexMemberSuffix = "Map";

        /**
         * @brief 셰이더 머티리얼 원소의 멤버가 텍스처 인덱스 필드인지 판정합니다. 스칼라 `uint` 이고 이름이 `kTextureIndexMemberSuffix` 로 끝나면 텍스처 인덱스 필드입니다.
         * @details 리플렉션은 텍스처 인덱스도 그냥 `uint` 로 알려 주므로(`pointFilter` 같은 플래그와 구분되지 않습니다) 셰이더 쪽 이름 규칙이 구분 기준입니다.
         *          유니티 셰이더의 `_MainTex`, `_BumpMap` 처럼 이름이 텍스처 슬롯을 말합니다. 규칙은 `binding.hlsli` 의 `SW_MATERIAL_BEGIN` 옆에 적혀 있습니다.
         */
        static bool isTextureIndexMember( const ShaderVariableInfo& member );
        /**
         * @brief 셰이더 머티리얼 원소의 채움 칸(`_swPad#`)이면 true 입니다. 원소 크기를 16 바이트 배수로 맞추는 자리라 머티리얼 속성이 아니다(값을 적지 않는다).
         * @details 규칙은 `binding.hlsli` 의 `SW_MATERIAL_BEGIN` 옆 — DX 의 촘촘한 간격과 GL std430 배열 간격이 같아야 한다(`ShaderBindingValidatorIssue`).
         */
        static bool isPaddingMember( string_view memberName );

        /**
         * @brief 머티리얼 없는 배치에 쓰는 폴백 원소 하나의 바이트를 만듭니다. 텍스처 인덱스 필드는 `kInvalidDescriptorIndex`, 나머지는 0 입니다.
         * @details 0 은 Vulkan bindless 의 첫 실제 텍스처이고 DX11 과 GL 에서는 머티리얼 텍스처 서수 0 이므로 유효한 인덱스입니다.
         *          `kInvalidDescriptorIndex` 는 셰이더의 `MaterialTexture::sampleIndex` 가 "텍스처 없음"(흰색)으로 읽습니다. 네 백엔드가 같은 값을 냅니다.
         */
        static vector<uint8> makeFallbackElement( const vector<ShaderVariableInfo>& listMember, uint32 stride );

        /**
         * @brief 머티리얼의 불리언 글(`true` · `false` · `1` · `0` · `yes` · `no` · `on` · `off`)을 읽습니다. 머티리얼의 불리언 글은 모두 여기를 지납니다.
         * @details 비었거나 불리언이 아닌 글이면 `name`(파라미터 · 필드 이름)과 함께 오류를 남기고 false 이며 @p outValue 는 그대로입니다.
         *          대신할 값을 받지 않습니다 — 읽지 못한 글을 어떤 값으로 읽든 `bSrgb="ture"` 가 데이터와 다른 값이 됩니다.
         */
        [[nodiscard]] static bool parseBoolToken( string_view token, string_view name, const utf8* pID, bool& outValue );

        static bool packPropertyIntoBuffer( MaterialProperty& prop, vector<uint8>& buffer );

        /** @brief 값 글 @p value 를 프로퍼티 자리에 묶습니다. 프로퍼티는 고치지 않으므로 복사 없이 부모 레이아웃을 빌린다(`MaterialInstance` 의 덮어쓰기). */
        static bool packValueIntoBuffer( const MaterialProperty& prop, string_view value, vector<uint8>& buffer );

        /**
         * @brief float 값을 글을 거치지 않고 프로퍼티 자리에 묶습니다. 결과 바이트는 `formatFloats` 글을 `packValueIntoBuffer` 로 묶은 것과 같습니다.
         * @details 값마다 프레임마다 글을 만들고 읽던 길을 없앤다(물 · 식생은 틱마다 값을 쓴다). 언리얼 `FMaterialInstanceDynamic` 도 값을 이진으로 든다(기억에 의존한 비교).
         */
        static bool packFloatsIntoBuffer( const MaterialProperty& prop, const float32* pValue, uint32 count, vector<uint8>& buffer );
        /**
         * @brief 선형 RGB · 알파 @p arrLinear 를 Color 칸에 sRGB 풀기 없이 묶습니다. 1 넘는 HDR 값도 그대로 간다(언리얼 `FLinearColor` 벡터 파라미터).
         * @details Color 가 아닌 칸이면 오류를 남기고 false 입니다.
         */
        static bool packLinearColorIntoBuffer( const MaterialProperty& prop, const float32 ( &arrLinear )[4], vector<uint8>& buffer );

        /** @brief float 값을 저장 · 표시용 글로 만듭니다(공백으로 나눈 최단 왕복 표현). */
        static string formatFloats( const float32* pValue, uint32 count );
    };
} // namespace sw
