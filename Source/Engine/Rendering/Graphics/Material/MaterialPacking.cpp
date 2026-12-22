#include "pch.h"

#include "Engine/Rendering/Graphics/Material/MaterialPacking.h"

#include "Core/Container/EnumArray.h"
#include "Core/Math/Color.h"
#include "Core/Math/MathUtil.h"
#include "Core/Memory/Memory.h"
#include "Core/String/StringBuilder.h"
#include "Core/String/StringUtil.h"

#include "Engine/Base/EngineSubsystems.h"
#include "Engine/Rendering/Graphics/Material/Material.h"
#include "Engine/Rendering/Graphics/RHI/RHIHandle.h"
#include "Engine/Rendering/Graphics/Shader/Reflection/ShaderReflectionData.h"

#include "Foundation/Reflection/TypeInfo.h"
#include "Foundation/Reflection/TypeRegistry.h"

namespace sw
{
    namespace
    {
        struct MaterialPackingInternal
        {
            /** @brief 종류의 별칭(유니티 · 언리얼 이름)입니다. 정식 이름 · 크기는 `kArrKindRow` 가 든다. */
            struct PropertyTypeAlias
            {
                const utf8*          _pName;
                MaterialPropertyKind _type;
            };

            static constexpr PropertyTypeAlias kArrPropertyTypeAlias[] = {
                {      "Scalar",       MaterialPropertyKind::Float},
                {      "Vector",      MaterialPropertyKind::Float4},
                {     "Vector2",      MaterialPropertyKind::Float2},
                {     "Vector3",      MaterialPropertyKind::Float3},
                {     "Vector4",      MaterialPropertyKind::Float4},
                {      "Matrix",    MaterialPropertyKind::Float4x4},
                {     "Integer",         MaterialPropertyKind::Int},
                {      "Toggle",        MaterialPropertyKind::Bool},
                {"StaticSwitch",     MaterialPropertyKind::Keyword},
                {     "Cubemap", MaterialPropertyKind::TextureCube},
                {      "Volume",   MaterialPropertyKind::Texture3D},
            };

            static bool equalsName( string_view value, const utf8* pExpected )
            {
                return StringUtil::equals( value, pExpected );
            }

            /** @brief `_enumType` 이 가리키는 리플렉션 enum 입니다. 타입 이름은 찾기만 한다(에셋 글을 전역 이름 표에 넣지 않는다). */
            static const EnumInfo* findReflectedEnum( const MaterialProperty& prop )
            {
                if ( prop._enumType.empty() )
                    return nullptr;
                const hashed_string typeName = hashed_string::findInterned( prop._enumType );
                return typeName.empty() ? nullptr : engine::getSubsystem<TypeRegistry>().findEnum( typeName );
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
                    if ( equalsName( token, enumEntry._name.c_str() ) )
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
            [[nodiscard]] static bool tryParseEnumOrFlags( const MaterialProperty& prop, string_view value, bool bitFlagMode, int64& outValue )
            {
                const string_view trimmed = StringUtil::trim( value );
                if ( trimmed.empty() )
                {
                    outValue = 0;
                    return true;
                }

                const EnumInfo* pInfo = findReflectedEnum( prop );
                int64           result{ 0 };
                if ( bitFlagMode || prop._type == MaterialPropertyKind::BitFlag )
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
            static bool isSRGBColor( const MaterialProperty& prop ) { return prop._type == MaterialPropertyKind::Color && prop._bSRGB != 0 && prop._bHDR == 0; }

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
            [[nodiscard]] static bool writeNumericValue( void* pDestination, size_t packSize, MaterialPropertyKind cpuType, MaterialPropertyKind shaderType, string_view value, bool bDecodeSRGB )
            {
                const uint32 need                  = MaterialPacking::computePackedSizeOf( shaderType );
                const bool   bInvalidPackArguments = need == 0 || packSize < need || pDestination == nullptr;
                if ( bInvalidPackArguments )
                    return false;

                // 성분 종류는 종류 표의 칸이다(셰이더 타입은 `getDefaultShaderTypeFor` · 리플렉션이 정해 늘 수 칸 종류다).
                const ShaderScalarKind scalar           = kArrKindRow[shaderType]._scalar;
                const bool             bFloatPackedType = scalar == ShaderScalarKind::Float;
                const bool             bUintPackedType  = scalar == ShaderScalarKind::Uint;
                constexpr uint32       kMaxWords        = 16; // Float4x4
                const uint32           count            = need / 4;
                const bool             bKnownType       = bFloatPackedType || bUintPackedType || scalar == ShaderScalarKind::Int;
                if ( bKnownType == false || count > kMaxWords )
                    return false;

                // 칸을 모두 읽은 뒤 한 번에 쓴다 — 못 읽은 칸이 있으면 0 으로 채우지 않고 버퍼를 건드리지 않은 채 실패한다. 글이 모자란 칸은 기본값(색의 알파는 1)이다.
                const vector<string_view> tokens = StringUtil::split( value, " \t,", StringUtil::kSplitDropEmpty );
                uint32                    arrWord[kMaxWords]{};
                for ( uint32 wordIndex = 0; wordIndex < count; ++wordIndex )
                {
                    if ( wordIndex >= tokens.size() )
                    {
                        const float32 alpha = 1.0f;
                        if ( wordIndex == 3 && cpuType == MaterialPropertyKind::Color )
                            Memory::copy( &arrWord[wordIndex], &alpha, sizeof( alpha ) );
                        continue;
                    }
                    bool bRead{ false };
                    if ( bFloatPackedType )
                    {
                        float32 component{ 0.0f };
                        bRead = StringUtil::parseFloat( tokens[wordIndex], component );
                        Memory::copy( &arrWord[wordIndex], &component, sizeof( component ) );
                    }
                    else if ( bUintPackedType )
                    {
                        uint64 component{ 0 };
                        bRead              = StringUtil::parseUint64( tokens[wordIndex], component, 10 ) && component <= MathUtil::kMaxUInt32; // 넘치는 값이 잘려 다른 값이 되지 않는다
                        arrWord[wordIndex] = static_cast<uint32>( component );
                    }
                    else
                    {
                        int32 component{ 0 };
                        bRead = StringUtil::parseInt( tokens[wordIndex], component, 10 );
                        Memory::copy( &arrWord[wordIndex], &component, sizeof( component ) );
                    }
                    if ( bRead == false )
                    {
                        SW_LOG_ERROR_ID( "Material.VectorNumberUnreadable", "Material value '%#' has an unreadable number '%#'", value, tokens[wordIndex] );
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
            [[nodiscard]] static bool packBool( const MaterialProperty& prop, string_view value, MaterialPropertyKind shaderType, uint8* pDestination, uint32 packSize )
            {
                bool bValue{ false };
                if ( MaterialPacking::parseBoolToken( value, prop._name, "Material.BooleanValueUnreadable", bValue ) == false )
                    return false;
                const uint32 boolValue = bValue ? 1u : 0u;
                if ( shaderType == MaterialPropertyKind::Float || shaderType == MaterialPropertyKind::Range )
                {
                    const float32 floatValue = boolValue != 0 ? 1.0f : 0.0f;
                    return writeBoundedValue( pDestination, packSize, &floatValue, sizeof( floatValue ) );
                }
                return writeBoundedValue( pDestination, packSize, &boolValue, sizeof( boolValue ) );
            }

            /** @brief Enum · BitFlag — 열거자 이름(BitFlag 면 `|` 조합)을 값으로 풀어 셰이더 타입(Int · Float · Uint)으로 씁니다. 모르는 이름이면 false 입니다. */
            [[nodiscard]] static bool packEnum( const MaterialProperty& prop, string_view value, MaterialPropertyKind shaderType, bool bFlags, uint8* pDestination, uint32 packSize )
            {
                int64 enumValue{ 0 };
                if ( tryParseEnumOrFlags( prop, value, bFlags, enumValue ) == false )
                {
                    SW_LOG_WARNING_ID( "Material.UnknownEnumValue", "Material parameter '%#' has an unknown enum value '%#' - value kept", prop._name, value );
                    return false;
                }
                if ( bFlags == false && shaderType == MaterialPropertyKind::Int )
                {
                    const int32 intValue = static_cast<int32>( enumValue );
                    return writeBoundedValue( pDestination, packSize, &intValue, sizeof( intValue ) );
                }
                if ( bFlags == false && shaderType == MaterialPropertyKind::Float )
                {
                    const float32 floatValue = static_cast<float32>( enumValue );
                    return writeBoundedValue( pDestination, packSize, &floatValue, sizeof( floatValue ) );
                }
                const uint32 uEnumValue = static_cast<uint32>( enumValue );
                return writeBoundedValue( pDestination, packSize, &uEnumValue, sizeof( uEnumValue ) );
            }

            /** @brief ChannelMask — 셰이더가 float4 면 채널마다 1.0 · 0.0, 아니면 비트 마스크입니다. 읽지 못한 글이면 false 입니다. */
            [[nodiscard]] static bool packChannelMask( const MaterialProperty& prop, string_view value, MaterialPropertyKind shaderType, uint8* pDestination, uint32 packSize )
            {
                uint32 mask{ 0 };
                if ( tryParseChannelMask( value, mask ) == false )
                {
                    SW_LOG_ERROR_ID( "Material.ChannelMaskUnreadable", "Material parameter '%#' has an unreadable channel mask '%#'", prop._name, value );
                    return false;
                }
                if ( shaderType == MaterialPropertyKind::Float4 )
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
            [[nodiscard]] static bool packTextureIndex( const MaterialProperty& prop, string_view value, uint8* pDestination, uint32 packSize )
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
            [[nodiscard]] static bool packRange( const MaterialProperty& prop, string_view value, uint8* pDestination, uint32 packSize )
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
            static MaterialPropertyKind resolveShaderType( const MaterialProperty& prop )
            {
                return prop._shaderType != MaterialPropertyKind::Unknown ? prop._shaderType : MaterialPacking::getDefaultShaderTypeFor( prop._type );
            }

            /** @brief 칸 크기입니다. 프로퍼티 크기가 먼저이고, 없으면 셰이더 타입의 크기(모르면 4)입니다. */
            static uint32 resolvePackSize( const MaterialProperty& prop, MaterialPropertyKind shaderType )
            {
                if ( prop._size != 0 )
                    return prop._size;
                const uint32 packSize = MaterialPacking::computePackedSizeOf( shaderType );
                return packSize != 0 ? packSize : 4u;
            }

            /**
             * @brief 종류 하나의 정식 이름(`.material` 의 type 글), 셰이더 · CB 칸으로 쓸 때의 패킹 크기(0 = CB 에 안 들어감), 기본 셰이더 타입(리플렉션 전 `getDefaultShaderTypeFor`),
             *        셰이더 타입으로 쓸 때 성분의 수 종류, 글을 그대로 `writeNumericValue` 로 넘기는지(불리언 · 열거 · 채널 · 텍스처 · Range 는 글을 저마다 읽는다)입니다.
             */
            struct KindRow
            {
                const utf8*          _pName;
                uint32               _size;
                MaterialPropertyKind _defaultShaderType;
                ShaderScalarKind     _scalar;
                uint8                _bNumeric : 1;
            };

            static constexpr auto kArrKindRow = makeKeyedEnumTable<MaterialPropertyKind, KindRow>( {
                {         MaterialPropertyKind::Float,        { "Float", 4, MaterialPropertyKind::Float, ShaderScalarKind::Float, 1 }},
                {        MaterialPropertyKind::Float2,      { "Float2", 8, MaterialPropertyKind::Float2, ShaderScalarKind::Float, 1 }},
                {        MaterialPropertyKind::Float3,     { "Float3", 12, MaterialPropertyKind::Float3, ShaderScalarKind::Float, 1 }},
                {        MaterialPropertyKind::Float4,     { "Float4", 16, MaterialPropertyKind::Float4, ShaderScalarKind::Float, 1 }},
                {      MaterialPropertyKind::Float4x4, { "Float4x4", 64, MaterialPropertyKind::Float4x4, ShaderScalarKind::Float, 1 }},
                {          MaterialPropertyKind::Uint,           { "Uint", 4, MaterialPropertyKind::Uint, ShaderScalarKind::Uint, 1 }},
                {         MaterialPropertyKind::Uint2,         { "Uint2", 8, MaterialPropertyKind::Uint2, ShaderScalarKind::Uint, 1 }},
                {         MaterialPropertyKind::Uint3,        { "Uint3", 12, MaterialPropertyKind::Uint3, ShaderScalarKind::Uint, 1 }},
                {         MaterialPropertyKind::Uint4,        { "Uint4", 16, MaterialPropertyKind::Uint4, ShaderScalarKind::Uint, 1 }},
                {           MaterialPropertyKind::Int,              { "Int", 4, MaterialPropertyKind::Int, ShaderScalarKind::Int, 1 }},
                {          MaterialPropertyKind::Int2,            { "Int2", 8, MaterialPropertyKind::Int2, ShaderScalarKind::Int, 1 }},
                {          MaterialPropertyKind::Int3,           { "Int3", 12, MaterialPropertyKind::Int3, ShaderScalarKind::Int, 1 }},
                {          MaterialPropertyKind::Int4,           { "Int4", 16, MaterialPropertyKind::Int4, ShaderScalarKind::Int, 1 }},
                {          MaterialPropertyKind::Bool,           { "Bool", 4, MaterialPropertyKind::Uint, ShaderScalarKind::Uint, 0 }},
                {         MaterialPropertyKind::Range,        { "Range", 4, MaterialPropertyKind::Float, ShaderScalarKind::Float, 0 }},
                {         MaterialPropertyKind::Color,      { "Color", 16, MaterialPropertyKind::Float4, ShaderScalarKind::Float, 1 }},
                {          MaterialPropertyKind::Enum,           { "Enum", 4, MaterialPropertyKind::Uint, ShaderScalarKind::Uint, 0 }},
                {       MaterialPropertyKind::BitFlag,        { "BitFlag", 4, MaterialPropertyKind::Uint, ShaderScalarKind::Uint, 0 }},
                {   MaterialPropertyKind::ChannelMask,    { "ChannelMask", 4, MaterialPropertyKind::Uint, ShaderScalarKind::Uint, 0 }},
                {     MaterialPropertyKind::Texture2D,      { "Texture2D", 4, MaterialPropertyKind::Uint, ShaderScalarKind::Uint, 0 }},
                {   MaterialPropertyKind::TextureCube,    { "TextureCube", 4, MaterialPropertyKind::Uint, ShaderScalarKind::Uint, 0 }},
                {     MaterialPropertyKind::Texture3D,      { "Texture3D", 4, MaterialPropertyKind::Uint, ShaderScalarKind::Uint, 0 }},
                {MaterialPropertyKind::Texture2DArray, { "Texture2DArray", 4, MaterialPropertyKind::Uint, ShaderScalarKind::Uint, 0 }},
                {       MaterialPropertyKind::Keyword,  { "Keyword", 0, MaterialPropertyKind::Unknown, ShaderScalarKind::Unknown, 0 }},
                {       MaterialPropertyKind::Unknown,  { "Unknown", 0, MaterialPropertyKind::Unknown, ShaderScalarKind::Unknown, 0 }},
            } );

            static bool isNumericPropertyType( MaterialPropertyKind type ) { return type < MaterialPropertyKind::Count && kArrKindRow[type]._bNumeric != 0; }

            /** @brief 글을 float 칸으로 읽는 셰이더 타입이면 true 입니다(`writeNumericValue` 의 float 갈래). */
            static bool isFloatShaderType( MaterialPropertyKind shaderType ) { return shaderType < MaterialPropertyKind::Count && kArrKindRow[shaderType]._scalar == ShaderScalarKind::Float; }

            /**
             * @brief 행 하나짜리 성분 종류 · 열 수의 셰이더 타입입니다. 종류 표에서 자기 자신이 기본 셰이더 타입이고(별칭 `Color` · `Range` · `Bool` 은 뺀다) 성분 종류와 크기가 맞는 행이다.
             *        불리언 변수는 4 바이트 uint 칸이라 uint 행을 쓴다. @p scalar 는 알려진 종류, @p columns 는 1 ~ 4 여야 한다.
             */
            static MaterialPropertyKind findVectorShaderType( ShaderScalarKind scalar, uint32 columns )
            {
                const ShaderScalarKind rowScalar = scalar == ShaderScalarKind::Bool ? ShaderScalarKind::Uint : scalar;
                for ( const MaterialPropertyKind kind : EnumRange<MaterialPropertyKind>() )
                {
                    const KindRow& row          = kArrKindRow[kind];
                    const bool     bSelfDefault = row._defaultShaderType == kind;
                    const bool     bSameShape   = row._scalar == rowScalar && row._size == columns * sizeof( uint32 );
                    if ( bSelfDefault && bSameShape )
                        return kind;
                }
                return MaterialPropertyKind::Unknown;
            }

            /** @brief `packFloatsIntoBuffer` · `packLinearColorIntoBuffer` 의 몸통입니다. @p bDecodeSRGB 면 앞 세 칸을 sRGB 에서 선형으로 푼다. */
            static bool packFloats( const MaterialProperty& prop, const float32* pValue, uint32 count, bool bDecodeSRGB, vector<uint8>& buffer )
            {
                const MaterialPropertyKind shaderType = resolveShaderType( prop );
                bool                       bFinite{ true };
                for ( uint32 index = 0; index < count; ++index )
                {
                    bFinite = bFinite && MathUtil::isFinite( pValue[index] );
                }
                const bool bPlainFloats = isNumericPropertyType( prop._type ) && isFloatShaderType( shaderType );
                const bool bRange       = prop._type == MaterialPropertyKind::Range && count == 1;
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

                const uint32 need = MaterialPacking::computePackedSizeOf( shaderType );
                if ( need == 0 || packSize < need )
                    return false;
                // 모자란 칸의 규칙은 `writeNumericValue` 와 같다(0, 색의 알파는 1).
                float32      arrWord[16]{};
                const uint32 wordCount = need / 4;
                for ( uint32 index = 0; index < wordCount && index < count; ++index )
                {
                    arrWord[index] = pValue[index];
                }
                const bool bAlphaNotGiven = count <= 3 && wordCount > 3;
                if ( bAlphaNotGiven && prop._type == MaterialPropertyKind::Color )
                    arrWord[3] = 1.0f;
                if ( bDecodeSRGB )
                    decodeSRGBWords( arrWord, MathUtil::min( wordCount, 3u ) );
                Memory::copy( pDestination, arrWord, need );
                return true;
            }
        };
    } // namespace
} // namespace sw

namespace sw
{
    MaterialPropertyKind MaterialPacking::stringToType( string_view str, uint32& outSize )
    {
        MaterialPropertyKind type = MaterialPropertyKind::Unknown;
        for ( const MaterialPropertyKind kind : EnumRange<MaterialPropertyKind>() )
        {
            if ( kind != MaterialPropertyKind::Unknown && MaterialPackingInternal::equalsName( str, MaterialPackingInternal::kArrKindRow[kind]._pName ) )
                type = kind;
        }
        for ( const MaterialPackingInternal::PropertyTypeAlias& alias : MaterialPackingInternal::kArrPropertyTypeAlias )
        {
            if ( MaterialPackingInternal::equalsName( str, alias._pName ) )
                type = alias._type;
        }
        outSize = computePackedSizeOf( type );
        return type;
    }

    const utf8* MaterialPacking::typeToString( MaterialPropertyKind type )
    {
        return type < MaterialPropertyKind::Count ? MaterialPackingInternal::kArrKindRow[type]._pName : "Unknown";
    }

    uint32 MaterialPacking::computePackedSizeOf( MaterialPropertyKind type )
    {
        return type < MaterialPropertyKind::Count ? MaterialPackingInternal::kArrKindRow[type]._size : 0u;
    }

    bool MaterialPacking::isTextureType( MaterialPropertyKind type )
    {
        return type == MaterialPropertyKind::Texture2D || type == MaterialPropertyKind::TextureCube || type == MaterialPropertyKind::Texture3D || type == MaterialPropertyKind::Texture2DArray;
    }

    bool MaterialPacking::isNonBufferType( MaterialPropertyKind type )
    {
        return type == MaterialPropertyKind::Keyword;
    }

    MaterialPropertyKind MaterialPacking::getDefaultShaderTypeFor( MaterialPropertyKind cpuType )
    {
        return cpuType < MaterialPropertyKind::Count ? MaterialPackingInternal::kArrKindRow[cpuType]._defaultShaderType : cpuType;
    }

    MaterialPropertyKind MaterialPacking::shaderTypeFromReflection( const ShaderVariableInfo& variable )
    {
        const bool bKnownScalar = variable._scalar != ShaderScalarKind::Unknown && variable._scalar < ShaderScalarKind::Count;
        const bool bVectorShape = variable.isMatrix() == false && 1 <= variable._columns && variable._columns <= 4;
        if ( bKnownScalar && bVectorShape )
            return MaterialPackingInternal::findVectorShaderType( variable._scalar, variable._columns );
        const bool bFourByFour = variable._rows == 4 && variable._columns == 4;
        if ( variable._scalar == ShaderScalarKind::Float && bFourByFour )
            return MaterialPropertyKind::Float4x4;
        // 성분을 모르거나(구조체 · 64 비트) 4 × 4 가 아닌 행렬이면 크기로 고른다
        const uint32 byteSize = variable._size;
        if ( byteSize == 4 )
            return MaterialPropertyKind::Float;
        if ( byteSize == 8 )
            return MaterialPropertyKind::Float2;
        if ( byteSize == 12 )
            return MaterialPropertyKind::Float3;
        if ( byteSize == 16 )
            return MaterialPropertyKind::Float4;
        if ( byteSize == 64 )
            return MaterialPropertyKind::Float4x4;
        return MaterialPropertyKind::Unknown;
    }

    uint32 MaterialPacking::alignOffset( uint32 offset, uint32 typeSize )
    {
        uint32 align = 4;
        if ( 4 < typeSize && typeSize <= 16 )
            align = 16;
        if ( typeSize == 64 )
            align = 16;
        return MathUtil::align( offset, align );
    }

    bool MaterialPacking::parseBoolToken( string_view token, string_view name, const utf8* pID, bool& outValue )
    {
        bool value{ false };
        if ( StringUtil::trim( token ).empty() || StringUtil::tryParseBool( token, value ) == false )
        {
            SW_LOG_WRITE( sw::LogLevel::Error, pID, "Material value '%#' has an unreadable boolean '%#'", name, token );
            return false;
        }
        outValue = value;
        return true;
    }

    bool MaterialPacking::packPropertyIntoBuffer( MaterialProperty& prop, vector<uint8>& buffer )
    {
        if ( MaterialPacking::isNonBufferType( prop._type ) )
        {
            prop._size = 0;
            return true;
        }

        prop._shaderType = MaterialPackingInternal::resolveShaderType( prop );
        prop._size       = MaterialPackingInternal::resolvePackSize( prop, prop._shaderType );
        return packValueIntoBuffer( prop, prop._value, buffer );
    }

    bool MaterialPacking::packValueIntoBuffer( const MaterialProperty& prop, string_view value, vector<uint8>& buffer )
    {
        if ( MaterialPacking::isNonBufferType( prop._type ) )
            return true;

        const MaterialPropertyKind shaderType = MaterialPackingInternal::resolveShaderType( prop );
        const uint32               packSize   = MaterialPackingInternal::resolvePackSize( prop, shaderType );

        if ( buffer.size() < prop._offset + packSize )
            buffer.resize( prop._offset + packSize, 0 );

        uint8* pDestination = buffer.data() + prop._offset;

        // 종류마다 쓰기 함수 하나인 짧은 디스패처다(긴 경우는 MaterialPackingInternal::pack* 에 있다).
        using Pack = MaterialPackingInternal;
        switch ( prop._type )
        {
            case MaterialPropertyKind::Bool:
                return Pack::packBool( prop, value, shaderType, pDestination, packSize );
            case MaterialPropertyKind::Enum:
                return Pack::packEnum( prop, value, shaderType, false, pDestination, packSize );
            case MaterialPropertyKind::BitFlag:
                return Pack::packEnum( prop, value, shaderType, true, pDestination, packSize );
            case MaterialPropertyKind::ChannelMask:
                return Pack::packChannelMask( prop, value, shaderType, pDestination, packSize );
            case MaterialPropertyKind::Texture2D:
            case MaterialPropertyKind::TextureCube:
            case MaterialPropertyKind::Texture3D:
            case MaterialPropertyKind::Texture2DArray:
                return Pack::packTextureIndex( prop, value, pDestination, packSize );
            case MaterialPropertyKind::Range:
                return Pack::packRange( prop, value, pDestination, packSize );
            case MaterialPropertyKind::Color:
            case MaterialPropertyKind::Float:
            case MaterialPropertyKind::Float2:
            case MaterialPropertyKind::Float3:
            case MaterialPropertyKind::Float4:
            case MaterialPropertyKind::Float4x4:
            case MaterialPropertyKind::Uint:
            case MaterialPropertyKind::Uint2:
            case MaterialPropertyKind::Uint3:
            case MaterialPropertyKind::Uint4:
            case MaterialPropertyKind::Int:
            case MaterialPropertyKind::Int2:
            case MaterialPropertyKind::Int3:
            case MaterialPropertyKind::Int4:
                return MaterialPackingInternal::writeNumericValue( pDestination, packSize, prop._type, shaderType, value, MaterialPackingInternal::isSRGBColor( prop ) );
            case MaterialPropertyKind::Keyword:
            case MaterialPropertyKind::Unknown:
            case MaterialPropertyKind::Count:
                return false;
        }
        return false;
    }

    bool MaterialPacking::packFloatsIntoBuffer( const MaterialProperty& prop, const float32* pValue, uint32 count, vector<uint8>& buffer )
    {
        return MaterialPackingInternal::packFloats( prop, pValue, count, MaterialPackingInternal::isSRGBColor( prop ), buffer );
    }

    bool MaterialPacking::packLinearColorIntoBuffer( const MaterialProperty& prop, const float32 ( &arrLinear )[4], vector<uint8>& buffer )
    {
        if ( prop._type != MaterialPropertyKind::Color )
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
