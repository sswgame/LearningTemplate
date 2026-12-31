#include "pch.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Base/Constants.h"
#include "Core/File/FileUtil.h"
#include "Core/Registry/RegistrationList.h"
#include "Core/String/StringBuilder.h"
#include "Core/String/StringUtil.h"

#include "Dev/Tools/Material/MaterialGraphCompileResult.h"
#include "Dev/Tools/Material/MaterialGraphDef.h"
#include "Dev/Tools/Material/MaterialGraphCooker.h"
#include "Dev/Tools/Material/MaterialGraphNodeLibrary.h"
#include "Dev/Tools/Material/MaterialGraphNodeRegistry.h"

#include "Engine/Data/Content/AssetGUID.h"
#include "Engine/Data/Content/AssetIO.h"
#include "Engine/Data/Content/AssetIndex.h"
#include "Engine/Data/Content/AssetTypeRegistry.h"
#include "Engine/Rendering/Graphics/Material/Material.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Dev/Tools/Material/MaterialGraphCookerTestAccess.h"
#include "Unit/Engine/Data/Content/ScopedAssetIndex.h"
#include "Unit/Engine/Data/Content/ScopedScratchDomain.h"
#include "Unit/Engine/Rendering/Graphics/Material/MaterialTestAccess.h"
#include "Unit/Foundation/Reflection/ReflectedFieldRead.h"
#include "Unit/Foundation/Reflection/ReflectedMethod.h"

namespace sw
{
    /** @struct MaterialGraphNodeRegistryTestAccess @brief `MaterialGraphNodeRegistry` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct MaterialGraphNodeRegistryTestAccess
    {
        static void collectProblems( vector<string>& outListProblem )
        {
            for ( const MaterialGraphNodeType* pType : MaterialGraphNodeType::getEntries().getItems() )
            {
                if ( pType->findProblem() != nullptr )
                {
                    string problem{ pType->getName() };
                    problem.append( ": " ).append( pType->findProblem() );
                    outListProblem.push_back( std::move( problem ) );
                }
            }
        }
    };
} // namespace sw

SW_TEST_FILE_BEGIN( TestMaterialGraphCompileResult )

using namespace sw;

namespace
{
    /** @struct MaterialGraphNodeLibraryTestAccess @brief `MaterialGraphNodeLibrary` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct MaterialGraphNodeLibraryTestAccess
    {
        static constexpr const utf8* kListEntryField = "_listEntry";
        static constexpr const utf8* kLoadFile = "loadFile";
        static constexpr const utf8* kAddTypes = "addTypes";

        static size_t getTypeCount( const MaterialGraphNodeLibrary& self ) { return test::ReflectedFieldRead::readReference<vector<unique_ptr<MaterialGraphNodeLibrary::Entry>>>( self, kListEntryField ).size(); }
        static bool   loadFile( MaterialGraphNodeLibrary& self, string_view assetID ) { return test::ReflectedMethod<bool( string_view )>::call( self, kLoadFile, assetID ); }
        static bool   addTypes( MaterialGraphNodeLibrary& self, const MaterialGraphNodeLibraryDef& def, string_view sourceID ) { return test::ReflectedMethod<bool( const MaterialGraphNodeLibraryDef&, string_view )>::call( self, kAddTypes, def, sourceID ); }
    };

    struct MaterialGraphTestUtil
    {
        static constexpr const utf8* kSource          = "game/x/materials/test.materialgraph.xml";
        static constexpr const utf8* kCustomSample    = "dev/engine/materials/material_graph/custom_nodes.materialgraph.xml";
        static constexpr const utf8* kSamplePackTypes = "dev/engine/materials/material_graph/testbed.matnodes.xml";

        /** @brief @p text 안 @p part 의 수입니다. */
        [[nodiscard]] static size_t countOf( string_view text, string_view part )
        {
            size_t count = 0;
            for ( size_t position = text.find( part ); position != string_view::npos; position = text.find( part, position + 1 ) )
            {
                ++count;
            }
            return count;
        }

        /** @brief Custom 노드 `C` 하나(@p inputs · @p output · @p body, 링크 @p links)를 BaseColor 에 이은 그래프를 컴파일합니다. 상수 `K` 가 함께 있다. */
        [[nodiscard]] static bool compileCustom( string_view inputs, string_view output, string_view body, string_view links, MaterialGraphCompileResult& outResult )
        {
            string values{ "Inputs=" };
            values.append( inputs ).append( ",Output=" ).append( output ).append( ",Body=" ).append( body );
            string nodes = makeNode( "K", "Constant", {}, "Value=2" );
            nodes.append( makeNode( "C", "Custom", links, values ) );
            nodes.append( makeNode( "Out", "Output", "BaseColor=C.Out" ) );
            return compileNodes( nodes, outResult );
        }

        /** @brief 노드 하나의 XML 입니다. @p links 는 `핀=노드.출력` 을 쉼표로 나눈 글입니다. */
        static string makeNode( string_view name, string_view type, string_view links = {}, string_view values = {} )
        {
            string text{ "<MaterialGraphNodeDef _name=\"" };
            text.append( name ).append( "\" _type=\"" ).append( type ).append( "\"><_listLink>" );
            for ( const string_view link : StringUtil::split( links, "," ) )
            {
                const size_t equals = link.find( '=' );
                const size_t dot    = link.find( '.' );
                if ( equals == string_view::npos )
                    continue;
                text.append( "<MaterialGraphLink _pin=\"" ).append( link.substr( 0, equals ) ).append( "\" _fromNode=\"" ).append( link.substr( equals + 1, dot - equals - 1 ) ).append( "\" _fromPin=\"" ).append( link.substr( dot + 1 ) ).append( "\" />" );
            }
            text.append( "</_listLink><_listValue>" );
            for ( const string_view value : StringUtil::split( values, "," ) )
            {
                const size_t equals = value.find( '=' );
                if ( equals == string_view::npos )
                    continue;
                text.append( "<MaterialGraphValue _name=\"" ).append( value.substr( 0, equals ) ).append( "\" _value=\"" ).append( value.substr( equals + 1 ) ).append( "\" />" );
            }
            text.append( "</_listValue></MaterialGraphNodeDef>" );
            return text;
        }

        static string wrapGraph( string_view nodes )
        {
            string text{ "<MaterialGraphDef formatVersion=\"0\"><_listNode>" };
            text.append( nodes ).append( "</_listNode></MaterialGraphDef>" );
            return text;
        }

        /** @brief @p nodes 로 그래프를 읽어 종류 표 @p types(적지 않으면 엔진 등록만)로 컴파일합니다. */
        [[nodiscard]] static bool compileNodes( string_view nodes, MaterialGraphCompileResult& outResult, const MaterialGraphNodeLibrary& types = MaterialGraphNodeLibrary{} )
        {
            MaterialGraphDef graph;
            if ( graph.loadFromDetachedText( wrapGraph( nodes ), kSource ) == false )
            {
                MaterialGraphIssue issue;
                issue._id = "Unreadable";
                outResult._listIssue.push_back( std::move( issue ) );
                return false;
            }
            return MaterialGraphCompileResult::compile( graph, types, kSource, outResult );
        }

        [[nodiscard]] static bool hasIssue( const MaterialGraphCompileResult& result, string_view id, string_view nodeName )
        {
            for ( const MaterialGraphIssue& issue : result._listIssue )
            {
                if ( issue._id == id && issue._nodeName == nodeName )
                    return true;
            }
            return false;
        }

        /** @brief 층 파일 하나를 쓰고 에셋 id 를 돌려줍니다(못 쓰면 빈 글): 색 칸 `_color` 를 BaseColor 로 내고, 아래 거칠기의 반을 Roughness 로 낸다. @p extraNodes 는 더 붙일 노드입니다. */
        [[nodiscard]] static string writeLayer( const test::ScopedScratchDomain& domain, string_view fileName, string_view extraNodes = {} )
        {
            string nodes = makeNode( "Color", "ColorParameter", {}, "Parameter=_color,Default=0.4 0.3 0.2 1" );
            nodes.append( makeNode( "BelowRough", "GraphInput", {}, "Name=Roughness,Type=float" ) );
            nodes.append( makeNode( "Half", "Multiply", "A=BelowRough.Out", "B=0.5" ) );
            nodes.append( makeNode( "OutColor", "GraphOutput", "Value=Color.RGB", "Name=BaseColor" ) );
            nodes.append( makeNode( "OutRough", "GraphOutput", "Value=Half.Out", "Name=Roughness" ) );
            nodes.append( extraNodes );
            if ( FileUtil::writeFile( domain.makeDiskPath( fileName ), wrapGraph( nodes ) ).has_value() == false )
                return {};
            return test::ScopedScratchDomain::makeID( fileName ).str();
        }

        /** @brief 출력 위에 층 노드 @p layerNodes 를 얹은 머티리얼을 읽고, 층 노드마다 @p layerID 를 겁니다. */
        [[nodiscard]] static bool compileLayered( string_view layerNodes, string_view layerID, MaterialGraphCompileResult& outResult )
        {
            string nodes = makeNode( "Out", "Output", {}, "BaseColor=1 1 1,Roughness=0.8" );
            nodes.append( layerNodes );
            MaterialGraphDef graph;
            if ( graph.loadFromDetachedText( wrapGraph( nodes ), kSource ) == false )
                return false;
            for ( MaterialGraphNodeDef& node : graph._listNode )
            {
                if ( node._type == "Layer" )
                    node._subgraph = layerID;
            }
            return MaterialGraphCompileResult::compile( graph, MaterialGraphNodeLibrary{}, kSource, outResult );
        }

        [[nodiscard]] static const MaterialGraphCompileResult::Field* findField( const MaterialGraphCompileResult& result, string_view name )
        {
            for ( const MaterialGraphCompileResult::Field& field : result._listProperty )
            {
                if ( field._name == name )
                    return &field;
            }
            return nullptr;
        }

        [[nodiscard]] static string withoutCarriageReturns( string_view text )
        {
            string out;
            for ( const utf8 c : text )
            {
                if ( c != '\r' )
                    out.push_back( c );
            }
            return out;
        }
    };
} // namespace

/** @brief [MaterialGraphCompilerTest] 등록한 노드 종류의 선언 글은 모두 문법에 맞고, 입력 · 출력 · 설정이 형식을 가진다 */
SW_TEST_CASE( MaterialGraphCompilerTest, EveryRegisteredTypeParses )
{
    vector<string> listProblem;
    MaterialGraphNodeRegistryTestAccess::collectProblems( listProblem );
    for ( const string& problem : listProblem )
    {
        SW_EXPECT_EQUAL( string{}, problem );
    }
    SW_EXPECT_TRUE( MaterialGraphNodeRegistry::find( "Fresnel" ) != nullptr );
    SW_EXPECT_TRUE( MaterialGraphNodeRegistry::find( "NoSuchType" ) == nullptr );
}

/** @brief [MaterialGraphCompilerTest] 조각 노드의 식은 모두 펼쳐진다 — 등록의 오타(`$없는핀`)는 노드를 쓰기 전에 잡힌다 */
SW_TEST_CASE( MaterialGraphCompilerTest, EverySnippetExpands )
{
    vector<const MaterialGraphNodeType*> listType;
    MaterialGraphNodeLibrary{}.collectTypes( listType );
    for ( const MaterialGraphNodeType* pType : listType )
    {
        if ( pType->getRole() != MaterialGraphNodeRole::Snippet )
            continue;
        string values;
        for ( uint32 slot = 0; slot < pType->getInputCount(); ++slot )
        {
            if ( pType->getInput( slot )._bRequired )
                values.append( values.empty() ? "" : "," ).append( pType->getInput( slot )._name ).append( "=1" );
        }
        string link{ "BaseColor=Node." };
        link.append( pType->getOutput( 0 )._name );
        string nodes = MaterialGraphTestUtil::makeNode( "Node", pType->getName(), {}, values );
        nodes.append( MaterialGraphTestUtil::makeNode( "Out", "Output", link ) );
        MaterialGraphCompileResult result;
        (void)MaterialGraphTestUtil::compileNodes( nodes, result ); // 출력 형식이 float3 이 아니면 형식 문제는 난다 — 여기서는 펼침만 본다
        SW_EXPECT_FALSE( MaterialGraphTestUtil::hasIssue( result, "BadSnippet", "Node" ) );
        SW_EXPECT_FALSE( MaterialGraphTestUtil::hasIssue( result, "BadDefault", "Node" ) );
    }
}

/** @brief [MaterialGraphCompilerTest] 수학 · 벡터 · 좌표 · 입력 노드마다 낸 HLSL 줄이 그 노드의 식이다(값을 적은 핀은 상수, 비운 핀은 등록의 기본값) */
SW_TEST_CASE( MaterialGraphCompilerTest, EachNodeEmitsItsExpression )
{
    struct NodeCase
    {
        const utf8* _pType;
        const utf8* _pValues;
        const utf8* _pPin; ///< 출력 노드로 잇는 출력 핀
        const utf8* _pLine;
    };
    static constexpr NodeCase kArrCase[] = {
        {           "Cosine",                                "In=0.5", "Out",                                                                                                    "const float n1_Out = cos( 0.5f );"                                                                             },
        {              "Abs",                               "In=-0.5", "Out",                                                                                                                                                                                "const float n1_Out = abs( -0.5f );"},
        {           "Negate",                                "In=0.5", "Out",                                                                                                                                                                                   "const float n1_Out = -( 0.5f );"},
        {         "OneMinus",                               "In=0.25", "Out",                                                                                                                                                                                "const float n1_Out = 1.0f - 0.25f;"},
        {            "Floor",                                "In=1.5", "Out",                                                                                                                                                                               "const float n1_Out = floor( 1.5f );"},
        {             "Ceil",                                "In=1.5", "Out",                                                                                                                                                                                "const float n1_Out = ceil( 1.5f );"},
        {            "Round",                                "In=1.5", "Out",                                                                                                                                                                               "const float n1_Out = round( 1.5f );"},
        {             "Frac",                                "In=1.5", "Out",                                                                                                                                                                                "const float n1_Out = frac( 1.5f );"},
        {             "Sqrt",                                  "In=4", "Out",                                                                                                                                                                   "const float n1_Out = sqrt( max( 4.0f, 0.0f ) );"},
        {             "Fmod",                               "A=5,B=2", "Out",                                                                                                                                                                          "const float n1_Out = fmod( 5.0f, 2.0f );"},
        {              "Min",                               "A=1,B=2", "Out",                                                                                                                                                                           "const float n1_Out = min( 1.0f, 2.0f );"},
        {              "Max",                               "A=1,B=2", "Out",                                                                                                                                                                           "const float n1_Out = max( 1.0f, 2.0f );"},
        {            "Clamp",                                  "In=2", "Out",                                                                                                                                                                   "const float n1_Out = clamp( 2.0f, 0.0f, 1.0f );"},
        {             "Step",                                "In=0.7", "Out",                                                                                                                                                                          "const float n1_Out = step( 0.5f, 0.7f );"},
        {       "SmoothStep",                                "In=0.5", "Out",                                                                                                                                                              "const float n1_Out = smoothstep( 0.0f, 1.0f, 0.5f );"},
        {            "Remap",              "In=0.5,OutMin=2,OutMax=4", "Out",                                                                                                                              "const float n1_Out = 2.0f + ( 0.5f - 0.0f ) * ( ( 4.0f - 2.0f ) / ( 1.0f - 0.0f ) );"},
        {              "Dot",                       "A=1 2 3,B=1 0 0", "Out",                                                                                                                               "const float n1_Out = dot( float3( 1.0f, 2.0f, 3.0f ), float3( 1.0f, 0.0f, 0.0f ) );"},
        {            "Cross",                       "A=1 0 0,B=0 1 0", "Out",                                                                                                                            "const float3 n1_Out = cross( float3( 1.0f, 0.0f, 0.0f ), float3( 0.0f, 1.0f, 0.0f ) );"},
        {        "Normalize",                              "In=3 4 0", "Out",                                                                                                                                                    "const float3 n1_Out = normalize( float3( 3.0f, 4.0f, 0.0f ) );"},
        {           "Length",                                "In=3 4", "Out",                                                                                                                                                              "const float n1_Out = length( float2( 3.0f, 4.0f ) );"},
        {         "Distance",                       "A=0 0 0,B=1 1 1", "Out",                                                                                                                          "const float n1_Out = distance( float3( 0.0f, 0.0f, 0.0f ), float3( 1.0f, 1.0f, 1.0f ) );"},
        {          "Reflect",                             "In=0 -1 0", "Out",                                                                                                                                    "const float3 n1_Out = reflect( float3( 0.0f, -1.0f, 0.0f ), context._normal );"},
        {     "TilingOffset",                            "Tiling=2 3", "Out",                                                                                                                                  "const float2 n1_Out = context._uv * float2( 2.0f, 3.0f ) + float2( 0.0f, 0.0f );"},
        {           "Panner",                                      "", "Out",                                                                                                                                      "const float2 n1_Out = context._uv + float2( 0.1f, 0.0f ) * g_SwMaterialTime;"},
        {          "Rotator",                            "Rotation=1", "Out",
         "const float2 n1_Out = mul( float2x2( cos( 1.0f ), -sin( 1.0f ), sin( 1.0f ), cos( 1.0f ) ), context._uv - float2( 0.5f, 0.5f ) ) + float2( 0.5f, 0.5f );"                                                                                                                              },
        {     "CameraVector",                                      "", "Out",                                                                                                                                              "const float3 n1_Out = View::computeToView( context._worldPosition );"},
        {   "ScreenPosition",                                      "",  "UV",                                                                                                                                                                 "const float2 n1_UV = n1_Pixel * g_SourceTexel.xy;"},
        {  "TriplanarSample",                                      "", "RGB",
         "SurfaceFunction::sampleTriplanar( context._material._triplanar, context._worldPosition, context._normal, SurfaceFunction::computeTriplanarWeights( context._normal, 4.0f ), 1.0f )"                                                                                                    },
        {            "Atan2",                               "Y=1,X=2", "Out",                                                                                                                                                                         "const float n1_Out = atan2( 1.0f, 2.0f );"},
        {              "Exp",                                  "In=1", "Out",                                                                                                                                                                                 "const float n1_Out = exp( 1.0f );"},
        {              "Log",                                  "In=2", "Out",                                                                                                                                                                   "const float n1_Out = log( max( 2.0f, 1e-6f ) );"},
        {             "Sign",                                 "In=-2", "Out",                                                                                                                                                                               "const float n1_Out = sign( -2.0f );"},
        {   "CameraPosition",                                      "", "Out",                                                                                                                                                                         "const float3 n1_Out = g_ViewPosition.xyz;"},
        {   "ObjectPosition",                                      "", "Out",                                                                                                                                                              "const float3 n1_Out = context._user._objectPosition;"},
        {    "LocalPosition",                                      "", "Out",                                                                                                                                                               "const float3 n1_Out = context._user._localPosition;"},
        {      "LocalNormal",                                      "", "Out",                                                                                                                                                    "const float3 n1_Out = normalize( context._user._localNormal );"},
        {       "PixelDepth",                                      "", "Out",                                                                                                                                            "const float n1_Out = View::computeViewDepth( context._worldPosition );"},
        {        "DepthFade",                        "FadeDistance=2", "Out",                                                                               "const float n1_Out = MaterialGraphDepth::computeDepthFade( context._worldPosition, context._position.xy * g_SourceTexel.xy, 2.0f );"},
        {    "GradientNoise",                                "Size=2", "Out",                                                                                                      "const float n1_Out = SurfaceFunction::computeGradientNoise( context._worldPosition / max( 2.0f, 0.0001f ) );"},
        {         "Flipbook",                                      "",  "UV",                                                                                         "const float2 n1_UV = ( context._uv + float2( fmod( n1_Frame, 4.0f ), floor( n1_Frame / 4.0f ) ) ) / float2( 4.0f, 4.0f );"},
        {"ParallaxOcclusion",                                      "",  "UV",
         "SurfaceFunction::computeParallaxOcclusionUV( context._material._heightMap, context._uv, ddx( context._uv ), ddy( context._uv ), computeTangentView( View::computeToView( context._worldPosition ), context._normal, SW_MATERIAL_GRAPH_TANGENT( context ) ), 0.05f, 1.0f, 8.0f, 32.0f )"},
        { "TangentNormalMap",                                      "", "Out",                                                                                            "normalize( decodeTangentNormal( MaterialTexture::sampleIndex( context._material._detailNormal, context._uv ), 1.0f ) )"},
        {     "DetailAlbedo", "Albedo=0.5 0.5 0.5,Detail=0.5 0.5 0.5", "Out",                                                                                         "const float3 n1_Out = SurfaceFunction::blendDetailAlbedo( float3( 0.5f, 0.5f, 0.5f ), float3( 0.5f, 0.5f, 0.5f ), 1.0f );"},
        {   "BlendNormalRNM",               "Base=0 0 1,Detail=0 0 1", "Out",                                                                                                  "const float3 n1_Out = SurfaceFunction::blendNormalRNM( float3( 0.0f, 0.0f, 1.0f ), float3( 0.0f, 0.0f, 1.0f ) );"},
        {   "TangentToWorld",                              "In=0 0 1", "Out",                                                                                "const float3 n1_Out = transformTangentNormal( float3( 0.0f, 0.0f, 1.0f ), context._normal, SW_MATERIAL_GRAPH_TANGENT( context ) );"},
    };
    for ( const NodeCase& nodeCase : kArrCase )
    {
        // 형식이 무엇이든 BaseColor(float3)로 잇게 Dot 하나를 거친다 — 검사할 노드가 첫 변수(n1)다.
        string link{ "A=N." };
        link.append( nodeCase._pPin ).append( ",B=N." ).append( nodeCase._pPin );
        string nodes = MaterialGraphTestUtil::makeNode( "N", nodeCase._pType, {}, nodeCase._pValues );
        nodes.append( MaterialGraphTestUtil::makeNode( "D", "Dot", link ) );
        nodes.append( MaterialGraphTestUtil::makeNode( "Out", "Output", "BaseColor=D.Out" ) );
        MaterialGraphCompileResult result;
        SW_EXPECT_TRUE( MaterialGraphTestUtil::compileNodes( nodes, result ) );
        if ( StringUtil::contains( result._hlsl, nodeCase._pLine ) == false )
            SW_EXPECT_EQUAL( string{ nodeCase._pLine }, result._hlsl ); // 틀리면 낸 글 전체를 보인다
    }
}

/**
 * @brief [MaterialGraphCompilerTest] 엔진이 등록한 조각 노드는 모두, 기본값 없는 핀에 상수만 준 노드 하나짜리 그래프로 문제 없이 컴파일되고 출력 핀마다 제 변수 줄을 낸다
 * @details `EverySnippetExpands` 는 식의 `$이름` 만 보고 `EachNodeEmitsItsExpression` 은 표에 적은 종류만 본다 — 기본값의 형식이 핀과 어긋나거나 출력 하나가 빠진 등록은 지나갔다.
 *          영역(표면 · 후처리)은 등록이 고른다. 조각이 아닌 종류 여덟(출력 둘 · 하위 그래프 셋 · 층 · Custom 둘)은 이름 붙은 케이스가 본다 — 그 수가 바뀌면 케이스를 더한다.
 */
SW_TEST_CASE( MaterialGraphCompilerTest, EverySnippetTypeCompilesAlone )
{
    using Util = MaterialGraphTestUtil;
    // 기본값이 없는 핀에 줄 상수 — `MaterialGraphValueType` 차례(Invalid · Float ~ Float4 · Any)
    static constexpr const utf8*         kArrPinValue[] = { "", "1", "1 1", "1 1 1", "1 1 1 1", "1" };
    vector<const MaterialGraphNodeType*> listType;
    MaterialGraphNodeLibrary{}.collectTypes( listType ); // 읽은 팩이 없으니 엔진 등록만이다
    uint32 snippetCount = 0;
    uint32 otherCount   = 0;
    for ( const MaterialGraphNodeType* pType : listType )
    {
        if ( pType->getRole() != MaterialGraphNodeRole::Snippet )
        {
            ++otherCount;
            continue;
        }
        ++snippetCount;
        SW_REQUIRE_TRUE_MSG( pType->getOutputCount() > 0, pType->getName() );
        string values;
        for ( uint32 slot = 0; slot < pType->getInputCount(); ++slot )
        {
            const MaterialGraphInputInfo& input = pType->getInput( slot );
            if ( input._default.empty() == false )
                continue;
            SW_REQUIRE_TRUE_MSG( static_cast<size_t>( input._type ) < SW_COUNT_OF( kArrPinValue ), pType->getName() );
            values.append( values.empty() ? "" : "," ).append( input._name ).append( "=" ).append( kArrPinValue[static_cast<size_t>( input._type )] );
        }
        // 형식이 무엇이든 출력(float3)으로 잇게 Dot 하나를 거친다 — 검사할 노드가 첫 변수(n1)다.
        const string_view firstPin = pType->getOutput( 0 )._name;
        string            link{ "A=N." };
        link.append( firstPin ).append( ",B=N." ).append( firstPin );
        const bool bPostProcess = pType->getDomain() == MaterialGraphNodeDomain::PostProcess;
        string     nodes        = Util::makeNode( "N", pType->getName(), {}, values );
        nodes.append( Util::makeNode( "D", "Dot", link ) );
        nodes.append( bPostProcess ? Util::makeNode( "Out", "PostProcessOutput", "Color=D.Out" ) : Util::makeNode( "Out", "Output", "BaseColor=D.Out" ) );
        MaterialGraphCompileResult result;
        const bool                 bCompiled = Util::compileNodes( nodes, result );
        SW_EXPECT_TRUE_MSG( bCompiled, pType->getName() );
        for ( const MaterialGraphIssue& issue : result._listIssue )
        {
            string text{ pType->getName() };
            text.append( ": " ).append( issue._id ).append( " - " ).append( issue._message );
            SW_EXPECT_EQUAL( string{}, text ); // 어느 종류가 무슨 문제로 졌는지 보인다
        }
        SW_EXPECT_EQUAL( bPostProcess, result._bPostProcess );
        for ( uint32 slot = 0; slot < pType->getOutputCount() && bCompiled; ++slot )
        {
            // 상수 1 만 준 `any` 핀은 float 로 정해진다.
            const MaterialGraphNodeType::OutputInfo& output = pType->getOutput( slot );
            const MaterialGraphValueType   type   = output._type == MaterialGraphValueType::Any ? MaterialGraphValueType::Float : output._type;
            string                         line{ "    const " };
            line.append( MaterialGraphNodeRegistry::getHLSLTypeName( type ) ).append( " n1_" ).append( output._name ).append( " = " );
            SW_EXPECT_TRUE_MSG( StringUtil::contains( result._hlsl, line ), line );
        }
    }
    SW_EXPECT_TRUE( snippetCount > 0 ); // 등록이 통째로 빠지면(정적 초기화 · 링크) 빈 표로 통과하지 않는다 — 지금 99 종이 한 TU 에 있다
    SW_EXPECT_EQUAL( 8u, otherCount );
}

/**
 * @brief [MaterialGraphCompilerTest] 머티리얼 그래프에 놓인 GraphInput 은 값이 없어 문제다. 하위 그래프 안에서는 부르는 노드의 핀 값을 낸다(SubgraphIsInlined)
 * @details 결함: 인자가 없는 GraphInput 이 말없이 빈 출력을 내, 그것을 읽는 출력 칸의 대입이 생성물에서 빠진 채 컴파일이 통과했다(셰이더 컴파일러가 초기화하지 않은 칸으로 뒤늦게 멈춘다).
 */
SW_TEST_CASE( MaterialGraphCompilerTest, GraphInputInMaterialGraphIsReported )
{
    using Util   = MaterialGraphTestUtil;
    string nodes = Util::makeNode( "In", "GraphInput", {}, "Name=Tint,Type=float3" );
    nodes.append( Util::makeNode( "Out", "Output", "BaseColor=In.Out" ) );
    MaterialGraphCompileResult result;
    SW_EXPECT_FALSE( Util::compileNodes( nodes, result ) );
    SW_EXPECT_TRUE( Util::hasIssue( result, "GraphInputOutsideSubgraph", "In" ) );
    SW_EXPECT_TRUE( result._hlsl.empty() );

    // 출력에 닿지 않는 GraphInput 은 다른 쓰이지 않는 노드처럼 펼치지 않는다.
    string unreachedNodes = Util::makeNode( "In", "GraphInput", {}, "Name=Tint,Type=float3" );
    unreachedNodes.append( Util::makeNode( "Out", "Output", {}, "BaseColor=1 1 1" ) );
    MaterialGraphCompileResult unreached;
    SW_EXPECT_TRUE( Util::compileNodes( unreachedNodes, unreached ) );
}

/** @brief [MaterialGraphCompilerTest] 정점 단계 입력을 읽는 그래프만 그 보간 칸을 뼈대 앞에, 채우는 정점 식을 뼈대 뒤에 적는다. 읽지 않는 그래프의 생성물은 그대로다 */
SW_TEST_CASE( MaterialGraphCompilerTest, ObjectPositionOpensVaryingOnlyWhenRead )
{
    constexpr string_view kSwitch = "#define SW_MATERIAL_CUSTOM_VARYINGS\n";
    // 표 차례로 시맨틱을 받는다 — 로컬 노멀은 Custom 본문만 읽어도 열린다.
    string nodes = MaterialGraphTestUtil::makeNode( "P", "ObjectPosition" );
    nodes.append( MaterialGraphTestUtil::makeNode( "C", "Custom", {}, "Inputs=,Output=float3,Body=return context._user._localNormal;" ) );
    nodes.append( MaterialGraphTestUtil::makeNode( "Sum", "Add", "A=P.Out,B=C.Out" ) );
    nodes.append( MaterialGraphTestUtil::makeNode( "Out", "Output", "BaseColor=Sum.Out" ) );
    MaterialGraphCompileResult result;
    SW_EXPECT_TRUE( MaterialGraphTestUtil::compileNodes( nodes, result ) );
    const size_t switchAt   = result._hlsl.find( kSwitch );
    const size_t skeletonAt = result._hlsl.find( "#include \"material/material_graph.hlsli\"" );
    const size_t fillAt     = result._hlsl.find( "MaterialVaryings computeMaterialVaryings( VertexContext context )" );
    SW_EXPECT_TRUE( switchAt != string::npos && skeletonAt != string::npos && switchAt < skeletonAt && skeletonAt < fillAt && fillAt != string::npos );
    SW_EXPECT_TRUE( StringUtil::contains( result._hlsl, "    nointerpolation float3 _objectPosition : TEXCOORD8;\n    float3 _localNormal : TEXCOORD9;\n" ) );
    SW_EXPECT_TRUE( StringUtil::contains( result._hlsl, "    varyings._objectPosition = context._instance._world[3].xyz;\n    varyings._localNormal = context._localNormal;\n" ) );
    SW_EXPECT_FALSE( StringUtil::contains( result._hlsl, "_localPosition" ) );

    string plain = MaterialGraphTestUtil::makeNode( "P", "WorldPosition" );
    plain.append( MaterialGraphTestUtil::makeNode( "Out", "Output", "BaseColor=P.Out" ) );
    MaterialGraphCompileResult plainResult;
    SW_EXPECT_TRUE( MaterialGraphTestUtil::compileNodes( plain, plainResult ) );
    SW_EXPECT_FALSE( StringUtil::contains( plainResult._hlsl, kSwitch ) );
    SW_EXPECT_FALSE( StringUtil::contains( plainResult._hlsl, "MaterialVaryings" ) );

    // 후처리 뼈대에는 정점 단계가 없어 보간 칸을 읽으면 컴파일 전에 거절한다.
    string post = MaterialGraphTestUtil::makeNode( "P", "LocalPosition" );
    post.append( MaterialGraphTestUtil::makeNode( "Out", "PostProcessOutput", "Color=P.Out" ) );
    MaterialGraphCompileResult postResult;
    SW_EXPECT_FALSE( MaterialGraphTestUtil::compileNodes( post, postResult ) );
    SW_EXPECT_TRUE( MaterialGraphTestUtil::hasIssue( postResult, "DomainMismatch", "" ) );
}

/** @brief [MaterialGraphCompilerTest] 파라미터는 머티리얼 칸이 되고, 생성된 글을 머티리얼이 읽으며 float4 가 있는 원소만 16 바이트 배수로 채워진다 */
SW_TEST_CASE( MaterialGraphCompilerTest, ParameterBecomesMaterialField )
{
    string nodes = MaterialGraphTestUtil::makeNode( "Tint", "ColorParameter", {}, "Parameter=_tint,Default=1 0 0 1" );
    nodes.append( MaterialGraphTestUtil::makeNode( "Rough", "ScalarParameter", {}, "Parameter=_rough,Default=0.25" ) );
    nodes.append( MaterialGraphTestUtil::makeNode( "Out", "Output", "BaseColor=Tint.RGB,Roughness=Rough.Out" ) );
    MaterialGraphCompileResult result;
    SW_REQUIRE_TRUE( MaterialGraphTestUtil::compileNodes( nodes, result ) );

    SW_EXPECT_TRUE( StringUtil::contains( result._hlsl, "float4 _tint;" ) );
    SW_EXPECT_TRUE( StringUtil::contains( result._hlsl, "output._roughness = n2_Out;" ) );
    SW_EXPECT_TRUE( StringUtil::contains( result._hlsl, "SW_MATERIAL_PADDING( 0 );" ) ); // float4 하나 + 스칼라 둘(컷오프 · 거칠기) → 채움 둘. 이름은 엔진 define 이 짓는다
    SW_EXPECT_TRUE( StringUtil::contains( result._hlsl, "SW_MATERIAL_PADDING( 1 );" ) );
    SW_EXPECT_FALSE( result._bEmissive );

    const string               text     = MaterialGraphCompileResult::makeMaterialText( result, "test", "game/x/shaders/material_graph/test_00000000.hlsl", MaterialGraphTestUtil::kSource );
    const shared_ptr<Material> material = Material::create();
    SW_REQUIRE_TRUE( material->loadFromDetachedText( text ) );
    const MaterialProperty* pTint = material->findProperty( hashed_string( "_tint" ) );
    SW_REQUIRE_TRUE( pTint != nullptr );
    SW_EXPECT_TRUE( pTint->_type == MaterialPropertyType::Color );
    float32 rough = 0.0f;
    SW_EXPECT_TRUE( MaterialTestAccess::tryGetScalarParameter( *material, hashed_string( "_rough" ), rough ) );
    SW_EXPECT_NEAR( 0.25f, rough, 1e-5f );

    // 스칼라 둘뿐인 원소는 4 바이트 정렬이라 8 바이트 그대로다.
    string scalarNodes = MaterialGraphTestUtil::makeNode( "Rough", "ScalarParameter", {}, "Parameter=_rough,Default=0.25" );
    scalarNodes.append( MaterialGraphTestUtil::makeNode( "Out", "Output", "Roughness=Rough.Out", "BaseColor=1 1 1" ) );
    MaterialGraphCompileResult scalarResult;
    SW_REQUIRE_TRUE( MaterialGraphTestUtil::compileNodes( scalarNodes, scalarResult ) );
    SW_EXPECT_TRUE( StringUtil::contains( scalarResult._hlsl, "float _rough;" ) );
    SW_EXPECT_FALSE( StringUtil::contains( scalarResult._hlsl, "SW_MATERIAL_PADDING" ) );
}

/** @brief [MaterialGraphCompilerTest] PostProcessOutput 그래프는 풀스크린 뼈대 · 후처리 영역 define 으로 나고, 화면 입력 노드는 그 그래프만 받는다 */
SW_TEST_CASE( MaterialGraphCompilerTest, PostProcessGraphUsesTheFullscreenSkeleton )
{
    string nodes = MaterialGraphTestUtil::makeNode( "Scene", "SceneColor" );
    nodes.append( MaterialGraphTestUtil::makeNode( "Tint", "ColorParameter", {}, "Parameter=_tint,Default=1 0.5 0.5 1" ) );
    nodes.append( MaterialGraphTestUtil::makeNode( "Mul", "Multiply", "A=Scene.Out,B=Tint.RGB" ) );
    nodes.append( MaterialGraphTestUtil::makeNode( "Out", "PostProcessOutput", "Color=Mul.Out", "Opacity=0.5" ) );
    MaterialGraphCompileResult result;
    SW_REQUIRE_TRUE( MaterialGraphTestUtil::compileNodes( nodes, result ) );
    SW_EXPECT_TRUE( result._bPostProcess );
    SW_EXPECT_TRUE( StringUtil::contains( result._hlsl, "#include \"post/post_process_material_graph.hlsli\"" ) );
    SW_EXPECT_TRUE( StringUtil::contains( result._hlsl, "#include \"post/post_process_material_graph_main.hlsli\"" ) );
    SW_EXPECT_TRUE( StringUtil::contains( result._hlsl, "PostProcessInput::sampleSceneColor( context._uv )" ) );
    SW_EXPECT_TRUE( StringUtil::contains( result._hlsl, "output._opacity = " ) );
    SW_EXPECT_FALSE( StringUtil::contains( result._hlsl, "#include \"material/material_graph_main.hlsli\"" ) ); // 표면 뼈대를 거치지 않는다
    const string text = MaterialGraphCompileResult::makeMaterialText( result, "test", "x", "y" );
    SW_EXPECT_TRUE( StringUtil::contains( text, "MATERIAL_DOMAIN_POST_PROCESS" ) );
    SW_EXPECT_FALSE( StringUtil::contains( text, "MATERIAL_DOMAIN_SURFACE" ) || StringUtil::contains( text, "FogMode" ) );

    // 화면 입력을 표면 그래프에 쓰면 노드 이름과 함께 거절한다.
    string surface = MaterialGraphTestUtil::makeNode( "Scene", "SceneColor" );
    surface.append( MaterialGraphTestUtil::makeNode( "Out", "Output", "BaseColor=Scene.Out" ) );
    MaterialGraphCompileResult rejected;
    SW_EXPECT_FALSE( MaterialGraphTestUtil::compileNodes( surface, rejected ) );
    SW_EXPECT_TRUE( MaterialGraphTestUtil::hasIssue( rejected, "DomainMismatch", "Scene" ) );
}

/** @brief [MaterialGraphCompilerTest] 후처리 그래프의 Custom 노드 — 손으로 쓴 본문이 후처리 뼈대 뒤(PixelContext 가 선 뒤)에 함수로 서고 그 출력이 화면 색이 된다 */
SW_TEST_CASE( MaterialGraphCompilerTest, PostProcessGraphRunsCustomNode )
{
    string nodes = MaterialGraphTestUtil::makeNode( "Scene", "SceneColor" );
    nodes.append( MaterialGraphTestUtil::makeNode( "Swap", "Custom", "Source=Scene.Out", "Inputs=Source:float3!,Output=float3,Body=return Source.bgr;" ) );
    nodes.append( MaterialGraphTestUtil::makeNode( "Out", "PostProcessOutput", "Color=Swap.Out" ) );
    MaterialGraphCompileResult result;
    SW_REQUIRE_TRUE( MaterialGraphTestUtil::compileNodes( nodes, result ) );
    SW_EXPECT_TRUE( result._bPostProcess );

    const size_t skeleton = result._hlsl.find( "#include \"post/post_process_material_graph.hlsli\"" );
    const size_t function = result._hlsl.find( "( PixelContext context, float3 Source )" );
    SW_REQUIRE_TRUE( skeleton != string::npos && function != string::npos );
    SW_EXPECT_TRUE( skeleton < function );
    SW_EXPECT_TRUE( StringUtil::contains( result._hlsl, "return Source.bgr;" ) );
    SW_EXPECT_TRUE( StringUtil::contains( result._hlsl, "output._color = " ) );
}

/**
 * @brief [MaterialGraphCompilerTest] 후처리 그래프 · 화면 입력은 종류 등록의 영역(`MaterialGraphNodeDomain`)이 정한다 — 종류 이름 · 메뉴 묶음 글은 보지 않는다
 * @details 음성 대조: 이름(`PostProcessOutput`)과 묶음("Post Process") 글로 가르던 판에서는 아래 셋이 모두 반대로 나왔다.
 */
SW_TEST_CASE( MaterialGraphCompilerTest, DomainComesFromTheTypeRegistration )
{
    // 지역 객체라 이 케이스 동안만 등록표에 오른다(소멸자가 내린다).
    const MaterialGraphNodeType menuOnly{ "TestMenuPostProcess", "Post Process", "", "Out:float3=float3( 1.0f, 1.0f, 1.0f )", "", "", MaterialGraphNodeRole::Snippet };
    const MaterialGraphNodeType screenInput{ "TestScreenInput", "Testbed", "", "Out:float3=float3( 1.0f, 0.0f, 0.0f )", "", "", MaterialGraphNodeRole::Snippet, "", "", MaterialGraphNodeDomain::PostProcess };
    const MaterialGraphNodeType screenOutput{ "TestScreenOutput", "Output", "Color:float3!|Opacity:float=1", "", "", "", MaterialGraphNodeRole::Output, "", "", MaterialGraphNodeDomain::PostProcess };
    SW_REQUIRE_TRUE( menuOnly.findProblem() == nullptr && screenInput.findProblem() == nullptr && screenOutput.findProblem() == nullptr );

    string menuNodes = MaterialGraphTestUtil::makeNode( "Menu", "TestMenuPostProcess" );
    menuNodes.append( MaterialGraphTestUtil::makeNode( "Out", "Output", "BaseColor=Menu.Out" ) );
    MaterialGraphCompileResult menuResult;
    SW_EXPECT_TRUE( MaterialGraphTestUtil::compileNodes( menuNodes, menuResult ) ); // 묶음 글은 메뉴만 정한다

    string inputNodes = MaterialGraphTestUtil::makeNode( "Screen", "TestScreenInput" );
    inputNodes.append( MaterialGraphTestUtil::makeNode( "Out", "Output", "BaseColor=Screen.Out" ) );
    MaterialGraphCompileResult inputResult;
    SW_EXPECT_FALSE( MaterialGraphTestUtil::compileNodes( inputNodes, inputResult ) );
    SW_EXPECT_TRUE( MaterialGraphTestUtil::hasIssue( inputResult, "DomainMismatch", "Screen" ) );

    string outputNodes = MaterialGraphTestUtil::makeNode( "Screen", "TestScreenInput" );
    outputNodes.append( MaterialGraphTestUtil::makeNode( "Out", "TestScreenOutput", "Color=Screen.Out" ) );
    MaterialGraphCompileResult outputResult;
    SW_EXPECT_TRUE( MaterialGraphTestUtil::compileNodes( outputNodes, outputResult ) );
    SW_EXPECT_TRUE( outputResult._bPostProcess );
}

/** @brief [MaterialGraphCompilerTest] 자체 발광을 써도 디퍼드로 그린다 — G버퍼 패스가 장면 색에 발광을 적는다(G버퍼 명세 판 3) */
SW_TEST_CASE( MaterialGraphCompilerTest, EmissiveStaysDeferred )
{
    const string               nodes = MaterialGraphTestUtil::makeNode( "Out", "Output", {}, "BaseColor=1 1 1,Emissive=2 0 0" );
    MaterialGraphCompileResult result;
    SW_REQUIRE_TRUE( MaterialGraphTestUtil::compileNodes( nodes, result ) );
    SW_EXPECT_TRUE( result._bEmissive );
    SW_EXPECT_TRUE( StringUtil::contains( result._hlsl, "#define SW_MATERIAL_GRAPH_EMISSIVE" ) );
    const string text = MaterialGraphCompileResult::makeMaterialText( result, "test", "x", "y" );
    SW_EXPECT_TRUE( StringUtil::contains( text, "surfaceModel=\"Emissive\"" ) );
    SW_EXPECT_FALSE( StringUtil::contains( text, "MATERIAL_FORWARD_ONLY" ) );
}

/** @brief [MaterialGraphCompilerTest] 셰이딩 모델 Hair 는 머리카락 조명 스위치 · 칸 셋 · 표면 모델 Hair(포워드 전용은 모델이 낸다)를 낸다. 기본(DefaultLit)은 표면 모델 Lit 이다 */
SW_TEST_CASE( MaterialGraphCompilerTest, HairShadingModelIsForwardOnlyWithHairProperties )
{
    MaterialGraphCompileResult hair;
    SW_REQUIRE_TRUE( MaterialGraphTestUtil::compileNodes( MaterialGraphTestUtil::makeNode( "Out", "Output", {}, "BaseColor=0.3 0.2 0.1,ShadingModel=Hair" ), hair ) );
    SW_EXPECT_TRUE( hair._shadingModel == ShadingModelID::Hair );
    SW_EXPECT_TRUE( StringUtil::contains( hair._hlsl, "#define SW_MATERIAL_GRAPH_HAIR" ) );
    SW_EXPECT_TRUE( StringUtil::contains( hair._hlsl, "_hairShift" ) && StringUtil::contains( hair._hlsl, "_hairScatter" ) && StringUtil::contains( hair._hlsl, "_hairStrandAxis" ) );
    const string hairText = MaterialGraphCompileResult::makeMaterialText( hair, "test", "x", "y" );
    SW_EXPECT_TRUE( StringUtil::contains( hairText, "surfaceModel=\"Hair\"" ) );
    SW_EXPECT_FALSE( StringUtil::contains( hairText, "MATERIAL_FORWARD_ONLY" ) ); // 포워드 전용 모델에 직접 적으면 읽기 오류다(Material.ForwardOnlyBelongsToSurfaceModel)

    MaterialGraphCompileResult lit;
    SW_REQUIRE_TRUE( MaterialGraphTestUtil::compileNodes( MaterialGraphTestUtil::makeNode( "Out", "Output", {}, "BaseColor=0.3 0.2 0.1" ), lit ) );
    SW_EXPECT_TRUE( lit._shadingModel == ShadingModelID::DefaultLit );
    SW_EXPECT_FALSE( StringUtil::contains( lit._hlsl, "SW_MATERIAL_GRAPH_HAIR" ) || StringUtil::contains( lit._hlsl, "_hairShift" ) );
    SW_EXPECT_TRUE( StringUtil::contains( MaterialGraphCompileResult::makeMaterialText( lit, "test", "x", "y" ), "surfaceModel=\"Lit\"" ) );

    // 모르는 이름과 코트판(픽셀마다 ClearCoat 핀이 고른다)은 고를 수 없다.
    for ( const utf8* const pModel : { "Toon", "SubsurfaceCoat", "None" } )
    {
        string values{ "BaseColor=1 1 1,ShadingModel=" };
        values.append( pModel );
        MaterialGraphCompileResult unknown;
        SW_EXPECT_FALSE( MaterialGraphTestUtil::compileNodes( MaterialGraphTestUtil::makeNode( "Out", "Output", {}, values ), unknown ) );
        SW_REQUIRE_TRUE( unknown._listIssue.size() == 1 );
        SW_EXPECT_EQUAL( string( "BadValue" ), unknown._listIssue[0]._id );
    }
}

/**
 * @brief [MaterialGraphCompilerTest] 겹 셰이딩 모델은 lighting.hlsli 앞에 겹 BRDF · 엽 define 과 G버퍼 번호(ShadingModelID 값)를 적고, 그 모델이 읽는 덧붙임 핀을 모두 칸에 적는다.
 *        표면 모델은 셰이딩 훅이 번호를 고르는 Lit 이고, 발광을 이어도 뼈대의 발광 스위치를 쓰지 않는다
 */
SW_TEST_CASE( MaterialGraphCompilerTest, LayeredShadingModelEmitsLobesAndGBufferIDs )
{
    struct ModelCase
    {
        const utf8*    _pModel;
        ShadingModelID _id;
        ShadingModelID _coatID;
        const utf8*    _pLobe; ///< 그 모델만 켜는 엽 define 하나(없으면 빈 글)
    };
    static constexpr ModelCase kArrCase[] = {
        {     "Subsurface",      ShadingModelID::Subsurface,      ShadingModelID::SubsurfaceCoat,   "MATERIAL_LOBE_SUBSURFACE"},
        {          "Cloth",           ShadingModelID::Cloth,           ShadingModelID::ClothCoat,        "MATERIAL_LOBE_SHEEN"},
        {      "ClearCoat",       ShadingModelID::ClearCoat,           ShadingModelID::ClearCoat,                           ""},
        {            "Eye",             ShadingModelID::Eye,                 ShadingModelID::Eye,         "MATERIAL_LOBE_IRIS"},
        {"ThinTranslucent", ShadingModelID::ThinTranslucent, ShadingModelID::ThinTranslucentCoat, "MATERIAL_LOBE_TRANSMISSION"},
        {    "Anisotropic",     ShadingModelID::Anisotropic,         ShadingModelID::Anisotropic,   "MATERIAL_LOBE_ANISOTROPY"},
    };
    for ( const ModelCase& modelCase : kArrCase )
    {
        string values{ "BaseColor=0.5 0.5 0.5,Emissive=1 0 0,ClearCoat=1,ShadingModel=" };
        values.append( modelCase._pModel );
        MaterialGraphCompileResult result;
        SW_REQUIRE_TRUE( MaterialGraphTestUtil::compileNodes( MaterialGraphTestUtil::makeNode( "Out", "Output", {}, values ), result ) );
        SW_EXPECT_TRUE( result._shadingModel == modelCase._id );
        StringBuilder<constant::buffer::kMax128> ids;
        ids.appendFormat( "#define SW_MATERIAL_GRAPH_SHADING_MODEL %#\n#define SW_MATERIAL_GRAPH_COAT_SHADING_MODEL %#\n#include \"lighting/lighting.hlsli\"", static_cast<uint32>( modelCase._id ),
                          static_cast<uint32>( modelCase._coatID ) );
        SW_EXPECT_TRUE( StringUtil::contains( result._hlsl, ids.view() ) );
        // 겹 BRDF 스위치는 lighting.hlsli 보다 앞이어야 lighting.hlsli 가 shading_model.hlsli 를 고른다.
        const size_t layered = result._hlsl.find( "#define SW_SHADING_MODEL_LAYERED\n#define MATERIAL_LOBE_COAT\n" );
        SW_EXPECT_TRUE( layered != string::npos && layered < result._hlsl.find( "#include \"lighting/lighting.hlsli\"" ) );
        if ( string_view( modelCase._pLobe ).empty() == false )
            SW_EXPECT_TRUE( StringUtil::contains( result._hlsl, string( "#define " ).append( modelCase._pLobe ).append( "\n" ) ) );
        SW_EXPECT_TRUE( StringUtil::contains( result._hlsl, "output._clearCoat = 1.0f;" ) );
        SW_EXPECT_TRUE( StringUtil::contains( result._hlsl, "output._specular = 0.5f;" ) );
        SW_EXPECT_TRUE( StringUtil::contains( result._hlsl, "output._tangent = SW_MATERIAL_GRAPH_TANGENT( context ).xyz;" ) ); // 겹 모델은 덧붙임 칸을 모두 채운다
        SW_EXPECT_FALSE( StringUtil::contains( result._hlsl, "SW_MATERIAL_GRAPH_EMISSIVE" ) );
        const string text = MaterialGraphCompileResult::makeMaterialText( result, "test", "x", "y" );
        SW_EXPECT_TRUE( StringUtil::contains( text, "surfaceModel=\"Lit\"" ) );
    }
}

/** @brief [MaterialGraphCompilerTest] 고른 셰이딩 모델이 읽지 않는 덧붙임 핀을 잇거나 값을 적으면 문제다. 기본 모델은 덧붙임 칸을 적지 않아 생성물이 그대로다 */
SW_TEST_CASE( MaterialGraphCompilerTest, PinUnreadByShadingModelIsReported )
{
    MaterialGraphCompileResult coatOnDefault;
    SW_EXPECT_FALSE( MaterialGraphTestUtil::compileNodes( MaterialGraphTestUtil::makeNode( "Out", "Output", {}, "BaseColor=1 1 1,ClearCoat=1" ), coatOnDefault ) );
    SW_EXPECT_TRUE( MaterialGraphTestUtil::hasIssue( coatOnDefault, "UnusedPin", "Out" ) );

    MaterialGraphCompileResult sheenOnSkin;
    SW_EXPECT_FALSE( MaterialGraphTestUtil::compileNodes( MaterialGraphTestUtil::makeNode( "Out", "Output", {}, "BaseColor=1 1 1,SheenColor=1 1 1,ShadingModel=Subsurface" ), sheenOnSkin ) );
    SW_EXPECT_TRUE( MaterialGraphTestUtil::hasIssue( sheenOnSkin, "UnusedPin", "Out" ) );

    MaterialGraphCompileResult plain;
    SW_REQUIRE_TRUE( MaterialGraphTestUtil::compileNodes( MaterialGraphTestUtil::makeNode( "Out", "Output", {}, "BaseColor=1 1 1" ), plain ) );
    SW_EXPECT_FALSE( StringUtil::contains( plain._hlsl, "output._specular" ) || StringUtil::contains( plain._hlsl, "output._ambientOcclusion" ) );
    SW_EXPECT_FALSE( StringUtil::contains( plain._hlsl, "SW_SHADING_MODEL_LAYERED" ) || StringUtil::contains( plain._hlsl, "SW_MATERIAL_GRAPH_OCCLUSION" ) );
}

/** @brief [MaterialGraphCompilerTest] AmbientOcclusion 핀은 이었을 때만 칸과 가림 스위치를 낸다. Unlit 은 조명 없는 스위치와 표면 모델 Unlit 이다 */
SW_TEST_CASE( MaterialGraphCompilerTest, OcclusionPinAndUnlitModel )
{
    string nodes = MaterialGraphTestUtil::makeNode( "AO", "Constant", {}, "Value=0.25" );
    nodes.append( MaterialGraphTestUtil::makeNode( "Out", "Output", "AmbientOcclusion=AO.Out", "BaseColor=1 1 1" ) );
    MaterialGraphCompileResult occluded;
    SW_REQUIRE_TRUE( MaterialGraphTestUtil::compileNodes( nodes, occluded ) );
    SW_EXPECT_TRUE( StringUtil::contains( occluded._hlsl, "#define SW_MATERIAL_GRAPH_OCCLUSION\n" ) );
    SW_EXPECT_TRUE( StringUtil::contains( occluded._hlsl, "output._ambientOcclusion = n1_Out;" ) );

    MaterialGraphCompileResult unlit;
    SW_REQUIRE_TRUE( MaterialGraphTestUtil::compileNodes( MaterialGraphTestUtil::makeNode( "Out", "Output", {}, "BaseColor=1 1 1,Emissive=2 2 2,ShadingModel=Unlit" ), unlit ) );
    SW_EXPECT_TRUE( unlit._shadingModel == ShadingModelID::Unlit );
    SW_EXPECT_TRUE( StringUtil::contains( unlit._hlsl, "#define SW_MATERIAL_GRAPH_UNLIT\n" ) );
    SW_EXPECT_FALSE( StringUtil::contains( unlit._hlsl, "SW_MATERIAL_GRAPH_EMISSIVE" ) );
    SW_EXPECT_TRUE( StringUtil::contains( MaterialGraphCompileResult::makeMaterialText( unlit, "test", "x", "y" ), "surfaceModel=\"Unlit\"" ) );

    MaterialGraphCompileResult unlitAO;
    SW_EXPECT_FALSE( MaterialGraphTestUtil::compileNodes( MaterialGraphTestUtil::makeNode( "Out", "Output", {}, "BaseColor=1 1 1,AmbientOcclusion=0.5,ShadingModel=Unlit" ), unlitAO ) );
    SW_EXPECT_TRUE( MaterialGraphTestUtil::hasIssue( unlitAO, "UnusedPin", "Out" ) );
}

/** @brief [MaterialGraphCompilerTest] 순환은 그 길의 노드 이름과 함께 오류다 */
SW_TEST_CASE( MaterialGraphCompilerTest, CycleIsReportedWithNames )
{
    string nodes = MaterialGraphTestUtil::makeNode( "A", "Saturate", "In=B.Out" );
    nodes.append( MaterialGraphTestUtil::makeNode( "B", "Saturate", "In=A.Out" ) );
    nodes.append( MaterialGraphTestUtil::makeNode( "Out", "Output", "BaseColor=A.Out" ) );
    MaterialGraphCompileResult result;
    SW_EXPECT_FALSE( MaterialGraphTestUtil::compileNodes( nodes, result ) );
    SW_REQUIRE_TRUE( result._listIssue.size() == 1 );
    SW_EXPECT_EQUAL( string( "Cycle" ), result._listIssue[0]._id );
    SW_EXPECT_TRUE( StringUtil::contains( result._listIssue[0]._message, "A -> B -> A" ) );
}

/** @brief [MaterialGraphCompilerTest] 끊긴 필수 핀은 노드 이름과 핀 이름으로 오류고, 값을 적으면 풀린다 */
SW_TEST_CASE( MaterialGraphCompilerTest, MissingRequiredPinIsReported )
{
    MaterialGraphCompileResult missing;
    string                     nodes = MaterialGraphTestUtil::makeNode( "Mul", "Multiply", {}, "A=2" );
    nodes.append( MaterialGraphTestUtil::makeNode( "Out", "Output", "BaseColor=Mul.Out" ) );
    SW_EXPECT_FALSE( MaterialGraphTestUtil::compileNodes( nodes, missing ) );
    SW_EXPECT_TRUE( MaterialGraphTestUtil::hasIssue( missing, "MissingPin", "Mul" ) );

    MaterialGraphCompileResult filled;
    string                     filledNodes = MaterialGraphTestUtil::makeNode( "Mul", "Multiply", {}, "A=2,B=3" );
    filledNodes.append( MaterialGraphTestUtil::makeNode( "Out", "Output", "BaseColor=Mul.Out" ) );
    SW_EXPECT_TRUE( MaterialGraphTestUtil::compileNodes( filledNodes, filled ) ); // float 는 float3 으로 넓어진다
}

/** @brief [MaterialGraphCompilerTest] 벡터 크기가 맞지 않으면 노드 이름과 함께 오류다(float 만 넓어진다) */
SW_TEST_CASE( MaterialGraphCompilerTest, TypeMismatchIsReported )
{
    string wrongPin = MaterialGraphTestUtil::makeNode( "Vec", "Constant4" );
    wrongPin.append( MaterialGraphTestUtil::makeNode( "Out", "Output", "BaseColor=Vec.Out" ) );
    MaterialGraphCompileResult wrongPinResult;
    SW_EXPECT_FALSE( MaterialGraphTestUtil::compileNodes( wrongPin, wrongPinResult ) );
    SW_EXPECT_TRUE( MaterialGraphTestUtil::hasIssue( wrongPinResult, "TypeMismatch", "Out" ) );

    string wrongAny = MaterialGraphTestUtil::makeNode( "Two", "Constant2" );
    wrongAny.append( MaterialGraphTestUtil::makeNode( "Three", "Constant3" ) );
    wrongAny.append( MaterialGraphTestUtil::makeNode( "Add", "Add", "A=Two.Out,B=Three.Out" ) );
    wrongAny.append( MaterialGraphTestUtil::makeNode( "Out", "Output", "BaseColor=Add.Out" ) );
    MaterialGraphCompileResult wrongAnyResult;
    SW_EXPECT_FALSE( MaterialGraphTestUtil::compileNodes( wrongAny, wrongAnyResult ) );
    SW_EXPECT_TRUE( MaterialGraphTestUtil::hasIssue( wrongAnyResult, "TypeMismatch", "Add" ) );
}

/** @brief [MaterialGraphCompilerTest] 없는 노드 · 모르는 종류 · 출력 노드 없음 · 같은 칸의 다른 형식은 오류다 */
SW_TEST_CASE( MaterialGraphCompilerTest, BrokenReferencesAreReported )
{
    MaterialGraphCompileResult missingNode;
    SW_EXPECT_FALSE( MaterialGraphTestUtil::compileNodes( MaterialGraphTestUtil::makeNode( "Out", "Output", "BaseColor=Ghost.Out" ), missingNode ) );
    SW_EXPECT_TRUE( MaterialGraphTestUtil::hasIssue( missingNode, "MissingNode", "Out" ) );

    MaterialGraphCompileResult unknownType;
    SW_EXPECT_FALSE( MaterialGraphTestUtil::compileNodes( MaterialGraphTestUtil::makeNode( "X", "NoSuchType" ), unknownType ) );
    SW_EXPECT_TRUE( MaterialGraphTestUtil::hasIssue( unknownType, "UnknownType", "X" ) );

    MaterialGraphCompileResult noOutput;
    SW_EXPECT_FALSE( MaterialGraphTestUtil::compileNodes( MaterialGraphTestUtil::makeNode( "C", "Constant" ), noOutput ) );
    SW_EXPECT_TRUE( MaterialGraphTestUtil::hasIssue( noOutput, "NoOutput", "(graph)" ) );

    string conflict = MaterialGraphTestUtil::makeNode( "P1", "ScalarParameter", {}, "Parameter=_same" );
    conflict.append( MaterialGraphTestUtil::makeNode( "P2", "ColorParameter", {}, "Parameter=_same" ) );
    conflict.append( MaterialGraphTestUtil::makeNode( "Out", "Output", "BaseColor=P2.RGB,Roughness=P1.Out" ) );
    MaterialGraphCompileResult conflictResult;
    SW_EXPECT_FALSE( MaterialGraphTestUtil::compileNodes( conflict, conflictResult ) );
    SW_EXPECT_TRUE( MaterialGraphTestUtil::hasIssue( conflictResult, "ParameterConflict", "P1" ) || MaterialGraphTestUtil::hasIssue( conflictResult, "ParameterConflict", "P2" ) );
}

/** @brief [MaterialGraphCompilerTest] 하위 그래프는 펼쳐 넣고, 안의 문제는 `바깥/안` 이름이며, 스스로를 부르면 오류다 */
SW_TEST_CASE( MaterialGraphCompilerTest, SubgraphIsInlined )
{
    const test::ScopedScratchDomain domain;
    const string                    subgraphID = test::ScopedScratchDomain::makeID( "sub.materialgraph.xml" ).str();
    string                          subNodes   = MaterialGraphTestUtil::makeNode( "In", "GraphInput", {}, "Name=Scale,Type=float" );
    subNodes.append( MaterialGraphTestUtil::makeNode( "Twice", "Multiply", "A=In.Out", "B=2" ) );
    subNodes.append( MaterialGraphTestUtil::makeNode( "Result", "GraphOutput", "Value=Twice.Out", "Name=Doubled" ) );
    SW_REQUIRE_TRUE( FileUtil::writeFile( domain.makeDiskPath( "sub.materialgraph.xml" ), MaterialGraphTestUtil::wrapGraph( subNodes ) ).has_value() );

    MaterialGraphDef graph;
    string           nodes = MaterialGraphTestUtil::makeNode( "Two", "Constant", {}, "Value=2" );
    nodes.append( MaterialGraphTestUtil::makeNode( "Sub", "Subgraph", "Scale=Two.Out" ) );
    nodes.append( MaterialGraphTestUtil::makeNode( "Out", "Output", "BaseColor=Sub.Doubled" ) );
    SW_REQUIRE_TRUE( graph.loadFromDetachedText( MaterialGraphTestUtil::wrapGraph( nodes ), MaterialGraphTestUtil::kSource ) );
    graph._listNode[1]._subgraph = subgraphID;

    const MaterialGraphNodeLibrary types;
    MaterialGraphCompileResult     result;
    SW_EXPECT_TRUE( MaterialGraphCompileResult::compile( graph, types, MaterialGraphTestUtil::kSource, result ) );
    SW_EXPECT_TRUE( StringUtil::contains( result._hlsl, "// Sub/Twice (Multiply)" ) );

    vector<MaterialGraphPinInfo> listInput;
    vector<MaterialGraphPinInfo> listOutput;
    SW_REQUIRE_TRUE( MaterialGraphCompileResult::collectNodePins( graph._listNode[1], types, listInput, listOutput ) );
    SW_REQUIRE_TRUE( listInput.size() == 1 && listOutput.size() == 1 );
    SW_EXPECT_EQUAL( string( "Scale" ), listInput[0]._name );
    SW_EXPECT_EQUAL( string( "Doubled" ), listOutput[0]._name );

    // 스스로를 펼치는 하위 그래프 — 바깥 노드가 거는 `Scale` 핀은 있어야 순환이 먼저 보인다(없으면 핀 이름 검사 `UnknownPin` 이 앞선다).
    string selfNodes = MaterialGraphTestUtil::makeNode( "In", "GraphInput", {}, "Name=Scale,Type=float" );
    selfNodes.append( MaterialGraphTestUtil::makeNode( "Self", "Subgraph" ) );
    selfNodes.append( MaterialGraphTestUtil::makeNode( "Result", "GraphOutput", "Value=Self.Doubled", "Name=Doubled" ) );
    MaterialGraphDef selfGraph;
    SW_REQUIRE_TRUE( selfGraph.loadFromDetachedText( MaterialGraphTestUtil::wrapGraph( selfNodes ), "self" ) );
    selfGraph._listNode[1]._subgraph = subgraphID; // `Self` (앞에 `In` 이 있다)
    SW_REQUIRE_TRUE( FileUtil::writeFile( domain.makeDiskPath( "sub.materialgraph.xml" ), selfGraph.saveToString() ).has_value() );
    MaterialGraphCompileResult cycleResult;
    SW_EXPECT_FALSE( MaterialGraphCompileResult::compile( graph, types, MaterialGraphTestUtil::kSource, cycleResult ) );
    SW_EXPECT_TRUE( MaterialGraphTestUtil::hasIssue( cycleResult, "SubgraphCycle", "Sub/Self" ) );
}

/**
 * @brief [MaterialGraphCompilerTest] 하위 그래프 노드의 링크 · 값 이름은 하위 그래프의 GraphInput 핀과 대조한다
 * @details 변이: 하위 그래프 노드를 이름 검사에서 빼기만 하면 틀린 핀 이름(`Scael`)에 건 링크 · 값이 말없이 빠지고 컴파일이 성공한다.
 */
SW_TEST_CASE( MaterialGraphCompilerTest, SubgraphPinNamesAreChecked )
{
    const test::ScopedScratchDomain domain;
    const string                    subgraphID = test::ScopedScratchDomain::makeID( "pins.materialgraph.xml" ).str();
    string                          subNodes   = MaterialGraphTestUtil::makeNode( "In", "GraphInput", {}, "Name=Scale,Type=float" );
    subNodes.append( MaterialGraphTestUtil::makeNode( "Result", "GraphOutput", "Value=In.Out", "Name=Same" ) );
    SW_REQUIRE_TRUE( FileUtil::writeFile( domain.makeDiskPath( "pins.materialgraph.xml" ), MaterialGraphTestUtil::wrapGraph( subNodes ) ).has_value() );

    string nodes = MaterialGraphTestUtil::makeNode( "Two", "Constant", {}, "Value=2" );
    nodes.append( MaterialGraphTestUtil::makeNode( "Sub", "Subgraph", "Scale=Two.Out,Scael=Two.Out", "Scal=3" ) );
    nodes.append( MaterialGraphTestUtil::makeNode( "Out", "Output", "BaseColor=Sub.Same" ) );
    MaterialGraphDef graph;
    SW_REQUIRE_TRUE( graph.loadFromDetachedText( MaterialGraphTestUtil::wrapGraph( nodes ), MaterialGraphTestUtil::kSource ) );
    graph._listNode[1]._subgraph = subgraphID;

    MaterialGraphCompileResult result;
    SW_EXPECT_FALSE( MaterialGraphCompileResult::compile( graph, MaterialGraphNodeLibrary{}, MaterialGraphTestUtil::kSource, result ) );
    SW_EXPECT_TRUE( MaterialGraphTestUtil::hasIssue( result, "UnknownPin", "Sub" ) );
    SW_EXPECT_TRUE( MaterialGraphTestUtil::hasIssue( result, "UnknownValue", "Sub" ) );
}

/** @brief [MaterialGraphCompilerTest] 그래프 변형은 `_base` 와 열쇠로 부모 노드의 값만 바꾼다 */
SW_TEST_CASE( MaterialGraphCompilerTest, BaseGraphIsInherited )
{
    const test::ScopedScratchDomain domain;
    string                          parentNodes = MaterialGraphTestUtil::makeNode( "Tint", "ColorParameter", {}, "Parameter=_tint,Default=1 1 1 1" );
    parentNodes.append( MaterialGraphTestUtil::makeNode( "Out", "Output", "BaseColor=Tint.RGB" ) );
    SW_REQUIRE_TRUE( FileUtil::writeFile( domain.makeDiskPath( "parent.materialgraph.xml" ), MaterialGraphTestUtil::wrapGraph( parentNodes ) ).has_value() );

    string child{ "<MaterialGraphDef _base=\"" };
    child.append( test::ScopedScratchDomain::makeID( "parent.materialgraph.xml" ).str() );
    child.append( "\"><_listNode><MaterialGraphNodeDef _name=\"Tint\"><_listValue><MaterialGraphValue _name=\"Default\" _value=\"0 1 0 1\" /></_listValue></MaterialGraphNodeDef></_listNode></MaterialGraphDef>" );
    MaterialGraphDef graph;
    SW_REQUIRE_TRUE( graph.loadFromDetachedText( child, "child" ) );
    MaterialGraphCompileResult result;
    SW_REQUIRE_TRUE( MaterialGraphCompileResult::compile( graph, MaterialGraphNodeLibrary{}, "child", result ) );
    bool bFound = false;
    for ( const MaterialGraphCompileResult::Field& field : result._listProperty )
    {
        if ( field._name != "_tint" )
            continue;
        bFound = true;
        SW_EXPECT_EQUAL( string( "0 1 0 1" ), field._defaultValue );
    }
    SW_EXPECT_TRUE( bFound );
}

/** @brief [MaterialGraphCompilerTest] 생성물 자리는 그래프 경로에서 정해지고, materials 폴더 밖 그래프는 오류다 */
SW_TEST_CASE( MaterialGraphCompilerTest, GeneratedPathsFollowGraphPath )
{
    MaterialGraphCooker paths;
    SW_REQUIRE_TRUE( MaterialGraphCooker::tryMakeGeneratedPaths( "game/x/materials/a/b.materialgraph.xml", paths ) );
    SW_EXPECT_EQUAL( string( "game/x/shaders/material_graph" ), paths._shadersFolder );
    SW_EXPECT_EQUAL( string( "a_b" ), paths._stem );
    SW_EXPECT_EQUAL( string( "game/x/materials/a/b.gen.material" ), paths._materialPath );
    SW_EXPECT_LOG( "MaterialGraph.PathNotInMaterials" );
    SW_EXPECT_FALSE( MaterialGraphCooker::tryMakeGeneratedPaths( "game/x/maps/b.materialgraph.xml", paths ) );
}

/**
 * @brief [MaterialGraphCompilerTest] 줄기가 겹치는 두 그래프(`a/b` 와 `a_b`)는 한 갱신에서 뒤의 것이 거절된다. 같은 그래프를 다시 잡는 것은 된다
 * @details 변이: 겹침을 보지 않으면 두 그래프가 같은 `a_b_<해시>.hlsl` 자리를 써서 쓸 때마다 서로의 셰이더를 옛 것으로 지운다.
 */
SW_TEST_CASE( MaterialGraphCompilerTest, OverlappingStemsAreRejected )
{
    SW_EXPECT_LOG( "MaterialGraph.GeneratedStemCollision" );
    MaterialGraphCooker nested;
    MaterialGraphCooker flat;
    SW_REQUIRE_TRUE( MaterialGraphCooker::tryMakeGeneratedPaths( "game/x/materials/a/b.materialgraph.xml", nested ) );
    SW_REQUIRE_TRUE( MaterialGraphCooker::tryMakeGeneratedPaths( "game/x/materials/a_b.materialgraph.xml", flat ) );
    unordered_map<string, string> mapStemOwner;
    SW_EXPECT_TRUE( MaterialGraphCookerTestAccess::claimStem( mapStemOwner, nested, "game/x/materials/a/b.materialgraph.xml" ) );
    SW_EXPECT_TRUE( MaterialGraphCookerTestAccess::claimStem( mapStemOwner, nested, "game/x/materials/a/b.materialgraph.xml" ) );
    SW_EXPECT_FALSE( MaterialGraphCookerTestAccess::claimStem( mapStemOwner, flat, "game/x/materials/a_b.materialgraph.xml" ) );
}

/** @brief [MaterialGraphCompilerTest] 미리보기 자리는 그래프마다 다르다 — scratch 폴더 하나를 같이 써서, 줄기가 같으면 한쪽 미리보기가 다른 쪽 셰이더를 지운다 */
SW_TEST_CASE( MaterialGraphCompilerTest, PreviewStemsDifferPerGraph )
{
    MaterialGraphCooker first;
    MaterialGraphCooker second;
    MaterialGraphCooker flat;
    SW_REQUIRE_TRUE( MaterialGraphCooker::tryMakeGeneratedPaths( "game/x/materials/a/b.materialgraph.xml", first ) );
    SW_REQUIRE_TRUE( MaterialGraphCooker::tryMakeGeneratedPaths( "game/y/materials/a/b.materialgraph.xml", second ) );
    SW_REQUIRE_TRUE( MaterialGraphCooker::tryMakeGeneratedPaths( "game/x/materials/a_b.materialgraph.xml", flat ) );
    const MaterialGraphCooker firstPreview  = MaterialGraphCooker::makePreviewPaths( first );
    const MaterialGraphCooker secondPreview = MaterialGraphCooker::makePreviewPaths( second );
    const MaterialGraphCooker flatPreview   = MaterialGraphCooker::makePreviewPaths( flat );
    SW_EXPECT_EQUAL( firstPreview._shadersFolder, secondPreview._shadersFolder );
    SW_EXPECT_NOT_EQUAL( firstPreview._stem, secondPreview._stem );
    SW_EXPECT_NOT_EQUAL( firstPreview._stem, flatPreview._stem );
    SW_EXPECT_NOT_EQUAL( firstPreview._materialPath, secondPreview._materialPath );
    SW_EXPECT_EQUAL( firstPreview._stem, MaterialGraphCooker::makePreviewPaths( first )._stem ); // 같은 그래프는 같은 자리(다시 쓸 때 옛 셰이더를 지운다)
}

/** @brief [MaterialGraphCompilerTest] 저장소의 생성물은 그래프와 같다 — 다르면 `App --refresh-material-graphs` 로 다시 쓴다(그래프를 손으로 고치고 생성하지 않은 것이다) */
SW_TEST_CASE( MaterialGraphCompilerTest, SampleGeneratedAssetsAreCurrent )
{
    // 하위 그래프 견본(rim_glow), 층 견본(layered_stone), 손으로 쓴 HLSL 견본(custom_nodes — 팩 노드 종류를 쓴다)
    MaterialGraphNodeLibrary packTypes;
    SW_REQUIRE_TRUE( MaterialGraphNodeLibraryTestAccess::loadFile( packTypes, MaterialGraphTestUtil::kSamplePackTypes ) );
    for ( const utf8* const pGraphID : { "dev/engine/materials/material_graph/rim_glow.materialgraph.xml", "dev/engine/materials/material_graph/layered_stone.materialgraph.xml", MaterialGraphTestUtil::kCustomSample } )
    {
        MaterialGraphDef graph;
        SW_REQUIRE_TRUE( graph.loadFromAsset( AssetID{ pGraphID } ) );
        MaterialGraphCompileResult result;
        SW_REQUIRE_TRUE( MaterialGraphCompileResult::compile( graph, packTypes, pGraphID, result ) );
        MaterialGraphCooker paths;
        SW_REQUIRE_TRUE( MaterialGraphCooker::tryMakeGeneratedPaths( pGraphID, paths ) );
        const string shaderPath = MaterialGraphCooker::makeShaderPath( paths, result );
        string       shaderText;
        string       materialText;
        SW_REQUIRE_TRUE( AssetIO::readTextAsset( AssetID{ shaderPath }, shaderText ) );
        SW_REQUIRE_TRUE( AssetIO::readTextAsset( AssetID{ paths._materialPath }, materialText ) );
        SW_EXPECT_EQUAL( result._hlsl, MaterialGraphTestUtil::withoutCarriageReturns( shaderText ) );
        // 생성기가 쓴 글은 컴파일 결과의 글 그대로고, 정체성은 곁 `.meta` 다(`ensureMaterialIdentity`).
        const string fileText = MaterialGraphTestUtil::withoutCarriageReturns( materialText );
        SW_EXPECT_EQUAL( MaterialGraphCompileResult::makeMaterialText( result, paths._stem, shaderPath, pGraphID ), fileText );
        SW_EXPECT_TRUE( AssetIndex::resolveGUID( paths._materialPath ).has_value() );
    }
}

/** @brief [MaterialGraphCompilerTest] 층은 출력 위에 마스크 × 무게로 얹고, 층 안 파라미터는 `_<층>` 머리의 칸, 무게는 `_<층>Weight` 칸이며 층이 내지 않은 칸은 아래 값 그대로다 */
SW_TEST_CASE( MaterialGraphCompilerTest, LayerBlendsOverOutput )
{
    const test::ScopedScratchDomain domain;
    const string                    layerID = MaterialGraphTestUtil::writeLayer( domain, "dirt.materialgraph.xml" );
    SW_REQUIRE_FALSE( layerID.empty() );
    MaterialGraphCompileResult result;
    SW_REQUIRE_TRUE( MaterialGraphTestUtil::compileLayered( MaterialGraphTestUtil::makeNode( "Dirt", "Layer", {}, "MaskChannel=G,Weight=0.75" ), layerID, result ) );

    const MaterialGraphCompileResult::Field* pWeight = MaterialGraphTestUtil::findField( result, "_DirtWeight" );
    SW_REQUIRE_TRUE( pWeight != nullptr );
    SW_EXPECT_EQUAL( string( "0.75" ), pWeight->_defaultValue );
    SW_EXPECT_TRUE( MaterialGraphTestUtil::findField( result, "_Dirt_color" ) != nullptr );
    const MaterialGraphCompileResult::Field* pMask = MaterialGraphTestUtil::findField( result, "_layerMask" );
    SW_REQUIRE_TRUE( pMask != nullptr );
    SW_EXPECT_FALSE( pMask->_bSRGB );

    SW_EXPECT_TRUE( StringUtil::contains( result._hlsl, "saturate( layerMask.g * context._material._DirtWeight )" ) );
    SW_EXPECT_TRUE( StringUtil::contains( result._hlsl, "output._baseColor = lerp( output._baseColor, " ) );
    SW_EXPECT_TRUE( StringUtil::contains( result._hlsl, "output._roughness * 0.5f" ) );                         // 층의 GraphInput 은 아래 칸을 읽는다
    SW_EXPECT_FALSE( StringUtil::contains( result._hlsl, "output._metallic = lerp" ) );                         // 층이 내지 않은 칸
    SW_EXPECT_TRUE( result._hlsl.find( "output._roughness = 0.8f;" ) < result._hlsl.find( "// Dirt (Layer" ) ); // 층은 출력 대입 뒤다

    const string               text     = MaterialGraphCompileResult::makeMaterialText( result, "test", "game/x/shaders/material_graph/test_00000000.hlsl", MaterialGraphTestUtil::kSource );
    const shared_ptr<Material> material = Material::create();
    SW_REQUIRE_TRUE( material->loadFromDetachedText( text ) );
    float32 weight = 0.0f;
    SW_EXPECT_TRUE( MaterialTestAccess::tryGetScalarParameter( *material, hashed_string( "_DirtWeight" ), weight ) );
    SW_EXPECT_NEAR( 0.75f, weight, 1e-5f );
}

/** @brief [MaterialGraphCompilerTest] 층 칸 표가 정한 대로 노멀은 섞은 뒤 단위 길이로 되돌리고, 발광을 얹은 층은 머티리얼을 발광으로 만든다 */
SW_TEST_CASE( MaterialGraphCompilerTest, LayerNormalAndEmissiveFollowTheAttributeTable )
{
    const test::ScopedScratchDomain domain;
    string                          extra = MaterialGraphTestUtil::makeNode( "Up", "Constant3", {}, "Value=0 1 0" );
    extra.append( MaterialGraphTestUtil::makeNode( "OutNormal", "GraphOutput", "Value=Up.Out", "Name=Normal" ) );
    extra.append( MaterialGraphTestUtil::makeNode( "Glow", "Constant3", {}, "Value=1 0 0" ) );
    extra.append( MaterialGraphTestUtil::makeNode( "OutGlow", "GraphOutput", "Value=Glow.Out", "Name=Emissive" ) );
    const string layerID = MaterialGraphTestUtil::writeLayer( domain, "glow.materialgraph.xml", extra );
    SW_REQUIRE_FALSE( layerID.empty() );
    MaterialGraphCompileResult result;
    SW_REQUIRE_TRUE( MaterialGraphTestUtil::compileLayered( MaterialGraphTestUtil::makeNode( "Glow", "Layer" ), layerID, result ) );
    SW_EXPECT_TRUE( StringUtil::contains( result._hlsl, "output._normal = normalize( lerp( output._normal, " ) );
    SW_EXPECT_TRUE( StringUtil::contains( result._hlsl, "output._emissive = lerp( output._emissive, " ) );
    SW_EXPECT_FALSE( StringUtil::contains( result._hlsl, "output._emissive = normalize(" ) );
    SW_EXPECT_TRUE( result._bEmissive );
}

/** @brief [MaterialGraphCompilerTest] 같은 층 파일을 두 번 쓰면 칸이 층 노드 이름으로 갈리고, 마스크 핀을 이으면 채널 대신 그 값이며, 층은 노드 차례로 쌓인다 */
SW_TEST_CASE( MaterialGraphCompilerTest, SharedLayerGetsSeparateProperties )
{
    const test::ScopedScratchDomain domain;
    const string                    layerID = MaterialGraphTestUtil::writeLayer( domain, "paint.materialgraph.xml" );
    SW_REQUIRE_FALSE( layerID.empty() );
    string layers = MaterialGraphTestUtil::makeNode( "Up", "WorldNormal" );
    layers.append( MaterialGraphTestUtil::makeNode( "UpY", "Split3", "In=Up.Out" ) );
    layers.append( MaterialGraphTestUtil::makeNode( "Red", "Layer", "Mask=UpY.Y" ) );
    layers.append( MaterialGraphTestUtil::makeNode( "Blue", "Layer" ) );
    MaterialGraphCompileResult result;
    SW_REQUIRE_TRUE( MaterialGraphTestUtil::compileLayered( layers, layerID, result ) );
    SW_EXPECT_TRUE( MaterialGraphTestUtil::findField( result, "_Red_color" ) != nullptr );
    SW_EXPECT_TRUE( MaterialGraphTestUtil::findField( result, "_Blue_color" ) != nullptr );
    SW_EXPECT_TRUE( MaterialGraphTestUtil::findField( result, "_layerMask" ) == nullptr ); // 채널을 쓰지 않으면 마스크 텍스처 칸이 없다
    SW_EXPECT_TRUE( StringUtil::contains( result._hlsl, "* context._material._RedWeight" ) );
    SW_EXPECT_TRUE( StringUtil::contains( result._hlsl, "saturate( 1.0f * context._material._BlueWeight )" ) );
    SW_EXPECT_TRUE( result._hlsl.find( "// Red (Layer" ) < result._hlsl.find( "// Blue (Layer" ) );
}

/** @brief [MaterialGraphCompilerTest] 층 문제: 하위 그래프 안의 층, 상한(`Config/Dev/DevConfig.json:_materialLayers`)보다 많은 층, 상한 밖 채널, 표면 칸이 아닌 층 출력 */
SW_TEST_CASE( MaterialGraphCompilerTest, LayerProblemsAreReported )
{
    const test::ScopedScratchDomain domain;
    const string                    layerID = MaterialGraphTestUtil::writeLayer( domain, "dirt.materialgraph.xml" );
    SW_REQUIRE_FALSE( layerID.empty() );

    MaterialGraphCompileResult badChannel;
    SW_EXPECT_FALSE( MaterialGraphTestUtil::compileLayered( MaterialGraphTestUtil::makeNode( "Dirt", "Layer", {}, "MaskChannel=Q" ), layerID, badChannel ) );
    SW_EXPECT_TRUE( MaterialGraphTestUtil::hasIssue( badChannel, "BadValue", "Dirt" ) );

    string tooMany;
    for ( const string_view name : { "L1", "L2", "L3", "L4", "L5", "L6", "L7", "L8", "L9" } )
    {
        tooMany.append( MaterialGraphTestUtil::makeNode( name, "Layer" ) );
    }
    MaterialGraphCompileResult tooManyResult;
    SW_EXPECT_FALSE( MaterialGraphTestUtil::compileLayered( tooMany, layerID, tooManyResult ) );
    SW_EXPECT_TRUE( StringUtil::contains( tooManyResult._listIssue.empty() ? string{} : tooManyResult._listIssue[0]._id, "TooManyLayers" ) );

    const string               nestedID = MaterialGraphTestUtil::writeLayer( domain, "nested.materialgraph.xml", MaterialGraphTestUtil::makeNode( "Inner", "Layer" ) );
    MaterialGraphCompileResult nested;
    SW_EXPECT_FALSE( MaterialGraphTestUtil::compileLayered( MaterialGraphTestUtil::makeNode( "Outer", "Layer" ), nestedID, nested ) );
    SW_EXPECT_TRUE( MaterialGraphTestUtil::hasIssue( nested, "LayerOutsideMaterial", "Outer/Inner" ) );

    const string               alphaID = MaterialGraphTestUtil::writeLayer( domain, "alpha.materialgraph.xml", MaterialGraphTestUtil::makeNode( "OutAlpha", "GraphOutput", "Value=Half.Out", "Name=Alpha" ) );
    MaterialGraphCompileResult alpha;
    SW_EXPECT_FALSE( MaterialGraphTestUtil::compileLayered( MaterialGraphTestUtil::makeNode( "Wet", "Layer" ), alphaID, alpha ) );
    SW_EXPECT_TRUE( MaterialGraphTestUtil::hasIssue( alpha, "BadLayerPin", "Wet" ) );

    // 마스크 핀은 float 다. float3 를 이으면 HLSL 이 첫 칸만 남기는 대신 형식 오류다
    string vectorMask = MaterialGraphTestUtil::makeNode( "Tint", "ColorParameter", {}, "Parameter=_tint,Default=1 0 0 1" );
    vectorMask.append( MaterialGraphTestUtil::makeNode( "Dirt", "Layer", "Mask=Tint.RGB" ) );
    MaterialGraphCompileResult vectorMaskResult;
    SW_EXPECT_FALSE( MaterialGraphTestUtil::compileLayered( vectorMask, layerID, vectorMaskResult ) );
    SW_EXPECT_TRUE( MaterialGraphTestUtil::hasIssue( vectorMaskResult, "TypeMismatch", "Dirt" ) );
}

/** @brief [MaterialGraphCompilerTest] Custom 노드는 `Inputs` 선언이 핀이 되고 `Body` 가 평가 함수 앞의 `sw_custom_<번호>( PixelContext context, 입력… )` 함수가 된다 */
SW_TEST_CASE( MaterialGraphCompilerTest, CustomNodeBecomesFunction )
{
    MaterialGraphCompileResult result;
    SW_REQUIRE_TRUE( MaterialGraphTestUtil::compileCustom( "A:float|B:float3=0 0 1", "float3", "return B * A;", "A=K.Out", result ) );
    const size_t functionAt = result._hlsl.find( "float3 sw_custom_2( PixelContext context, float A, float3 B )\n{\nreturn B * A;\n}\n" );
    SW_REQUIRE_TRUE( functionAt != string::npos );
    SW_EXPECT_TRUE( functionAt < result._hlsl.find( "evaluateMaterialGraph( PixelContext context )" ) );
    SW_EXPECT_TRUE( StringUtil::contains( result._hlsl, "const float3 n2_Out = sw_custom_2( context, n1_Out, float3( 0.0f, 0.0f, 1.0f ) );" ) );
    SW_EXPECT_TRUE( StringUtil::contains( result._hlsl, "output._baseColor = n2_Out;" ) );

    MaterialGraphDef graph;
    SW_REQUIRE_TRUE( graph.loadFromDetachedText(
        MaterialGraphTestUtil::wrapGraph( MaterialGraphTestUtil::makeNode( "C", "Custom", {}, "Inputs=A:float|B:float3=0 0 1,Output=float2" ) ), MaterialGraphTestUtil::kSource ) );
    vector<MaterialGraphPinInfo> listInput;
    vector<MaterialGraphPinInfo> listOutput;
    SW_REQUIRE_TRUE( MaterialGraphCompileResult::collectNodePins( graph._listNode[0], MaterialGraphNodeLibrary{}, listInput, listOutput ) );
    SW_REQUIRE_TRUE( listInput.size() == 2 && listOutput.size() == 1 );
    SW_EXPECT_EQUAL( string( "B" ), listInput[1]._name );
    SW_EXPECT_TRUE( listInput[1]._type == MaterialGraphValueType::Float3 );
    SW_EXPECT_TRUE( listOutput[0]._type == MaterialGraphValueType::Float2 );
}

/** @brief [MaterialGraphCompilerTest] Custom 의 선언 · 본문이 생성물을 깨거나 이름이 겹치면 컴파일 문제다(중괄호 짝 · 전처리 줄 · 닫히지 않은 주석 · 겹친 입력 · 예약 이름 · 없는 핀) */
SW_TEST_CASE( MaterialGraphCompilerTest, CustomNodeRejectsTextThatBreaksTheShader )
{
    struct Case
    {
        const utf8* _pInputs;
        const utf8* _pOutput;
        const utf8* _pBody;
        const utf8* _pIssue;
    };
    const Case kArrCase[] = {
        {          "A:float", "float3", "return A; } float3 leak() { return 0;", "BadCustom"},
        {          "A:float", "float3",                           "return A; }", "BadCustom"},
        {          "A:float", "float3",                "#define A 1\nreturn A;", "BadCustom"},
        {          "A:float", "float3",                     "return A; /* open", "BadCustom"},
        {  "A:float|A:float", "float3",                             "return A;", "BadCustom"},
        {    "context:float", "float3",                       "return context;", "BadCustom"},
        {"sw_custom_1:float", "float3",                             "return 1;", "BadCustom"},
        {            "A:any", "float3",                             "return A;", "BadCustom"},
        {          "A:float", "float5",                             "return A;", "BadCustom"},
        {          "A:float", "float3",                                      "", "BadCustom"},
        {     "Output:float", "float3",                        "return Output;", "BadCustom"}, // 설정 이름과 겹치면 핀의 상수가 설정 글을 읽는다
    };
    for ( const Case& testCase : kArrCase )
    {
        MaterialGraphCompileResult result;
        SW_EXPECT_FALSE( MaterialGraphTestUtil::compileCustom( testCase._pInputs, testCase._pOutput, testCase._pBody, "A=K.Out", result ) );
        SW_EXPECT_TRUE( MaterialGraphTestUtil::hasIssue( result, testCase._pIssue, "C" ) );
    }
    MaterialGraphCompileResult unknownPin;
    SW_EXPECT_FALSE( MaterialGraphTestUtil::compileCustom( "A:float=1", "float3", "return A;", "Missing=K.Out", unknownPin ) );
    SW_EXPECT_TRUE( MaterialGraphTestUtil::hasIssue( unknownPin, "UnknownPin", "C" ) );
    MaterialGraphCompileResult missingPin;
    SW_EXPECT_FALSE( MaterialGraphTestUtil::compileCustom( "A:float!", "float3", "return A;", {}, missingPin ) );
    SW_EXPECT_TRUE( MaterialGraphTestUtil::hasIssue( missingPin, "MissingPin", "C" ) );
}

/** @brief [MaterialGraphCompilerTest] 여러 줄로 고친 Custom 본문은 저장 글(파일 · 되돌리기)을 지나도 줄바꿈이 남고 그대로 함수 본문이 된다 */
SW_TEST_CASE( MaterialGraphCompilerTest, CustomBodyKeepsItsLines )
{
    constexpr string_view kBody = "float twice = 2.0f; // 둘째 줄은 주석 뒤에 온다\nreturn float3( twice, twice, twice );";

    MaterialGraphDef graph;
    string           nodes = MaterialGraphTestUtil::makeNode( "C", "Custom" );
    nodes.append( MaterialGraphTestUtil::makeNode( "Out", "Output", "BaseColor=C.Out" ) );
    SW_REQUIRE_TRUE( graph.loadFromDetachedText( MaterialGraphTestUtil::wrapGraph( nodes ), MaterialGraphTestUtil::kSource ) );
    MaterialGraphValue body;
    body._name  = "Body";
    body._value = string{ kBody };
    graph._listNode[0]._listValue.push_back( body );

    MaterialGraphDef reloaded;
    SW_REQUIRE_TRUE( reloaded.loadFromDetachedText( graph.saveToString(), MaterialGraphTestUtil::kSource ) );
    const MaterialGraphValue* pValue = reloaded._listNode[0].findValue( "Body" );
    SW_REQUIRE_TRUE( pValue != nullptr );
    SW_EXPECT_EQUAL( string{ kBody }, pValue->_value );

    MaterialGraphCompileResult result;
    SW_REQUIRE_TRUE( MaterialGraphCompileResult::compile( reloaded, MaterialGraphNodeLibrary{}, MaterialGraphTestUtil::kSource, result ) );
    SW_EXPECT_TRUE( StringUtil::contains( MaterialGraphTestUtil::withoutCarriageReturns( result._hlsl ), kBody ) );
}

/** @brief [MaterialGraphCompilerTest] Custom 의 핀은 `Inputs` 값에서 오고 선언 기본값을 지닌다 — 인스펙터가 잇지 않은 핀의 상수 칸을 그 값으로 그린다 */
SW_TEST_CASE( MaterialGraphCompilerTest, CustomNodePinsCarryTheirDefaults )
{
    MaterialGraphDef graph;
    SW_REQUIRE_TRUE( graph.loadFromDetachedText( MaterialGraphTestUtil::wrapGraph( MaterialGraphTestUtil::makeNode( "C", "Custom", {}, "Inputs=Gain:float=0.5|Mask:float!" ) ), MaterialGraphTestUtil::kSource ) );
    vector<MaterialGraphPinInfo> listInput;
    vector<MaterialGraphPinInfo> listOutput;
    SW_REQUIRE_TRUE( MaterialGraphCompileResult::collectNodePins( graph._listNode[0], MaterialGraphNodeLibrary{}, listInput, listOutput ) );
    SW_REQUIRE_EQUAL( size_t{ 2 }, listInput.size() );
    SW_EXPECT_EQUAL( string{ "Gain" }, listInput[0]._name );
    SW_EXPECT_EQUAL( string{ "0.5" }, listInput[0]._default );
    SW_EXPECT_TRUE( listInput[1]._default.empty() );
}

/** @brief [MaterialGraphCompilerTest] CustomFunction 은 shaders 폴더의 `.hlsli` 를 한 번만 붙여 넣고 함수를 부른다. include · 없는 함수 · shaders 밖 경로 · 다른 파일의 같은 함수 이름은 문제다 */
SW_TEST_CASE( MaterialGraphCompilerTest, CustomFunctionPastesTheFileOnce )
{
    const test::ScopedScratchDomain domain;
    (void)domain.makeDiskFolder( "shaders" );
    SW_REQUIRE_TRUE( FileUtil::writeFile( domain.makeDiskPath( "shaders/twice.hlsli" ), "#ifndef TWICE\n#define TWICE\nfloat twice( float x )\n{\n    return x * 2.0f;\n}\n#endif\n" ).has_value() );
    SW_REQUIRE_TRUE( FileUtil::writeFile( domain.makeDiskPath( "shaders/other.hlsli" ), "float twice( float x ) { return x; }\n" ).has_value() );
    SW_REQUIRE_TRUE( FileUtil::writeFile( domain.makeDiskPath( "shaders/include.hlsli" ), "#include \"lighting/lighting.hlsli\"\nfloat twice( float x ) { return x; }\n" ).has_value() );
    const string twiceID   = test::ScopedScratchDomain::makeID( "shaders/twice.hlsli" ).str();
    const string otherID   = test::ScopedScratchDomain::makeID( "shaders/other.hlsli" ).str();
    const string includeID = test::ScopedScratchDomain::makeID( "shaders/include.hlsli" ).str();
    const auto   makeCall  = []( string_view name, string_view file, string_view function )
    {
        string values{ "File=" };
        values.append( file ).append( ",Function=" ).append( function ).append( ",Inputs=X:float=1,Output=float" );
        return MaterialGraphTestUtil::makeNode( name, "CustomFunction", {}, values );
    };
    const auto compileTwo = [&]( string_view secondFile, string_view secondFunction, MaterialGraphCompileResult& outResult )
    {
        string nodes = makeCall( "F1", twiceID, "twice" );
        nodes.append( makeCall( "F2", secondFile, secondFunction ) );
        nodes.append( MaterialGraphTestUtil::makeNode( "Out", "Output", "BaseColor=F1.Out,Roughness=F2.Out" ) );
        return MaterialGraphTestUtil::compileNodes( nodes, outResult );
    };

    MaterialGraphCompileResult result;
    SW_REQUIRE_TRUE( compileTwo( twiceID, "twice", result ) );
    string fileLine{ "// File " };
    fileLine.append( twiceID );
    SW_EXPECT_EQUAL( size_t{ 1 }, MaterialGraphTestUtil::countOf( result._hlsl, fileLine ) );
    SW_EXPECT_TRUE( StringUtil::contains( result._hlsl, "    return x * 2.0f;" ) );
    SW_EXPECT_TRUE( StringUtil::contains( result._hlsl, "_Out = twice( 1.0f );" ) );
    {
        // 정체성 참조로 적어도 푼 경로로 붙인다 — 경로로 적은 노드와 섞여도 한 번이고 생성물이 같다.
        const test::ScopedAssetIndex scope;
        AssetIndex::record( *AssetGUID::tryParse( "0000000000000000000000000000f1e6" ), twiceID );
        MaterialGraphCompileResult byIdentity;
        SW_REQUIRE_TRUE( compileTwo( "guid:0000000000000000000000000000f1e6", "twice", byIdentity ) );
        SW_EXPECT_EQUAL( result._hlsl, byIdentity._hlsl );
        MaterialGraphCompileResult unknown;
        SW_EXPECT_FALSE( compileTwo( "guid:0000000000000000000000000000dead", "twice", unknown ) );
        SW_EXPECT_TRUE( MaterialGraphTestUtil::hasIssue( unknown, "BadCustom", "F2" ) );
    }

    MaterialGraphCompileResult conflict;
    SW_EXPECT_FALSE( compileTwo( otherID, "twice", conflict ) );
    SW_EXPECT_TRUE( MaterialGraphTestUtil::hasIssue( conflict, "FunctionConflict", "F1" ) || MaterialGraphTestUtil::hasIssue( conflict, "FunctionConflict", "F2" ) );
    MaterialGraphCompileResult included;
    SW_EXPECT_FALSE( compileTwo( includeID, "twice", included ) );
    SW_EXPECT_TRUE( MaterialGraphTestUtil::hasIssue( included, "BadCustom", "F2" ) );
    MaterialGraphCompileResult missingFunction;
    SW_EXPECT_FALSE( compileTwo( twiceID, "thrice", missingFunction ) );
    SW_EXPECT_TRUE( MaterialGraphTestUtil::hasIssue( missingFunction, "BadCustom", "F2" ) );
    MaterialGraphCompileResult outsideShaders;
    SW_EXPECT_FALSE( compileTwo( "game/x/materials/twice.hlsli", "twice", outsideShaders ) );
    SW_EXPECT_TRUE( MaterialGraphTestUtil::hasIssue( outsideShaders, "BadCustom", "F2" ) );
}

/**
 * @brief [MaterialGraphCompilerTest] 팩 선언 파일의 노드 종류는 읽은 표에만 있고, 엔진 · 먼저 읽은 파일의 이름과 겹치거나 식이 줄을 깨면 거절된다
 * @details 변이: 종류를 전역 등록표에 올리면 다른 표로 컴파일한 그래프도 그 종류를 찾는다 — 워커의 컴파일이 게임 스레드가 바꾸는 표를 읽게 된다.
 */
SW_TEST_CASE( MaterialGraphCompilerTest, PackTypesComeFromLibraryData )
{
    const auto readDef = []( string_view typeText, MaterialGraphNodeLibraryDef& outDef )
    {
        string text{ "<MaterialGraphNodeLibraryDef formatVersion=\"0\"><_listType>" };
        text.append( typeText ).append( "</_listType></MaterialGraphNodeLibraryDef>" );
        return outDef.loadFromDetachedText( text, "test.matnodes.xml" );
    };
    {
        MaterialGraphNodeLibraryDef def;
        SW_REQUIRE_TRUE( readDef( "<MaterialGraphNodeTypeDef _name=\"TestPackTriple\" _category=\"Test\" _inputs=\"In:any!\" _outputs=\"Out:any=$In * 3.0f\" />", def ) );
        MaterialGraphNodeLibrary library;
        SW_REQUIRE_TRUE( MaterialGraphNodeLibraryTestAccess::addTypes( library, def, "test.matnodes.xml" ) );
        SW_EXPECT_EQUAL( size_t{ 1 }, MaterialGraphNodeLibraryTestAccess::getTypeCount( library ) );
        string nodes = MaterialGraphTestUtil::makeNode( "K", "Constant", {}, "Value=2" );
        nodes.append( MaterialGraphTestUtil::makeNode( "T", "TestPackTriple", "In=K.Out" ) );
        nodes.append( MaterialGraphTestUtil::makeNode( "Out", "Output", "BaseColor=T.Out" ) );
        MaterialGraphCompileResult result;
        SW_REQUIRE_TRUE( MaterialGraphTestUtil::compileNodes( nodes, result, library ) );
        SW_EXPECT_TRUE( StringUtil::contains( result._hlsl, "const float n2_Out = n1_Out * 3.0f;" ) );

        // 표가 살아 있는 동안에도 다른 표와 등록표는 그 종류를 모른다.
        SW_EXPECT_NULL( MaterialGraphNodeRegistry::find( "TestPackTriple" ) );
        MaterialGraphCompileResult unknown;
        SW_EXPECT_FALSE( MaterialGraphTestUtil::compileNodes( nodes, unknown ) );
        SW_EXPECT_TRUE( MaterialGraphTestUtil::hasIssue( unknown, "UnknownType", "T" ) );

        // 메뉴 목록은 엔진 등록 뒤에 팩 종류를 붙인다.
        vector<const MaterialGraphNodeType*> listType;
        library.collectTypes( listType );
        SW_REQUIRE_EQUAL( static_cast<size_t>( MaterialGraphNodeRegistry::getCount() ) + 1, listType.size() );
        SW_EXPECT_TRUE( listType.back() == library.find( "TestPackTriple" ) );

        // 먼저 읽은 파일과 겹친 이름은 거절한다.
        SW_EXPECT_LOG( "MaterialGraph.PackTypeRejected" );
        SW_EXPECT_FALSE( MaterialGraphNodeLibraryTestAccess::addTypes( library, def, "other.matnodes.xml" ) );
        SW_EXPECT_EQUAL( size_t{ 1 }, MaterialGraphNodeLibraryTestAccess::getTypeCount( library ) );
    }

    MaterialGraphNodeLibraryDef rejected;
    SW_REQUIRE_TRUE( readDef( "<MaterialGraphNodeTypeDef _name=\"Add\" _inputs=\"A:float!\" _outputs=\"Out:float=$A\" />"
                              "<MaterialGraphNodeTypeDef _name=\"TestPackLeak\" _inputs=\"A:float!\" _outputs=\"Out:float=$A; } float leak() { return 0\" />",
                              rejected ) );
    MaterialGraphNodeLibrary library;
    SW_EXPECT_FALSE( MaterialGraphNodeLibraryTestAccess::addTypes( library, rejected, "test.matnodes.xml" ) );
    SW_EXPECT_EQUAL( size_t{ 0 }, MaterialGraphNodeLibraryTestAccess::getTypeCount( library ) );
    SW_EXPECT_NULL( library.find( "TestPackLeak" ) );
    SW_EXPECT_TRUE( library.find( "Add" )->getSourceFile().empty() ); // 엔진 등록은 그대로다
}

/** @brief [MaterialGraphCompilerTest] 노드 종류 파일은 카탈로그 편집기가 묻는 종류이고, 그 검사(진짜 로더)가 견본을 읽으면서 등록표는 건드리지 않는다 */
SW_TEST_CASE( MaterialGraphCompilerTest, PackTypeFileIsAValidatedCatalog )
{
    const AssetTypeDesc* pType = AssetTypeRegistry::findSingleMatch( MaterialGraphTestUtil::kSamplePackTypes );
    SW_REQUIRE_NOT_NULL( pType );
    SW_EXPECT_TRUE( pType->_name == MaterialGraphNodeLibraryDef::kAssetType._name );
    SW_EXPECT_TRUE( AssetTypeRegistry::validateLoad( *pType, AssetID{ MaterialGraphTestUtil::kSamplePackTypes } ) );
    SW_EXPECT_NULL( MaterialGraphNodeRegistry::find( "HeightTint" ) );
}

/** @brief [MaterialGraphCompilerTest] 견본 custom_nodes 는 팩 종류 · CustomFunction · Custom 을 함께 쓰고, 같은 파일을 두 노드가 써도 한 번만 붙는다 */
SW_TEST_CASE( MaterialGraphCompilerTest, CustomSampleCompiles )
{
    MaterialGraphNodeLibrary packTypes;
    SW_REQUIRE_TRUE( MaterialGraphNodeLibraryTestAccess::loadFile( packTypes, MaterialGraphTestUtil::kSamplePackTypes ) );
    MaterialGraphDef graph;
    SW_REQUIRE_TRUE( graph.loadFromAsset( AssetID{ MaterialGraphTestUtil::kCustomSample } ) );
    MaterialGraphCompileResult result;
    SW_REQUIRE_TRUE( MaterialGraphCompileResult::compile( graph, packTypes, MaterialGraphTestUtil::kCustomSample, result ) );
    SW_EXPECT_EQUAL( size_t{ 1 }, MaterialGraphTestUtil::countOf( result._hlsl, "// File dev/engine/shaders/custom/wave_bands.hlsli" ) );
    SW_EXPECT_TRUE( StringUtil::contains( result._hlsl, "computeWaveBands( context._uv, " ) );
    SW_EXPECT_TRUE( StringUtil::contains( result._hlsl, "return lerp( Cold, Warm, Mask );" ) );
    SW_EXPECT_TRUE( StringUtil::contains( result._hlsl, "tintByHeight( " ) );
    SW_EXPECT_TRUE( StringUtil::contains( result._hlsl, "float _frequency;" ) );
}

/** @brief [MaterialGraphCompilerTest] 겹 셰이딩 모델 견본(clearcoat_paint)은 코트 엽과 ClearCoat 번호로 컴파일된다 */
SW_TEST_CASE( MaterialGraphCompilerTest, ClearCoatSampleCompiles )
{
    constexpr const utf8* kGraphID = "dev/engine/materials/material_graph/clearcoat_paint.materialgraph.xml";
    MaterialGraphDef      graph;
    SW_REQUIRE_TRUE( graph.loadFromAsset( AssetID{ kGraphID } ) );
    MaterialGraphCompileResult result;
    SW_REQUIRE_TRUE( MaterialGraphCompileResult::compile( graph, MaterialGraphNodeLibrary{}, kGraphID, result ) );
    SW_EXPECT_TRUE( result._shadingModel == ShadingModelID::ClearCoat );
    SW_EXPECT_TRUE( StringUtil::contains( result._hlsl, "#define SW_SHADING_MODEL_LAYERED\n" ) );
    SW_EXPECT_TRUE( StringUtil::contains( result._hlsl, "SurfaceFunction::computeGradientNoise( " ) );
    SW_EXPECT_TRUE( MaterialGraphTestUtil::findField( result, "_coatRoughness" ) != nullptr );
}

/** @brief [MaterialGraphCompilerTest] 저장한 Custom 본문을 고쳐 다시 저장하면 생성 셰이더가 새 본문으로 바뀌고 옛 것은 지워지며, 셰이더 GUID 와 머티리얼의 참조는 이어진다 */
SW_TEST_CASE( MaterialGraphCompilerTest, SavedBodyEditRegeneratesTheShader )
{
    const test::ScopedScratchDomain domain;
    (void)domain.makeDiskFolder( "materials" );
    (void)domain.makeDiskFolder( "shaders/material_graph" );
    const AssetPaths& assetPaths = engine::EngineScopeUtil::getSubsystem<AssetPaths>();
    const string      graphID    = test::ScopedScratchDomain::makeID( "materials/authored.materialgraph.xml" ).str();

    MaterialGraphCooker paths;
    SW_REQUIRE_TRUE( MaterialGraphCooker::tryMakeGeneratedPaths( graphID, paths ) );

    // 저장 → 생성 한 번: 생성 셰이더의 id 를 돌려줍니다(실패하면 빈 글).
    const auto saveAndRefresh = [&]( string_view body ) -> string
    {
        string values{ "Inputs=A:float=1,Output=float3,Body=" };
        values.append( body );
        string nodes = MaterialGraphTestUtil::makeNode( "C", "Custom", {}, values );
        nodes.append( MaterialGraphTestUtil::makeNode( "Out", "Output", "BaseColor=C.Out" ) );
        if ( FileUtil::writeFile( domain.makeDiskPath( "materials/authored.materialgraph.xml" ), MaterialGraphTestUtil::wrapGraph( nodes ) ).has_value() == false )
            return {};
        unordered_map<string, string> mapStemOwner;
        uint32                        writtenCount = 0;
        const MaterialGraphNodeLibrary types;
        if ( MaterialGraphCookerTestAccess::cookGraph( assetPaths, types, graphID, WriteMode::Apply, mapStemOwner, &writtenCount ) == false || writtenCount == 0 )
            return {};
        MaterialGraphDef           graph;
        MaterialGraphCompileResult result;
        if ( graph.loadFromAsset( AssetID{ graphID } ) == false || MaterialGraphCompileResult::compile( graph, types, graphID, result ) == false )
            return {};
        return MaterialGraphCooker::makeShaderPath( paths, result );
    };
    // 생성물의 글입니다(없으면 빈 글).
    const auto readContent = [&]( string_view assetID ) -> string
    {
        string                       text;
        const optional<DiskPath> diskPath = assetPaths.toDiskPath( assetID );
        const bool                   bExists  = diskPath.has_value() && FileUtil::exists( *diskPath );
        if ( bExists == false || FileUtil::readTextFile( *diskPath, text ).has_value() == false )
            return {};
        return text;
    };

    const string firstShader = saveAndRefresh( "return A * 0.25f;" );
    SW_REQUIRE_TRUE( firstShader.empty() == false );
    SW_EXPECT_TRUE( StringUtil::contains( readContent( firstShader ), "return A * 0.25f;" ) );
    const optional<AssetGUID> firstGUID = AssetIndex::resolveGUID( firstShader );
    SW_REQUIRE_TRUE( firstGUID.has_value() );

    const string secondShader = saveAndRefresh( "return A * 0.75f;" );
    SW_REQUIRE_TRUE( secondShader.empty() == false );
    SW_EXPECT_TRUE( firstShader != secondShader );
    SW_EXPECT_TRUE( StringUtil::contains( readContent( secondShader ), "return A * 0.75f;" ) );
    SW_EXPECT_TRUE( readContent( firstShader ).empty() ); // 옛 해시 셰이더는 지운다
    const optional<AssetGUID> secondGUID = AssetIndex::resolveGUID( secondShader );
    SW_REQUIRE_TRUE( secondGUID.has_value() );
    SW_EXPECT_TRUE( *firstGUID == *secondGUID );
    SW_EXPECT_TRUE( StringUtil::contains( readContent( paths._materialPath ), AssetIndex::makeIndexedReferenceText( secondShader ) ) );
}

/** @brief [MaterialGraphCompilerTest] 원본 모으기는 훑기 한 번으로 팩 선언과 그래프를 가른다 — 컴파일과 떼어 워커에서 도는 몫이다 */
SW_TEST_CASE( MaterialGraphCompilerTest, CollectSourcesSplitsLibrariesFromGraphs )
{
    const AssetPaths&             assetPaths = engine::EngineScopeUtil::getSubsystem<AssetPaths>();
    const MaterialGraphSourceList sources    = MaterialGraphCooker::collectSources( assetPaths.getRootFolderPath() );
    SW_EXPECT_TRUE( sources._bComplete );
    SW_EXPECT_TRUE( VectorUtil::contains( sources._listLibraryID, string{ MaterialGraphTestUtil::kSamplePackTypes } ) );
    SW_EXPECT_TRUE( VectorUtil::contains( sources._listGraphID, string{ "dev/engine/materials/material_graph/rim_glow.materialgraph.xml" } ) );
    SW_EXPECT_FALSE( VectorUtil::contains( sources._listGraphID, string{ MaterialGraphTestUtil::kSamplePackTypes } ) );
}

SW_TEST_FILE_END()
