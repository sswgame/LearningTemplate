#include "pch.h"

#include "Dev/Tools/Material/MaterialGraphCompileResult.h"

#include "Core/Base/CharUtil.h"
#include "Core/Base/Constants.h"
#include "Core/Base/expected.h"
#include "Core/Container/DependencyGraph.h"
#include "Core/Hash/Hash.h"
#include "Core/Registry/RegistrationList.h"
#include "Core/String/StringBuilder.h"
#include "Core/String/StringUtil.h"
#include "Core/String/fixed_string.h"
#include "Core/String/formatString.h"

#include "Engine/Config/ConfigSubsystem.h"
#include "Engine/Content/AssetIO.h"
#include "Engine/Content/AssetIndex.h"
#include "Engine/Graphics/Material/Material.h"
#include "Engine/Graphics/Material/MaterialPacking.h"
#include "Engine/Graphics/Material/MaterialStandardProperty.h"
#include "Engine/Graphics/Shader/Binding/ShaderBindingSlots.h"
#include "Engine/Graphics/Shader/Compile/ShaderSourceResolver.h"
#include "Engine/Serialization/JSON/JSONDocument.h"

#include "Foundation/Reflection/EnumNameCache.h"

namespace sw
{
    namespace
    {
        struct MaterialGraphCompilerInternal
        {
            /** @brief 줄 안의 빈칸(공백 · 탭)입니다. */
            static bool isBlank( utf8 character ) { return character == ' ' || character == '\t'; }

            /** @brief 칸 이름 · HLSL 형식이 든 값 하나입니다. 형식이 `Invalid` 면 이미 문제를 남긴 값이다 — 뒤 노드가 같은 문제를 다시 알리지 않는다. */
            struct Value
            {
                string                 _expression;
                MaterialGraphValueKind _type{ MaterialGraphValueKind::Invalid };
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
            [[nodiscard]] static bool isNodeName( string_view text )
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

            /** @brief @p text 가 @p access 를 읽는지 봅니다. 뒤 글자가 이름 글자면(`_localNormalX`) 다른 칸이라 넘긴다. */
            [[nodiscard]] static bool hasAccess( string_view text, string_view access )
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
                buffer.assignFormat( "%g", value );
                return string{ buffer.c_str() };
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
            [[nodiscard]] static bool isVectorKind( MaterialGraphValueKind type )
            {
                const uint32 width = static_cast<uint32>( type );
                return 1 <= width && width <= 4;
            }

            /** @brief @p value 를 @p type 으로 편 식입니다. float 만 넓어지고, 다른 벡터 크기는 false 입니다. */
            [[nodiscard]] static bool coerce( const Value& value, MaterialGraphValueKind type, string& outExpression )
            {
                if ( value._type == type )
                {
                    outExpression = value._expression;
                    return true;
                }
                if ( value._type != MaterialGraphValueKind::Float )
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
            [[nodiscard]] static bool makeLiteral( string_view text, MaterialGraphValueKind type, Value& outValue )
            {
                float32 arrValue[4]{};
                uint32  count = 0;
                for ( const string_view token : StringUtil::split( text, " ," ) )
                {
                    if ( token.empty() )
                        continue;
                    if ( count >= 4 || StringUtil::parseFloat( token, arrValue[count] ) == false )
                        return false;
                    ++count;
                }
                if ( count == 0 )
                    return false;
                const MaterialGraphValueKind resolved   = type == MaterialGraphValueKind::Any ? static_cast<MaterialGraphValueKind>( count ) : type;
                const uint32                 wanted     = static_cast<uint32>( resolved );
                const bool                   bCountFits = count == 1 || count == wanted;
                if ( wanted > 4 || bCountFits == false )
                    return false;
                outValue._type = resolved;
                if ( resolved == MaterialGraphValueKind::Float )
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
            [[nodiscard]] static bool makeDefault( string_view text, MaterialGraphValueKind type, Value& outValue )
            {
                const utf8 first    = text.empty() ? '\0' : text.front();
                const bool bNumeric = ( '0' <= first && first <= '9' ) || first == '-' || first == '.';
                if ( bNumeric )
                    return makeLiteral( text, type, outValue );
                if ( text.empty() || type == MaterialGraphValueKind::Any )
                    return false;
                outValue._expression = string{ text };
                outValue._type       = type;
                return true;
            }

            /** @brief 생성된 함수 이름의 머리입니다. 손으로 쓴 함수 · 입력 이름은 이 머리로 시작하지 못한다. */
            static constexpr string_view kCustomFunctionPrefix = "sw_custom_";

            /** @brief 손으로 쓴 이름(Custom 입력 · CustomFunction 함수)이 생성물의 이름과 겹치지 않는지 봅니다. 문법 낱말은 셰이더 컴파일러보다 먼저 여기서 잡는다. */
            [[nodiscard]] static bool isFreeName( string_view name )
            {
                static constexpr string_view kArrReserved[] = { "context", "output", "return", "if", "else", "for", "while", "do", "switch", "case", "default", "break", "continue", "discard",
                                                                "in", "out", "inout", "uniform", "static", "const", "struct", "void", "true", "false", "bool", "int", "uint", "half", "float",
                                                                "float2", "float3", "float4", "evaluateMaterialGraph" };
                if ( StringUtil::isIdentifier( name ) == false || StringUtil::startsWith( name, kCustomFunctionPrefix ) )
                    return false;
                for ( const string_view reserved : kArrReserved )
                {
                    if ( name == reserved )
                        return false;
                }
                return true;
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
                        while ( directive < text.size() && isBlank( text[directive] ) )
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
                    while ( after < text.size() && isBlank( text[after] ) )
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
            [[nodiscard]] static const utf8* findCustomPinProblem( string_view text, vector<MaterialGraphPinDecl>& outListPin )
            {
                outListPin.clear();
                for ( const string_view entry : StringUtil::split( text, "|" ) )
                {
                    if ( entry.empty() )
                        continue;
                    MaterialGraphPinDecl pin;
                    const bool           bVectorPin = MaterialGraphNodeRegistry::parsePinDecl( entry, pin ) && isVectorKind( pin._type );
                    if ( bVectorPin == false )
                        return "Inputs must be 'Name:type' entries split by '|' with type float, float2, float3 or float4";
                    if ( isFreeName( pin._name ) == false )
                        return "an input name is not an identifier, is an HLSL word or 'context', or starts with sw_custom_";
                    for ( const MaterialGraphPinDecl& existing : outListPin )
                    {
                        if ( existing._name == pin._name )
                            return "two inputs have the same name";
                    }
                    outListPin.push_back( pin );
                }
                return outListPin.size() <= MaterialGraphNodeKind::kMaxInput ? nullptr : "too many inputs";
            }

            /** @brief 층이 얹을 수 있는 표면 칸 하나입니다(층 그래프의 `GraphOutput` · `GraphInput` 이름). */
            struct LayerAttribute
            {
                string_view            _pin;   ///< 층 그래프가 쓰는 이름(`Output` 노드의 핀과 같다)
                string_view            _field; ///< `MaterialGraphOutput` 의 칸
                MaterialGraphValueKind _type;
                bool                   _bNormalized; ///< 섞은 뒤 단위 길이로 되돌리는 방향 칸(노멀)
                bool                   _bEmissive;   ///< 발광 칸 — 얹으면 머티리얼이 발광한다(`MaterialGraphCompileResult::_bEmissive`)
            };

            /**
             * @brief 층이 얹는 칸입니다. 알파는 넣지 않는다 — 알파 방식 · 컷오프는 머티리얼의 렌더 상태라 층이 바꾸면 패스가 달라진다.
             *        언리얼 Material Layers 는 Material Attributes 를 통째로 섞는다(기억에 의존). 여기서는 층이 내지 않은 칸은 아래 값 그대로다(젖음은 거칠기 · 색만 바꾼다).
             */
            static constexpr LayerAttribute kArrLayerAttribute[] = {
                {"BaseColor", "_baseColor", MaterialGraphValueKind::Float3, false, false},
                { "Metallic",  "_metallic",  MaterialGraphValueKind::Float, false, false},
                {"Roughness", "_roughness",  MaterialGraphValueKind::Float, false, false},
                {   "Normal",    "_normal", MaterialGraphValueKind::Float3,  true, false},
                { "Emissive",  "_emissive", MaterialGraphValueKind::Float3, false,  true},
            };

            /**
             * @brief 출력 노드가 고를 수 있는 셰이딩 모델입니다(언리얼 머티리얼 Shading Model 목록 자리). 번호는 G버퍼 표(ShadingModelID) 그대로라 표가 두 벌이 아니다.
             * @details 겹 모델(_bLayered)은 appearance_lit.hlsl 과 같은 겹 BRDF(shading_model.hlsli)와 셰이딩 훅으로 그린다. 코트는 늘 켜고, 코트가 있는 픽셀만 코트판 번호(_coatID)에 싣는다.
             *          코트판(SubsurfaceCoat 등)은 고르는 이름이 아니다. 같은 머티리얼 안에서도 ClearCoat 핀 값이 픽셀마다 정한다.
             */
            struct ShadingModelEntry
            {
                string_view    _name;
                ShadingModelID _id;
                ShadingModelID _coatID;
                string_view    _lobeDefines; ///< 공백으로 나눈 엽 define(shading_model.hlsli 머리말 표)
                bool           _bLayered;
            };
            static constexpr ShadingModelEntry kArrShadingModel[] = {
                {          "Unlit",           ShadingModelID::Unlit,               ShadingModelID::Unlit,                                                    "", false},
                {     "DefaultLit",      ShadingModelID::DefaultLit,          ShadingModelID::DefaultLit,                                                    "", false},
                {     "Subsurface",      ShadingModelID::Subsurface,      ShadingModelID::SubsurfaceCoat, "MATERIAL_LOBE_SUBSURFACE MATERIAL_LOBE_TRANSMISSION",  true},
                {          "Cloth",           ShadingModelID::Cloth,           ShadingModelID::ClothCoat,                                 "MATERIAL_LOBE_SHEEN",  true},
                {      "ClearCoat",       ShadingModelID::ClearCoat,           ShadingModelID::ClearCoat,                                                    "",  true},
                {           "Hair",            ShadingModelID::Hair,                ShadingModelID::Hair,                                                    "", false},
                {            "Eye",             ShadingModelID::Eye,                 ShadingModelID::Eye,         "MATERIAL_LOBE_SUBSURFACE MATERIAL_LOBE_IRIS",  true},
                {"ThinTranslucent", ShadingModelID::ThinTranslucent, ShadingModelID::ThinTranslucentCoat,                          "MATERIAL_LOBE_TRANSMISSION",  true},
                {    "Anisotropic",     ShadingModelID::Anisotropic,         ShadingModelID::Anisotropic,                            "MATERIAL_LOBE_ANISOTROPY",  true},
            };

            [[nodiscard]] static const ShadingModelEntry* findShadingModel( string_view name )
            {
                for ( const ShadingModelEntry& entry : kArrShadingModel )
                {
                    if ( entry._name == name )
                        return &entry;
                }
                return nullptr;
            }

            static constexpr size_t kDefaultLitIndex = 1;
            static_assert( kArrShadingModel[kDefaultLitIndex]._id == ShadingModelID::DefaultLit, "설정 ShadingModel 의 기본값은 DefaultLit 이다" );

            [[nodiscard]] static uint32 makeModelBit( ShadingModelID id ) { return 1u << static_cast<uint32>( id ); }
            // 클래스 안의 constexpr 함수는 클래스가 끝나기 전 상수식에 못 쓴다 — 비트를 시프트로 적는다.
            static constexpr uint32 kSubsurfaceBit      = 1u << static_cast<uint32>( ShadingModelID::Subsurface );
            static constexpr uint32 kClothBit           = 1u << static_cast<uint32>( ShadingModelID::Cloth );
            static constexpr uint32 kEyeBit             = 1u << static_cast<uint32>( ShadingModelID::Eye );
            static constexpr uint32 kThinTranslucentBit = 1u << static_cast<uint32>( ShadingModelID::ThinTranslucent );
            static constexpr uint32 kAnisotropicBit     = 1u << static_cast<uint32>( ShadingModelID::Anisotropic );
            static constexpr uint32 kLayeredModelBits   = kSubsurfaceBit | kClothBit | kEyeBit | kThinTranslucentBit | kAnisotropicBit | ( 1u << static_cast<uint32>( ShadingModelID::ClearCoat ) );
            static constexpr uint32 kLitModelBits       = kLayeredModelBits | ( 1u << static_cast<uint32>( ShadingModelID::DefaultLit ) );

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
                for ( const OutputPinUse& use : kArrOutputPinUse )
                {
                    if ( use._pin == pin )
                        return &use;
                }
                return nullptr;
            }

            static constexpr string_view kLayerMaskField = "_layerMask";
            static constexpr string_view kMaskChannels   = "RGBA";

            /** @brief 셰이딩 모델 Hair 의 머티리얼 칸을 덧붙입니다(이름 · 범위는 hair.material 의 같은 뜻 칸과 같다). */
            static void appendHairProperties( vector<MaterialGraphField>& inoutListField )
            {
                static constexpr float32 kHairShiftLimit = 0.2f; ///< 큐티클 기울기 칸의 범위(± 라디안, hair.material `_shift` 와 같다)
                const auto               add             = [&inoutListField]( const utf8* pName, const utf8* pDefault, float32 minValue, float32 maxValue )
                {
                    MaterialGraphField field;
                    field._name         = pName;
                    field._hlslType     = "float";
                    field._propertyType = MaterialPropertyKind::Range;
                    field._defaultValue = pDefault;
                    field._min          = minValue;
                    field._max          = maxValue;
                    inoutListField.push_back( std::move( field ) );
                };
                add( "_hairShift", "0.035", -kHairShiftLimit, kHairShiftLimit );
                add( "_hairScatter", "0.5", 0.0f, 1.0f );
                add( "_hairStrandAxis", "1", 0.0f, 1.0f );
            }

            /** @brief 컴파일 한 번의 상태와 단계입니다. */
            struct Session
            {
                vector<MaterialGraphField> _listField;
                vector<MaterialGraphIssue> _listIssue;
                vector<string>             _listGraphStack;  ///< 펼치는 중인 하위 그래프(순환 검사)
                string                     _body;            ///< `evaluateMaterialGraph` 의 본문
                string                     _outputLines;     ///< 출력 칸 대입. 층은 그 뒤에 이어 쓴다(층이 아래 칸 `output._x` 를 읽는다)
                string                     _parameterPrefix; ///< 층 안 파라미터 칸 이름의 머리(`_<층 노드>`) — 같은 층 파일을 두 번 써도 칸이 갈린다
                string                     _functions;       ///< `evaluateMaterialGraph` 앞에 둘 함수(Custom 본문 · 붙여 넣은 `.hlsli`)
                vector<NamedValue>         _listPastedFile;  ///< 붙여 넣은 파일(이름 = 에셋 경로, 식 = 글). 같은 파일은 한 번만 넣는다
                vector<NamedValue>         _listFunction;    ///< CustomFunction 이 부른 함수(이름 = 함수, 식 = 파일). 같은 이름을 다른 파일에서 부르면 문제다
                MaterialGraphLayerLimits   _layerLimits;
                uint32                     _nextVariable{ 1 };
                bool                       _bEmissive{ false };
                bool                       _bOcclusion{ false }; ///< 가림 핀(AmbientOcclusion)을 잇거나 값을 적었다
                const ShadingModelEntry*   _pShadingModel{ &kArrShadingModel[kDefaultLitIndex] };
                bool                       _bPostProcess{ false };
                bool                       _bLayerPhase{ false };
                bool                       _bLayerMaskSampled{ false };

                /** @brief 생성 글이 읽는 정점 단계 입력입니다(표 차례). 노드 이름이 아니라 식을 보므로 Custom 본문이 읽어도 열린다. */
                [[nodiscard]] vector<const MaterialGraphVaryingDecl*> makeUsedVaryingList() const
                {
                    vector<const MaterialGraphVaryingDecl*> listVarying;
                    for ( const MaterialGraphVaryingDecl& varying : MaterialGraphNodeRegistry::getVaryingTable() )
                    {
                        string access{ "context._user." };
                        access.append( varying._name );
                        const bool bUsed = hasAccess( _body, access ) || hasAccess( _outputLines, access ) || hasAccess( _functions, access );
                        if ( bUsed )
                            listVarying.push_back( &varying );
                    }
                    return listVarying;
                }

                /** @brief 조각 줄을 쓸 곳입니다. 층의 조각은 출력 대입 뒤에 와야 아래 칸을 읽는다. */
                [[nodiscard]] string& emitTarget() { return _bLayerPhase ? _outputLines : _body; }

                void report( string_view scope, string_view nodeName, const utf8* pID, string message )
                {
                    MaterialGraphIssue issue;
                    issue._nodeName = string{ scope };
                    issue._nodeName.append( nodeName );
                    issue._id      = pID;
                    issue._message = std::move( message );
                    _listIssue.push_back( std::move( issue ) );
                }

                /** @brief 종류 · 이름 · 링크 · 값이 이 그래프 안에서 맞는지 봅니다(핀이 파일에서 오는 하위 그래프 노드의 링크는 펼칠 때 본다). */
                [[nodiscard]] bool validateNodes( const MaterialGraphDef& graph, string_view scope )
                {
                    const size_t issueCount = _listIssue.size();
                    for ( size_t nodeIndex = 0; nodeIndex < graph._listNode.size(); ++nodeIndex )
                    {
                        const MaterialGraphNodeDef& node = graph._listNode[nodeIndex];
                        if ( isNodeName( node._name ) == false )
                            report( scope, node._name, "BadName", "node name may hold only letters, digits, space, '_', '-' and '.'" );
                        if ( static_cast<size_t>( graph.findNodeIndex( node._name ).value() ) != nodeIndex ) // 자기 자신이 목록에 있어 늘 찾는다
                            report( scope, node._name, "DuplicateName", "another node has the same name" );
                        const MaterialGraphNodeKind* pKind = MaterialGraphNodeRegistry::find( node._kind );
                        if ( pKind == nullptr )
                        {
                            string message{ "unknown node kind '" };
                            message.append( node._kind ).append( "'" );
                            report( scope, node._name, "UnknownKind", std::move( message ) );
                            continue;
                        }
                        const bool bSubgraphNode = pKind->getRole() == MaterialGraphNodeRole::Subgraph;
                        // Custom 의 핀은 값 `Inputs` 가 정한다. 선언이 틀렸으면 핀을 보지 않는다(`emitCustom` 이 그 문제를 남긴다).
                        const string                 customInputs = pKind->getRole() == MaterialGraphNodeRole::Custom ? readSettingText( *pKind, node, "Inputs" ) : string{};
                        vector<MaterialGraphPinDecl> listCustomPin;
                        const bool                   bCustomPins = pKind->getRole() == MaterialGraphNodeRole::Custom && findCustomPinProblem( customInputs, listCustomPin ) == nullptr;
                        const auto                   hasInput    = [&]( string_view pin )
                        {
                            if ( pKind->getRole() != MaterialGraphNodeRole::Custom )
                                return pKind->findInputIndex( pin ).has_value();
                            bool bFound = bCustomPins == false;
                            for ( const MaterialGraphPinDecl& customPin : listCustomPin )
                            {
                                bFound = bFound || customPin._name == pin;
                            }
                            return bFound;
                        };
                        for ( const MaterialGraphLink& link : node._listLink )
                        {
                            if ( bSubgraphNode == false && hasInput( link._pin ) == false )
                            {
                                string message{ "kind has no input pin '" };
                                message.append( link._pin ).append( "'" );
                                report( scope, node._name, "UnknownPin", std::move( message ) );
                            }
                            if ( graph.findNodeIndex( link._fromNode ).has_value() == false )
                            {
                                string message{ "input '" };
                                message.append( link._pin ).append( "' reads missing node '" ).append( link._fromNode ).append( "'" );
                                report( scope, node._name, "MissingNode", std::move( message ) );
                            }
                        }
                        for ( const MaterialGraphValue& value : node._listValue )
                        {
                            const bool bUnknownValue = bSubgraphNode == false && hasInput( value._name ) == false && pKind->findSetting( value._name ) == nullptr;
                            if ( bUnknownValue )
                            {
                                string message{ "kind has no setting or input named '" };
                                message.append( value._name ).append( "'" );
                                report( scope, node._name, "UnknownValue", std::move( message ) );
                            }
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
                [[nodiscard]] Value resolveInput( const MaterialGraphDef& graph, const vector<NodeResult>& listResult, const MaterialGraphNodeDef& node, string_view pin, MaterialGraphValueKind type, string_view defaultText, string_view scope )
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
                        {
                            string message{ "input '" };
                            message.append( pin ).append( "' reads missing output '" ).append( pLink->_fromPin ).append( "' of node '" ).append( pLink->_fromNode ).append( "'" );
                            report( scope, node._name, "UnknownPin", std::move( message ) );
                        }
                        return value;
                    }
                    const MaterialGraphValue* pValue = node.findValue( pin );
                    if ( pValue != nullptr )
                    {
                        if ( makeLiteral( pValue->_value, type, value ) )
                            return value;
                        string message{ "value '" };
                        message.append( pValue->_value ).append( "' of input '" ).append( pin ).append( "' is not " ).append( MaterialGraphNodeRegistry::getHLSLTypeName( type ) );
                        report( scope, node._name, "BadValue", std::move( message ) );
                        return Value{};
                    }
                    if ( defaultText.empty() == false )
                    {
                        if ( makeDefault( defaultText, type, value ) == false )
                            report( scope, node._name, "BadDefault", "the kind's default value cannot be read" );
                        return value;
                    }
                    string message{ "required input pin '" };
                    message.append( pin ).append( "' is not connected" );
                    report( scope, node._name, "MissingPin", std::move( message ) );
                    return value;
                }

                /** @brief `any` 핀들의 형식을 정합니다. 서로 다른 크기의 벡터가 섞이면 문제를 남깁니다. */
                [[nodiscard]] MaterialGraphValueKind resolveAny( const MaterialGraphNodeKind& kind, const vector<Value>& listInput, const MaterialGraphNodeDef& node, string_view scope )
                {
                    MaterialGraphValueKind resolved = MaterialGraphValueKind::Float;
                    for ( uint32 index = 0; index < kind.getInputCount(); ++index )
                    {
                        const MaterialGraphValueKind type         = listInput[index]._type;
                        const bool                   bWiredVector = type != MaterialGraphValueKind::Invalid && type != MaterialGraphValueKind::Float;
                        if ( kind.getInput( index )._type != MaterialGraphValueKind::Any || bWiredVector == false )
                            continue;
                        if ( resolved != MaterialGraphValueKind::Float && resolved != type )
                        {
                            string message{ "pin '" };
                            message.append( kind.getInput( index )._name ).append( "' is " ).append( MaterialGraphNodeRegistry::getHLSLTypeName( type ) ).append( " but another input is " ).append( MaterialGraphNodeRegistry::getHLSLTypeName( resolved ) );
                            report( scope, node._name, "TypeMismatch", std::move( message ) );
                            continue;
                        }
                        resolved = type;
                    }
                    return resolved;
                }

                /** @brief 파라미터 노드의 머티리얼 칸을 올리고 칸 이름을 돌려줍니다. 같은 이름 · 같은 형식은 한 칸을 함께 쓴다. 문제가 있으면 빈 글입니다. */
                [[nodiscard]] string registerParameter( const MaterialGraphNodeKind& kind, const MaterialGraphNodeDef& node, string_view scope )
                {
                    const string localName       = readSettingText( kind, node, "Parameter" );
                    const bool   bUnderscoreName = StringUtil::isIdentifier( localName ) && localName.front() == '_';
                    const bool   bReservedName   = bUnderscoreName && ( shaderslot::isMaterialPaddingField( localName ) || localName == MaterialStandardPropertyInfo::getName( MaterialStandardProperty::AlphaCutoff ) );
                    if ( bUnderscoreName == false || bReservedName )
                    {
                        string message{ "parameter name '" };
                        message.append( localName ).append( "' must be an identifier starting with '_' and not _alphaCutoff or " ).append( shaderslot::kMaterialPaddingFieldPrefix ).append( "<number>" );
                        report( scope, node._name, "BadParameter", std::move( message ) );
                        return {};
                    }
                    StringBuilder<constant::buffer::kMax128> nameBuilder;
                    nameBuilder.appendFormat( "%#%#", _parameterPrefix, localName );
                    const string name( nameBuilder.view() );
                    for ( const MaterialGraphField& field : _listField )
                    {
                        if ( field._name != name )
                            continue;
                        if ( field._hlslType == kind.getParameterHLSLType() && field._propertyType == kind.getParameterPropertyType() )
                            return name;
                        string message{ "parameter '" };
                        message.append( name ).append( "' is used with two types: " ).append( MaterialPacking::typeToString( field._propertyType ) ).append( " and " ).append( MaterialPacking::typeToString( kind.getParameterPropertyType() ) );
                        report( scope, node._name, "ParameterConflict", std::move( message ) );
                        return {};
                    }
                    MaterialGraphField field;
                    field._name         = name;
                    field._hlslType     = string{ kind.getParameterHLSLType() };
                    field._propertyType = kind.getParameterPropertyType();
                    field._assetPath    = node._texture.path();
                    if ( kind.findSetting( "Default" ) != nullptr )
                        field._defaultValue = readSettingText( kind, node, "Default" );
                    if ( kind.findSetting( "Min" ) != nullptr )
                        (void)StringUtil::parseFloat( readSettingText( kind, node, "Min" ), field._min ); // 수치가 아니면 앞의 `validateNumericSettings` 가 문제로 남겨 컴파일이 진다
                    if ( kind.findSetting( "Max" ) != nullptr )
                        (void)StringUtil::parseFloat( readSettingText( kind, node, "Max" ), field._max );
                    if ( kind.findSetting( "SRGB" ) != nullptr )
                        field._bSRGB = readSettingText( kind, node, "SRGB" ) != "0";
                    _listField.push_back( std::move( field ) );
                    return name;
                }

                [[nodiscard]] static string readSettingText( const MaterialGraphNodeKind& kind, const MaterialGraphNodeDef& node, string_view name )
                {
                    const MaterialGraphValue* pValue = node.findValue( name );
                    if ( pValue != nullptr )
                        return pValue->_value;
                    const MaterialGraphSettingDecl* pSetting = kind.findSetting( name );
                    return pSetting != nullptr ? string{ pSetting->_default } : string{};
                }

                /** @brief 수치 설정이 형식에 맞는지 봅니다(식에 쓰이지 않는 `Min` · `Default` 도 데이터의 오타를 잡는다). */
                void validateNumericSettings( const MaterialGraphNodeKind& kind, const MaterialGraphNodeDef& node, string_view scope )
                {
                    for ( uint32 index = 0; index < kind.getSettingCount(); ++index )
                    {
                        const MaterialGraphSettingDecl& setting = kind.getSetting( index );
                        if ( setting._type == MaterialGraphValueKind::String )
                            continue;
                        Value        value;
                        const string text = readSettingText( kind, node, setting._name );
                        if ( makeLiteral( text, setting._type, value ) )
                            continue;
                        string message{ "setting '" };
                        message.append( setting._name ).append( "' value '" ).append( text ).append( "' is not " ).append( MaterialGraphNodeRegistry::getHLSLTypeName( setting._type ) );
                        report( scope, node._name, "BadValue", std::move( message ) );
                    }
                }

                /** @brief 식의 `$핀` · `%설정` 을 펼칩니다. 모르는 이름은 등록의 잘못이라 문제를 남깁니다(단위 테스트가 모든 종류를 펼쳐 본다). */
                [[nodiscard]] string expand( string_view expression, const MaterialGraphNodeKind& kind, const vector<string>& listInput, const vector<NamedValue>& listOutput, const string& parameterName, const MaterialGraphNodeDef& node, string_view scope )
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
                            const optional<uint32> inputIndex = kind.findInputIndex( token );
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
                        else if ( token == "Parameter" && kind.getParameterHLSLType().empty() == false )
                        {
                            text.append( "context._material." ).append( parameterName );
                            bFound = true;
                        }
                        else if ( kind.findSetting( token ) != nullptr )
                        {
                            Value value;
                            bFound = makeLiteral( readSettingText( kind, node, token ), kind.findSetting( token )->_type, value );
                            text.append( value._expression );
                        }
                        if ( bFound == false )
                        {
                            string message{ "the kind's expression names unknown '" };
                            message.append( token ).append( "'" );
                            report( scope, node._name, "BadSnippet", std::move( message ) );
                        }
                    }
                    return text;
                }

                /** @brief HLSL 조각 노드 하나를 펼칩니다. */
                void emitSnippet( const MaterialGraphDef& graph, const vector<NodeResult>& listResult, const MaterialGraphNodeDef& node, const MaterialGraphNodeKind& kind, string_view scope, NodeResult& outResult )
                {
                    vector<Value> listValue;
                    bool          bAllRead = true;
                    for ( uint32 index = 0; index < kind.getInputCount(); ++index )
                    {
                        const MaterialGraphPinDecl& pin = kind.getInput( index );
                        listValue.push_back( resolveInput( graph, listResult, node, pin._name, pin._type, pin._default, scope ) );
                        bAllRead = bAllRead && listValue.back()._type != MaterialGraphValueKind::Invalid;
                    }
                    validateNumericSettings( kind, node, scope );
                    const MaterialGraphValueKind anyType = resolveAny( kind, listValue, node, scope );
                    vector<string>               listInput;
                    for ( uint32 index = 0; index < kind.getInputCount(); ++index )
                    {
                        const MaterialGraphPinDecl&  pin    = kind.getInput( index );
                        const MaterialGraphValueKind wanted = pin._type == MaterialGraphValueKind::Any ? anyType : pin._type;
                        string                       expression;
                        if ( listValue[index]._type != MaterialGraphValueKind::Invalid && coerce( listValue[index], wanted, expression ) == false )
                        {
                            string message{ "pin '" };
                            message.append( pin._name ).append( "' wants " ).append( MaterialGraphNodeRegistry::getHLSLTypeName( wanted ) ).append( " but got " ).append( MaterialGraphNodeRegistry::getHLSLTypeName( listValue[index]._type ) );
                            report( scope, node._name, "TypeMismatch", std::move( message ) );
                            bAllRead = false;
                        }
                        listInput.push_back( std::move( expression ) );
                    }
                    string parameterName;
                    if ( kind.getParameterHLSLType().empty() == false )
                    {
                        parameterName = registerParameter( kind, node, scope );
                        bAllRead      = bAllRead && parameterName.empty() == false;
                    }
                    if ( bAllRead == false )
                        return; // 문제는 남겼다 — 이 노드의 출력은 비어 뒤 노드가 같은 문제를 다시 말하지 않는다
                    string includeText;
                    if ( kind.getIncludeFile().empty() == false && pasteFile( kind.getIncludeFile(), node, scope, includeText ) == false )
                        return;

                    emitTarget().append( "    // " ).append( scope ).append( node._name ).append( " (" ).append( kind.getName() ).append( ")\n" );
                    const uint32 variable = _nextVariable++;
                    for ( uint32 index = 0; index < kind.getOutputCount(); ++index )
                    {
                        const MaterialGraphOutputDecl& output = kind.getOutput( index );
                        const MaterialGraphValueKind   type   = output._type == MaterialGraphValueKind::Any ? anyType : output._type;
                        // 생성 HLSL 의 이름이라 잘리면 셰이더가 깨진다. 출력 이름 길이는 노드 정의가 정하므로 힙으로 늘어나는 빌더에 쓴다.
                        StringBuilder<constant::buffer::kMax64> variableName;
                        variableName.appendFormat( "n%#_%#", variable, output._name );
                        const string expression = expand( output._expression, kind, listInput, outResult._listOutput, parameterName, node, scope );
                        emitTarget().append( "    const " ).append( MaterialGraphNodeRegistry::getHLSLTypeName( type ) ).append( " " ).append( variableName.view() ).append( " = " ).append( expression ).append( ";\n" );
                        outResult._listOutput.push_back( NamedValue{
                            string{ output._name },
                            Value{ string{ variableName.view() }, type }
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
                    for ( const NamedValue& pasted : _listPastedFile )
                    {
                        if ( pasted._name == path )
                        {
                            outText = pasted._value._expression;
                            return true;
                        }
                    }
                    const bool bShaderHeader = StringUtil::endsWith( path, ".hlsli", TextCase::IgnoreCase ) && ShaderSourceID{ path }.getShadersFolder().has_value() && isAttributeSafe( path );
                    if ( bShaderHeader == false )
                    {
                        string message{ "file '" };
                        message.append( path ).append( "' must be a .hlsli asset path under a domain shaders folder (game/<pack>/shaders/...)" );
                        report( scope, node._name, "BadCustom", std::move( message ) );
                        return false;
                    }
                    string text;
                    if ( AssetIO::readTextAsset( AssetID{ path }, text ) == false )
                    {
                        string message{ "file cannot be read: " };
                        message.append( path );
                        report( scope, node._name, "CustomFileUnreadable", std::move( message ) );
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
                        string message{ path };
                        message.append( ": " ).append( pProblem );
                        report( scope, node._name, "BadCustom", std::move( message ) );
                        return false;
                    }
                    _functions.append( "// File " ).append( path ).append( "\n" ).append( outText );
                    _functions.append( outText.empty() == false && outText.back() == '\n' ? "\n" : "\n\n" );
                    _listPastedFile.push_back( NamedValue{
                        string{ path },
                        Value{ outText, MaterialGraphValueKind::String }
                    } );
                    return true;
                }

                /**
                 * @brief Custom · CustomFunction 노드 하나를 함수 호출로 펼칩니다. 입력 핀은 값 `Inputs` 의 선언이고 출력은 `Out` 하나(`Output` 형식)입니다.
                 * @details Custom 은 본문을 `sw_custom_<번호>( PixelContext context, 입력… )` 함수로 감싼다 — 번호가 생성물 안에서 하나라 노드 이름 · 본문이 이름을 겹치게 하지 못한다.
                 *          CustomFunction 은 파일을 붙여 넣고(`pasteFile`) `Function( 입력… )` 을 부른다. 같은 함수 이름을 다른 파일에서 부르면 문제다.
                 */
                void emitCustom( const MaterialGraphDef& graph, const vector<NodeResult>& listResult, const MaterialGraphNodeDef& node, const MaterialGraphNodeKind& kind, string_view scope, NodeResult& outResult )
                {
                    const string                 inputsText = readSettingText( kind, node, "Inputs" );
                    vector<MaterialGraphPinDecl> listPin;
                    const utf8*                  pProblem = findCustomPinProblem( inputsText, listPin );
                    if ( pProblem != nullptr )
                    {
                        report( scope, node._name, "BadCustom", pProblem );
                        return;
                    }
                    const MaterialGraphValueKind outputType = MaterialGraphNodeRegistry::parseValueType( readSettingText( kind, node, "Output" ) );
                    if ( isVectorKind( outputType ) == false )
                    {
                        report( scope, node._name, "BadCustom", "Output must be float, float2, float3 or float4" );
                        return;
                    }
                    string arguments;
                    bool   bAllRead = true;
                    for ( const MaterialGraphPinDecl& pin : listPin )
                    {
                        const Value value = resolveInput( graph, listResult, node, pin._name, pin._type, pin._default, scope );
                        string      expression;
                        if ( value._type == MaterialGraphValueKind::Invalid )
                        {
                            bAllRead = false;
                            continue;
                        }
                        if ( coerce( value, pin._type, expression ) == false )
                        {
                            string message{ "pin '" };
                            message.append( pin._name ).append( "' wants " ).append( MaterialGraphNodeRegistry::getHLSLTypeName( pin._type ) ).append( " but got " ).append( MaterialGraphNodeRegistry::getHLSLTypeName( value._type ) );
                            report( scope, node._name, "TypeMismatch", std::move( message ) );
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
                    if ( kind.findSetting( "Body" ) != nullptr )
                    {
                        const string      body     = readSettingText( kind, node, "Body" );
                        const utf8* const pProblem = body.empty() ? "Body is empty" : findHLSLTextProblem( body, false );
                        if ( pProblem != nullptr )
                        {
                            report( scope, node._name, "BadCustom", pProblem );
                            return;
                        }
                        StringBuilder<constant::buffer::kMax64> functionName;
                        functionName.appendFormat( "%#%#", kCustomFunctionPrefix, variable );
                        _functions.append( "// " ).append( scope ).append( node._name ).append( " (Custom)\n" ).append( pOutputType ).append( " " ).append( functionName.view() ).append( "( PixelContext context" );
                        for ( const MaterialGraphPinDecl& pin : listPin )
                        {
                            _functions.append( ", " ).append( MaterialGraphNodeRegistry::getHLSLTypeName( pin._type ) ).append( " " ).append( pin._name );
                        }
                        _functions.append( " )\n{\n" ).append( body ).append( "\n}\n\n" ); // 본문 끝의 `//` 주석이 닫는 괄호를 먹지 않게 줄을 바꾼다
                        call.append( functionName.view() ).append( "( context" ).append( arguments.empty() ? "" : ", " ).append( arguments ).append( " )" );
                    }
                    else
                    {
                        const string function = readSettingText( kind, node, "Function" );
                        const string file     = readSettingText( kind, node, "File" );
                        if ( isFreeName( function ) == false )
                        {
                            report( scope, node._name, "BadCustom", "Function must be an identifier that is not an HLSL word and does not start with sw_custom_" );
                            return;
                        }
                        string fileText;
                        if ( pasteFile( file, node, scope, fileText ) == false )
                            return;
                        if ( hasFunctionCall( fileText, function ) == false )
                        {
                            string message{ file };
                            message.append( " does not define function '" ).append( function ).append( "'" );
                            report( scope, node._name, "BadCustom", std::move( message ) );
                            return;
                        }
                        for ( const NamedValue& called : _listFunction )
                        {
                            if ( called._name == function && called._value._expression != file )
                            {
                                string message{ "function '" };
                                message.append( function ).append( "' is called from " ).append( called._value._expression ).append( " and " ).append( file );
                                report( scope, node._name, "FunctionConflict", std::move( message ) );
                                return;
                            }
                        }
                        _listFunction.push_back( NamedValue{
                            function, Value{ file, MaterialGraphValueKind::String }
                        } );
                        call.append( function ).append( "( " ).append( arguments ).append( " )" );
                    }
                    fixed_string<constant::buffer::kMax64> variableName;
                    variableName.assignFormat( "n%#_Out", variable );
                    emitTarget().append( "    // " ).append( scope ).append( node._name ).append( " (" ).append( kind.getName() ).append( ")\n" );
                    emitTarget().append( "    const " ).append( pOutputType ).append( " " ).append( variableName.c_str() ).append( " = " ).append( call ).append( ";\n" );
                    outResult._listOutput.push_back( NamedValue{
                        string{ "Out" },
                        Value{ string{ variableName.c_str() }, outputType }
                    } );
                }

                /** @brief 출력 노드입니다 — 입력 핀 이름이 표면 칸입니다(`BaseColor` → `output._baseColor`). */
                void emitOutput( const MaterialGraphDef& graph, const vector<NodeResult>& listResult, const MaterialGraphNodeDef& node, const MaterialGraphNodeKind& kind, string_view scope )
                {
                    // 셰이딩 모델을 먼저 읽는다 — 덧붙임 핀을 적을지가 모델에 달렸다. 후처리 출력은 이 설정이 없다(빛을 받지 않는다).
                    if ( _bPostProcess == false )
                    {
                        const string             shadingModelText = readSettingText( kind, node, "ShadingModel" );
                        const ShadingModelEntry* pShadingModel    = findShadingModel( shadingModelText );
                        if ( pShadingModel != nullptr )
                        {
                            _pShadingModel = pShadingModel;
                        }
                        else
                        {
                            string message{ "ShadingModel '" };
                            message.append( shadingModelText ).append( "' - must be one of" );
                            for ( const ShadingModelEntry& entry : kArrShadingModel )
                            {
                                message.append( " " ).append( entry._name );
                            }
                            message.append( " (case-sensitive; coat variants follow the ClearCoat pin per pixel)" );
                            report( scope, node._name, "BadValue", std::move( message ) );
                        }
                    }
                    const uint32 modelBit = makeModelBit( _pShadingModel->_id );
                    for ( uint32 index = 0; index < kind.getInputCount(); ++index )
                    {
                        const MaterialGraphPinDecl& pin  = kind.getInput( index );
                        const OutputPinUse*         pUse = findOutputPinUse( pin._name );
                        if ( pUse != nullptr )
                        {
                            const bool bSet  = node.findLink( pin._name ) != nullptr || node.findValue( pin._name ) != nullptr;
                            const bool bRead = ( pUse->_modelBits & modelBit ) != 0;
                            if ( bSet && bRead == false )
                            {
                                string message{ "pin '" };
                                message.append( pin._name ).append( "' is not read by ShadingModel " ).append( _pShadingModel->_name );
                                report( scope, node._name, "UnusedPin", std::move( message ) );
                            }
                            const bool bWrite = pUse->_bWhenSet ? ( bSet && bRead ) : _pShadingModel->_bLayered;
                            if ( bWrite == false )
                                continue;
                            _bOcclusion = _bOcclusion || pUse->_bWhenSet;
                        }
                        const Value value = resolveInput( graph, listResult, node, pin._name, pin._type, pin._default, scope );
                        if ( value._type == MaterialGraphValueKind::Invalid )
                            continue;
                        string expression;
                        if ( coerce( value, pin._type, expression ) == false )
                        {
                            string message{ "pin '" };
                            message.append( pin._name ).append( "' wants " ).append( MaterialGraphNodeRegistry::getHLSLTypeName( pin._type ) ).append( " but got " ).append( MaterialGraphNodeRegistry::getHLSLTypeName( value._type ) );
                            report( scope, node._name, "TypeMismatch", std::move( message ) );
                            continue;
                        }
                        string field{ pin._name };
                        field[0] = static_cast<utf8>( field[0] - 'A' + 'a' );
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
                        string message{ "subgraph cycle through " };
                        message.append( node._subgraph.path() );
                        report( scope, node._name, "SubgraphCycle", std::move( message ) );
                        return false;
                    }
                    if ( outGraph.loadFromAsset( node._subgraph.id() ) == false )
                    {
                        string message{ "subgraph cannot be read: " };
                        message.append( node._subgraph.path() );
                        report( scope, node._name, "SubgraphUnreadable", std::move( message ) );
                        return false;
                    }
                    if ( MaterialGraphCompileResult::isSubgraph( outGraph ) == false )
                    {
                        string message{ node._subgraph.path() };
                        message.append( " has no GraphOutput node or has an Output node - it is not a subgraph" );
                        report( scope, node._name, "NotSubgraph", std::move( message ) );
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
                    const MaterialGraphNodeKind* pInputKind = MaterialGraphNodeRegistry::find( "GraphInput" );
                    vector<NamedValue>           listArgument;
                    vector<string>               listPinName;
                    bool                         bAllRead = true;
                    for ( const MaterialGraphNodeDef& inner : subgraph._listNode )
                    {
                        if ( inner._kind != pInputKind->getName() )
                            continue;
                        const string pinName = readSettingText( *pInputKind, inner, "Name" );
                        listPinName.push_back( pinName );
                        const MaterialGraphValueKind type = MaterialGraphNodeRegistry::parseValueType( readSettingText( *pInputKind, inner, "Type" ) );
                        if ( isVectorKind( type ) == false )
                        {
                            report( scope, inner._name, "BadValue", "GraphInput type must be float, float2, float3 or float4" );
                            bAllRead = false;
                            continue;
                        }
                        const Value value = resolveInput( graph, listResult, node, pinName, type, {}, scope );
                        string      expression;
                        if ( value._type == MaterialGraphValueKind::Invalid )
                        {
                            bAllRead = false;
                            continue;
                        }
                        if ( coerce( value, type, expression ) == false )
                        {
                            string message{ "pin '" };
                            message.append( pinName ).append( "' wants " ).append( MaterialGraphNodeRegistry::getHLSLTypeName( type ) ).append( " but got " ).append( MaterialGraphNodeRegistry::getHLSLTypeName( value._type ) );
                            report( scope, node._name, "TypeMismatch", std::move( message ) );
                            bAllRead = false;
                            continue;
                        }
                        listArgument.push_back( NamedValue{
                            pinName, Value{ std::move( expression ), type }
                        } );
                    }
                    // 하위 그래프에 없는 핀에 건 링크 · 값은 펼치면 아무도 읽지 않는다 — 이름을 틀리면 말없이 빠졌다.
                    const auto hasPin = [&listPinName]( string_view pin )
                    {
                        for ( const string& pinName : listPinName )
                        {
                            if ( pinName == pin )
                                return true;
                        }
                        return false;
                    };
                    for ( const MaterialGraphLink& link : node._listLink )
                    {
                        if ( hasPin( link._pin ) )
                            continue;
                        string message{ "subgraph has no input pin '" };
                        message.append( link._pin ).append( "'" );
                        report( scope, node._name, "UnknownPin", std::move( message ) );
                        bAllRead = false;
                    }
                    for ( const MaterialGraphValue& value : node._listValue )
                    {
                        if ( hasPin( value._name ) )
                            continue;
                        string message{ "subgraph has no input named '" };
                        message.append( value._name ).append( "'" );
                        report( scope, node._name, "UnknownValue", std::move( message ) );
                        bAllRead = false;
                    }
                    if ( bAllRead == false )
                        return;
                    string innerScope{ scope };
                    innerScope.append( node._name ).append( "/" );
                    _listGraphStack.push_back( node._subgraph.path() );
                    (void)emitGraph( subgraph, innerScope, listArgument, false, outResult._listOutput ); // 문제는 목록에 남았다
                    _listGraphStack.pop_back();
                }

                [[nodiscard]] static const LayerAttribute* findLayerAttribute( string_view pin )
                {
                    for ( const LayerAttribute& attribute : kArrLayerAttribute )
                    {
                        if ( attribute._pin == pin )
                            return &attribute;
                    }
                    return nullptr;
                }

                /** @brief 머티리얼 칸 하나를 더합니다. 같은 이름의 칸이 이미 있으면 문제를 남기고 false 입니다(층 칸은 노드 이름으로 정해져 겹치면 데이터의 잘못이다). */
                [[nodiscard]] bool addLayerField( MaterialGraphField field, const MaterialGraphNodeDef& node, string_view scope )
                {
                    for ( const MaterialGraphField& existing : _listField )
                    {
                        if ( existing._name != field._name )
                            continue;
                        string message{ "layer field '" };
                        message.append( field._name ).append( "' is already a field of the material" );
                        report( scope, node._name, "ParameterConflict", std::move( message ) );
                        return false;
                    }
                    _listField.push_back( std::move( field ) );
                    return true;
                }

                /** @brief 층 마스크 식입니다: 핀 `Mask` 를 이었거나 값을 적었으면 그 값, 아니면 `MaskChannel` 이 고른 `_layerMask` 의 채널(처음 쓸 때 한 번 읽는다), `None` 이면 1 입니다. 문제면 빈 글입니다. */
                [[nodiscard]] string makeLayerMask( const MaterialGraphDef& graph, const vector<NodeResult>& listResult, const MaterialGraphNodeDef& node, const MaterialGraphNodeKind& kind, string_view scope )
                {
                    if ( node.findLink( "Mask" ) != nullptr || node.findValue( "Mask" ) != nullptr )
                    {
                        const Value value = resolveInput( graph, listResult, node, "Mask", MaterialGraphValueKind::Float, {}, scope );
                        if ( value._type == MaterialGraphValueKind::Invalid )
                            return {};
                        // 링크는 앞 노드의 형식 그대로 온다 — 벡터를 `const float` 에 넣으면 HLSL 이 조용히 첫 칸만 남긴다.
                        string expression;
                        if ( coerce( value, MaterialGraphValueKind::Float, expression ) == false )
                        {
                            string message{ "pin 'Mask' wants float but got " };
                            message.append( MaterialGraphNodeRegistry::getHLSLTypeName( value._type ) );
                            report( scope, node._name, "TypeMismatch", std::move( message ) );
                            return {};
                        }
                        return expression;
                    }
                    const string channel = readSettingText( kind, node, "MaskChannel" );
                    if ( channel == "None" )
                        return string{ "1.0f" };
                    const size_t channelIndex = channel.size() == 1 ? kMaskChannels.find( channel.front() ) : string_view::npos;
                    if ( channelIndex == string_view::npos || channelIndex >= _layerLimits._maxMaskChannelCount )
                    {
                        string message{ "MaskChannel '" };
                        message.append( channel ).append( "' must be None or one of the first " ).append( kMaskChannels.substr( 0, _layerLimits._maxMaskChannelCount ) ).append( " channels (" ).append( MaterialGraphLayerLimits::kConfigFile.getPath() ).append( ")" );
                        report( scope, node._name, "BadValue", std::move( message ) );
                        return {};
                    }
                    if ( _bLayerMaskSampled == false )
                    {
                        MaterialGraphField field;
                        field._name         = string{ kLayerMaskField };
                        field._hlslType     = "uint";
                        field._propertyType = MaterialPropertyKind::Texture2D;
                        field._bSRGB        = false; // 마스크는 색이 아니라 비율이다
                        if ( addLayerField( std::move( field ), node, scope ) == false )
                            return {};
                        _outputLines.append( "    const float4 layerMask = MaterialTexture::sampleIndex( context._material._layerMask, context._uv );\n" );
                        _bLayerMaskSampled = true;
                    }
                    string expression{ "layerMask." };
                    expression.push_back( static_cast<utf8>( channel.front() - 'A' + 'a' ) );
                    return expression;
                }

                /**
                 * @brief 층 노드 하나를 펼쳐 출력 위에 얹습니다. 층 그래프(하위 그래프)의 `GraphOutput` 이 표면 칸이고 `GraphInput` 은 아래 칸을 읽습니다.
                 * @details 생성 길은 하위 그래프와 같다(펼침, 런타임은 생성물만 읽는다). 층 안 파라미터는 `_<노드>` 를 머리에 붙인 칸이고, 칸 `_<노드>Weight` 가 마스크에 곱해져
                 *          자식 `.material` 이 0 을 적으면 층이 꺼진다. 켜고 끄기를 값으로 두어 셰이더 · PSO 가 하나다(언리얼은 층 보이기를 정적 스위치로 다시 컴파일하고,
                 *          유니티 HDRP Layered Lit 은 층 수가 키워드다 — 기억에 의존). 층 파일을 바꾸는 변형은 셰이더가 달라지므로 그래프 `_base` 로 한다.
                 */
                void emitLayer( const MaterialGraphDef& graph, const vector<NodeResult>& listResult, const MaterialGraphNodeDef& node, const MaterialGraphNodeKind& kind, string_view scope )
                {
                    if ( StringUtil::isIdentifier( node._name ) == false )
                    {
                        report( scope, node._name, "BadName", "layer node name prefixes material fields - use letters, digits and '_'" );
                        return;
                    }
                    validateNumericSettings( kind, node, scope );
                    MaterialGraphDef layer;
                    if ( loadSubgraph( node, scope, layer ) == false )
                        return;

                    const MaterialGraphNodeKind* pInputKind = MaterialGraphNodeRegistry::find( "GraphInput" );
                    vector<NamedValue>           listArgument;
                    bool                         bAllRead = true;
                    for ( const MaterialGraphNodeDef& inner : layer._listNode )
                    {
                        if ( inner._kind != pInputKind->getName() )
                            continue;
                        const string          pinName    = readSettingText( *pInputKind, inner, "Name" );
                        const LayerAttribute* pAttribute = findLayerAttribute( pinName );
                        if ( pAttribute == nullptr || MaterialGraphNodeRegistry::parseValueType( readSettingText( *pInputKind, inner, "Type" ) ) != pAttribute->_type )
                        {
                            string message{ "layer input '" };
                            message.append( pinName ).append( "' must be a surface attribute below the layer with its type (BaseColor float3, Metallic float, Roughness float, Normal float3, Emissive float3)" );
                            report( scope, inner._name, "BadLayerPin", std::move( message ) );
                            bAllRead = false;
                            continue;
                        }
                        string below{ "output." };
                        below.append( pAttribute->_field );
                        listArgument.push_back( NamedValue{
                            pinName, Value{ std::move( below ), pAttribute->_type }
                        } );
                    }
                    const string mask = makeLayerMask( graph, listResult, node, kind, scope );
                    if ( bAllRead == false || mask.empty() )
                        return;

                    StringBuilder<constant::buffer::kMax128> weightNameBuilder;
                    weightNameBuilder.appendFormat( "_%#Weight", node._name );
                    const string       weightName( weightNameBuilder.view() );
                    MaterialGraphField weight;
                    weight._name         = weightName;
                    weight._hlslType     = "float";
                    weight._propertyType = MaterialPropertyKind::Range;
                    weight._defaultValue = readSettingText( kind, node, "Weight" );
                    if ( addLayerField( std::move( weight ), node, scope ) == false )
                        return;

                    string innerScope{ scope };
                    innerScope.append( node._name ).append( "/" );
                    const string                             previousPrefix = _parameterPrefix;
                    StringBuilder<constant::buffer::kMax128> prefixBuilder;
                    prefixBuilder.appendFormat( "_%#", node._name );
                    _parameterPrefix = string( prefixBuilder.view() );
                    _listGraphStack.push_back( node._subgraph.path() );
                    vector<NamedValue> listLayerOutput;
                    const bool         bLayerEmitted = emitGraph( layer, innerScope, listArgument, false, listLayerOutput );
                    _listGraphStack.pop_back();
                    _parameterPrefix = previousPrefix;
                    if ( bLayerEmitted == false )
                        return;

                    const uint32                           variable = _nextVariable++;
                    fixed_string<constant::buffer::kMax64> maskName;
                    maskName.assignFormat( "n%#_Mask", variable );
                    _outputLines.append( "    // " ).append( scope ).append( node._name ).append( " (Layer " ).append( node._subgraph.path() ).append( ")\n" );
                    _outputLines.append( "    const float " ).append( maskName.c_str() ).append( " = saturate( " ).append( mask ).append( " * context._material." ).append( weightName ).append( " );\n" );
                    for ( const NamedValue& output : listLayerOutput )
                    {
                        const LayerAttribute* pAttribute = findLayerAttribute( output._name );
                        string                expression;
                        if ( pAttribute == nullptr || coerce( output._value, pAttribute->_type, expression ) == false )
                        {
                            string message{ "layer output '" };
                            message.append( output._name ).append( "' must be a surface attribute (BaseColor float3, Metallic float, Roughness float, Normal float3, Emissive float3)" );
                            report( scope, node._name, "BadLayerPin", std::move( message ) );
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
                    const expected<MaterialGraphLayerLimits> limits = ConfigSubsystem::readConfig( MaterialGraphLayerLimits::kConfigFile );
                    if ( limits.has_value() == false )
                    {
                        StringBuilder<constant::buffer::kMax1024> message;
                        message.appendFormat( "%#", limits.error() );
                        report( scope, "(graph)", "LayerLimitsUnreadable", string( message.view() ) );
                        return false;
                    }
                    _layerLimits = *limits;
                    if ( listLayer.size() > _layerLimits._maxLayerCount )
                    {
                        string message{ "the material has more layers than _maxLayerCount in " };
                        message.append( MaterialGraphLayerLimits::kConfigFile.getPath() );
                        report( scope, graph._listNode[listLayer[_layerLimits._maxLayerCount]]._name, "TooManyLayers", std::move( message ) );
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
                        const MaterialGraphNodeRole role = MaterialGraphNodeRegistry::find( graph._listNode[nodeIndex]._kind )->getRole();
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
                    const DependencyOrder order = dependencyGraph.sortDepthFirst( listRoot );
                    if ( order.isSorted() == false )
                    {
                        string message{ "cycle: " };
                        for ( size_t step = 0; step < order._listCycle.size(); ++step )
                        {
                            message.append( step == 0 ? "" : " -> " ).append( graph._listNode[order._listCycle[step]]._name );
                        }
                        report( scope, graph._listNode[order._listCycle.front()]._name, "Cycle", std::move( message ) );
                        return false;
                    }

                    vector<NodeResult> listResult;
                    listResult.resize( graph._listNode.size() );
                    for ( const uint32 nodeIndex : order._listOrder )
                    {
                        const MaterialGraphNodeDef&  node = graph._listNode[nodeIndex];
                        const MaterialGraphNodeKind& kind = *MaterialGraphNodeRegistry::find( node._kind );
                        switch ( kind.getRole() )
                        {
                            case MaterialGraphNodeRole::Snippet:
                            {
                                // 화면 입력(장면 색 · 깊이 · G버퍼)은 후처리 그래프만 읽는다 — 표면 셰이더에는 그 입력이 없어 컴파일이 멈춘다. 펼침은 그대로 해 등록 오타도 잡는다.
                                if ( _bPostProcess == false && kind.getDomain() == MaterialGraphNodeDomain::PostProcess )
                                    report( scope, node._name, "DomainMismatch", "a Post Process input node needs a PostProcessOutput graph" );
                                emitSnippet( graph, listResult, node, kind, scope, listResult[nodeIndex] );
                                break;
                            }
                            case MaterialGraphNodeRole::Output:
                            {
                                emitOutput( graph, listResult, node, kind, scope );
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
                                emitLayer( graph, listResult, node, kind, scope );
                                break;
                            }
                            case MaterialGraphNodeRole::Subgraph:
                            {
                                emitSubgraph( graph, listResult, node, scope, listResult[nodeIndex] );
                                break;
                            }
                            case MaterialGraphNodeRole::Custom:
                            {
                                emitCustom( graph, listResult, node, kind, scope, listResult[nodeIndex] );
                                break;
                            }
                            case MaterialGraphNodeRole::GraphInput:
                            {
                                const string pinName = readSettingText( kind, node, "Name" );
                                for ( const NamedValue& argument : listArgument )
                                {
                                    if ( argument._name == pinName )
                                        listResult[nodeIndex]._listOutput.push_back( NamedValue{ string{ "Out" }, argument._value } );
                                }
                                break;
                            }
                            case MaterialGraphNodeRole::GraphOutput:
                            {
                                const Value value = resolveInput( graph, listResult, node, "Value", MaterialGraphValueKind::Any, {}, scope );
                                if ( value._type != MaterialGraphValueKind::Invalid )
                                    outListGraphOutput.push_back( NamedValue{ readSettingText( kind, node, "Name" ), value } );
                                break;
                            }
                        }
                    }
                    return _listIssue.size() == issueCount;
                }

                /** @brief 칸 @p listField 의 선언입니다. 원소 크기가 16 의 배수여야 해 float4 를 앞에 두고 끝을 채운다(`ShaderBindingValidatorIssue::validateStructuredElementLayouts`). */
                [[nodiscard]] static string makeFieldLines( const vector<MaterialGraphField>& listField )
                {
                    string text;
                    for ( const MaterialGraphField& field : listField )
                    {
                        if ( field._hlslType == "float4" )
                            text.append( "    float4 " ).append( field._name ).append( ";\n" );
                    }
                    uint32 scalarCount = 0;
                    for ( const MaterialGraphField& field : listField )
                    {
                        if ( field._hlslType == "float4" )
                            continue;
                        text.append( "    " ).append( field._hlslType ).append( " " ).append( field._name ).append( ";\n" );
                        ++scalarCount;
                    }
                    for ( uint32 padIndex = 0; scalarCount % 4 != 0; ++padIndex, ++scalarCount )
                    {
                        fixed_string<constant::buffer::kMax64> line;
                        line.assignFormat( "    SW_MATERIAL_PADDING( %# );\n", padIndex );
                        text.append( line.c_str() );
                    }
                    return text;
                }
            };
        };
    } // namespace

    bool MaterialGraphCompileResult::compile( const MaterialGraphDef& graph, string_view sourceName, MaterialGraphCompileResult& outResult )
    {
        outResult = MaterialGraphCompileResult{};
        MaterialGraphCompilerInternal::Session session;
        // 문턱값 칸은 늘 있다 — `alphaMode="Mask"` 는 자식 머티리얼이 적는 칸이고 셰이더는 그때도 같아야 한다(pbr_lit 과 같다).
        MaterialGraphField cutoff;
        cutoff._name         = string( MaterialStandardPropertyInfo::getName( MaterialStandardProperty::AlphaCutoff ) );
        cutoff._hlslType     = "float";
        cutoff._propertyType = MaterialPropertyKind::Range;
        cutoff._defaultValue = "0.5";
        session._listField.push_back( std::move( cutoff ) );

        session._bPostProcess = isPostProcessGraph( graph );
        vector<MaterialGraphCompilerInternal::NamedValue> listUnused;
        const bool                                        bEmitted    = session.emitGraph( graph, {}, {}, true, listUnused );
        const vector<const MaterialGraphVaryingDecl*>     listVarying = session.makeUsedVaryingList();
        // 후처리 뼈대에는 정점 단계가 없다(풀스크린 삼각형) — 보간 칸을 읽는 식은 그 그래프에서 컴파일되지 않는다.
        if ( session._bPostProcess && listVarying.empty() == false )
        {
            string message{ "a vertex-stage input (context._user." };
            message.append( listVarying.front()->_name ).append( ") needs a surface graph - a PostProcessOutput graph has no vertex stage" );
            session.report( {}, {}, "DomainMismatch", std::move( message ) );
        }
        outResult._listIssue = std::move( session._listIssue );
        outResult._listField = std::move( session._listField );
        if ( bEmitted == false || outResult._listIssue.empty() == false )
            return false;
        // 셰이딩 모델 Hair 의 칸(hair_shading.hlsli 의 큐티클 이동 · 다중 산란, 가닥 축) — 그래프 핀이 아니라 머티리얼 칸이라 다른 그래프의 생성물이 바뀌지 않는다.
        const MaterialGraphCompilerInternal::ShadingModelEntry& shadingModel = *session._pShadingModel;
        if ( shadingModel._id == ShadingModelID::Hair )
            MaterialGraphCompilerInternal::appendHairProperties( outResult._listField );

        string& hlsl = outResult._hlsl;
        hlsl.append( "// clang-format off\n// Generated from " ).append( sourceName ).append( " by MaterialGraphCompiler - edit the graph, not this file.\n" );
        // 겹 모델은 lighting.hlsli 가 겹 BRDF(shading_model.hlsli)를 고르도록 그 앞에 엽을 적는다. 번호는 ShadingModelID 의 값이다(shading_model_ids.hlsli 와 같은 표).
        if ( shadingModel._bLayered )
        {
            hlsl.append( "#define SW_SHADING_MODEL_LAYERED\n#define MATERIAL_LOBE_COAT\n" );
            for ( const string_view lobe : StringUtil::split( shadingModel._lobeDefines, " " ) )
            {
                if ( lobe.empty() == false )
                    hlsl.append( "#define " ).append( lobe ).append( "\n" );
            }
            StringBuilder<constant::buffer::kMax128> ids;
            ids.appendFormat( "#define SW_MATERIAL_GRAPH_SHADING_MODEL %#\n#define SW_MATERIAL_GRAPH_COAT_SHADING_MODEL %#\n", static_cast<uint32>( shadingModel._id ), static_cast<uint32>( shadingModel._coatID ) );
            hlsl.append( ids.view() );
        }
        hlsl.append( "#include \"lighting.hlsli\"\n\nSW_MATERIAL_BEGIN\n{\n" ).append( MaterialGraphCompilerInternal::Session::makeFieldLines( outResult._listField ) ).append( "}\nSW_MATERIAL_END\n\n" );
        // 겹 모델 · Unlit 의 발광은 뼈대의 발광 훅(기본 PBR 전용)이 아니라 조명 · 셰이딩 훅이 더한다(material_graph_main.hlsli).
        const bool bSkeletonEmissiveHook = shadingModel._id == ShadingModelID::DefaultLit || shadingModel._id == ShadingModelID::Hair;
        if ( session._bEmissive && bSkeletonEmissiveHook )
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
                const MaterialGraphVaryingDecl&         varying = *listVarying[index];
                StringBuilder<constant::buffer::kMax32> semantic;
                semantic.appendFormat( "TEXCOORD%#", static_cast<uint32>( MaterialGraphNodeRegistry::kFirstVaryingSemantic + index ) );
                hlsl.append( "    " ).append( varying._hlslType ).append( " " ).append( varying._name ).append( " : " ).append( semantic.view() ).append( ";\n" );
                varyingFill.append( "    varyings." ).append( varying._name ).append( " = " ).append( varying._vertexExpression ).append( ";\n" );
            }
            hlsl.append( "};\n" );
            varyingFill.append( "    return varyings;\n}\n\n" );
        }
        // 후처리 그래프는 풀스크린 뼈대(post_process_material_graph.hlsli)로 낸다 — 표면 뼈대(정점 · 패스 · 깊이)를 거치지 않는다(언리얼 Material Domain).
        const utf8* const pSkeleton = session._bPostProcess ? "post_process_material_graph" : "material_graph";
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

    bool MaterialGraphCompileResult::isPostProcessGraph( const MaterialGraphDef& graph )
    {
        for ( const MaterialGraphNodeDef& node : graph._listNode )
        {
            // 출력 노드의 영역이 정한다(종류 이름을 견주지 않는다). 모르는 종류는 검사(`validateNodes`)가 따로 알린다.
            const MaterialGraphNodeKind* pKind   = MaterialGraphNodeRegistry::find( node._kind );
            const bool                   bOutput = pKind != nullptr && pKind->getRole() == MaterialGraphNodeRole::Output;
            if ( bOutput && pKind->getDomain() == MaterialGraphNodeDomain::PostProcess )
                return true;
        }
        return false;
    }

    bool MaterialGraphCompileResult::isSubgraph( const MaterialGraphDef& graph )
    {
        bool bGraphOutput = false;
        for ( const MaterialGraphNodeDef& node : graph._listNode )
        {
            const MaterialGraphNodeKind* pKind = MaterialGraphNodeRegistry::find( node._kind );
            if ( pKind == nullptr )
                continue;
            if ( pKind->getRole() == MaterialGraphNodeRole::Output )
                return false;
            bGraphOutput = bGraphOutput || pKind->getRole() == MaterialGraphNodeRole::GraphOutput;
        }
        return bGraphOutput;
    }

    string MaterialGraphCompileResult::makeMaterialText( const MaterialGraphCompileResult& result, string_view materialName, string_view shaderPath, string_view sourceName )
    {
        string text;
        text.append( "<?xml version=\"1.0\" encoding=\"utf-8\"?>\n<!-- Generated from " ).append( sourceName ).append( " by MaterialGraphCompiler - edit the graph; change values in a child material with _base. -->\n" );
        // 표면 모델은 셰이더 뼈대의 조명 훅과 짝이다(material_graph.hlsli). 후처리는 조명이 없고, Hair 는 포워드 전용을 모델이 낸다. 겹 모델은 셰이딩 훅이 번호를 고르는 Lit 이다.
        const bool  bLayered      = ( MaterialGraphCompilerInternal::kLayeredModelBits & MaterialGraphCompilerInternal::makeModelBit( result._shadingModel ) ) != 0;
        const utf8* pSurfaceModel = "Lit";
        if ( result._bPostProcess || result._shadingModel == ShadingModelID::Unlit )
            pSurfaceModel = "Unlit";
        else if ( result._shadingModel == ShadingModelID::Hair )
            pSurfaceModel = "Hair";
        else if ( result._bEmissive && bLayered == false )
            pSurfaceModel = "Emissive";
        text.append( "<MaterialDef formatVersion=\"0\" name=\"" ).append( materialName ).append( "\" shaderPath=\"" ).append( AssetIndex::makeIndexedReferenceText( shaderPath ) ).append( "\" surfaceModel=\"" ).append( pSurfaceModel );
        text.append( "\" alphaMode=\"Opaque\">\n\t<_properties>\n" );
        for ( const MaterialGraphField& field : result._listField )
        {
            text.append( "\t\t<item name=\"" ).append( field._name ).append( "\" type=\"" ).append( MaterialPacking::typeToString( field._propertyType ) ).append( "\"" );
            if ( field._defaultValue.empty() == false )
                text.append( " defaultValue=\"" ).append( field._defaultValue ).append( "\"" );
            if ( field._assetPath.empty() == false )
                text.append( " assetPath=\"" ).append( AssetIndex::makeIndexedReferenceText( field._assetPath ) ).append( "\"" );
            if ( field._propertyType == MaterialPropertyKind::Range )
                text.append( " min=\"" ).append( MaterialGraphCompilerInternal::formatPlainFloat( field._min ) ).append( "\" max=\"" ).append( MaterialGraphCompilerInternal::formatPlainFloat( field._max ) ).append( "\"" );
            if ( field._propertyType == MaterialPropertyKind::Color )
                text.append( " bHdr=\"0\" bSrgb=\"1\"" );
            if ( field._propertyType == MaterialPropertyKind::Texture2D )
                text.append( field._bSRGB ? " bSrgb=\"1\"" : " bSrgb=\"0\"" );
            text.append( " group=\"Graph\"/>\n" );
        }
        // 후처리 머티리얼은 영역 define 하나뿐이다 — 메시 패스 변형도 안개 모드도 없다(풀스크린 VS · PS 한 벌).
        if ( result._bPostProcess )
        {
            text.append( "\t</_properties>\n\t<_permutations quality=\"High\" shaderLOD=\"300\" usage=\"StaticMesh\">\n\t\t<_alwaysDefines>\n\t\t\t<item>MATERIAL_DOMAIN_POST_PROCESS</item>\n" );
            text.append( "\t\t</_alwaysDefines>\n\t</_permutations>\n</MaterialDef>\n" );
            return text;
        }
        text.append( "\t</_properties>\n\t<_permutations quality=\"High\" shaderLOD=\"300\" usage=\"StaticMesh\">\n\t\t<_alwaysDefines>\n\t\t\t<item>MATERIAL_DOMAIN_SURFACE</item>\n" );
        // 자체 발광은 디퍼드로도 그린다 — G버퍼 패스가 장면 색에 미리 적는다(G버퍼 명세 판 3). 머리카락(Hair)의 포워드 전용은 표면 모델이 낸다(G버퍼 사용자 칸 뜻을 정하지 않았다).
        text.append( "\t\t</_alwaysDefines>\n\t\t<_multiCompiles>\n\t\t\t<item name=\"FogMode\" selected=\"FOG_OFF\">\n\t\t\t\t<_options>\n\t\t\t\t\t<item>FOG_OFF</item>\n\t\t\t\t\t<item>FOG_LINEAR</item>\n\t\t\t\t\t<item>FOG_EXP</item>\n\t\t\t\t</_options>\n\t\t\t</item>\n\t\t</_multiCompiles>\n" );
        text.append( "\t</_permutations>\n</MaterialDef>\n" );
        return text;
    }

    bool MaterialGraphCompileResult::collectNodePins( const MaterialGraphNodeDef& node, vector<MaterialGraphPinInfo>& outListInput, vector<MaterialGraphPinInfo>& outListOutput )
    {
        outListInput.clear();
        outListOutput.clear();
        const MaterialGraphNodeKind* pKind = MaterialGraphNodeRegistry::find( node._kind );
        if ( pKind == nullptr )
            return false;
        if ( pKind->getRole() == MaterialGraphNodeRole::Subgraph )
        {
            if ( node._subgraph.empty() )
                return true; // 아직 그래프를 고르지 않았다 — 핀이 없다
            MaterialGraphDef subgraph;
            if ( subgraph.loadFromAsset( node._subgraph.id() ) == false )
                return false;
            for ( const MaterialGraphNodeDef& inner : subgraph._listNode )
            {
                const MaterialGraphNodeKind* pInnerKind = MaterialGraphNodeRegistry::find( inner._kind );
                if ( pInnerKind == nullptr )
                    continue;
                if ( pInnerKind->getRole() == MaterialGraphNodeRole::GraphInput )
                {
                    const string typeName = MaterialGraphCompilerInternal::Session::readSettingText( *pInnerKind, inner, "Type" );
                    outListInput.push_back( MaterialGraphPinInfo{ MaterialGraphCompilerInternal::Session::readSettingText( *pInnerKind, inner, "Name" ), MaterialGraphNodeRegistry::parseValueType( typeName ) } );
                }
                if ( pInnerKind->getRole() == MaterialGraphNodeRole::GraphOutput )
                    outListOutput.push_back( MaterialGraphPinInfo{ MaterialGraphCompilerInternal::Session::readSettingText( *pInnerKind, inner, "Name" ), MaterialGraphValueKind::Any } );
            }
            return true;
        }
        if ( pKind->getRole() == MaterialGraphNodeRole::GraphInput )
        {
            outListOutput.push_back( MaterialGraphPinInfo{ string{ "Out" }, MaterialGraphNodeRegistry::parseValueType( MaterialGraphCompilerInternal::Session::readSettingText( *pKind, node, "Type" ) ) } );
            return true;
        }
        if ( pKind->getRole() == MaterialGraphNodeRole::Custom )
        {
            // 선언이 틀렸으면 입력 핀 없이 그린다 — 문제는 컴파일이 노드에 붙인다.
            const string                 inputsText = MaterialGraphCompilerInternal::Session::readSettingText( *pKind, node, "Inputs" );
            vector<MaterialGraphPinDecl> listPin;
            if ( MaterialGraphCompilerInternal::findCustomPinProblem( inputsText, listPin ) == nullptr )
            {
                for ( const MaterialGraphPinDecl& pin : listPin )
                {
                    outListInput.push_back( MaterialGraphPinInfo{ string{ pin._name }, pin._type } );
                }
            }
            outListOutput.push_back( MaterialGraphPinInfo{ string{ "Out" }, MaterialGraphNodeRegistry::parseValueType( MaterialGraphCompilerInternal::Session::readSettingText( *pKind, node, "Output" ) ) } );
            return true;
        }
        for ( uint32 index = 0; index < pKind->getInputCount(); ++index )
        {
            outListInput.push_back( MaterialGraphPinInfo{ string{ pKind->getInput( index )._name }, pKind->getInput( index )._type } );
        }
        for ( uint32 index = 0; index < pKind->getOutputCount(); ++index )
        {
            outListOutput.push_back( MaterialGraphPinInfo{ string{ pKind->getOutput( index )._name }, pKind->getOutput( index )._type } );
        }
        return true;
    }
} // namespace sw
