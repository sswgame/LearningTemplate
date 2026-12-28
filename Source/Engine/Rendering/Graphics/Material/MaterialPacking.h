/**
 * @file MaterialPacking.h
 * @brief 머티리얼 프로퍼티 타입 · 크기 · 정렬, 셰이더 리플렉션 타입 대응, 불리언 글 읽기, 프로퍼티 값을 상수 버퍼 바이트로 묶기를 담당합니다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"

#include "Engine/Rendering/Graphics/Material/MaterialDef.h"

namespace sw
{
    struct ShaderVariableInfo;

    /** @brief 머티리얼 프로퍼티 타입 · 크기 · 정렬, 셰이더 리플렉션 타입 대응, 불리언 글 읽기, 프로퍼티 값을 상수 버퍼 바이트로 묶기를 담당합니다. */
    struct SW_API MaterialPacking
    {
        /** @brief 값 글의 수를 가르는 글자입니다(`"1 0 0 1"` · `"1,0,0,1"`). 값 글을 수로 읽는 곳은 모두 이것을 씁니다. */
        static constexpr string_view kValueSeparators{ " ,\t" };

        static MaterialPropertyType stringToType( string_view str, uint32& outSize );

        static const utf8* typeToString( MaterialPropertyType type );

        static uint32 computePackedSizeOf( MaterialPropertyType type );

        static bool isTextureType( MaterialPropertyType type );

        /** @brief 실수 벡터 한 줄로 쓰는 종류(`Float` ~ `Float4` · `Range` · `Color`)의 성분 수(1 ~ 4)입니다. 그 밖(정수 · 행렬 · 텍스처 …)은 0 입니다. 종류 목록의 크기 · 성분 칸에서 나온다. */
        static uint32 getFloatComponentCount( MaterialPropertyType type );

        static bool isNonBufferType( MaterialPropertyType type );

        /** @brief 값 글을 그대로 수로 읽는 종류(`Float` ~ `Int4` · `Color`)면 true 입니다. 종류 목록의 쓰기 칸이 `Numeric` 입니다. */
        static bool isNumericType( MaterialPropertyType type );

        static MaterialPropertyType getDefaultShaderTypeFor( MaterialPropertyType cpuType );

        /**
         * @brief 리플렉션 멤버의 셰이더 타입입니다. 행 하나짜리 32 비트 성분은 종류 · 열 수로, float 4 × 4 는 `Float4x4` 로 고릅니다(불리언은 uint 칸).
         *        성분을 모르거나 다른 꼴의 행렬이면 크기(4 · 8 · 12 · 16 · 64)로 고르고, 맞는 크기가 없으면 `Unknown` 입니다.
         */
        static MaterialPropertyType shaderTypeFromReflection( const ShaderVariableInfo& variable );

        static uint32 alignOffset( uint32 offset, uint32 typeSize );

        /**
         * @brief 머티리얼의 불리언 글(`true` · `false` · `1` · `0` · `yes` · `no` · `on` · `off`)을 읽습니다. 머티리얼의 불리언 글은 모두 여기를 지납니다.
         * @details 비었거나 불리언이 아닌 글이면 `name`(파라미터 · 필드 이름)과 함께 오류를 남기고 false 이며 @p bOutValue 는 그대로입니다.
         *          대신할 값을 받지 않습니다 — 읽지 못한 글을 어떤 값으로 읽든 `bSrgb="ture"` 가 데이터와 다른 값이 됩니다.
         */
        [[nodiscard]] static bool parseBoolToken( string_view token, string_view name, const utf8* pID, bool& bOutValue );

        /** @brief 비어 있는 셰이더 타입(종류의 기본) · 칸 크기(타입의 크기, 모르면 4 바이트)를 @p inoutProp 에 채웁니다. */
        static void resolvePackedLayout( MaterialProperty& inoutProp );

        static bool packPropertyIntoBuffer( MaterialProperty& prop, vector<uint8>& buffer );

        /** @brief 텍스처 프로퍼티 @p prop 자리에 셰이더가 읽는 텍스처 값(네이티브 bindless 는 SRV 번호, 에뮬은 칸 서수)을 씁니다. 텍스처 종류가 아니면 false 입니다. */
        static bool packTextureIndexIntoBuffer( const MaterialProperty& prop, uint32 textureIndex, vector<uint8>& buffer );

        /** @brief 값 글 @p value 를 프로퍼티 자리에 묶습니다. 프로퍼티는 고치지 않으므로 복사 없이 부모 레이아웃을 빌린다(`MaterialInstance` 의 덮어쓰기). */
        static bool packValueIntoBuffer( const MaterialProperty& prop, string_view value, vector<uint8>& buffer );

        /**
         * @brief float 값을 글을 거치지 않고 프로퍼티 자리에 묶습니다. 결과 바이트는 `formatFloats` 글을 `packValueIntoBuffer` 로 묶은 것과 같습니다.
         * @details 값마다 프레임마다 글을 만들고 읽던 길을 없앤다(물 · 식생은 틱마다 값을 쓴다). 언리얼 `FMaterialInstanceDynamic` 도 값을 이진으로 든다(기억에 의존한 비교).
         */
        static bool packFloatsIntoBuffer( const MaterialProperty& prop, const float32* pValue, uint32 count, vector<uint8>& buffer );
        /**
         * @brief 선형 RGB · 알파 @p linearArray 를 Color 칸에 sRGB 풀기 없이 묶습니다. 1 넘는 HDR 값도 그대로 간다(언리얼 `FLinearColor` 벡터 파라미터).
         * @details Color 가 아닌 칸이면 오류를 남기고 false 입니다.
         */
        static bool packLinearColorIntoBuffer( const MaterialProperty& prop, const float32 ( &linearArray )[4], vector<uint8>& buffer );

        /** @brief float 값을 저장 · 표시용 글로 만듭니다(공백으로 나눈 최단 왕복 표현). */
        static string formatFloats( const float32* pValue, uint32 count );
    };
} // namespace sw
