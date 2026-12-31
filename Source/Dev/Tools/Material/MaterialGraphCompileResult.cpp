#include "pch.h"

#include "Dev/Tools/Material/MaterialGraphCompileResult.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Base/CharUtil.h"
#include "Core/Base/Constants.h"
#include "Core/Base/EnumUtil.h"
#include "Core/Base/expected.h"
#include "Core/Graph/DependencyGraph.h"
#include "Core/Hash/Hash.h"
#include "Core/Registry/RegistrationList.h"
#include "Core/String/FormatString.h"
#include "Core/String/StringBuilder.h"
#include "Core/String/StringUtil.h"
#include "Core/String/fixed_string.h"

#include "Dev/Tools/Material/MaterialGraphDef.h"
#include "Dev/Tools/Material/MaterialGraphNodeLibrary.h"

#include "Engine/Data/Content/AssetIO.h"
#include "Engine/Data/Content/AssetIndex.h"
#include "Engine/Data/Serialization/JSON/JSONDocument.h"
#include "Engine/Rendering/Graphics/Material/Material.h"
#include "Engine/Rendering/Graphics/Material/MaterialPacking.h"
#include "Engine/Rendering/Graphics/Material/MaterialPermutation.h"
#include "Engine/Rendering/Graphics/Material/MaterialStandardProperty.h"
#include "Engine/Rendering/Graphics/Shader/Binding/ShaderBindingSlots.h"
#include "Engine/Rendering/Graphics/Shader/Compile/ShaderSourceResolver.h"
#include "Engine/System/Config/ConfigReader.h"

#include "Foundation/Reflection/EnumNameCache.h"

namespace sw
{
    namespace
    {
        struct MaterialGraphCompileResultInternal
        {
            /** @brief 칸 이름 · HLSL 형식이 든 값 하나입니다. 형식이 `Invalid` 면 이미 문제를 남긴 값이다 — 뒤 노드가 같은 문제를 다시 알리지 않는다. */
            struct Value
            {
                string                 _expression;
                MaterialGraphValueType _type{ MaterialGraphValueType::Invalid };
            };

            struct NamedValue
            {
                string _name;
                Value  _value;
            };

            /** @brief 노드 하나가 낸 출력들입니다. */
            struct NodeResult
            {
                vector<NamedValue> _listOutput;
            };

            /** @brief 노드 이름은 생성물의 주석에 들어간다 — 줄을 끊는 글자를 받지 않는다. */
            [[nodiscard]] static bool isValidNodeName( string_view text )
            {
                if ( text.empty() )
                    return false;
                for ( const utf8 c : text )
                {
                    const bool bAllowed = CharUtil::isIdentifierChar( c ) || c == ' ' || c == '-' || c == '.';
                    if ( bAllowed == false )
                        return false;
                }
                return true;
            }

            /** @brief @p text 가 @p access 를 읽는지 봅니다. 뒤 글자가 이름 글자면(`_localNormal<글자>`) 다른 칸이라 넘긴다. */
            [[nodiscard]] static bool usesAccess( string_view text, string_view access )
            {
                for ( size_t at = text.find( access ); at != string_view::npos; at = text.find( access, at + 1 ) )
                {
                    const size_t end = at + access.size();
                    if ( end == text.size() || CharUtil::isIdentifierChar( text[end] ) == false )
                        return true;
                }
                return false;
            }

            /** @brief 경로는 생성된 머티리얼의 XML 속성에 그대로 들어간다. */
            [[nodiscard]] static bool isAttributeSafe( string_view text )
            {
                return text.find_first_of( "\"<>&\n\r" ) == string_view::npos;
            }

            [[nodiscard]] static string formatPlainFloat( float32 value )
            {
                fixed_string<constant::buffer::kMax64> buffer;
                formatstring( buffer, "%g", value );
                return buffer.toString();
            }

            /** @brief HLSL float 상수 글(`1.0f` · `0.5f`)입니다. */
            [[nodiscard]] static string formatFloatLiteral( float32 value )
            {
                string text = formatPlainFloat( value );
                if ( text.find_first_of( ".en" ) == string::npos )
                    text.append( ".0" );
                text.append( "f" );
                return text;
            }

            /** @brief @p type 이 float ~ float4 면 true 입니다(Custom 핀 · 출력, 하위 그래프 입력이 받는 형식). */
            [[nodiscard]] static bool isVectorType( MaterialGraphValueType type ) { return MaterialGraphNodeRegistry::getComponentCount( type ) != 0; }

            /** @brief @p value 를 @p type 으로 편 식입니다. float 만 넓어지고, 다른 벡터 크기는 false 입니다. */
            [[nodiscard]] static bool coerce( const Value& value, MaterialGraphValueType type, string& outExpression )
            {
                if ( value._type == type )
                {
                    outExpression = value._expression;
                    return true;
                }
                if ( value._type != MaterialGraphValueType::Float )
                    return false;
                const uint32 count = static_cast<uint32>( type );
                outExpression      = MaterialGraphNodeRegistry::getHLSLTypeName( type );
                outExpression.append( "( " );
                for ( uint32 index = 0; index < count; ++index )
                {
                    outExpression.append( index == 0 ? "" : ", " );
                    outExpression.append( value._expression );
                }
                outExpression.append( " )" );
                return true;
            }

            /**
             * @brief 수치 글(공백 · 쉼표로 나눈다)을 HLSL 상수로 읽습니다. @p type 이 `Any` 면 수의 개수가 형식이고, 벡터인데 수가 하나면 모든 칸에 씁니다.
             * @return 수가 아니거나 개수가 맞지 않으면 false 입니다.
             */
            [[nodiscard]] static bool tryMakeLiteral( string_view text, MaterialGraphValueType type, Value& outValue )
            {
                float32 arrValue[4]{};
                uint32  count = 0;
                for ( const string_view token : StringUtil::split( text, MaterialPacking::kValueSeparators, StringUtil::kSplitDropEmpty ) )
                {
                    if ( count >= 4 || StringUtil::parseFloat( token, arrValue[count] ) == false )
                        return false;
                    ++count;
                }
                if ( count == 0 )
                    return false;
                const MaterialGraphValueType resolved   = type == MaterialGraphValueType::Any ? static_cast<MaterialGraphValueType>( count ) : type;
                const uint32                 wanted     = static_cast<uint32>( resolved );
                const bool                   bCountFits = count == 1 || count == wanted;
                if ( wanted > 4 || bCountFits == false )
                    return false;
                outValue._type = resolved;
                if ( resolved == MaterialGraphValueType::Float )
                {
                    outValue._expression = formatFloatLiteral( arrValue[0] );
                    return true;
                }
                outValue._expression = MaterialGraphNodeRegistry::getHLSLTypeName( resolved );
                outValue._expression.append( "( " );
                for ( uint32 index = 0; index < wanted; ++index )
                {
                    outValue._expression.append( index == 0 ? "" : ", " );
                    outValue._expression.append( formatFloatLiteral( arrValue[count == 1 ? 0 : index] ) );
                }
                outValue._expression.append( " )" );
                return true;
            }

            /** @brief 등록의 기본값 글입니다 — 수로 시작하면 상수이고, 아니면 선언한 형식의 HLSL 식입니다. */
            [[nodiscard]] static bool tryMakeDefault( string_view text, MaterialGraphValueType type, Value& outValue )
            {
                const utf8 first    = text.empty() ? '\0' : text.front();
                const bool bNumeric = CharUtil::isDigit( first ) || first == '-' || first == '.';
                if ( bNumeric )
                    return tryMakeLiteral( text, type, outValue );
                if ( text.empty() || type == MaterialGraphValueType::Any )
                    return false;
                outValue._expression = string{ text };
                outValue._type       = type;
                return true;
            }

            /** @brief 생성된 함수 이름의 머리입니다. 손으로 쓴 함수 · 입력 이름은 이 머리로 시작하지 못한다. */
            static constexpr string_view kCustomFunctionPrefix = "sw_custom_";

            /** @brief 손으로 쓴 이름(Custom 입력 · CustomFunction 함수)이 생성물의 이름과 겹치지 않는지 봅니다. 문법 낱말은 셰이더 컴파일러보다 먼저 여기서 잡는다. */
            [[nodiscard]] static bool isNameAvailable( string_view name )
            {
                static constexpr string_view kArrReserved[] = { "context", "output", "return", "if", "else", "for", "while", "do", "switch", "case", "default", "break", "continue", "discard",
                                                                "in", "out", "inout", "uniform", "static", "const", "struct", "void", "true", "false", "bool", "int", "uint", "half", "float",
                                                                "float2", "float3", "float4", "evaluateMaterialGraph" };
                if ( StringUtil::isIdentifier( name ) == false || StringUtil::startsWith( name, kCustomFunctionPrefix ) )
                    return false;
                return VectorUtil::contains( kArrReserved, name ) == false;
            }

            /**
             * @brief 생성물에 넣을 HLSL 글이 둘레를 깨지 않는지 봅니다: 중괄호가 짝을 맞추고(먼저 닫지 않는다) 블록 주석이 닫힌다.
             * @param bFile 붙여 넣는 `.hlsli` 이면 true — 전처리 줄(include 가드)은 받되 `#include` 는 받지 않는다. 함수 본문에는 전처리 줄이 없다(뒤 노드의 식까지 바뀐다)
             * @return 문제가 없으면 nullptr 입니다.
             */
            [[nodiscard]] static const utf8* findHLSLTextProblem( string_view text, bool bFile )
            {
                int32 depth = 0;
                for ( size_t position = 0; position < text.size(); ++position )
                {
                    const utf8 c    = text[position];
                    const utf8 next = position + 1 < text.size() ? text[position + 1] : '\0';
                    if ( c == '/' && next == '/' )
                    {
                        const size_t lineEnd = text.find( '\n', position );
                        if ( lineEnd == string_view::npos )
                            break;
                        position = lineEnd;
                        continue;
                    }
                    if ( c == '/' && next == '*' )
                    {
                        const size_t close = text.find( "*/", position + 2 );
                        if ( close == string_view::npos )
                            return "a /* comment is not closed";
                        position = close + 1;
                        continue;
                    }
                    if ( c == '#' )
                    {
                        if ( bFile == false )
                            return "a preprocessor line ('#') cannot be in a node body";
                        size_t directive = position + 1;
                        while ( directive < text.size() && CharUtil::isBlank( text[directive] ) )
                        {
                            ++directive;
                        }
                        if ( StringUtil::startsWith( text.substr( directive ), "include" ) )
                            return "#include is not allowed - the file is pasted into the generated shader, which already includes the engine headers";
                    }
                    if ( c == '{' )
                        ++depth;
                    if ( c == '}' && --depth < 0 )
                        return "a '}' closes a brace the text did not open";
                }
                return depth == 0 ? nullptr : "a '{' is not closed";
            }

            /** @brief @p text 에 함수 @p name 의 정의 또는 호출 꼴(`name (`)이 있으면 true 입니다. */
            [[nodiscard]] static bool hasFunctionCall( string_view text, string_view name )
            {
                for ( size_t position = text.find( name ); position != string_view::npos; position = text.find( name, position + 1 ) )
                {
                    if ( position > 0 && CharUtil::isIdentifierChar( text[position - 1] ) )
                        continue;
                    size_t after = position + name.size();
                    while ( after < text.size() && CharUtil::isBlank( text[after] ) )
                    {
                        ++after;
                    }
                    if ( after < text.size() && text[after] == '(' )
                        return true;
                }
                return false;
            }

            /**
             * @brief Custom 노드의 입력 선언 글(`A:float|B:float3=0 0 0`)을 읽습니다. 핀은 함수 인자가 되어 벡터 형식이어야 하고(`any` 는 받지 않는다) 이름이 겹치지 않아야 한다.
             * @return 문제가 없으면 nullptr 입니다. 글 조각은 @p text 를 가리킵니다.
             */
            [[nodiscard]] static const utf8* findCustomPinProblem( string_view text, vector<MaterialGraphInputInfo>& outListPin )
            {
                outListPin.clear();
                for ( const string_view entry : StringUtil::split( text, "|" ) )
                {
                    if ( entry.empty() )
                        continue;
                    MaterialGraphInputInfo pin;
                    const bool             bVectorPin = MaterialGraphNodeRegistry::parseInputInfo( entry, pin ) && isVectorType( pin._type );
                    if ( bVectorPin == false )
                        return "Inputs must be 'Name:type' entries split by '|' with type float, float2, float3 or float4";
                    if ( isNameAvailable( pin._name ) == false )
                        return "an input name is not an identifier, is an HLSL word or 'context', or starts with sw_custom_";
                    // 잇지 않은 핀의 상수와 설정은 같은 `_listValue` 를 이름으로 읽는다 — 겹치면 핀이 본문 · 파일 글을 값으로 읽는다.
                    const bool bSettingName = pin._name == "Inputs" || pin._name == "Output" || pin._name == "Body" || pin._name == "File" || pin._name == "Function";
                    if ( bSettingName )
                        return "an input name is taken by a node setting (Inputs, Output, Body, File or Function)";
                    if ( ContainerUtil::containsIf( outListPin, [&pin]( const MaterialGraphInputInfo& existing )
                    { return existing._name == pin._name; } ) )
                        return "two inputs have the same name";
                    outListPin.push_back( pin );
                }
                return outListPin.size() <= MaterialGraphNodeType::kMaxInput ? nullptr : "too many inputs";
            }

            /** @brief 층이 얹을 수 있는 표면 칸 하나입니다(층 그래프의 `GraphOutput` · `GraphInput` 이름). */
            struct LayerAttribute
            {
                string_view            _pin;   ///< 층 그래프가 쓰는 이름(`Output` 노드의 핀과 같다)
                string_view            _field; ///< `MaterialGraphOutput` 의 칸
                MaterialGraphValueType _type;
                bool                   _bNormalized; ///< 섞은 뒤 단위 길이로 되돌리는 방향 칸(노멀)
                bool                   _bEmissive;   ///< 발광 칸 — 얹으면 머티리얼이 발광한다(`MaterialGraphCompileResult::_bEmissive`)
            };

            /**
             * @brief 층이 얹는 칸입니다. 알파는 넣지 않는다 — 알파 방식 · 컷오프는 머티리얼의 렌더 상태라 층이 바꾸면 패스가 달라진다.
             *        언리얼 Material Layers 는 Material Attributes 를 통째로 섞는다(기억에 의존). 여기서는 층이 내지 않은 칸은 아래 값 그대로다(젖음은 거칠기 · 색만 바꾼다).
             */
            static constexpr LayerAttribute kArrLayerAttribute[] = {
                {"BaseColor", "_baseColor", MaterialGraphValueType::Float3, false, false},
                { "Metallic",  "_metallic",  MaterialGraphValueType::Float, false, false},
                {"Roughness", "_roughness",  MaterialGraphValueType::Float, false, false},
                {   "Normal",    "_normal", MaterialGraphValueType::Float3,  true, false},
                { "Emissive",  "_emissive", MaterialGraphValueType::Float3, false,  true},
            };

            /**
             * @brief 출력 노드가 고를 수 있는 셰이딩 모델입니다(언리얼 머티리얼 Shading Model 목록 자리). 번호는 G버퍼 표(ShadingModelID) 그대로라 표가 두 벌이 아니다.
             * @details 겹 모델(isLayered)은 appearance_lit.hlsl 과 같은 겹 BRDF(shading_model.hlsli)와 셰이딩 훅으로 그린다. 코트는 늘 켜고, 코트가 있는 픽셀만 코트판 번호(_coatID)에 싣는다.
             *          코트판(SubsurfaceCoat 등)은 고르는 이름이 아니다. 같은 머티리얼 안에서도 ClearCoat 핀 값이 픽셀마다 정한다.
             */
            struct ShadingModelEntry
            {
                string_view    _name;
                ShadingModelID _id;
                ShadingModelID _coatID;
                string_view    _lobeDefines; ///< 공백으로 나눈 엽 define(shading_model.hlsli 머리말 표)

                /** @brief 겹 모델인지 봅니다. 겹 모델 목록은 kLayeredModelBits 한 곳이 정한다(덧붙임 핀 표와 같은 비트). */
                [[nodiscard]] bool isLayered() const { return isLayeredModel( _id ); }
            };
            static constexpr ShadingModelEntry kArrShadingModel[] = {
                {          "Unlit",           ShadingModelID::Unlit,               ShadingModelID::Unlit,                                                    ""},
                {     "DefaultLit",      ShadingModelID::DefaultLit,          ShadingModelID::DefaultLit,                                                    ""},
                {     "Subsurface",      ShadingModelID::Subsurface,      ShadingModelID::SubsurfaceCoat, "MATERIAL_LOBE_SUBSURFACE MATERIAL_LOBE_TRANSMISSION"},
                {          "Cloth",           ShadingModelID::Cloth,           ShadingModelID::ClothCoat,                                 "MATERIAL_LOBE_SHEEN"},
                {      "ClearCoat",       ShadingModelID::ClearCoat,           ShadingModelID::ClearCoat,                                                    ""},
                {           "Hair",            ShadingModelID::Hair,                ShadingModelID::Hair,                                                    ""},
                {            "Eye",             ShadingModelID::Eye,                 ShadingModelID::Eye,         "MATERIAL_LOBE_SUBSURFACE MATERIAL_LOBE_IRIS"},
                {"ThinTranslucent", ShadingModelID::ThinTranslucent, ShadingModelID::ThinTranslucentCoat,                          "MATERIAL_LOBE_TRANSMISSION"},
                {    "Anisotropic",     ShadingModelID::Anisotropic,         ShadingModelID::Anisotropic,                            "MATERIAL_LOBE_ANISOTROPY"},
            };

            [[nodiscard]] static const ShadingModelEntry* findShadingModel( string_view name )
            {
                return VectorUtil::findBy<&ShadingModelEntry::_name>( kArrShadingModel, name );
            }

            static constexpr size_t kDefaultLitIndex = 1;
            static_assert( kArrShadingModel[kDefaultLitIndex]._id == ShadingModelID::DefaultLit, "설정 ShadingModel 의 기본값은 DefaultLit 이다" );

            static constexpr uint32 kSubsurfaceBit      = EnumUtil::bit<uint32>( ShadingModelID::Subsurface );
            static constexpr uint32 kClothBit           = EnumUtil::bit<uint32>( ShadingModelID::Cloth );
            static constexpr uint32 kEyeBit             = EnumUtil::bit<uint32>( ShadingModelID::Eye );
            static constexpr uint32 kThinTranslucentBit = EnumUtil::bit<uint32>( ShadingModelID::ThinTranslucent );
            static constexpr uint32 kAnisotropicBit     = EnumUtil::bit<uint32>( ShadingModelID::Anisotropic );
            static constexpr uint32 kLayeredModelBits   = kSubsurfaceBit | kClothBit | kEyeBit | kThinTranslucentBit | kAnisotropicBit | EnumUtil::bit<uint32>( ShadingModelID::ClearCoat );
            static constexpr uint32 kLitModelBits       = kLayeredModelBits | EnumUtil::bit<uint32>( ShadingModelID::DefaultLit );

            /** @brief 겹 모델인지 봅니다(표 줄 `ShadingModelEntry` 와 생성한 머티리얼 글이 같은 판정을 쓴다). */
            [[nodiscard]] static bool isLayeredModel( ShadingModelID id ) { return ( kLayeredModelBits & EnumUtil::bit<uint32>( id ) ) != 0; }

            /**
             * @brief 출력 노드의 덧붙임 핀 하나를 읽는 셰이딩 모델입니다(언리얼은 모델이 쓰지 않는 핀을 흐리게 그린다). 표에 없는 여섯 핀(BaseColor … Alpha)은 모든 모델이 받는다.
             * @details 잇거나 값을 적은 핀을 고른 모델이 읽지 않으면 문제다(조용히 버리지 않는다). 겹 핀은 겹 모델이면 모두 적고(MaterialGraphOutput 의 칸이 모두 채워진다),
             *          가림(_bWhenSet)은 잇거나 값을 적었을 때만 적고 define 을 낸다 — 그 핀을 쓰지 않는 그래프의 생성물은 그대로다.
             */
            struct OutputPinUse
            {
                string_view _pin;
                uint32      _modelBits;
                bool        _bWhenSet;
            };
            static constexpr OutputPinUse kArrOutputPinUse[] = {
                {  "AmbientOcclusion",                        kLitModelBits,  true},
                {          "Specular",                    kLayeredModelBits, false},
                {         "ClearCoat",                    kLayeredModelBits, false},
                {"ClearCoatRoughness",                    kLayeredModelBits, false},
                {   "SubsurfaceColor",             kSubsurfaceBit | kEyeBit, false},
                { "TransmissionColor", kSubsurfaceBit | kThinTranslucentBit, false},
                {  "TransmissionWrap", kSubsurfaceBit | kThinTranslucentBit, false},
                {        "SheenColor",                            kClothBit, false},
                {    "SheenRoughness",                            kClothBit, false},
                {             "Cloth",                            kClothBit, false},
                {        "Anisotropy",                      kAnisotropicBit, false},
                {           "Tangent",                      kAnisotropicBit, false},
                {        "IrisNormal",                              kEyeBit, false},
                {          "IrisMask",                              kEyeBit, false},
            };

            [[nodiscard]] static const OutputPinUse* findOutputPinUse( string_view pin )
            {
                return VectorUtil::findBy<&OutputPinUse::_pin>( kArrOutputPinUse, pin );
            }

            static constexpr string_view kLayerMaskField = "_layerMask";
            static constexpr string_view kMaskChannels   = "RGBA";

            /** @brief 셰이딩 모델 Hair 의 머티리얼 칸을 덧붙입니다(이름 · 범위는 hair.material 의 같은 뜻 칸과 같다). */
            static void appendHairProperties( vector<MaterialGraphCompileResult::Field>& inoutListProperty )
            {
                static constexpr float32 kHairShiftLimit = 0.2f; ///< 큐티클 기울기 칸의 범위(± 라디안, hair.material `_shift` 와 같다)
                const auto               add             = [&inoutListProperty]( const utf8* pName, const utf8* pDefault, float32 minValue, float32 maxValue )
                {
                    MaterialGraphCompileResult::Field field;
                    field._name         = pName;
                    field._hlslType     = "float";
                    field._propertyType = MaterialPropertyType::Range;
                    field._defaultValue = pDefault;
                    field._min          = minValue;
                    field._max          = maxValue;
                    inoutListProperty.push_back( std::move( field ) );
                };
                add( "_hairShift", "0.035", -kHairShiftLimit, kHairShiftLimit );
                add( "_hairScatter", "0.5", 0.0f, 1.0f );
                add( "_hairStrandAxis", "1", 0.0f, 1.0f );
            }

            /** @brief 컴파일 한 번의 상태와 단계입니다. */
            struct Session
            {
                const MaterialGraphNodeLibrary*           _pTypes{ nullptr }; ///< 그래프 · 하위 그래프가 쓰는 종류 표(`compile` 이 건다)
                vector<MaterialGraphCompileResult::Field> _listProperty;
                vector<MaterialGraphIssue>                _listIssue;
                vector<string>                            _listGraphStack;     ///< 펼치는 중인 하위 그래프(순환 검사)
                string                                    _body;               ///< `evaluateMaterialGraph` 의 본문
                string                                    _outputLines;        ///< 출력 칸 대입. 층은 그 뒤에 이어 쓴다(층이 아래 칸 `output._x` 를 읽는다)
                string                                    _parameterPrefix;    ///< 층 안 파라미터 칸 이름의 머리(`_<층 노드>`) — 같은 층 파일을 두 번 써도 칸이 갈린다
                string                                    _functions;          ///< `evaluateMaterialGraph` 앞에 둘 함수(Custom 본문 · 붙여 넣은 `.hlsli`)
                vector<NamedValue>                        _listPastedFile;     ///< 붙여 넣은 파일(이름 = 에셋 경로, 식 = 글). 같은 파일은 한 번만 넣는다
                vector<NamedValue>                        _listCalledFunction; ///< CustomFunction 이 부른 함수(이름 = 함수, 식 = 파일). 같은 이름을 다른 파일에서 부르면 문제다
                MaterialGraphLayerLimits                  _layerLimits;
                uint32                                    _nextVariable{ 1 };
                bool                                      _bEmissive{ false };
                bool                                      _bOcclusion{ false }; ///< 가림 핀(AmbientOcclusion)을 잇거나 값을 적었다
                const ShadingModelEntry*                  _pShadingModel{ &kArrShadingModel[kDefaultLitIndex] };
                bool                                      _bPostProcess{ false };
                bool                                      _bLayerPhase{ false };
                bool                                      _bLayerMaskSampled{ false };

                /** @brief 생성 글이 읽는 정점 단계 입력입니다(표 차례). 노드 이름이 아니라 식을 보므로 Custom 본문이 읽어도 열린다. */
                [[nodiscard]] vector<const MaterialGraphNodeRegistry::VaryingInfo*> makeUsedVaryingList() const
                {
                    vector<const MaterialGraphNodeRegistry::VaryingInfo*> listVarying;
                    for ( const MaterialGraphNodeRegistry::VaryingInfo& varying : MaterialGraphNodeRegistry::getVaryingTable() )
                    {
                        string access{ "context._user." };
                        access.append( varying._name );
                        const bool bUsed = usesAccess( _body, access ) || usesAccess( _outputLines, access ) || usesAccess( _functions, access );
                        if ( bUsed )
                            listVarying.push_back( &varying );
                    }
                    return listVarying;
                }

                /** @brief 조각 줄을 쓸 곳입니다. 층의 조각은 출력 대입 뒤에 와야 아래 칸을 읽는다. */
                [[nodiscard]] string& getEmitTarget() { return _bLayerPhase ? _outputLines : _body; }

                /** @brief 하위 그래프 · 층 안 노드의 범위 머리(`<범위><노드>/`)입니다. */
                [[nodiscard]] static string makeChildScope( string_view scope, string_view nodeName )
                {
                    string childScope{ scope };
                    childScope.append( nodeName ).append( "/" );
                    return childScope;
                }

                /** @brief 노드 하나의 생성 줄 앞에 붙는 설명 주석 줄을 `getEmitTarget` 에 씁니다. */
                void emitNodeComment( string_view scope, const MaterialGraphNodeDef& node, string_view typeName )
                {
                    getEmitTarget().append( "    // " ).append( scope ).append( node._name ).append( " (" ).append( typeName ).append( ")\n" );
                }

                void report( string_view scope, string_view nodeName, const utf8* pID, string message )
                {
                    MaterialGraphIssue issue;
                    issue._nodeName = string{ scope };
                    issue._nodeName.append( nodeName );
                    issue._id      = pID;
                    issue._message = std::move( message );
                    _listIssue.push_back( std::move( issue ) );
                }

                /** @brief 서식으로 지은 문제 글을 `report` 로 남깁니다(글을 이어 붙이는 `string` 임시 변수를 두지 않는다). */
                template <typename... Args>
                void reportFormat( string_view scope, string_view nodeName, const utf8* pID, const utf8* pFormat, const Args&... args )
                {
                    StringBuilder<constant::buffer::kMax512> builder;
                    builder.appendFormat( pFormat, args... );
                    report( scope, nodeName, pID, builder.toString() );
                }

                /** @brief 종류 · 이름 · 링크 · 값이 이 그래프 안에서 맞는지 봅니다(핀이 파일에서 오는 하위 그래프 노드의 링크는 펼칠 때 본다). */
                [[nodiscard]] bool validateNodes( const MaterialGraphDef& graph, string_view scope )
                {
                    const size_t issueCount = _listIssue.size();
                    for ( size_t nodeIndex = 0; nodeIndex < graph._listNode.size(); ++nodeIndex )
                    {
                        const MaterialGraphNodeDef& node = graph._listNode[nodeIndex];
                        if ( isValidNodeName( node._name ) == false )
                            report( scope, node._name, "BadName", "node name may hold only letters, digits, space, '_', '-' and '.'" );
                        if ( static_cast<size_t>( graph.findNodeIndex( node._name ).value() ) != nodeIndex ) // 자기 자신이 목록에 있어 늘 찾는다
                            report( scope, node._name, "DuplicateName", "another node has the same name" );
                        const MaterialGraphNodeType* pType = _pTypes->find( node._type );
                        if ( pType == nullptr )
                        {
                            reportFormat( scope, node._name, "UnknownType", "unknown node type '%#'", node._type );
                            continue;
                        }
                        const bool bSubgraphNode = pType->getRole() == MaterialGraphNodeRole::Subgraph;
                        // Custom 의 핀은 값 `Inputs` 가 정한다. 선언이 틀렸으면 핀을 보지 않는다(`emitCustom` 이 그 문제를 남긴다).
                        const string                   customInputs = pType->getRole() == MaterialGraphNodeRole::Custom ? readSettingText( *pType, node, "Inputs" ) : string{};
                        vector<MaterialGraphInputInfo> listCustomPin;
                        const bool                     bCustomPins = pType->getRole() == MaterialGraphNodeRole::Custom && findCustomPinProblem( customInputs, listCustomPin ) == nullptr;
                        const auto                     hasInput    = [&]( string_view pin )
                        {
                            if ( pType->getRole() != MaterialGraphNodeRole::Custom )
                                return pType->findInputIndex( pin ).has_value();
                            return bCustomPins == false || ContainerUtil::containsIf( listCustomPin, [pin]( const MaterialGraphInputInfo& customPin )
                            { return customPin._name == pin; } );
                        };
                        for ( const MaterialGraphLink& link : node._listLink )
                        {
                            if ( bSubgraphNode == false && hasInput( link._pin ) == false )
                                reportFormat( scope, node._name, "UnknownPin", "type has no input pin '%#'", link._pin );
                            if ( graph.findNodeIndex( link._fromNode ).has_value() == false )
                                reportFormat( scope, node._name, "MissingNode", "input '%#' reads missing node '%#'", link._pin, link._fromNode );
                        }
                        for ( const MaterialGraphValue& value : node._listValue )
                        {
                            const bool bUnknownValue = bSubgraphNode == false && hasInput( value._name ) == false && pType->findSetting( value._name ) == nullptr;
                            if ( bUnknownValue )
                                reportFormat( scope, node._name, "UnknownValue", "type has no setting or input named '%#'", value._name );
                        }
                        if ( isAttributeSafe( node._texture.path() ) == false )
                            report( scope, node._name, "BadValue", "asset path holds a character that cannot be written to the material" );
                    }
                    return _listIssue.size() == issueCount;
                }

                /**
                 * @brief 입력 핀 하나의 값입니다: 링크 → 노드 값(상수) → 등록의 기본값. 필수인데 아무것도 없으면 문제를 남기고 `Invalid` 입니다.
                 * @param defaultText 기본값 글. 비면 필수 핀이다
                 */
                [[nodiscard]] Value resolveInput( const MaterialGraphDef& graph, const vector<NodeResult>& listResult, const MaterialGraphNodeDef& node, string_view pin, MaterialGraphValueType type, string_view defaultText, string_view scope )
                {
                    Value                    value;
                    const MaterialGraphLink* pLink = node.findLink( pin );
                    if ( pLink != nullptr )
                    {
                        const uint32 fromIndex = graph.findNodeIndex( pLink->_fromNode ).value(); // 없는 노드는 `validateNodes` 가 거절했다
                        for ( const NamedValue& output : listResult[fromIndex]._listOutput )
                        {
                            if ( output._name == pLink->_fromPin )
                                return output._value;
                        }
                        // 앞 노드가 이미 문제를 남겼으면 출력이 비어 있다 — 없는 핀이라고 또 말하지 않는다.
                        if ( listResult[fromIndex]._listOutput.empty() == false )
                            reportFormat( scope, node._name, "UnknownPin", "input '%#' reads missing output '%#' of node '%#'", pin, pLink->_fromPin, pLink->_fromNode );
                        return value;
                    }
                    const MaterialGraphValue* pValue = node.findValue( pin );
                    if ( pValue != nullptr )
                    {
                        if ( tryMakeLiteral( pValue->_value, type, value ) )
                            return value;
                        reportFormat( scope, node._name, "BadValue", "value '%#' of input '%#' is not %#", pValue->_value, pin, MaterialGraphNodeRegistry::getHLSLTypeName( type ) );
                        return Value{};
                    }
                    if ( defaultText.empty() == false )
                    {
                        if ( tryMakeDefault( defaultText, type, value ) == false )
                            report( scope, node._name, "BadDefault", "the type's default value cannot be read" );
                        return value;
                    }
                    reportFormat( scope, node._name, "MissingPin", "required input pin '%#' is not connected", pin );
                    return value;
                }

                /** @brief @p value 를 @p type 으로 편 식을 씁니다. 이미 문제를 남긴 값(`Invalid`)은 조용히, 크기가 다른 벡터는 TypeMismatch 를 남기고 false 입니다. */
                [[nodiscard]] bool coerceInput( const Value& value, string_view pin, MaterialGraphValueType type, const MaterialGraphNodeDef& node, string_view scope, string& outExpression )
                {
                    if ( value._type == MaterialGraphValueType::Invalid )
                        return false;
                    if ( coerce( value, type, outExpression ) )
                        return true;
                    reportFormat( scope, node._name, "TypeMismatch", "pin '%#' wants %# but got %#", pin, MaterialGraphNodeRegistry::getHLSLTypeName( type ), MaterialGraphNodeRegistry::getHLSLTypeName( value._type ) );
                    return false;
                }

                /** @brief 입력 핀 하나를 읽어(`resolveInput`) @p type 으로 편 식입니다. 문제면 false 이고 문제는 목록에 남았다. */
                [[nodiscard]] bool readInput( const MaterialGraphDef& graph, const vector<NodeResult>& listResult, const MaterialGraphNodeDef& node, string_view pin, MaterialGraphValueType type, string_view defaultText, string_view scope, string& outExpression )
                {
                    const Value value = resolveInput( graph, listResult, node, pin, type, defaultText, scope );
                    return coerceInput( value, pin, type, node, scope, outExpression );
                }

                /** @brief `any` 핀들의 형식을 정합니다. 서로 다른 크기의 벡터가 섞이면 문제를 남깁니다. */
                [[nodiscard]] MaterialGraphValueType resolveAny( const MaterialGraphNodeType& nodeType, const vector<Value>& listInput, const MaterialGraphNodeDef& node, string_view scope )
                {
                    MaterialGraphValueType resolved = MaterialGraphValueType::Float;
                    for ( uint32 index = 0; index < nodeType.getInputCount(); ++index )
                    {
                        const MaterialGraphValueType type         = listInput[index]._type;
                        const bool                   bWiredVector = type != MaterialGraphValueType::Invalid && type != MaterialGraphValueType::Float;
                        if ( nodeType.getInput( index )._type != MaterialGraphValueType::Any || bWiredVector == false )
                            continue;
                        if ( resolved != MaterialGraphValueType::Float && resolved != type )
                        {
                            reportFormat( scope, node._name, "TypeMismatch", "pin '%#' is %# but another input is %#", nodeType.getInput( index )._name, MaterialGraphNodeRegistry::getHLSLTypeName( type ),
                                          MaterialGraphNodeRegistry::getHLSLTypeName( resolved ) );
                            continue;
                        }
                        resolved = type;
                    }
                    return resolved;
                }

                /** @brief 파라미터 노드의 머티리얼 칸을 올리고 칸 이름을 돌려줍니다. 같은 이름 · 같은 형식은 한 칸을 함께 쓴다. 문제가 있으면 빈 글입니다. */
                [[nodiscard]] string registerParameter( const MaterialGraphNodeType& nodeType, const MaterialGraphNodeDef& node, string_view scope )
                {
                    const string localName       = readSettingText( nodeType, node, "Parameter" );
                    const bool   bUnderscoreName = StringUtil::isIdentifier( localName ) && localName.front() == '_';
                    const bool   bReservedName   = bUnderscoreName && ( shaderslot::ShaderFieldNameUtil::isMaterialPaddingField( localName ) || localName == kMaterialStandardProperties._alphaCutoff._name );
                    if ( bUnderscoreName == false || bReservedName )
                    {
                        reportFormat( scope, node._name, "BadParameter", "parameter name '%#' must be an identifier starting with '_' and not _alphaCutoff or %#<number>", localName, shaderslot::kMaterialPaddingFieldPrefix );
                        return {};
                    }
                    StringBuilder<constant::buffer::kMax128> nameBuilder;
                    nameBuilder.appendFormat( "%#%#", _parameterPrefix, localName );
                    string name = nameBuilder.toString();
                    for ( const MaterialGraphCompileResult::Field& field : _listProperty )
                    {
                        if ( field._name != name )
                            continue;
                        if ( field._hlslType == nodeType.getParameterHLSLType() && field._propertyType == nodeType.getParameterPropertyType() )
                            return name;
                        reportFormat( scope, node._name, "ParameterConflict", "parameter '%#' is used with two types: %# and %#", name, MaterialPacking::typeToString( field._propertyType ),
                                      MaterialPacking::typeToString( nodeType.getParameterPropertyType() ) );
                        return {};
                    }
                    MaterialGraphCompileResult::Field field;
                    field._name         = name;
                    field._hlslType     = string{ nodeType.getParameterHLSLType() };
                    field._propertyType = nodeType.getParameterPropertyType();
                    field._assetPath    = node._texture.path();
                    if ( nodeType.findSetting( "Default" ) != nullptr )
                        field._defaultValue = readSettingText( nodeType, node, "Default" );
                    if ( nodeType.findSetting( "Min" ) != nullptr )
                        (void)StringUtil::parseFloat( readSettingText( nodeType, node, "Min" ), field._min ); // 수치가 아니면 앞의 `validateNumericSettings` 가 문제로 남겨 컴파일이 진다
                    if ( nodeType.findSetting( "Max" ) != nullptr )
                        (void)StringUtil::parseFloat( readSettingText( nodeType, node, "Max" ), field._max ); // 위와 같다
                    if ( nodeType.findSetting( "SRGB" ) != nullptr )
                        field._bSRGB = readSettingText( nodeType, node, "SRGB" ) != "0";
                    _listProperty.push_back( std::move( field ) );
                    return name;
                }

                [[nodiscard]] static string readSettingText( const MaterialGraphNodeType& nodeType, const MaterialGraphNodeDef& node, string_view name )
                {
                    const MaterialGraphValue* pValue = node.findValue( name );
                    if ( pValue != nullptr )
                        return pValue->_value;
                    const MaterialGraphNodeType::SettingInfo* pSetting = nodeType.findSetting( name );
                    return pSetting != nullptr ? string{ pSetting->_default } : string{};
                }

                /** @brief 하위 그래프의 핀 선언 노드(GraphInput · GraphOutput) 하나입니다. 문제를 그 노드에 붙이려고 노드를 함께 둔다. */
                struct SubgraphPin
                {
                    const MaterialGraphNodeDef* _pNode;
                    MaterialGraphPinInfo        _pin;
                };

                /** @brief 하위 그래프에서 역할이 @p role 인 노드의 핀(`Name` · `Type`)을 파일 차례로 모읍니다. GraphOutput 은 형식 설정이 없어 Any 다(값을 이은 노드가 정한다). */
                [[nodiscard]] static vector<SubgraphPin> collectSubgraphPins( const MaterialGraphDef& graph, const MaterialGraphNodeLibrary& types, MaterialGraphNodeRole role )
                {
                    vector<SubgraphPin> listPin;
                    for ( const MaterialGraphNodeDef& inner : graph._listNode )
                    {
                        const MaterialGraphNodeType* pType = types.find( inner._type );
                        if ( pType == nullptr || pType->getRole() != role )
                            continue;
                        const MaterialGraphValueType type = role == MaterialGraphNodeRole::GraphInput ? MaterialGraphNodeRegistry::parseValueType( readSettingText( *pType, inner, "Type" ) ) : MaterialGraphValueType::Any;
                        listPin.push_back( SubgraphPin{
                            &inner, MaterialGraphPinInfo{ readSettingText( *pType, inner, "Name" ), type, {} }
                        } );
                    }
                    return listPin;
                }

                /** @brief 수치 설정이 형식에 맞는지 봅니다(식에 쓰이지 않는 `Min` · `Default` 도 데이터의 오타를 잡는다). */
                void validateNumericSettings( const MaterialGraphNodeType& nodeType, const MaterialGraphNodeDef& node, string_view scope )
                {
                    for ( uint32 index = 0; index < nodeType.getSettingCount(); ++index )
                    {
                        const MaterialGraphNodeType::SettingInfo& setting = nodeType.getSetting( index );
                        if ( setting._type == MaterialGraphValueType::String || setting._type == MaterialGraphValueType::Asset )
                            continue;
                        Value        value;
                        const string text = readSettingText( nodeType, node, setting._name );
                        if ( tryMakeLiteral( text, setting._type, value ) )
                            continue;
                        reportFormat( scope, node._name, "BadValue", "setting '%#' value '%#' is not %#", setting._name, text, MaterialGraphNodeRegistry::getHLSLTypeName( setting._type ) );
                    }
                }

                /** @brief 식의 `$핀` · `%설정` 을 펼칩니다. 모르는 이름은 등록의 잘못이라 문제를 남깁니다(단위 테스트가 모든 종류를 펼쳐 본다). */
                [[nodiscard]] string expand( string_view expression, const MaterialGraphNodeType& nodeType, const vector<string>& listInput, const vector<NamedValue>& listOutput, const string& parameterName, const MaterialGraphNodeDef& node, string_view scope )
                {
                    string text;
                    for ( size_t position = 0; position < expression.size(); ++position )
                    {
                        const utf8 c = expression[position];
                        if ( c != '$' && c != '%' )
                        {
                            text.push_back( c );
                            continue;
                        }
                        size_t tokenEnd = position + 1;
                        while ( tokenEnd < expression.size() && CharUtil::isIdentifierChar( expression[tokenEnd] ) )
                        {
                            ++tokenEnd;
                        }
                        const string_view token = expression.substr( position + 1, tokenEnd - position - 1 );
                        position                = tokenEnd - 1;
                        bool bFound             = false;
                        if ( c == '$' )
                        {
                            const optional<uint32> inputIndex = nodeType.findInputIndex( token );
                            if ( inputIndex.has_value() )
                            {
                                text.append( listInput[*inputIndex] );
                                bFound = true;
                            }
                            for ( const NamedValue& output : listOutput )
                            {
                                if ( bFound == false && output._name == token )
                                {
                                    text.append( output._value._expression );
                                    bFound = true;
                                }
                            }
                        }
                        else if ( token == "Parameter" && nodeType.getParameterHLSLType().empty() == false )
                        {
                            text.append( "context._material." ).append( parameterName );
                            bFound = true;
                        }
                        else if ( nodeType.findSetting( token ) != nullptr )
                        {
                            Value value;
                            bFound = tryMakeLiteral( readSettingText( nodeType, node, token ), nodeType.findSetting( token )->_type, value );
                            text.append( value._expression );
                        }
                        if ( bFound == false )
                            reportFormat( scope, node._name, "BadSnippet", "the type's expression names unknown '%#'", token );
                    }
                    return text;
                }

                /** @brief HLSL 조각 노드 하나를 펼칩니다. */
                void emitSnippet( const MaterialGraphDef& graph, const vector<NodeResult>& listResult, const MaterialGraphNodeDef& node, const MaterialGraphNodeType& nodeType, string_view scope, NodeResult& outResult )
                {
                    vector<Value> listValue;
                    bool          bAllRead = true;
                    for ( uint32 index = 0; index < nodeType.getInputCount(); ++index )
                    {
                        const MaterialGraphInputInfo& pin = nodeType.getInput( index );
                        listValue.push_back( resolveInput( graph, listResult, node, pin._name, pin._type, pin._default, scope ) );
                        bAllRead = bAllRead && listValue.back()._type != MaterialGraphValueType::Invalid;
                    }
                    validateNumericSettings( nodeType, node, scope );
                    const MaterialGraphValueType anyType = resolveAny( nodeType, listValue, node, scope );
                    vector<string>               listInput;
                    for ( uint32 index = 0; index < nodeType.getInputCount(); ++index )
                    {
                        const MaterialGraphInputInfo& pin    = nodeType.getInput( index );
                        const MaterialGraphValueType  wanted = pin._type == MaterialGraphValueType::Any ? anyType : pin._type;
                        string                        expression;
                        if ( coerceInput( listValue[index], pin._name, wanted, node, scope, expression ) == false )
                            bAllRead = false;
                        listInput.push_back( std::move( expression ) );
                    }
                    string parameterName;
                    if ( nodeType.getParameterHLSLType().empty() == false )
                    {
                        parameterName = registerParameter( nodeType, node, scope );
                        bAllRead      = bAllRead && parameterName.empty() == false;
                    }
                    if ( bAllRead == false )
                        return; // 문제는 남겼다 — 이 노드의 출력은 비어 뒤 노드가 같은 문제를 다시 말하지 않는다
                    string includeText;
                    if ( nodeType.getIncludeFile().empty() == false && pasteFile( nodeType.getIncludeFile(), node, scope, includeText ) == false )
                        return;

                    emitNodeComment( scope, node, nodeType.getName() );
                    const uint32 variable = _nextVariable++;
                    for ( uint32 index = 0; index < nodeType.getOutputCount(); ++index )
                    {
                        const MaterialGraphNodeType::OutputInfo& output = nodeType.getOutput( index );
                        const MaterialGraphValueType             type   = output._type == MaterialGraphValueType::Any ? anyType : output._type;
                        // 생성 HLSL 의 이름이라 잘리면 셰이더가 깨진다. 출력 이름 길이는 노드 정의가 정하므로 힙으로 늘어나는 빌더에 쓴다.
                        StringBuilder<constant::buffer::kMax64> variableName;
                        variableName.appendFormat( "n%#_%#", variable, output._name );
                        const string expression = expand( output._expression, nodeType, listInput, outResult._listOutput, parameterName, node, scope );
                        getEmitTarget().append( "    const " ).append( MaterialGraphNodeRegistry::getHLSLTypeName( type ) ).append( " " ).append( variableName.view() ).append( " = " ).append( expression ).append( ";\n" );
                        outResult._listOutput.push_back( NamedValue{
                            string{ output._name },
                            Value{ variableName.toString(), type }
                        } );
                    }
                }

                /**
                 * @brief `.hlsli` 파일 @p path 를 함수 자리에 한 번 붙여 넣고 그 글을 @p outText 에 담습니다. 경로 · 읽기 · 글의 문제는 남기고 false 입니다.
                 * @details include 대신 붙여 넣는다. 편집기 미리보기는 생성물을 작업 도메인(scratch)에 써서 상대 include 가 게임 도메인 파일에 닿지 않는다. 붙여 넣으면 파일 글이
                 *          생성물 내용 해시에 들어 파일만 고쳐도 셰이더 경로가 바뀌고 다시 쿠킹된다(하위 그래프를 펼치는 것과 같은 길, 언리얼 Material Function 도 펼친다 — 기억에 의존).
                 */
                [[nodiscard]] bool pasteFile( string_view path, const MaterialGraphNodeDef& node, string_view scope, string& outText )
                {
                    if ( const NamedValue* const pPasted = VectorUtil::findBy<&NamedValue::_name>( _listPastedFile, path ) )
                    {
                        outText = pPasted->_value._expression;
                        return true;
                    }
                    const bool bShaderHeader = StringUtil::endsWith( path, ".hlsli", TextCase::IgnoreCase ) && ShaderSourceID{ path }.getShadersFolder().has_value() && isAttributeSafe( path );
                    if ( bShaderHeader == false )
                    {
                        reportFormat( scope, node._name, "BadCustom", "file '%#' must be a .hlsli asset path under a domain shaders folder (game/shaders/<pack>/...)", path );
                        return false;
                    }
                    string text;
                    if ( AssetIO::readTextAsset( AssetID{ path }, text ) == false )
                    {
                        reportFormat( scope, node._name, "CustomFileUnreadable", "file cannot be read: %#", path );
                        return false;
                    }
                    outText.clear();
                    for ( const utf8 c : text )
                    {
                        if ( c != '\r' )
                            outText.push_back( c ); // 체크아웃의 줄끝이 생성물 해시를 바꾸지 않게
                    }
                    const utf8* pProblem = findHLSLTextProblem( outText, true );
                    if ( pProblem != nullptr )
                    {
                        reportFormat( scope, node._name, "BadCustom", "%#: %#", path, pProblem );
                        return false;
                    }
                    _functions.append( "// File " ).append( path ).append( "\n" ).append( outText );
                    _functions.append( outText.empty() == false && outText.back() == '\n' ? "\n" : "\n\n" );
                    _listPastedFile.push_back( NamedValue{
                        string{ path },
                        Value{ outText, MaterialGraphValueType::String }
                    } );
                    return true;
                }

                /**
                 * @brief Custom · CustomFunction 노드 하나를 함수 호출로 펼칩니다. 입력 핀은 값 `Inputs` 의 선언이고 출력은 `Out` 하나(`Output` 형식)입니다.
                 * @details Custom 은 본문을 `sw_custom_<번호>( PixelContext context, 입력… )` 함수로 감싼다 — 번호가 생성물 안에서 하나라 노드 이름 · 본문이 이름을 겹치게 하지 못한다.
                 *          CustomFunction 은 파일을 붙여 넣고(`pasteFile`) `Function( 입력… )` 을 부른다. 같은 함수 이름을 다른 파일에서 부르면 문제다.
                 */
                void emitCustom( const MaterialGraphDef& graph, const vector<NodeResult>& listResult, const MaterialGraphNodeDef& node, const MaterialGraphNodeType& nodeType, string_view scope, NodeResult& outResult )
                {
                    const string                   inputsText = readSettingText( nodeType, node, "Inputs" );
                    vector<MaterialGraphInputInfo> listPin;
                    const utf8*                    pProblem = findCustomPinProblem( inputsText, listPin );
                    if ( pProblem != nullptr )
                    {
                        report( scope, node._name, "BadCustom", pProblem );
                        return;
                    }
                    const MaterialGraphValueType outputType = MaterialGraphNodeRegistry::parseValueType( readSettingText( nodeType, node, "Output" ) );
                    if ( isVectorType( outputType ) == false )
                    {
                        report( scope, node._name, "BadCustom", "Output must be float, float2, float3 or float4" );
                        return;
                    }
                    string arguments;
                    bool   bAllRead = true;
                    for ( const MaterialGraphInputInfo& pin : listPin )
                    {
                        string expression;
                        if ( readInput( graph, listResult, node, pin._name, pin._type, pin._default, scope, expression ) == false )
                        {
                            bAllRead = false;
                            continue;
                        }
                        arguments.append( arguments.empty() ? "" : ", " ).append( expression );
                    }
                    if ( bAllRead == false )
                        return;

                    const utf8* const pOutputType = MaterialGraphNodeRegistry::getHLSLTypeName( outputType );
                    const uint32      variable    = _nextVariable++;
                    string            call;
                    if ( nodeType.findSetting( "Body" ) != nullptr )
                    {
                        const string      body     = readSettingText( nodeType, node, "Body" );
                        const utf8* const pProblem = body.empty() ? "Body is empty" : findHLSLTextProblem( body, false );
                        if ( pProblem != nullptr )
                        {
                            report( scope, node._name, "BadCustom", pProblem );
                            return;
                        }
                        StringBuilder<constant::buffer::kMax64> functionName;
                        functionName.appendFormat( "%#%#", kCustomFunctionPrefix, variable );
                        _functions.append( "// " ).append( scope ).append( node._name ).append( " (Custom)\n" ).append( pOutputType ).append( " " ).append( functionName.view() ).append( "( PixelContext context" );
                        for ( const MaterialGraphInputInfo& pin : listPin )
                        {
                            _functions.append( ", " ).append( MaterialGraphNodeRegistry::getHLSLTypeName( pin._type ) ).append( " " ).append( pin._name );
                        }
                        _functions.append( " )\n{\n" ).append( body ).append( "\n}\n\n" ); // 본문 끝의 `//` 주석이 닫는 괄호를 먹지 않게 줄을 바꾼다
                        call.append( functionName.view() ).append( "( context" ).append( arguments.empty() ? "" : ", " ).append( arguments ).append( " )" );
                    }
                    else
                    {
                        const string function = readSettingText( nodeType, node, "Function" );
                        if ( isNameAvailable( function ) == false )
                        {
                            report( scope, node._name, "BadCustom", "Function must be an identifier that is not an HLSL word and does not start with sw_custom_" );
                            return;
                        }
                        const expected<AssetReferenceTarget> target = AssetIndex::readReferenceText( readSettingText( nodeType, node, "File" ) );
                        if ( target.has_value() == false )
                        {
                            reportFormat( scope, node._name, "BadCustom", "File '%#' is %#", target.error().detail(), target.error().message() );
                            return;
                        }
                        const string& file = target->_path; // 아래는 모두 푼 경로만 쓴다 — 적힌 글(`guid:`)이 섞이면 생성물의 `// File` 줄과 해시가 갈린다
                        string        fileText;
                        if ( pasteFile( file, node, scope, fileText ) == false )
                            return;
                        if ( hasFunctionCall( fileText, function ) == false )
                        {
                            reportFormat( scope, node._name, "BadCustom", "%# does not define function '%#'", file, function );
                            return;
                        }
                        const NamedValue* const pConflict = VectorUtil::findIf( _listCalledFunction, [&]( const NamedValue& called )
                        { return called._name == function && called._value._expression != file; } );
                        if ( pConflict != nullptr )
                        {
                            reportFormat( scope, node._name, "FunctionConflict", "function '%#' is called from %# and %#", function, pConflict->_value._expression, file );
                            return;
                        }
                        _listCalledFunction.push_back( NamedValue{
                            function, Value{ file, MaterialGraphValueType::String }
                        } );
                        call.append( function ).append( "( " ).append( arguments ).append( " )" );
                    }
                    fixed_string<constant::buffer::kMax64> variableName;
                    formatstring( variableName, "n%#_Out", variable );
                    emitNodeComment( scope, node, nodeType.getName() );
                    getEmitTarget().append( "    const " ).append( pOutputType ).append( " " ).append( variableName.c_str() ).append( " = " ).append( call ).append( ";\n" );
                    outResult._listOutput.push_back( NamedValue{
                        string{ "Out" },
                        Value{ variableName.toString(), outputType }
                    } );
                }

                /** @brief 출력 노드입니다 — 입력 핀 이름이 표면 칸입니다(`BaseColor` → `output._baseColor`). */
                void emitOutput( const MaterialGraphDef& graph, const vector<NodeResult>& listResult, const MaterialGraphNodeDef& node, const MaterialGraphNodeType& nodeType, string_view scope )
                {
                    // 셰이딩 모델을 먼저 읽는다 — 덧붙임 핀을 적을지가 모델에 달렸다. 후처리 출력은 이 설정이 없다(빛을 받지 않는다).
                    if ( _bPostProcess == false )
                    {
                        const string             shadingModelText = readSettingText( nodeType, node, "ShadingModel" );
                        const ShadingModelEntry* pShadingModel    = findShadingModel( shadingModelText );
                        if ( pShadingModel != nullptr )
                        {
                            _pShadingModel = pShadingModel;
                        }
                        else
                        {
                            string message;
                            StringBuilder<>::appendFormatTo( message, "ShadingModel '%#' - must be one of", shadingModelText );
                            for ( const ShadingModelEntry& entry : kArrShadingModel )
                            {
                                message.append( " " ).append( entry._name );
                            }
                            message.append( " (case-sensitive; coat variants follow the ClearCoat pin per pixel)" );
                            report( scope, node._name, "BadValue", std::move( message ) );
                        }
                    }
                    const uint32 modelBit = EnumUtil::bit<uint32>( _pShadingModel->_id );
                    for ( uint32 index = 0; index < nodeType.getInputCount(); ++index )
                    {
                        const MaterialGraphInputInfo& pin  = nodeType.getInput( index );
                        const OutputPinUse*           pUse = findOutputPinUse( pin._name );
                        if ( pUse != nullptr )
                        {
                            const bool bSet  = node.findLink( pin._name ) != nullptr || node.findValue( pin._name ) != nullptr;
                            const bool bRead = ( pUse->_modelBits & modelBit ) != 0;
                            if ( bSet && bRead == false )
                                reportFormat( scope, node._name, "UnusedPin", "pin '%#' is not read by ShadingModel %#", pin._name, _pShadingModel->_name );
                            const bool bWrite = pUse->_bWhenSet ? ( bSet && bRead ) : _pShadingModel->isLayered();
                            if ( bWrite == false )
                                continue;
                            _bOcclusion = _bOcclusion || pUse->_bWhenSet;
                        }
                        string expression;
                        if ( readInput( graph, listResult, node, pin._name, pin._type, pin._default, scope, expression ) == false )
                            continue;
                        string field{ pin._name };
                        field[0] = CharUtil::toLower( field[0] );
                        _outputLines.append( "    output._" ).append( field ).append( " = " ).append( expression ).append( ";\n" );
                    }
                    // 후처리 출력(Color · Opacity)은 빛을 받지 않는다 — 발광 · 셰이딩 모델이 없다.
                    if ( _bPostProcess )
                        return;
                    _bEmissive = node.findLink( "Emissive" ) != nullptr || node.findValue( "Emissive" ) != nullptr;
                }

                /** @brief 하위 그래프 · 층 노드가 가리키는 그래프(`_subgraph`)를 읽습니다. 경로 없음 · 순환 · 읽기 실패 · 하위 그래프가 아님은 문제를 남기고 false 입니다. */
                [[nodiscard]] bool loadSubgraph( const MaterialGraphNodeDef& node, string_view scope, MaterialGraphDef& outGraph )
                {
                    if ( node._subgraph.empty() )
                    {
                        report( scope, node._name, "MissingSubgraph", "subgraph node has no graph (_subgraph)" );
                        return false;
                    }
                    for ( const string& stacked : _listGraphStack )
                    {
                        if ( node._subgraph != stacked )
                            continue;
                        reportFormat( scope, node._name, "SubgraphCycle", "subgraph cycle through %#", node._subgraph.path() );
                        return false;
                    }
                    if ( outGraph.loadFromAsset( node._subgraph.getAssetID() ) == false )
                    {
                        reportFormat( scope, node._name, "SubgraphUnreadable", "subgraph cannot be read: %#", node._subgraph.path() );
                        return false;
                    }
                    if ( MaterialGraphCompileResult::isSubgraph( outGraph, *_pTypes ) == false )
                    {
                        reportFormat( scope, node._name, "NotSubgraph", "%# has no GraphOutput node or has an Output node - it is not a subgraph", node._subgraph.path() );
                        return false;
                    }
                    return true;
                }

                /**
                 * @brief 하위 그래프 노드를 펼칩니다(언리얼 Material Function 처럼 호출이 아니라 펼침이다 — 칸 · 순열이 머티리얼 하나로 모인다).
                 * @details 핀은 하위 그래프의 GraphInput 이 정하므로 노드의 링크 · 값 이름은 여기서 그 핀과 대조한다(`validateNodes` 는 파일을 읽지 않아 보지 못한다).
                 */
                void emitSubgraph( const MaterialGraphDef& graph, const vector<NodeResult>& listResult, const MaterialGraphNodeDef& node, string_view scope, NodeResult& outResult )
                {
                    MaterialGraphDef subgraph;
                    if ( loadSubgraph( node, scope, subgraph ) == false )
                        return;
                    vector<NamedValue> listArgument;
                    vector<string>     listPinName;
                    bool               bAllRead = true;
                    for ( const SubgraphPin& input : collectSubgraphPins( subgraph, *_pTypes, MaterialGraphNodeRole::GraphInput ) )
                    {
                        const string&                pinName = input._pin._name;
                        const MaterialGraphValueType type    = input._pin._type;
                        listPinName.push_back( pinName );
                        if ( isVectorType( type ) == false )
                        {
                            report( scope, input._pNode->_name, "BadValue", "GraphInput type must be float, float2, float3 or float4" );
                            bAllRead = false;
                            continue;
                        }
                        string expression;
                        if ( readInput( graph, listResult, node, pinName, type, {}, scope, expression ) == false )
                        {
                            bAllRead = false;
                            continue;
                        }
                        listArgument.push_back( NamedValue{
                            pinName, Value{ std::move( expression ), type }
                        } );
                    }
                    // 하위 그래프에 없는 핀에 건 링크 · 값은 펼치면 아무도 읽지 않는다 — 이름을 틀리면 말없이 빠졌다.
                    const auto hasPin = [&listPinName]( string_view pin )
                    { return VectorUtil::contains( listPinName, pin ); };
                    for ( const MaterialGraphLink& link : node._listLink )
                    {
                        if ( hasPin( link._pin ) )
                            continue;
                        reportFormat( scope, node._name, "UnknownPin", "subgraph has no input pin '%#'", link._pin );
                        bAllRead = false;
                    }
                    for ( const MaterialGraphValue& value : node._listValue )
                    {
                        if ( hasPin( value._name ) )
                            continue;
                        reportFormat( scope, node._name, "UnknownValue", "subgraph has no input named '%#'", value._name );
                        bAllRead = false;
                    }
                    if ( bAllRead == false )
                        return;
                    const string innerScope = makeChildScope( scope, node._name );
                    _listGraphStack.push_back( node._subgraph.path() );
                    (void)emitGraph( subgraph, innerScope, listArgument, false, outResult._listOutput ); // 문제는 목록에 남았다
                    _listGraphStack.pop_back();
                }

                [[nodiscard]] static const LayerAttribute* findLayerAttribute( string_view pin )
                {
                    return VectorUtil::findBy<&LayerAttribute::_pin>( kArrLayerAttribute, pin );
                }

                /** @brief 머티리얼 칸 하나를 더합니다. 같은 이름의 칸이 이미 있으면 문제를 남기고 false 입니다(층 칸은 노드 이름으로 정해져 겹치면 데이터의 잘못이다). */
                [[nodiscard]] bool addLayerField( MaterialGraphCompileResult::Field field, const MaterialGraphNodeDef& node, string_view scope )
                {
                    if ( VectorUtil::findBy<&MaterialGraphCompileResult::Field::_name>( _listProperty, field._name ) != nullptr )
                    {
                        reportFormat( scope, node._name, "ParameterConflict", "layer field '%#' is already a field of the material", field._name );
                        return false;
                    }
                    _listProperty.push_back( std::move( field ) );
                    return true;
                }

                /** @brief 층 마스크 식입니다: 핀 `Mask` 를 이었거나 값을 적었으면 그 값, 아니면 `MaskChannel` 이 고른 `_layerMask` 의 채널(처음 쓸 때 한 번 읽는다), `None` 이면 1 입니다. 문제면 빈 글입니다. */
                [[nodiscard]] string makeLayerMask( const MaterialGraphDef& graph, const vector<NodeResult>& listResult, const MaterialGraphNodeDef& node, const MaterialGraphNodeType& nodeType, string_view scope )
                {
                    if ( node.findLink( "Mask" ) != nullptr || node.findValue( "Mask" ) != nullptr )
                    {
                        // 링크는 앞 노드의 형식 그대로 온다 — 벡터를 `const float` 에 넣으면 HLSL 이 조용히 첫 칸만 남긴다.
                        string expression;
                        if ( readInput( graph, listResult, node, "Mask", MaterialGraphValueType::Float, {}, scope, expression ) == false )
                            return {};
                        return expression;
                    }
                    const string channel = readSettingText( nodeType, node, "MaskChannel" );
                    if ( channel == "None" )
                        return string{ "1.0f" };
                    const size_t channelIndex = channel.size() == 1 ? kMaskChannels.find( channel.front() ) : string_view::npos;
                    if ( channelIndex == string_view::npos || channelIndex >= _layerLimits._maxMaskChannelCount )
                    {
                        reportFormat( scope, node._name, "BadValue", "MaskChannel '%#' must be None or one of the first %# channels (%#)", channel, kMaskChannels.substr( 0, _layerLimits._maxMaskChannelCount ),
                                      MaterialGraphLayerLimits::kConfigFile.getPath() );
                        return {};
                    }
                    if ( _bLayerMaskSampled == false )
                    {
                        MaterialGraphCompileResult::Field field;
                        field._name         = string{ kLayerMaskField };
                        field._hlslType     = "uint";
                        field._propertyType = MaterialPropertyType::Texture2D;
                        field._bSRGB        = false; // 마스크는 색이 아니라 비율이다
                        if ( addLayerField( std::move( field ), node, scope ) == false )
                            return {};
                        _outputLines.append( "    const float4 layerMask = MaterialTexture::sampleIndex( context._material._layerMask, context._uv );\n" );
                        _bLayerMaskSampled = true;
                    }
                    string expression{ "layerMask." };
                    expression.push_back( CharUtil::toLower( channel.front() ) );
                    return expression;
                }

                /**
                 * @brief 층 노드 하나를 펼쳐 출력 위에 얹습니다. 층 그래프(하위 그래프)의 `GraphOutput` 이 표면 칸이고 `GraphInput` 은 아래 칸을 읽습니다.
                 * @details 생성 길은 하위 그래프와 같다(펼침, 런타임은 생성물만 읽는다). 층 안 파라미터는 `_<노드>` 를 머리에 붙인 칸이고, 칸 `_<노드>Weight` 가 마스크에 곱해져
                 *          자식 `.material` 이 0 을 적으면 층이 꺼진다. 켜고 끄기를 값으로 두어 셰이더 · PSO 가 하나다(언리얼은 층 보이기를 정적 스위치로 다시 컴파일하고,
                 *          유니티 HDRP Layered Lit 은 층 수가 키워드다 — 기억에 의존). 층 파일을 바꾸는 변형은 셰이더가 달라지므로 그래프 `_base` 로 한다.
                 */
                void emitLayer( const MaterialGraphDef& graph, const vector<NodeResult>& listResult, const MaterialGraphNodeDef& node, const MaterialGraphNodeType& nodeType, string_view scope )
                {
                    if ( StringUtil::isIdentifier( node._name ) == false )
                    {
                        report( scope, node._name, "BadName", "layer node name prefixes material fields - use letters, digits and '_'" );
                        return;
                    }
                    validateNumericSettings( nodeType, node, scope );
                    MaterialGraphDef layer;
                    if ( loadSubgraph( node, scope, layer ) == false )
                        return;

                    vector<NamedValue> listArgument;
                    bool               bAllRead = true;
                    for ( const SubgraphPin& input : collectSubgraphPins( layer, *_pTypes, MaterialGraphNodeRole::GraphInput ) )
                    {
                        const string&         pinName    = input._pin._name;
                        const LayerAttribute* pAttribute = findLayerAttribute( pinName );
                        if ( pAttribute == nullptr || input._pin._type != pAttribute->_type )
                        {
                            reportFormat( scope, input._pNode->_name, "BadLayerPin", "layer input '%#' must be a surface attribute below the layer with its type (BaseColor float3, Metallic float, Roughness float, Normal float3, Emissive float3)", pinName );
                            bAllRead = false;
                            continue;
                        }
                        string below{ "output." };
                        below.append( pAttribute->_field );
                        listArgument.push_back( NamedValue{
                            pinName, Value{ std::move( below ), pAttribute->_type }
                        } );
                    }
                    const string mask = makeLayerMask( graph, listResult, node, nodeType, scope );
                    if ( bAllRead == false || mask.empty() )
                        return;

                    StringBuilder<constant::buffer::kMax128> weightNameBuilder;
                    weightNameBuilder.appendFormat( "_%#Weight", node._name );
                    const string                      weightName = weightNameBuilder.toString();
                    MaterialGraphCompileResult::Field weight;
                    weight._name         = weightName;
                    weight._hlslType     = "float";
                    weight._propertyType = MaterialPropertyType::Range;
                    weight._defaultValue = readSettingText( nodeType, node, "Weight" );
                    if ( addLayerField( std::move( weight ), node, scope ) == false )
                        return;

                    const string                             innerScope     = makeChildScope( scope, node._name );
                    const string                             previousPrefix = _parameterPrefix;
                    StringBuilder<constant::buffer::kMax128> prefixBuilder;
                    prefixBuilder.appendFormat( "_%#", node._name );
                    _parameterPrefix = prefixBuilder.toString();
                    _listGraphStack.push_back( node._subgraph.path() );
                    vector<NamedValue> listLayerOutput;
                    const bool         bLayerEmitted = emitGraph( layer, innerScope, listArgument, false, listLayerOutput );
                    _listGraphStack.pop_back();
                    _parameterPrefix = previousPrefix;
                    if ( bLayerEmitted == false )
                        return;

                    const uint32                           variable = _nextVariable++;
                    fixed_string<constant::buffer::kMax64> maskName;
                    formatstring( maskName, "n%#_Mask", variable );
                    _outputLines.append( "    // " ).append( scope ).append( node._name ).append( " (Layer " ).append( node._subgraph.path() ).append( ")\n" );
                    _outputLines.append( "    const float " ).append( maskName.c_str() ).append( " = saturate( " ).append( mask ).append( " * context._material." ).append( weightName ).append( " );\n" );
                    for ( const NamedValue& output : listLayerOutput )
                    {
                        const LayerAttribute* pAttribute = findLayerAttribute( output._name );
                        string                expression;
                        if ( pAttribute == nullptr || coerce( output._value, pAttribute->_type, expression ) == false )
                        {
                            reportFormat( scope, node._name, "BadLayerPin", "layer output '%#' must be a surface attribute (BaseColor float3, Metallic float, Roughness float, Normal float3, Emissive float3)", output._name );
                            continue;
                        }
                        const string                             field{ pAttribute->_field };
                        StringBuilder<constant::buffer::kMax512> blended;
                        blended.appendFormat( "lerp( output.%#, %#, %# )", field, expression, maskName.c_str() );
                        _outputLines.append( "    output." ).append( field ).append( " = " );
                        if ( pAttribute->_bNormalized )
                            _outputLines.append( "normalize( " ).append( blended.view() ).append( " )" );
                        else
                            _outputLines.append( blended.view() );
                        _outputLines.append( ";\n" );
                        _bEmissive = _bEmissive || pAttribute->_bEmissive;
                    }
                }

                /** @brief 층은 머티리얼 그래프에만 있고 수가 상한(`Config/Dev/DevConfig.json:_materialLayers`) 안인지 봅니다. 상한은 층이 있을 때만 읽는다. */
                [[nodiscard]] bool validateLayers( const MaterialGraphDef& graph, const vector<uint32>& listLayer, bool bMaterial, string_view scope )
                {
                    if ( bMaterial == false )
                    {
                        report( scope, graph._listNode[listLayer.front()]._name, "LayerOutsideMaterial", "a Layer node belongs in a material graph, not in a subgraph or a layer" );
                        return false;
                    }
                    const expected<MaterialGraphLayerLimits> limits = ConfigReader::readConfig( MaterialGraphLayerLimits::kConfigFile );
                    if ( limits.has_value() == false )
                    {
                        report( scope, "(graph)", "LayerLimitsUnreadable", StringUtil::toString( limits.error() ) );
                        return false;
                    }
                    _layerLimits = *limits;
                    if ( listLayer.size() > _layerLimits._maxLayerCount )
                    {
                        reportFormat( scope, graph._listNode[listLayer[_layerLimits._maxLayerCount]]._name, "TooManyLayers", "the material has more layers than _maxLayerCount in %#",
                                      MaterialGraphLayerLimits::kConfigFile.getPath() );
                        return false;
                    }
                    return true;
                }

                /**
                 * @brief 그래프 하나를 펼칩니다. 머티리얼은 `Output` 이, 하위 그래프는 `GraphOutput` 들이 뿌리이고 뿌리에 닿지 않는 노드는 펼치지 않습니다(언리얼의 쓰이지 않는 노드와 같다).
                 * @param listArgument 하위 그래프의 입력 값
                 * @param outListGraphOutput 하위 그래프의 출력 값
                 * @return 이 그래프에서 새 문제가 없으면 true 입니다.
                 */
                [[nodiscard]] bool emitGraph( const MaterialGraphDef& graph, string_view scope, const vector<NamedValue>& listArgument, bool bMaterial, vector<NamedValue>& outListGraphOutput )
                {
                    const size_t issueCount = _listIssue.size();
                    if ( validateNodes( graph, scope ) == false )
                        return false;

                    const MaterialGraphNodeRole rootRole = bMaterial ? MaterialGraphNodeRole::Output : MaterialGraphNodeRole::GraphOutput;
                    vector<uint32>              listRoot;
                    vector<uint32>              listLayer;
                    for ( uint32 nodeIndex = 0; nodeIndex < static_cast<uint32>( graph._listNode.size() ); ++nodeIndex )
                    {
                        const MaterialGraphNodeRole role = _pTypes->find( graph._listNode[nodeIndex]._type )->getRole();
                        if ( role == rootRole )
                            listRoot.push_back( nodeIndex );
                        if ( role == MaterialGraphNodeRole::Layer )
                            listLayer.push_back( nodeIndex );
                    }
                    if ( listRoot.empty() )
                    {
                        report( scope, "(graph)", "NoOutput", "the graph has no Output node" );
                        return false;
                    }
                    if ( bMaterial && listRoot.size() > 1 )
                    {
                        report( scope, graph._listNode[listRoot[1]]._name, "TwoOutputs", "the graph has more than one Output node" );
                        return false;
                    }
                    if ( listLayer.empty() == false && validateLayers( graph, listLayer, bMaterial, scope ) == false )
                        return false;
                    // 층은 출력 뒤에 노드 차례대로 쌓는다 — 뿌리 목록의 차례가 곧 층 차례다(언리얼 Material Layers 의 층 목록과 같은 자리).
                    listRoot.insert( listRoot.end(), listLayer.begin(), listLayer.end() );

                    // 링크가 간선이다(받는 노드가 내는 노드를 기다린다). 깊이 우선이라 링크 차례가 생성 HLSL 의 차례이고 내용 해시에 든다.
                    DependencyGraph dependencyGraph{ static_cast<uint32>( graph._listNode.size() ) };
                    for ( uint32 nodeIndex = 0; nodeIndex < static_cast<uint32>( graph._listNode.size() ); ++nodeIndex )
                    {
                        for ( const MaterialGraphLink& link : graph._listNode[nodeIndex]._listLink )
                        {
                            dependencyGraph.addDependency( nodeIndex, graph.findNodeIndex( link._fromNode ).value() ); // 없는 노드는 `validateNodes` 가 거절했다
                        }
                    }
                    const DependencyGraph::Order order = dependencyGraph.sortDepthFirst( listRoot );
                    if ( order.isSorted() == false )
                    {
                        string message{ "cycle: " };
                        StringUtil::appendJoined( message, order._listCycle, " -> ", [&graph]( const uint32 nodeIndex ) -> const string&
                        { return graph._listNode[nodeIndex]._name; } );
                        report( scope, graph._listNode[order._listCycle.front()]._name, "Cycle", std::move( message ) );
                        return false;
                    }

                    vector<NodeResult> listResult;
                    listResult.resize( graph._listNode.size() );
                    for ( const uint32 nodeIndex : order._listOrder )
                    {
                        const MaterialGraphNodeDef&  node     = graph._listNode[nodeIndex];
                        const MaterialGraphNodeType& nodeType = *_pTypes->find( node._type );
                        switch ( nodeType.getRole() )
                        {
                            case MaterialGraphNodeRole::Snippet:
                            {
                                // 화면 입력(장면 색 · 깊이 · G버퍼)은 후처리 그래프만 읽는다 — 표면 셰이더에는 그 입력이 없어 컴파일이 멈춘다. 펼침은 그대로 해 등록 오타도 잡는다.
                                if ( _bPostProcess == false && nodeType.getDomain() == MaterialGraphNodeDomain::PostProcess )
                                    report( scope, node._name, "DomainMismatch", "a Post Process input node needs a PostProcessOutput graph" );
                                emitSnippet( graph, listResult, node, nodeType, scope, listResult[nodeIndex] );
                                break;
                            }
                            case MaterialGraphNodeRole::Output:
                            {
                                emitOutput( graph, listResult, node, nodeType, scope );
                                _bLayerPhase = true; // 뒤에 오는 노드는 층과 그 마스크뿐이다(뿌리 차례)
                                break;
                            }
                            case MaterialGraphNodeRole::Layer:
                            {
                                // 층은 표면 칸(BaseColor · Roughness …) 위에 쌓는다 — 후처리 출력에는 그 칸이 없다.
                                if ( _bPostProcess )
                                {
                                    report( scope, node._name, "DomainMismatch", "a Layer stacks surface fields - a PostProcessOutput graph has none" );
                                    break;
                                }
                                emitLayer( graph, listResult, node, nodeType, scope );
                                break;
                            }
                            case MaterialGraphNodeRole::Subgraph:
                            {
                                emitSubgraph( graph, listResult, node, scope, listResult[nodeIndex] );
                                break;
                            }
                            case MaterialGraphNodeRole::Custom:
                            {
                                emitCustom( graph, listResult, node, nodeType, scope, listResult[nodeIndex] );
                                break;
                            }
                            case MaterialGraphNodeRole::GraphInput:
                            {
                                const string pinName = readSettingText( nodeType, node, "Name" );
                                for ( const NamedValue& argument : listArgument )
                                {
                                    if ( argument._name == pinName )
                                        listResult[nodeIndex]._listOutput.push_back( NamedValue{ string{ "Out" }, argument._value } );
                                }
                                // 하위 그래프 · 층은 펼치기 전에 GraphInput 마다 인자를 채운다 — 인자가 없는 것은 머티리얼 그래프에 놓인 GraphInput 뿐이다.
                                // 말없이 넘기면 이 값을 읽는 출력 칸의 대입이 생성물에서 빠진 채 컴파일이 통과한다.
                                if ( listResult[nodeIndex]._listOutput.empty() )
                                    reportFormat( scope, node._name, "GraphInputOutsideSubgraph", "graph input '%#' has no value here - a GraphInput node belongs in a subgraph or a layer graph", pinName );
                                break;
                            }
                            case MaterialGraphNodeRole::GraphOutput:
                            {
                                const Value value = resolveInput( graph, listResult, node, "Value", MaterialGraphValueType::Any, {}, scope );
                                if ( value._type != MaterialGraphValueType::Invalid )
                                    outListGraphOutput.push_back( NamedValue{ readSettingText( nodeType, node, "Name" ), value } );
                                break;
                            }
                        }
                    }
                    return _listIssue.size() == issueCount;
                }

                /** @brief 칸 @p listProperty 의 선언입니다. float4 를 앞에 두고, float4 가 있으면 원소 크기가 16 의 배수가 되게 끝을 채운다(`ShaderBindingValidator::validateStructuredElementLayouts`). 스칼라뿐이면 채우지 않는다. */
                [[nodiscard]] static string makeFieldLines( const vector<MaterialGraphCompileResult::Field>& listProperty )
                {
                    string text;
                    for ( const MaterialGraphCompileResult::Field& field : listProperty )
                    {
                        if ( field._hlslType == "float4" )
                            text.append( "    float4 " ).append( field._name ).append( ";\n" );
                    }
                    const bool bHasFloat4  = text.empty() == false;
                    uint32     scalarCount = 0;
                    for ( const MaterialGraphCompileResult::Field& field : listProperty )
                    {
                        if ( field._hlslType == "float4" )
                            continue;
                        text.append( "    " ).append( field._hlslType ).append( " " ).append( field._name ).append( ";\n" );
                        ++scalarCount;
                    }
                    for ( uint32 padIndex = 0; bHasFloat4 && scalarCount % 4 != 0; ++padIndex, ++scalarCount )
                    {
                        fixed_string<constant::buffer::kMax64> line;
                        formatstring( line, "    SW_MATERIAL_PADDING( %# );\n", padIndex );
                        text.append( line.c_str() );
                    }
                    return text;
                }
            };

            /** @brief @p graph 의 출력 노드가 `PostProcessOutput` 이면 true 입니다 — 후처리 머티리얼(화면 입력을 읽고 풀스크린으로 그린다)이다. */
            static bool isPostProcessGraph( const MaterialGraphDef& graph, const MaterialGraphNodeLibrary& types )
            {
                for ( const MaterialGraphNodeDef& node : graph._listNode )
                {
                    // 출력 노드의 영역이 정한다(종류 이름을 견주지 않는다). 모르는 종류는 검사(`validateNodes`)가 따로 알린다.
                    const MaterialGraphNodeType* pType   = types.find( node._type );
                    const bool                   bOutput = pType != nullptr && pType->getRole() == MaterialGraphNodeRole::Output;
                    if ( bOutput && pType->getDomain() == MaterialGraphNodeDomain::PostProcess )
                        return true;
                }
                return false;
            }
        };
    } // namespace

    bool MaterialGraphCompileResult::compile( const MaterialGraphDef& graph, const MaterialGraphNodeLibrary& types, string_view sourceName, MaterialGraphCompileResult& outResult )
    {
        outResult = MaterialGraphCompileResult{};
        MaterialGraphCompileResultInternal::Session session;
        session._pTypes = &types;
        // 문턱값 칸은 늘 있다 — `alphaMode="Mask"` 는 자식 머티리얼이 적는 칸이고 셰이더는 그때도 같아야 한다(pbr_lit 과 같다).
        Field cutoff;
        cutoff._name         = string( kMaterialStandardProperties._alphaCutoff._name );
        cutoff._hlslType     = "float";
        cutoff._propertyType = MaterialPropertyType::Range;
        cutoff._defaultValue = "0.5";
        session._listProperty.push_back( std::move( cutoff ) );

        session._bPostProcess = MaterialGraphCompileResultInternal::isPostProcessGraph( graph, types );
        vector<MaterialGraphCompileResultInternal::NamedValue>      listUnused;
        const bool                                                  bEmitted    = session.emitGraph( graph, {}, {}, true, listUnused );
        const vector<const MaterialGraphNodeRegistry::VaryingInfo*> listVarying = session.makeUsedVaryingList();
        // 후처리 뼈대에는 정점 단계가 없다(풀스크린 삼각형) — 보간 칸을 읽는 식은 그 그래프에서 컴파일되지 않는다.
        if ( session._bPostProcess && listVarying.empty() == false )
            session.reportFormat( {}, {}, "DomainMismatch", "a vertex-stage input (context._user.%#) needs a surface graph - a PostProcessOutput graph has no vertex stage", listVarying.front()->_name );
        outResult._listIssue    = std::move( session._listIssue );
        outResult._listProperty = std::move( session._listProperty );
        if ( bEmitted == false || outResult._listIssue.empty() == false )
            return false;
        // 셰이딩 모델 Hair 의 칸(hair_shading.hlsli 의 큐티클 이동 · 다중 산란, 가닥 축) — 그래프 핀이 아니라 머티리얼 칸이라 다른 그래프의 생성물이 바뀌지 않는다.
        const MaterialGraphCompileResultInternal::ShadingModelEntry& shadingModel = *session._pShadingModel;
        if ( shadingModel._id == ShadingModelID::Hair )
            MaterialGraphCompileResultInternal::appendHairProperties( outResult._listProperty );

        string& hlsl = outResult._hlsl;
        hlsl.append( "// clang-format off\n// Generated from " ).append( sourceName ).append( " by MaterialGraphCompiler - edit the graph, not this file.\n" );
        // 겹 모델은 lighting.hlsli 가 겹 BRDF(shading_model.hlsli)를 고르도록 그 앞에 엽을 적는다. 번호는 ShadingModelID 의 값이다(shading_model_ids.hlsli 와 같은 표).
        if ( shadingModel.isLayered() )
        {
            hlsl.append( "#define SW_SHADING_MODEL_LAYERED\n#define MATERIAL_LOBE_COAT\n" );
            for ( const string_view lobe : StringUtil::split( shadingModel._lobeDefines, " " ) )
            {
                if ( lobe.empty() == false )
                    hlsl.append( "#define " ).append( lobe ).append( "\n" );
            }
            StringBuilder<>::appendFormatTo( hlsl, "#define SW_MATERIAL_GRAPH_SHADING_MODEL %#\n#define SW_MATERIAL_GRAPH_COAT_SHADING_MODEL %#\n", static_cast<uint32>( shadingModel._id ),
                                             static_cast<uint32>( shadingModel._coatID ) );
        }
        hlsl.append( "#include \"lighting/lighting.hlsli\"\n\nSW_MATERIAL_BEGIN\n{\n" ).append( MaterialGraphCompileResultInternal::Session::makeFieldLines( outResult._listProperty ) ).append( "}\nSW_MATERIAL_END\n\n" );
        // 겹 모델 · Unlit 의 발광은 뼈대의 발광 훅(기본 PBR 전용)이 아니라 조명 · 셰이딩 훅이 더한다(material_graph_main.hlsli).
        const bool bSkeletonAppliesEmissive = shadingModel._id == ShadingModelID::DefaultLit || shadingModel._id == ShadingModelID::Hair;
        if ( session._bEmissive && bSkeletonAppliesEmissive )
            hlsl.append( "#define SW_MATERIAL_GRAPH_EMISSIVE\n" );
        if ( shadingModel._id == ShadingModelID::Hair )
            hlsl.append( "#define SW_MATERIAL_GRAPH_HAIR\n" );
        if ( shadingModel._id == ShadingModelID::Unlit )
            hlsl.append( "#define SW_MATERIAL_GRAPH_UNLIT\n" );
        if ( session._bOcclusion )
            hlsl.append( "#define SW_MATERIAL_GRAPH_OCCLUSION\n" );
        // 정점 단계 입력은 읽는 칸만 보간 칸 구조체에 싣는다(뼈대 앞이라 VertexContext 가 아직 없어 채우는 함수는 뼈대 뒤에 적는다). 아무것도 읽지 않으면 생성물이 전과 같다.
        string varyingFill;
        if ( listVarying.empty() == false )
        {
            hlsl.append( "#define SW_MATERIAL_CUSTOM_VARYINGS\nstruct MaterialVaryings\n{\n" );
            varyingFill.append( "MaterialVaryings computeMaterialVaryings( VertexContext context )\n{\n    MaterialVaryings varyings;\n" );
            for ( size_t index = 0; index < listVarying.size(); ++index )
            {
                const MaterialGraphNodeRegistry::VaryingInfo& varying = *listVarying[index];
                hlsl.append( "    " ).append( varying._hlslType ).append( " " ).append( varying._name ).append( " : " );
                StringBuilder<>::appendFormatTo( hlsl, "TEXCOORD%#", static_cast<uint32>( MaterialGraphNodeRegistry::kFirstVaryingSemantic + index ) );
                hlsl.append( ";\n" );
                varyingFill.append( "    varyings." ).append( varying._name ).append( " = " ).append( varying._vertexExpression ).append( ";\n" );
            }
            hlsl.append( "};\n" );
            varyingFill.append( "    return varyings;\n}\n\n" );
        }
        // 후처리 그래프는 풀스크린 뼈대(post_process_material_graph.hlsli)로 낸다 — 표면 뼈대(정점 · 패스 · 깊이)를 거치지 않는다(언리얼 Material Domain).
        const utf8* const pSkeleton = session._bPostProcess ? "post/post_process_material_graph" : "material/material_graph";
        const utf8* const pOutput   = session._bPostProcess ? "PostProcessGraphOutput" : "MaterialGraphOutput";
        // 손으로 쓴 함수는 뼈대 뒤(PixelContext 가 선 뒤), 평가 함수 앞이다. 없으면 생성물이 전과 같다.
        hlsl.append( "#include \"" ).append( pSkeleton ).append( ".hlsli\"\n\n" ).append( varyingFill ).append( session._functions ).append( pOutput ).append( " evaluateMaterialGraph( PixelContext context )\n{\n" );
        hlsl.append( session._body ).append( "    " ).append( pOutput ).append( " output;\n" ).append( session._outputLines );
        hlsl.append( "    return output;\n}\n\n#include \"" ).append( pSkeleton ).append( "_main.hlsli\"\n" );

        outResult._bEmissive    = session._bEmissive;
        outResult._shadingModel = shadingModel._id;
        outResult._bPostProcess = session._bPostProcess;
        outResult._contentHash  = static_cast<uint32>( Hash::compute( hlsl, TextCase::Exact ) & 0xFFFFFFFFu );
        return true;
    }

    bool MaterialGraphCompileResult::isSubgraph( const MaterialGraphDef& graph, const MaterialGraphNodeLibrary& types )
    {
        bool bGraphOutput = false;
        for ( const MaterialGraphNodeDef& node : graph._listNode )
        {
            const MaterialGraphNodeType* pType = types.find( node._type );
            if ( pType == nullptr )
                continue;
            if ( pType->getRole() == MaterialGraphNodeRole::Output )
                return false;
            bGraphOutput = bGraphOutput || pType->getRole() == MaterialGraphNodeRole::GraphOutput;
        }
        return bGraphOutput;
    }

    string MaterialGraphCompileResult::makeMaterialText( const MaterialGraphCompileResult& result, string_view materialName, string_view shaderPath, string_view sourceName )
    {
        string text;
        text.append( "<?xml version=\"1.0\" encoding=\"utf-8\"?>\n<!-- Generated from " ).append( sourceName ).append( " by MaterialGraphCompiler - edit the graph; change values in a child material with _base. -->\n" );
        // 표면 모델은 셰이더 뼈대의 조명 훅과 짝이다(material_graph.hlsli). 후처리는 조명이 없고, Hair 는 포워드 전용을 모델이 낸다. 겹 모델은 셰이딩 훅이 번호를 고르는 Lit 이다.
        const bool  bLayered      = MaterialGraphCompileResultInternal::isLayeredModel( result._shadingModel );
        const utf8* pSurfaceModel = "Lit";
        if ( result._bPostProcess || result._shadingModel == ShadingModelID::Unlit )
            pSurfaceModel = "Unlit";
        else if ( result._shadingModel == ShadingModelID::Hair )
            pSurfaceModel = "Hair";
        else if ( result._bEmissive && bLayered == false )
            pSurfaceModel = "Emissive";
        constexpr AssetFormatVersion            kFormatVersion = Material::kAssetType._formatVersion; // 상수로 읽는다 - 칸을 직접 쓰면 Engine 이 내보내지 않는 접미사 표까지 링크한다
        StringBuilder<constant::buffer::kMax64> head;
        head.appendFormat( "<MaterialDef formatVersion=\"%#\" name=\"", kFormatVersion );
        text.append( head.view() ).append( materialName ).append( "\" shaderPath=\"" ).append( AssetIndex::makeIndexedReferenceText( shaderPath ) ).append( "\" surfaceModel=\"" ).append( pSurfaceModel );
        text.append( "\" alphaMode=\"Opaque\">\n\t<_properties>\n" );
        for ( const Field& field : result._listProperty )
        {
            text.append( "\t\t<item name=\"" ).append( field._name ).append( "\" type=\"" ).append( MaterialPacking::typeToString( field._propertyType ) ).append( "\"" );
            if ( field._defaultValue.empty() == false )
                text.append( " defaultValue=\"" ).append( field._defaultValue ).append( "\"" );
            if ( field._assetPath.empty() == false )
                text.append( " assetPath=\"" ).append( AssetIndex::makeIndexedReferenceText( field._assetPath ) ).append( "\"" );
            if ( field._propertyType == MaterialPropertyType::Range )
                text.append( " min=\"" ).append( MaterialGraphCompileResultInternal::formatPlainFloat( field._min ) ).append( "\" max=\"" ).append( MaterialGraphCompileResultInternal::formatPlainFloat( field._max ) ).append( "\"" );
            if ( field._propertyType == MaterialPropertyType::Color )
                text.append( " bHdr=\"0\" bSrgb=\"1\"" );
            if ( field._propertyType == MaterialPropertyType::Texture2D )
                text.append( field._bSRGB ? " bSrgb=\"1\"" : " bSrgb=\"0\"" );
            text.append( " group=\"Graph\"/>\n" );
        }
        // 후처리 머티리얼은 영역 define 하나뿐이다 — 메시 패스 변형도 안개 모드도 없다(풀스크린 VS · PS 한 벌).
        text.append( "\t</_properties>\n\t<_permutations quality=\"High\" shaderLOD=\"300\" usage=\"StaticMesh\">\n\t\t<_alwaysDefines>\n\t\t\t<item>" );
        text.append( result._bPostProcess ? kMaterialDomainPostProcessDefine : kMaterialDomainSurfaceDefine ).append( "</item>\n" );
        // 자체 발광은 디퍼드로도 그린다 — G버퍼 패스가 장면 색에 미리 적는다(G버퍼 명세 판 3). 머리카락(Hair)의 포워드 전용은 표면 모델이 낸다(G버퍼 사용자 칸 뜻을 정하지 않았다).
        text.append( "\t\t</_alwaysDefines>\n" );
        if ( result._bPostProcess == false )
            text.append( "\t\t<_multiCompiles>\n\t\t\t<item name=\"FogMode\" selected=\"FOG_OFF\">\n\t\t\t\t<_listChoice>\n\t\t\t\t\t<item>FOG_OFF</item>\n\t\t\t\t\t<item>FOG_LINEAR</item>\n\t\t\t\t\t<item>FOG_EXP</item>\n\t\t\t\t</_listChoice>\n\t\t\t</item>\n\t\t</_multiCompiles>\n" );
        text.append( "\t</_permutations>\n</MaterialDef>\n" );
        return text;
    }

    bool MaterialGraphCompileResult::collectNodePins( const MaterialGraphNodeDef& node, const MaterialGraphNodeLibrary& types, vector<MaterialGraphPinInfo>& outListInput, vector<MaterialGraphPinInfo>& outListOutput )
    {
        outListInput.clear();
        outListOutput.clear();
        const MaterialGraphNodeType* pType = types.find( node._type );
        if ( pType == nullptr )
            return false;
        if ( pType->getRole() == MaterialGraphNodeRole::Subgraph )
        {
            if ( node._subgraph.empty() )
                return true; // 아직 그래프를 고르지 않았다 — 핀이 없다
            MaterialGraphDef subgraph;
            if ( subgraph.loadFromAsset( node._subgraph.getAssetID() ) == false )
                return false;
            using Session = MaterialGraphCompileResultInternal::Session;
            for ( Session::SubgraphPin& input : Session::collectSubgraphPins( subgraph, types, MaterialGraphNodeRole::GraphInput ) )
            {
                outListInput.push_back( std::move( input._pin ) );
            }
            for ( Session::SubgraphPin& output : Session::collectSubgraphPins( subgraph, types, MaterialGraphNodeRole::GraphOutput ) )
            {
                outListOutput.push_back( std::move( output._pin ) );
            }
            return true;
        }
        if ( pType->getRole() == MaterialGraphNodeRole::GraphInput )
        {
            outListOutput.push_back( MaterialGraphPinInfo{ string{ "Out" }, MaterialGraphNodeRegistry::parseValueType( MaterialGraphCompileResultInternal::Session::readSettingText( *pType, node, "Type" ) ), {} } );
            return true;
        }
        if ( pType->getRole() == MaterialGraphNodeRole::Custom )
        {
            // 선언이 틀렸으면 입력 핀 없이 그린다 — 문제는 컴파일이 노드에 붙인다.
            const string                   inputsText = MaterialGraphCompileResultInternal::Session::readSettingText( *pType, node, "Inputs" );
            vector<MaterialGraphInputInfo> listPin;
            if ( MaterialGraphCompileResultInternal::findCustomPinProblem( inputsText, listPin ) == nullptr )
            {
                for ( const MaterialGraphInputInfo& pin : listPin )
                {
                    outListInput.push_back( MaterialGraphPinInfo{ string{ pin._name }, pin._type, string{ pin._default } } );
                }
            }
            outListOutput.push_back( MaterialGraphPinInfo{ string{ "Out" }, MaterialGraphNodeRegistry::parseValueType( MaterialGraphCompileResultInternal::Session::readSettingText( *pType, node, "Output" ) ), {} } );
            return true;
        }
        for ( uint32 index = 0; index < pType->getInputCount(); ++index )
        {
            const MaterialGraphInputInfo& pin = pType->getInput( index );
            outListInput.push_back( MaterialGraphPinInfo{ string{ pin._name }, pin._type, string{ pin._default } } );
        }
        for ( uint32 index = 0; index < pType->getOutputCount(); ++index )
        {
            outListOutput.push_back( MaterialGraphPinInfo{ string{ pType->getOutput( index )._name }, pType->getOutput( index )._type, {} } );
        }
        return true;
    }
} // namespace sw
