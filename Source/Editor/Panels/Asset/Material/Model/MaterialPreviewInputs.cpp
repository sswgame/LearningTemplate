#include "pch.h"

#include "Editor/Panels/Asset/Material/Model/MaterialPreviewInputs.h"

#include "Core/Base/Macros.h"
#include "Core/Math/Color.h"
#include "Core/Math/MathUtil.h"
#include "Core/String/StringUtil.h"

#include "Engine/Rendering/Graphics/Material/MaterialDef.h"
#include "Engine/Rendering/Graphics/Material/MaterialPacking.h"
#include "Engine/Rendering/Graphics/Material/MaterialStandardProperty.h"

namespace sw::editor
{
    namespace
    {
        struct MaterialPreviewInputsInternal
        {
            static constexpr float32 kPreviewLightY           = 0.7f; ///< 미리보기 구를 비추는 빛의 방향
            static constexpr float32 kPreviewLightZ           = 0.6f;
            static constexpr float32 kSpecularExponentRange   = 254.0f;
            static constexpr float32 kNonMetalReflectance     = 0.04f; ///< 비금속의 정반사율(F0)
            static constexpr float32 kSpecularSmoothnessRange = 0.96f;
            static constexpr float32 kSpecularBoost           = 4.0f;
            static constexpr float32 kByteScale               = 255.0f;

            /** @brief 주변광 세기입니다. */
            static constexpr float32 kAmbient = 0.12f;
            /** @brief 평균을 낼 때 한 변의 표본 수입니다. */
            static constexpr int32 kSampleSide = 24;

            /** @brief 표준 칸 @p property 의 프로퍼티입니다. 엔진 셰이더가 선언한 이름만 보고 비슷한 이름으로 짐작하지 않는다. 없으면 nullptr 입니다. */
            static const MaterialProperty* findStandard( const vector<MaterialProperty>& listProperty, MaterialStandardProperty property )
            {
                const string_view name = property._name;
                for ( const MaterialProperty& prop : listProperty )
                {
                    if ( string_view{ prop._name } == name )
                        return &prop;
                }
                return nullptr;
            }

            /**
             * @brief 색 값을 선형 색으로 읽어 @p outColor 에 씁니다. sRGB 로 적힌 값(`bSRGB`)은 풉니다.
             * @details 못 읽으면 @p outColor 를 건드리지 않는다 — 그 값의 행은 패널이 원문 칸으로 보여 알린다(`MaterialPanel::drawTypedProperty`).
             */
            static void parseLinearColor( const MaterialProperty& prop, float3& outColor )
            {
                float32 arrValue[4]{};
                if ( MaterialPreviewInputsInternal::parseColor( prop.getValueText(), arrValue ) == false )
                    return;
                if ( prop._bSRGB == SW_FALSE )
                    outColor = float3{ arrValue[0], arrValue[1], arrValue[2] };
                else
                    outColor = Color::decodeSRGB( float3{ arrValue[0], arrValue[1], arrValue[2] } );
            }

            /** @brief 실수 하나를 읽어 0..1 로 잘라 @p outValue 에 씁니다. 못 읽으면 건드리지 않는다(`parseLinearColor` 와 같다). */
            static void parseUnitScalar( const MaterialProperty& prop, float32& outValue )
            {
                float32 arrValue[1]{};
                if ( MaterialPreviewInputsInternal::parseFloats( prop.getValueText(), arrValue ) == false )
                    return;
                outValue = MathUtil::clamp( arrValue[0], 0.0f, 1.0f );
            }

            // 머티리얼 패널의 구 미리보기를 셈합니다.
            // GPU 미리보기 창(로드맵 9 의 다중 월드 툴 창)이 오기 전까지 임시로 쓰는 것입니다. 셰이더 코드는 보지 않고 관례 이름의 값만 읽어
            /**
             * @brief 글(`"1 0 0 1"` · `"1,0,0,1"`)에서 실수를 정확히 @p N 개 읽습니다. 개수는 배열 형식이 정한다.
             * @details 모자라거나 남거나 숫자가 아닌 토큰이 있으면 false 이고 @p outArrValue 은 그대로다 — 빠진 칸을 0 으로 메우지 않는다.
             *          값을 못 읽은 행은 패널이 원문 칸으로 보여 사용자가 고치게 한다.
             */
            template <uint32 N>
            static bool parseFloats( string_view text, float32 ( &outArrValue )[N] )
            {
                return StringUtil::parseExactFloats( text, MaterialPacking::kValueSeparators, outArrValue, N );
            }

            /**
             * @brief 색 값(RGB 또는 RGBA)을 읽습니다. 알파를 적지 않은 글은 알파 1 이다 — 엔진이 색을 묶는 규칙(`MaterialPacking`)과 같은 형식이다.
             * @details 셋도 넷도 아니거나 숫자가 아닌 토큰이 있으면 false 이고 @p outArrValue 은 그대로다.
             */
            static bool parseColor( string_view text, float32 ( &outArrValue )[4] )
            {
                if ( parseFloats( text, outArrValue ) )
                    return true;
                float32 arrRGB[3]{};
                if ( parseFloats( text, arrRGB ) == false )
                    return false;
                outArrValue[0] = arrRGB[0];
                outArrValue[1] = arrRGB[1];
                outArrValue[2] = arrRGB[2];
                outArrValue[3] = 1.0f; // 알파를 적지 않은 색 — 엔진 묶기(MaterialPacking::writeNumericValue)와 같은 규칙
                return true;
            }
        };
    } // namespace

    bool MaterialPreviewInputs::parseValue( string_view text, uint32 count, bool bColor, float32 ( &outArrValue )[4] )
    {
        if ( bColor )
            return MaterialPreviewInputsInternal::parseColor( text, outArrValue );
        return count <= 4 && StringUtil::parseExactFloats( text, MaterialPacking::kValueSeparators, outArrValue, count );
    }

    MaterialPreviewInputs MaterialPreviewInputs::makeFromProperties( const vector<MaterialProperty>& listProperty )
    {
        using Internal = MaterialPreviewInputsInternal;
        MaterialPreviewInputs inputs{};
        // 기본색은 셰이더 계열마다 표준 칸 둘 가운데 하나다(`pbr_lit` 계열 Color, 툰 · 표면 계열 BaseColor). 둘 다 없으면 선언한 형식이 색인 첫 칸이다.
        const MaterialProperty* pBase = Internal::findStandard( listProperty, kMaterialStandardProperties._color );
        if ( pBase == nullptr )
            pBase = Internal::findStandard( listProperty, kMaterialStandardProperties._baseColor );
        if ( pBase == nullptr )
        {
            for ( const MaterialProperty& prop : listProperty )
            {
                if ( prop._type == MaterialPropertyType::Color )
                {
                    pBase = &prop;
                    break;
                }
            }
        }
        if ( pBase != nullptr )
            Internal::parseLinearColor( *pBase, inputs._baseColor );
        const MaterialProperty* pEmissive  = Internal::findStandard( listProperty, kMaterialStandardProperties._emissiveColor );
        const MaterialProperty* pRoughness = Internal::findStandard( listProperty, kMaterialStandardProperties._roughness );
        const MaterialProperty* pMetallic  = Internal::findStandard( listProperty, kMaterialStandardProperties._metallic );
        if ( pEmissive != nullptr )
            Internal::parseLinearColor( *pEmissive, inputs._emissive );
        if ( pRoughness != nullptr )
            Internal::parseUnitScalar( *pRoughness, inputs._roughness );
        if ( pMetallic != nullptr )
            Internal::parseUnitScalar( *pMetallic, inputs._metallic );
        return inputs;
    }

    float3 MaterialPreviewInputs::shadePoint( const MaterialPreviewInputs& inputs, float32 nx, float32 ny )
    {
        const float32 radiusSq = nx * nx + ny * ny;
        if ( radiusSq > 1.0f )
            return float3{ 0.0f, 0.0f, 0.0f };

        // 화면 좌표(아래가 +y)를 오른손 법선(위가 +y, 보는 쪽이 +z)으로 바꾼다.
        const float32 normalX = nx;
        const float32 normalY = -ny;
        const float32 normalZ = MathUtil::sqrt( 1.0f - radiusSq );

        // 빛은 왼쪽 위 앞에서 온다(언리얼 · 유니티 미리보기의 기본 구도).
        const float32 lightLength = MathUtil::sqrt( 0.5f * 0.5f + MaterialPreviewInputsInternal::kPreviewLightY * MaterialPreviewInputsInternal::kPreviewLightY + MaterialPreviewInputsInternal::kPreviewLightZ * MaterialPreviewInputsInternal::kPreviewLightZ );
        const float32 lightX      = -0.5f / lightLength;
        const float32 lightY      = MaterialPreviewInputsInternal::kPreviewLightY / lightLength;
        const float32 lightZ      = MaterialPreviewInputsInternal::kPreviewLightZ / lightLength;
        const float32 diffuse     = MathUtil::max( 0.0f, normalX * lightX + normalY * lightY + normalZ * lightZ );

        // 블린-퐁 하이라이트 — 거칠수록 넓고 약하다. 금속은 하이라이트가 기본색을 띤다.
        float32       halfX      = lightX;
        float32       halfY      = lightY;
        float32       halfZ      = lightZ + 1.0f;
        const float32 halfLength = MathUtil::sqrt( halfX * halfX + halfY * halfY + halfZ * halfZ );
        halfX /= halfLength;
        halfY /= halfLength;
        halfZ /= halfLength;
        const float32 smoothness = 1.0f - inputs._roughness;
        const float32 exponent   = 2.0f + smoothness * smoothness * MaterialPreviewInputsInternal::kSpecularExponentRange;
        const float32 specular   = MathUtil::pow( MathUtil::max( 0.0f, normalX * halfX + normalY * halfY + normalZ * halfZ ), exponent ) * ( MaterialPreviewInputsInternal::kNonMetalReflectance + MaterialPreviewInputsInternal::kSpecularSmoothnessRange * smoothness ) *
                                   ( diffuse > 0.0f ? 1.0f : 0.0f );

        const float32 diffuseWeight = 1.0f - inputs._metallic;
        float32       arrChannel[3]{ inputs._baseColor._x, inputs._baseColor._y, inputs._baseColor._z };
        const float32 arrEmissive[3]{ inputs._emissive._x, inputs._emissive._y, inputs._emissive._z };
        for ( uint32 channel = 0; channel < 3; ++channel )
        {
            const float32 base         = arrChannel[channel];
            const float32 specularTint = MaterialPreviewInputsInternal::kNonMetalReflectance + ( base - MaterialPreviewInputsInternal::kNonMetalReflectance ) * inputs._metallic;
            const float32 linear       = base * diffuseWeight * ( MaterialPreviewInputsInternal::kAmbient + diffuse ) + specular * specularTint * MaterialPreviewInputsInternal::kSpecularBoost + arrEmissive[channel];
            arrChannel[channel]        = Color::encodeSRGB( MathUtil::saturate( linear ) );
        }
        return float3{ arrChannel[0], arrChannel[1], arrChannel[2] };
    }

    float32 MaterialPreviewInputs::computeMeanRedMinusBlue( const MaterialPreviewInputs& inputs )
    {
        float32 sum{ 0.0f };
        uint32  sampleCount{ 0 };
        for ( int32 sampleY = 0; sampleY < MaterialPreviewInputsInternal::kSampleSide; ++sampleY )
        {
            for ( int32 sampleX = 0; sampleX < MaterialPreviewInputsInternal::kSampleSide; ++sampleX )
            {
                const float32 nx = ( static_cast<float32>( sampleX ) + 0.5f ) / static_cast<float32>( MaterialPreviewInputsInternal::kSampleSide ) * 2.0f - 1.0f;
                const float32 ny = ( static_cast<float32>( sampleY ) + 0.5f ) / static_cast<float32>( MaterialPreviewInputsInternal::kSampleSide ) * 2.0f - 1.0f;
                if ( nx * nx + ny * ny > 1.0f )
                    continue;
                const float3 color = shadePoint( inputs, nx, ny );
                sum += ( color._x - color._z ) * MaterialPreviewInputsInternal::kByteScale;
                ++sampleCount;
            }
        }
        return sampleCount > 0 ? sum / static_cast<float32>( sampleCount ) : 0.0f;
    }
} // namespace sw::editor
