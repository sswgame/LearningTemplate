#include "pch.h"

#include "Engine/Rendering/Graphics/Material/MaterialPacking.h"

#include "Core/Container/EnumArray.h"
#include "Core/Math/Color.h"
#include "Core/Math/MathUtil.h"
#include "Core/Memory/Memory.h"
#include "Core/String/StringBuilder.h"
#include "Core/String/StringUtil.h"

#include "Engine/Base/Subsystem/EngineSubsystems.h"
#include "Engine/Rendering/Graphics/Material/Material.h"
#include "Engine/Rendering/Graphics/RHI/RHIHandle.h"
#include "Engine/Rendering/Graphics/Shader/Reflection/ShaderReflectionData.h"

#include "Foundation/Reflection/EnumNameCache.h"
#include "Foundation/Reflection/TypeInfo.h"
#include "Foundation/Reflection/TypeRegistry.h"

namespace sw
{
    namespace
    {
        struct MaterialPackingInternal
        {
            static constexpr uint32 kMaxValueWords = 16; ///< 값 하나가 차지하는 가장 많은 32 비트 낱말(4×4 행렬)
            static constexpr uint32 kRegisterBytes = 16; ///< 상수 버퍼의 레지스터(float4) 하나
            static constexpr uint32 kMatrixBytes   = 64;

            /** @brief 종류의 별칭(유니티 · 언리얼 이름)입니다. 정식 이름은 열거자 이름이고 크기는 `MaterialPropertyTypeInfo` 가 든다. */
            struct PropertyTypeAlias
            {
                const utf8*          _pName;
                MaterialPropertyType _type;
            };

            static constexpr PropertyTypeAlias kArrPropertyTypeAlias[] = {
                {      "Scalar",       MaterialPropertyType::Float},
                {      "Vector",      MaterialPropertyType::Float4},
                {     "Vector2",      MaterialPropertyType::Float2},
                {     "Vector3",      MaterialPropertyType::Float3},
                {     "Vector4",      MaterialPropertyType::Float4},
                {      "Matrix",    MaterialPropertyType::Float4x4},
                {     "Integer",         MaterialPropertyType::Int},
                {      "Toggle",        MaterialPropertyType::Bool},
                {"StaticSwitch",     MaterialPropertyType::Keyword},
                {     "Cubemap", MaterialPropertyType::TextureCube},
                {      "Volume",   MaterialPropertyType::Texture3D},
            };

            /** @brief 종류의 성질입니다. 열거 밖 값이면 nullptr 입니다. */
            static const MaterialPropertyTypeInfo* findTypeInfo( MaterialPropertyType type )
            {
                return type < MaterialPropertyType::Count ? &EnumNameCache::getEnumData<MaterialPropertyTypeInfo>( type ) : nullptr;
            }

            /** @brief `_enumType` 이 가리키는 리플렉션 enum 입니다. 타입 이름은 찾기만 한다(에셋 글을 전역 이름 표에 넣지 않는다). */
            static const EnumInfo* findReflectedEnum( const MaterialProperty& prop )
            {
                if ( prop._enumType.empty() )
                    return nullptr;
                const hashed_string typeName = hashed_string::findInterned( prop._enumType );
                return typeName.empty() ? nullptr : engine::EngineScopeUtil::getSubsystem<TypeRegistry>().findEnum( typeName );
            }

            /**
             * @brief 이름 · 숫자 토큰 하나를 값으로 읽습니다. 모르는 토큰이면 false 입니다.
             * @details 파일의 `_enumEntries` 이름(철자 그대로)이 먼저다. 리플렉션 enum 이 있으면 `EnumInfo::tryParseText`(이름 · ValueAlias ·
             *          알려진 값의 숫자)이고, 없으면 숫자 리터럴을 받는다.
             */
            [[nodiscard]] static bool tryParseEnumToken( const MaterialProperty& prop, const EnumInfo* pInfo, string_view token, int64& outValue )
            {
                for ( const MaterialEnumEntry& enumEntry : prop._listEnumEntry )
                {
                    if ( StringUtil::equals( token, enumEntry._name.c_str() ) )
                    {
                        outValue = enumEntry._value;
                        return true;
                    }
                }
                if ( pInfo != nullptr )
                    return pInfo->tryParseText( token, outValue );
                return StringUtil::parseInt64( token, outValue, 0 );
            }

            /**
             * @brief Enum · BitFlag 값 글을 읽습니다. 모르는 이름 · 토큰이나 표식 값(`Invalid` · `Count`)이 하나라도 있으면 false 입니다.
             * @details 비트플래그는 `|` · `,` 로 나눈 토큰마다 읽어 합친다. 빈 글은 0 이다(값을 적지 않은 프로퍼티). 실패하면 부르는 쪽이
             *          경고하고 쓰지 않는다 — 버퍼의 앞 값이 남는다.
             */
            [[nodiscard]] static bool tryParseEnumOrFlags( const MaterialProperty& prop, string_view value, bool bBitFlagMode, int64& outValue )
            {
                const string_view trimmed = StringUtil::trim( value );
                if ( trimmed.empty() )
                {
                    outValue = 0;
                    return true;
                }

                const EnumInfo* pInfo = findReflectedEnum( prop );
                int64           result{ 0 };
                if ( bBitFlagMode || prop._type == MaterialPropertyType::BitFlag )
                {
                    for ( const string_view part : StringUtil::split( trimmed, "|,", StringUtil::kSplitDropEmpty ) )
                    {
                        const string_view token = StringUtil::trim( part );
                        if ( token.empty() )
                            continue;
                        int64 tokenValue{ 0 };
                        if ( tryParseEnumToken( prop, pInfo, token, tokenValue ) == false )
                            return false;
                        result |= tokenValue;
                    }
                }
                else if ( tryParseEnumToken( prop, pInfo, trimmed, result ) == false )
                {
                    return false;
                }

                if ( pInfo != nullptr && pInfo->isValidValue( result ) == false )
                    return false;
                outValue = result;
                return true;
            }

            /**
             * @brief ChannelMask 글(`RGBA` 글자 조합 · 0..15 숫자)을 비트 마스크로 읽습니다. 빈 글은 네 채널 모두입니다(값을 적지 않은 프로퍼티).
             * @details 모르는 글자나 넷을 넘는 비트는 false 입니다 — 오타가 조용히 네 채널이 되지 않는다(Bool · Enum · Range 와 같은 규칙).
             */
            [[nodiscard]] static bool tryParseChannelMask( string_view value, uint32& outMask )
            {
                constexpr uint32  kAllChannels = 0xFu;
                const string_view trimmedValue = StringUtil::trim( value );
                if ( trimmedValue.empty() )
                {
                    outMask = kAllChannels;
                    return true;
                }

                // 숫자
                uint64 numericValue{ 0 };
                if ( StringUtil::parseUint64( trimmedValue, numericValue, 0 ) )
                {
                    if ( numericValue > kAllChannels )
                        return false;
                    outMask = static_cast<uint32>( numericValue );
                    return true;
                }

                uint32 mask{ 0 };
                for ( utf8 charByte : trimmedValue )
                {
                    switch ( CharUtil::toUpper( charByte ) )
                    {
                        case 'R':
                        {
                            mask |= 1u;
                            break;
                        }
                        case 'G':
                        {
                            mask |= 2u;
                            break;
                        }
                        case 'B':
                        {
                            mask |= 4u;
                            break;
                        }
                        case 'A':
                        {
                            mask |= 8u;
                            break;
                        }
                        default:
                        {
                            return false;
                        }
                    }
                }
                outMask = mask;
                return true;
            }

            /**
             * @brief 확보된 칸(`packSize`) 안에 들어갈 때만 씁니다.
             * @details `writeNumericValue` 뿐 아니라 switch 안에서 직접 `Memory::copy` 하는 형제 경로들도 이것을 거쳐야 합니다.
             *          칸 크기는 셰이더 리플렉션이 정하고(`ShaderVariableInfo::_size`) 쓰는 크기는
             *          `_shaderType`(리플렉션 전에는 `getDefaultShaderTypeFor`)이 정하므로 둘이 어긋날 수 있습니다.
             *          예를 들어 셰이더가 `uint`(4바이트)로 선언한 자리에 `_shaderType` 이
             *          `Float4` 인 `ChannelMask` 를 쓰면 4바이트 칸에 16바이트를 씁니다.
             *          조용히 넘치는 대신 쓰지 않고 false 를 반환합니다(부르는 쪽이 경고합니다).
             */
            [[nodiscard]] static bool writeBoundedValue( void* pDestination, size_t packSize, const void* pSource, size_t byteCount )
            {
                const bool bInvalidBoundedWrite = pDestination == nullptr || pSource == nullptr || byteCount > packSize;
                if ( bInvalidBoundedWrite )
                    return false;
                Memory::copy( pDestination, pSource, byteCount );
                return true;
            }

            /**
             * @brief sRGB 로 적은 색 칸이면 true 입니다. 셰이더에 쓰기 전에 RGB 를 선형으로 푼다(`Color` 의 적는 색 규칙).
             * @details 유니티 선형 작업 공간의 `Material.SetColor` 와 같다. HDR 색(`bHdr`)은 언리얼 VectorParameter · 유니티 [HDR] 처럼 선형으로 적으므로 풀지 않고,
             *          `bSrgb="0"` 칸(마스크 · 비율)도 그대로 간다.
             */
            static bool isSRGBColor( const MaterialProperty& prop ) { return prop._type == MaterialPropertyType::Color && prop._bSRGB != 0 && prop._bHDR == 0; }

            /** @brief 앞 세 float 칸(@p wordCount 개까지)을 sRGB 에서 선형으로 바꿉니다. 알파 칸은 건드리지 않는다. */
            static void decodeSRGBWords( float32* pWord, uint32 wordCount )
            {
                const float3  linear = Color::decodeSRGB( float3{ pWord[0], wordCount > 1 ? pWord[1] : 0.0f, wordCount > 2 ? pWord[2] : 0.0f } );
                const float32 arrLinear[3]{ linear._x, linear._y, linear._z };
                for ( uint32 index = 0; index < wordCount && index < 3; ++index )
                {
                    pWord[index] = arrLinear[index];
                }
            }

            /**
             * @brief 숫자 글을 셰이더 타입의 칸들로 씁니다. 색인지는 @p cpuType 이 정한다 — 색의 셰이더 타입은 `Float4` 라(`getDefaultShaderTypeFor` · 리플렉션 · XML) 셰이더 타입으로는 가릴 수 없다.
             * @param bDecodeSRGB `isSRGBColor` — 읽은 RGB 를 선형으로 풀어 쓴다.
             */
            [[nodiscard]] static bool writeNumericValue( void* pDestination, size_t packSize, MaterialPropertyType cpuType, MaterialPropertyType shaderType, string_view value, bool bDecodeSRGB )
            {
                const MaterialPropertyTypeInfo* const pShaderInfo           = findTypeInfo( shaderType );
                const uint32                          need                  = pShaderInfo != nullptr ? pShaderInfo->_size : 0u;
                const bool                            bInvalidPackArguments = need == 0 || packSize < need || pDestination == nullptr;
                if ( bInvalidPackArguments )
                    return false;

                // 성분 종류는 종류의 값이다(셰이더 타입은 `getDefaultShaderTypeFor` · 리플렉션이 정해 늘 수 칸 종류다).
                const ShaderScalarType scalar           = pShaderInfo->_scalar;
                const bool             bFloatPackedType = scalar == ShaderScalarType::Float;
                const bool             bUintPackedType  = scalar == ShaderScalarType::Uint;
                const uint32           count            = need / 4;
                const bool             bKnownType       = bFloatPackedType || bUintPackedType || scalar == ShaderScalarType::Int;
                if ( bKnownType == false || count > kMaxValueWords )
                    return false;

                // 칸을 모두 읽은 뒤 한 번에 쓴다 — 못 읽은 칸이 있으면 0 으로 채우지 않고 버퍼를 건드리지 않은 채 실패한다. 글이 모자란 칸은 기본값(색의 알파는 1)이다.
                const vector<string_view> listToken = StringUtil::split( value, MaterialPacking::kValueSeparators, StringUtil::kSplitDropEmpty );
                uint32                    arrWord[kMaxValueWords]{};
                for ( uint32 wordIndex = 0; wordIndex < count; ++wordIndex )
                {
                    if ( wordIndex >= listToken.size() )
                    {
                        const float32 alpha = 1.0f;
                        if ( wordIndex == 3 && cpuType == MaterialPropertyType::Color )
                            Memory::copy( &arrWord[wordIndex], &alpha, sizeof( alpha ) );
                        continue;
                    }
                    bool bRead{ false };
                    if ( bFloatPackedType )
                    {
                        float32 component{ 0.0f };
                        bRead = StringUtil::parseFloat( listToken[wordIndex], component );
                        Memory::copy( &arrWord[wordIndex], &component, sizeof( component ) );
                    }
                    else if ( bUintPackedType )
                    {
                        uint64 component{ 0 };
                        bRead              = StringUtil::parseUint64( listToken[wordIndex], component, StringUtil::kDecimalBase ) && component <= MathUtil::kMaxUInt32; // 넘치는 값이 잘려 다른 값이 되지 않는다
                        arrWord[wordIndex] = static_cast<uint32>( component );
                    }
                    else
                    {
                        int32 component{ 0 };
                        bRead = StringUtil::parseInt( listToken[wordIndex], component, StringUtil::kDecimalBase );
                        Memory::copy( &arrWord[wordIndex], &component, sizeof( component ) );
                    }
                    if ( bRead == false )
                    {
                        SW_LOG_ERROR_ID( "Material.VectorNumberUnreadable", "Material value '%#' has an unreadable number '%#'", value, listToken[wordIndex] );
                        return false;
                    }
                }
                if ( bDecodeSRGB && bFloatPackedType )
                {
                    float32      arrFloat[3]{};
                    const uint32 colorWords = MathUtil::min( count, 3u );
                    Memory::copy( arrFloat, arrWord, colorWords * sizeof( float32 ) );
                    decodeSRGBWords( arrFloat, colorWords );
                    Memory::copy( arrWord, arrFloat, colorWords * sizeof( float32 ) );
                }
                Memory::copy( pDestination, arrWord, need );
                return true;
            }
            // `packPropertyIntoBuffer` 의 종류별 쓰기 — 셰이더 타입에 맞는 바이트를 pDestination 의 packSize 안에 쓴다.

            /** @brief Bool — 셰이더가 float(Range 포함)면 1.0 · 0.0, 아니면 1 · 0 입니다. 읽지 못한 글이면 false 입니다. */
            [[nodiscard]] static bool packBool( const MaterialProperty& prop, string_view value, MaterialPropertyType shaderType, uint8* pDestination, uint32 packSize )
            {
                bool bValue{ false };
                if ( MaterialPacking::parseBoolToken( value, prop._name, "Material.BooleanValueUnreadable", bValue ) == false )
                    return false;
                const uint32 boolValue = bValue ? 1u : 0u;
                if ( shaderType == MaterialPropertyType::Float || shaderType == MaterialPropertyType::Range )
                {
                    const float32 floatValue = boolValue != 0 ? 1.0f : 0.0f;
                    return writeBoundedValue( pDestination, packSize, &floatValue, sizeof( floatValue ) );
                }
                return writeBoundedValue( pDestination, packSize, &boolValue, sizeof( boolValue ) );
            }

            /** @brief Enum · BitFlag — 열거자 이름(BitFlag 면 `|` 조합)을 값으로 풀어 셰이더 타입(Int · Float · Uint)으로 씁니다. 모르는 이름이면 false 입니다. */
            [[nodiscard]] static bool packEnumValue( const MaterialProperty& prop, string_view value, MaterialPropertyType shaderType, bool bFlags, uint8* pDestination, uint32 packSize )
            {
                int64 enumValue{ 0 };
                if ( tryParseEnumOrFlags( prop, value, bFlags, enumValue ) == false )
                {
                    SW_LOG_WARNING_ID( "Material.UnknownEnumValue", "Material parameter '%#' has an unknown enum value '%#' - value kept", prop._name, value );
                    return false;
                }
                if ( bFlags == false && shaderType == MaterialPropertyType::Int )
                {
                    const int32 intValue = static_cast<int32>( enumValue );
                    return writeBoundedValue( pDestination, packSize, &intValue, sizeof( intValue ) );
                }
                if ( bFlags == false && shaderType == MaterialPropertyType::Float )
                {
                    const float32 floatValue = static_cast<float32>( enumValue );
                    return writeBoundedValue( pDestination, packSize, &floatValue, sizeof( floatValue ) );
                }
                const uint32 uEnumValue = static_cast<uint32>( enumValue );
                return writeBoundedValue( pDestination, packSize, &uEnumValue, sizeof( uEnumValue ) );
            }

            [[nodiscard]] static bool packEnum( const MaterialProperty& prop, string_view value, MaterialPropertyType shaderType, uint8* pDestination, uint32 packSize )
            {
                return packEnumValue( prop, value, shaderType, false, pDestination, packSize );
            }

            [[nodiscard]] static bool packBitFlag( const MaterialProperty& prop, string_view value, MaterialPropertyType shaderType, uint8* pDestination, uint32 packSize )
            {
                return packEnumValue( prop, value, shaderType, true, pDestination, packSize );
            }

            /** @brief ChannelMask — 셰이더가 float4 면 채널마다 1.0 · 0.0, 아니면 비트 마스크입니다. 읽지 못한 글이면 false 입니다. */
            [[nodiscard]] static bool packChannelMask( const MaterialProperty& prop, string_view value, MaterialPropertyType shaderType, uint8* pDestination, uint32 packSize )
            {
                uint32 mask{ 0 };
                if ( tryParseChannelMask( value, mask ) == false )
                {
                    SW_LOG_ERROR_ID( "Material.ChannelMaskUnreadable", "Material parameter '%#' has an unreadable channel mask '%#'", prop._name, value );
                    return false;
                }
                if ( shaderType == MaterialPropertyType::Float4 )
                {
                    float32 arrComp[4] = {
                        ( mask & 1 ) != 0 ? 1.0f : 0.0f,
                        ( mask & 2 ) != 0 ? 1.0f : 0.0f,
                        ( mask & 4 ) != 0 ? 1.0f : 0.0f,
                        ( mask & 8 ) != 0 ? 1.0f : 0.0f,
                    };
                    return writeBoundedValue( pDestination, packSize, arrComp, sizeof( arrComp ) );
                }
                return writeBoundedValue( pDestination, packSize, &mask, sizeof( mask ) );
            }

            /**
             * @brief 텍스처 — 붙은 텍스처의 bindless 인덱스입니다(_value 에 숫자를 적어 덮어쓰는 것도 허용한다).
             * @details 붙은 텍스처가 없으면 0 이 아니라 kInvalidIndex 를 넣는다. 0 은 Vulkan 에서 첫 번째 텍스처라는 유효한 인덱스다(DX12 는 0 을
             *          null 텍스처로 비워 둔다 — D3D12RHIDevice::kNullTextureBindlessIndex). 셰이더의 Bindless::sampleIndex 는 kInvalidIndex 를 "텍스처 없음" 으로 처리한다.
             */
            [[nodiscard]] static bool packTexture( const MaterialProperty& prop, string_view value, MaterialPropertyType /*shaderType*/, uint8* pDestination, uint32 packSize )
            {
                uint32 textureIndex = prop._textureIndex;
                if ( textureIndex == kInvalidDescriptorIndex && value.empty() == false )
                {
                    uint64 parsedIndex{ 0 };
                    if ( StringUtil::parseUint64( value, parsedIndex, 0 ) && parsedIndex <= MathUtil::kMaxUInt32 ) // 넘치는 값이 잘려 유효한 인덱스가 되지 않는다
                        textureIndex = static_cast<uint32>( parsedIndex );
                }
                return writeBoundedValue( pDestination, packSize, &textureIndex, sizeof( textureIndex ) );
            }

            /** @brief Range — float 로 읽어 [min, max] 로 자릅니다(min < max 일 때). 못 읽는 글(빈 글 포함)이면 0 으로 쓰지 않고 false 입니다. */
            [[nodiscard]] static bool packRange( const MaterialProperty& prop, string_view value, MaterialPropertyType /*shaderType*/, uint8* pDestination, uint32 packSize )
            {
                float32 floatValue{ 0.0f };
                if ( StringUtil::parseFloat( value, floatValue ) == false )
                {
                    SW_LOG_ERROR_ID( "Material.ParameterNumberUnreadable", "Material parameter '%#' has an unreadable number '%#'", prop._name, value );
                    return false;
                }
                if ( prop._min < prop._max )
                    floatValue = MathUtil::clamp( floatValue, prop._min, prop._max );
                return writeBoundedValue( pDestination, packSize, &floatValue, sizeof( floatValue ) );
            }

            /** @brief 프로퍼티의 셰이더 타입입니다. 비어 있으면(리플렉션 전) 종류의 기본입니다. */
            static MaterialPropertyType resolveShaderType( const MaterialProperty& prop )
            {
                return prop._shaderType != MaterialPropertyType::Unknown ? prop._shaderType : MaterialPacking::getDefaultShaderTypeFor( prop._type );
            }

            /** @brief 칸 크기입니다. 프로퍼티 크기가 먼저이고, 없으면 셰이더 타입의 크기(모르면 4)입니다. */
            static uint32 resolvePackSize( const MaterialProperty& prop, MaterialPropertyType shaderType )
            {
                if ( prop._size != 0 )
                    return prop._size;
                const uint32 packSize = MaterialPacking::computePackedSizeOf( shaderType );
                return packSize != 0 ? packSize : 4u;
            }

            /** @brief 숫자 종류 — 글을 그대로 셰이더 타입의 칸으로 읽습니다(`writeNumericValue`). 색은 sRGB 면 선형으로 풉니다. */
            [[nodiscard]] static bool packNumeric( const MaterialProperty& prop, string_view value, MaterialPropertyType shaderType, uint8* pDestination, uint32 packSize )
            {
                return writeNumericValue( pDestination, packSize, prop._type, shaderType, value, isSRGBColor( prop ) );
            }

            /** @brief CB 에 들어가지 않거나(Keyword) 모르는 종류 — 쓰지 않습니다. */
            [[nodiscard]] static bool packNone( const MaterialProperty& /*prop*/, string_view /*value*/, MaterialPropertyType /*shaderType*/, uint8* /*pDestination*/, uint32 /*packSize*/ )
            {
                return false;
            }

            /** @brief 값 글 @p value 를 셰이더 타입 @p shaderType 에 맞는 바이트로 @p pDestination 의 @p packSize 안에 쓰는 함수입니다. */
            using PackFunction = bool ( * )( const MaterialProperty& prop, string_view value, MaterialPropertyType shaderType, uint8* pDestination, uint32 packSize );

            static constexpr auto kPackTable = EnumArray<MaterialPackType, PackFunction>::makeKeyed( {
                {       MaterialPackType::None,        &packNone},
                {    MaterialPackType::Numeric,     &packNumeric},
                {       MaterialPackType::Bool,        &packBool},
                {      MaterialPackType::Range,       &packRange},
                {       MaterialPackType::Enum,        &packEnum},
                {    MaterialPackType::BitFlag,     &packBitFlag},
                {MaterialPackType::ChannelMask, &packChannelMask},
                {    MaterialPackType::Texture,     &packTexture},
            } );

            /**
             * @brief 성분 종류 @p scalar 이고 패킹 크기가 @p byteSize 인 셰이더 타입입니다. 종류 가운데 자기 자신이 기본 셰이더 타입이고(별칭 `Color` · `Range` · `Bool` 은 뺀다) 성분 종류와 크기가 맞는 것이다.
             *        불리언 변수는 4 바이트 uint 칸이라 uint 종류를 쓴다. 맞는 종류가 없으면 `Unknown` 입니다. @p scalar 는 알려진 종류여야 한다.
             */
            static MaterialPropertyType findShaderTypeOfSize( ShaderScalarType scalar, uint32 byteSize )
            {
                const ShaderScalarType typeScalar = scalar == ShaderScalarType::Bool ? ShaderScalarType::Uint : scalar;
                for ( const MaterialPropertyType type : EnumRange<MaterialPropertyType>() )
                {
                    const MaterialPropertyTypeInfo& info         = EnumNameCache::getEnumData<MaterialPropertyTypeInfo>( type );
                    const bool                      bSelfDefault = info._defaultShaderType == type;
                    const bool                      bSameShape   = info._scalar == typeScalar && info._size == byteSize;
                    if ( bSelfDefault && bSameShape )
                        return type;
                }
                return MaterialPropertyType::Unknown;
            }

            /** @brief `packFloatsIntoBuffer` · `packLinearColorIntoBuffer` 의 몸통입니다. @p bDecodeSRGB 면 앞 세 칸을 sRGB 에서 선형으로 푼다. */
            static bool packFloats( const MaterialProperty& prop, const float32* pValue, uint32 count, bool bDecodeSRGB, vector<uint8>& buffer )
            {
                const MaterialPropertyType            shaderType  = resolveShaderType( prop );
                const MaterialPropertyTypeInfo* const pShaderInfo = findTypeInfo( shaderType );
                bool                                  bFinite{ true };
                for ( uint32 index = 0; index < count; ++index )
                {
                    bFinite = bFinite && MathUtil::isFinite( pValue[index] );
                }
                const bool bFloatShaderType = pShaderInfo != nullptr && pShaderInfo->_scalar == ShaderScalarType::Float;
                const bool bPlainFloats     = bFloatShaderType && MaterialPacking::isNumericType( prop._type );
                const bool bRange           = prop._type == MaterialPropertyType::Range && count == 1;
                // 글로 읽어야 뜻이 같은 경우(불리언 · 열거 · 정수 칸, 글이 거절하는 NaN · 무한)는 글로 간다. 최단 왕복 글이라 float 칸은 어느 길이든 같은 비트다.
                const bool bFloatLayout = bPlainFloats || bRange;
                if ( bFinite == false || bFloatLayout == false )
                    return MaterialPacking::packValueIntoBuffer( prop, MaterialPacking::formatFloats( pValue, count ), buffer );

                const uint32 packSize = resolvePackSize( prop, shaderType );
                if ( buffer.size() < prop._offset + packSize )
                    buffer.resize( prop._offset + packSize, 0 );
                uint8* pDestination = buffer.data() + prop._offset;
                if ( bRange )
                {
                    const float32 floatValue = prop._min < prop._max ? MathUtil::clamp( pValue[0], prop._min, prop._max ) : pValue[0];
                    return writeBoundedValue( pDestination, packSize, &floatValue, sizeof( floatValue ) );
                }

                const uint32 need = pShaderInfo->_size; // Range 가 아니면 float 셰이더 타입이라 있다
                if ( need == 0 || packSize < need )
                    return false;
                // 모자란 칸의 규칙은 `writeNumericValue` 와 같다(0, 색의 알파는 1).
                float32      arrWord[kMaxValueWords]{};
                const uint32 wordCount = need / 4;
                for ( uint32 index = 0; index < wordCount && index < count; ++index )
                {
                    arrWord[index] = pValue[index];
                }
                const bool bAlphaNotGiven = count <= 3 && wordCount > 3;
                if ( bAlphaNotGiven && prop._type == MaterialPropertyType::Color )
                    arrWord[3] = 1.0f;
                if ( bDecodeSRGB )
                    decodeSRGBWords( arrWord, MathUtil::min( wordCount, 3u ) );
                Memory::copy( pDestination, arrWord, need );
                return true;
            }
        };
    } // namespace

    MaterialPropertyType MaterialPacking::stringToType( string_view str, uint32& outSize )
    {
        MaterialPropertyType type = MaterialPropertyType::Unknown;
        for ( const MaterialPropertyType candidate : EnumRange<MaterialPropertyType>() )
        {
            if ( candidate != MaterialPropertyType::Unknown && StringUtil::equals( str, EnumNameCache::getEnumName( candidate ) ) )
                type = candidate;
        }
        for ( const MaterialPackingInternal::PropertyTypeAlias& alias : MaterialPackingInternal::kArrPropertyTypeAlias )
        {
            if ( StringUtil::equals( str, alias._pName ) )
                type = alias._type;
        }
        outSize = computePackedSizeOf( type );
        return type;
    }

    const utf8* MaterialPacking::typeToString( MaterialPropertyType type )
    {
        return type < MaterialPropertyType::Count ? EnumNameCache::getEnumName( type ) : "Unknown";
    }

    uint32 MaterialPacking::computePackedSizeOf( MaterialPropertyType type )
    {
        const MaterialPropertyTypeInfo* const pInfo = MaterialPackingInternal::findTypeInfo( type );
        return pInfo != nullptr ? pInfo->_size : 0u;
    }

    uint32 MaterialPacking::getFloatComponentCount( MaterialPropertyType type )
    {
        const MaterialPropertyTypeInfo* const pInfo = MaterialPackingInternal::findTypeInfo( type );
        if ( pInfo == nullptr )
            return 0;
        constexpr uint32 kMaxVectorComponents = 4; // 벡터 한 줄 — `Float4x4` 는 실수여도 벡터 값으로 쓰지 않는다
        const uint32     count                = pInfo->_size / static_cast<uint32>( sizeof( float32 ) );
        const bool       bFloatVector         = pInfo->_scalar == ShaderScalarType::Float && count <= kMaxVectorComponents;
        return bFloatVector ? count : 0u;
    }

    bool MaterialPacking::isTextureType( MaterialPropertyType type )
    {
        const MaterialPropertyTypeInfo* const pInfo = MaterialPackingInternal::findTypeInfo( type );
        return pInfo != nullptr && pInfo->_packType == MaterialPackType::Texture;
    }

    bool MaterialPacking::isNonBufferType( MaterialPropertyType type )
    {
        return type == MaterialPropertyType::Keyword;
    }

    bool MaterialPacking::isNumericType( MaterialPropertyType type )
    {
        const MaterialPropertyTypeInfo* const pInfo = MaterialPackingInternal::findTypeInfo( type );
        return pInfo != nullptr && pInfo->_packType == MaterialPackType::Numeric;
    }

    MaterialPropertyType MaterialPacking::getDefaultShaderTypeFor( MaterialPropertyType cpuType )
    {
        const MaterialPropertyTypeInfo* const pInfo = MaterialPackingInternal::findTypeInfo( cpuType );
        return pInfo != nullptr ? pInfo->_defaultShaderType : cpuType;
    }

    MaterialPropertyType MaterialPacking::shaderTypeFromReflection( const ShaderVariableInfo& variable )
    {
        const bool bKnownScalar = variable._scalar != ShaderScalarType::Unknown && variable._scalar < ShaderScalarType::Count;
        const bool bVectorShape = variable.isMatrix() == false && 1 <= variable._columns && variable._columns <= 4;
        if ( bKnownScalar && bVectorShape )
            return MaterialPackingInternal::findShaderTypeOfSize( variable._scalar, variable._columns * static_cast<uint32>( sizeof( uint32 ) ) );
        const bool bFourByFour = variable._rows == 4 && variable._columns == 4;
        if ( variable._scalar == ShaderScalarType::Float && bFourByFour )
            return MaterialPropertyType::Float4x4;
        // 성분을 모르거나(구조체 · 64 비트) 4 × 4 가 아닌 행렬이면 크기가 같은 실수 종류로 고른다(크기는 `MaterialPropertyTypeInfo` 의 칸 하나다)
        return MaterialPackingInternal::findShaderTypeOfSize( ShaderScalarType::Float, variable._size );
    }

    uint32 MaterialPacking::alignOffset( uint32 offset, uint32 typeSize )
    {
        uint32 align = 4;
        if ( 4 < typeSize && typeSize <= MaterialPackingInternal::kRegisterBytes )
            align = MaterialPackingInternal::kRegisterBytes;
        if ( typeSize == MaterialPackingInternal::kMatrixBytes )
            align = MaterialPackingInternal::kRegisterBytes;
        return MathUtil::align( offset, align );
    }

    bool MaterialPacking::parseBoolToken( string_view token, string_view name, const utf8* pID, bool& outbValue )
    {
        bool bValue{ false };
        if ( StringUtil::trim( token ).empty() || StringUtil::tryParseBool( token, bValue ) == false )
        {
            SW_LOG_WRITE( sw::LogLevel::Error, pID, "Material value '%#' has an unreadable boolean '%#'", name, token );
            return false;
        }
        outbValue = bValue;
        return true;
    }

    void MaterialPacking::resolvePackedLayout( MaterialProperty& inoutProp )
    {
        inoutProp._shaderType = MaterialPackingInternal::resolveShaderType( inoutProp );
        inoutProp._size       = MaterialPackingInternal::resolvePackSize( inoutProp, inoutProp._shaderType );
    }

    bool MaterialPacking::packPropertyIntoBuffer( MaterialProperty& prop, vector<uint8>& buffer )
    {
        if ( MaterialPacking::isNonBufferType( prop._type ) )
        {
            prop._size = 0;
            return true;
        }

        resolvePackedLayout( prop );
        return packValueIntoBuffer( prop, prop._value, buffer );
    }

    bool MaterialPacking::packTextureIndexIntoBuffer( const MaterialProperty& prop, uint32 textureIndex, vector<uint8>& buffer )
    {
        if ( isTextureType( prop._type ) == false )
            return false;

        const uint32 packSize = MaterialPackingInternal::resolvePackSize( prop, MaterialPackingInternal::resolveShaderType( prop ) );
        if ( buffer.size() < prop._offset + packSize )
            buffer.resize( prop._offset + packSize, 0 );
        return MaterialPackingInternal::writeBoundedValue( buffer.data() + prop._offset, packSize, &textureIndex, sizeof( textureIndex ) );
    }

    bool MaterialPacking::packValueIntoBuffer( const MaterialProperty& prop, string_view value, vector<uint8>& buffer )
    {
        if ( MaterialPacking::isNonBufferType( prop._type ) )
            return true;

        const MaterialPropertyType shaderType = MaterialPackingInternal::resolveShaderType( prop );
        const uint32               packSize   = MaterialPackingInternal::resolvePackSize( prop, shaderType );

        if ( buffer.size() < prop._offset + packSize )
            buffer.resize( prop._offset + packSize, 0 );

        uint8* pDestination = buffer.data() + prop._offset;

        const MaterialPropertyTypeInfo* const pInfo = MaterialPackingInternal::findTypeInfo( prop._type );
        return pInfo != nullptr && MaterialPackingInternal::kPackTable[pInfo->_packType]( prop, value, shaderType, pDestination, packSize );
    }

    bool MaterialPacking::packFloatsIntoBuffer( const MaterialProperty& prop, const float32* pValue, uint32 count, vector<uint8>& buffer )
    {
        return MaterialPackingInternal::packFloats( prop, pValue, count, MaterialPackingInternal::isSRGBColor( prop ), buffer );
    }

    bool MaterialPacking::packLinearColorIntoBuffer( const MaterialProperty& prop, const float32 ( &arrLinear )[4], vector<uint8>& buffer )
    {
        if ( prop._type != MaterialPropertyType::Color )
        {
            SW_LOG_ERROR_ID( "Material.LinearColorNotColor", "Material parameter '%#' is not a Color - a linear color goes only to a Color parameter", prop._name );
            return false;
        }
        return MaterialPackingInternal::packFloats( prop, arrLinear, 4, false, buffer );
    }

    string MaterialPacking::formatFloats( const float32* pValue, uint32 count )
    {
        StringBuilder<constant::buffer::kMax64> text;
        for ( uint32 index = 0; index < count; ++index )
        {
            text.appendFormat( index == 0 ? "%#" : " %#", pValue[index] );
        }
        return string{ text.c_str(), text.size() };
    }
} // namespace sw
