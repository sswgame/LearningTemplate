// RenderPassTypeInfo — 패스 표의 PSO 기본 블렌드 · 입력 계약 · 셰이더 define 이 그 패스가 그리는 방식과 셰이더 철자에 맞는다(nogpu).
#include "pch.h"
#include "Core/Base/CharUtil.h"
#include "Core/Container/EnumArray.h"
#include "Core/Container/unordered_set.h"
#include "Core/String/fixed_string.h"

#include "Engine/Base/Subsystem/EngineSubsystems.h"
#include "Engine/Data/Asset/EngineDefaultAssetsSubsystem.h"
#include "Engine/System/Config/EngineDefaultAssets.h"
#include "Engine/Data/Content/AssetIO.h"
#include "Engine/Rendering/Graphics/View/RenderViewMode.h"
#include "Engine/Rendering/Renderer/Pipeline/RenderPassTypeInfo.h"

#include "Foundation/Reflection/EnumNameCache.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Engine/Rendering/Renderer/Pipeline/RenderPassTypeInfoTestAccess.h"
#include "Unit/Engine/Rendering/Renderer/Pipeline/RenderPipelineTestUtil.h"

SW_TEST_FILE_BEGIN( TestRenderPassTypeInfo )

using namespace sw;

namespace
{
    /** @brief 셰이더 전처리 줄에서 define 이름을 찾는 도우미입니다. 이름이 C++ 문자열과 HLSL 두 곳에 있고 "정의되지 않음" 도 합법이라 철자가 어긋나도 컴파일된다. */
    struct RenderPassTypeInfoTestInternal
    {
        /** @brief "SW_PASS_X=1" 의 이름 부분입니다. */
        static string_view getDefineName( string_view define ) { return define.substr( 0, define.find( '=' ) ); }

        /** @brief 기동이 읽어 둔 배포 표의 줄입니다. */
        static const vector<RenderPassTypeInfo>& getTypes() { return RenderPassTypeTable::getLoaded( engine::EngineScopeUtil::getSubsystem<EngineDefaultAssetsSubsystem>() )._listType; }

        /** @brief 줄 글 @p types(`<_listType>` 의 안쪽)로 표를 읽습니다. 읽기 · 표 검사 · 읽은 뒤 단계가 모두 받으면 true 입니다. */
        static bool loadTable( string_view types, RenderPassTypeTable& outTable )
        {
            string text{ "<RenderPassTypeTable><_listType>" };
            text.append( types.data(), types.size() );
            text += "</_listType></RenderPassTypeTable>";
            return outTable.loadFromDetachedText( string_view( text ), "TestRenderPassTypeInfo" );
        }

        /** @brief @p text 에 @p name 이 낱말 하나로 있는지 봅니다. SW_VIEW_MODE_LOD_FADE 가 더 긴 이름 안에서 맞으면 안 된다. */
        static bool containsToken( string_view text, string_view name )
        {
            for ( size_t at = text.find( name ); at != string_view::npos; at = text.find( name, at + 1 ) )
            {
                const size_t end = at + name.size();
                const bool   bWordStart = at == 0 || CharUtil::isIdentifierChar( text[at - 1] ) == false;
                const bool   bWordEnd   = end == text.size() || CharUtil::isIdentifierChar( text[end] ) == false;
                if ( bWordStart && bWordEnd )
                    return true;
            }
            return false;
        }

        /**
         * @brief @p assetPath 와 그 파일이 include 하는 셰이더의 전처리 줄(`#` 줄과 `\` 로 이은 줄)을 @p inoutPreprocessorText 에 모읍니다. 주석 속 이름은 세지 않는다.
         * @details 패스 define 은 include 한 헤더(binding.hlsli · material_shader_main.hlsli)에서 갈리기도 한다. include 글은 컴파일러(`ShaderIncludeResolver`)처럼 `shaders` 루트 기준이고,
         *          `.hlsl` · `.hlsli` 만 따라간다(`Core/...h` 는 C++ 공유 헤더다).
         */
        static bool collectPreprocessorText( const string& assetPath, vector<string>& inoutListVisited, string& inoutPreprocessorText )
        {
            for ( const string& visited : inoutListVisited )
            {
                if ( visited == assetPath )
                    return true;
            }
            inoutListVisited.push_back( assetPath );
            string text;
            if ( AssetIO::readTextAsset( AssetID{ assetPath }, text ) == false )
                return false;
            const string_view root       = string_view( assetPath ).substr( 0, assetPath.find( "shaders/" ) + string_view( "shaders/" ).size() );
            bool             bReadAll   = true;
            bool              bContinued = false;
            size_t            begin      = 0;
            while ( begin < text.size() )
            {
                const size_t newline = text.find( '\n', begin );
                const size_t end     = newline == string::npos ? text.size() : newline;
                string_view  line( text.data() + begin, end - begin );
                begin = end + 1;
                while ( line.empty() == false && CharUtil::isJSONSpace( line.back() ) ) // 줄은 `\n` 으로 나눠 `\n` 이 없다
                {
                    line.remove_suffix( 1 );
                }
                const size_t      first   = line.find_first_not_of( " \t" );
                const string_view trimmed = first == string_view::npos ? string_view{} : line.substr( first );
                const bool        bDirective = trimmed.empty() == false && trimmed.front() == '#';
                if ( bContinued || bDirective )
                {
                    inoutPreprocessorText.append( line.data(), line.size() );
                    inoutPreprocessorText.push_back( '\n' );
                    const size_t quote = trimmed.find( '"' );
                    if ( trimmed.find( "include" ) != string_view::npos && quote != string_view::npos )
                    {
                        const string_view name    = trimmed.substr( quote + 1, trimmed.find( '"', quote + 1 ) - quote - 1 );
                        const bool        bShader = name.find( ".hlsl" ) != string_view::npos; // .hlsl · .hlsli
                        if ( bShader )
                        {
                            string includePath( root.data(), root.size() );
                            includePath.append( name.data(), name.size() );
                            bReadAll = collectPreprocessorText( includePath, inoutListVisited, inoutPreprocessorText ) && bReadAll;
                        }
                    }
                }
                bContinued = line.empty() == false && line.back() == '\\';
            }
            return bReadAll;
        }

        /** @brief @p assetPath 를 뿌리로 모은 전처리 줄에 @p define 의 이름이 있는지 봅니다. 없으면 무엇이 어긋났는지 남긴다. */
        static void expectDefineUsed( const string& assetPath, string_view define, string_view owner )
        {
            vector<string> listVisited;
            string         preprocessorText;
            SW_REQUIRE_TRUE( collectPreprocessorText( assetPath, listVisited, preprocessorText ) );
            const string_view                       name = getDefineName( define );
            fixed_string<constant::buffer::kMax512> message;
            formatstring( message, "%# define '%#' is not tested by any #if in %# or its includes", owner, name, assetPath );
            SW_EXPECT_TRUE_MSG( containsToken( preprocessorText, name ), message );
        }
    };

    struct PassTypeBranchCase
    {
        const utf8* _pWhat;
        bool ( *_pQuery )( const RenderPassTypeInfo& info );
        const utf8* _pTypes; ///< 이 질의가 참이어야 하는 종류 이름(빈칸으로 가른다) — 코드가 이름으로 견주던 종류 그대로다
    };

    const PassTypeBranchCase kArrPassTypeBranchCase[] = {
        { "후처리 체인", []( const RenderPassTypeInfo& info ) { return info.isPostChain(); }, "Tonemap Present" },
        { "톤맵 자리", []( const RenderPassTypeInfo& info ) { return info.isTonemapStage(); }, "Tonemap" },
        { "주 출력의 후처리 체인", []( const RenderPassTypeInfo& info ) { return info.isPostChainOutput(); }, "Present" },
        { "가닥 머리카락 깊이", []( const RenderPassTypeInfo& info ) { return info.shouldDrawStrandHairDepth(); }, "Shadow DepthPrepass" },
        { "가닥 머리카락 색", []( const RenderPassTypeInfo& info ) { return info.shouldDrawStrandHairColor(); }, "ForwardOpaque ForwardOpaqueNoDepthWrite ForwardOnlyOpaque" },
        { "원본 복사", []( const RenderPassTypeInfo& info ) { return info.isSourceCopy(); }, "SceneColorCopy" },
        { "이름으로 읽는 풀스크린", []( const RenderPassTypeInfo& info ) { return info.usesNamedInputs(); }, "Fullscreen" },
        { "G버퍼 명세", []( const RenderPassTypeInfo& info ) { return info.usesGBufferLayout(); }, "GBuffer" },
        { "표가 MRT 수를 정한 뷰 패스", []( const RenderPassTypeInfo& info ) { return info.isViewPass() && info.getColorTargetCount() > 1; }, "GBuffer WeightedTransparent" },
        { "깊이 프리패스 뒤의 슬롯", []( const RenderPassTypeInfo& info ) { return info.getDepthPrimedSlot().empty() == false; }, "ForwardOpaque" },
        { "XML 이 셰이더를 고르는 컴퓨트", []( const RenderPassTypeInfo& info ) { return info.isPipelineComputePass(); }, "Compute" },
        { "타일 분류로 그리는 조명", []( const RenderPassTypeInfo& info ) { return info.usesDeferredTiles(); }, "Lighting" },
        { "렌즈 값을 받는 컴퓨트 구현", []( const RenderPassTypeInfo& info ) { return info.getComputeImplementationConstant() == EngineConstant::CameraLens; }, "DepthOfField" },
        { "블룸 값을 받는 컴퓨트 구현", []( const RenderPassTypeInfo& info ) { return info.getComputeImplementationConstant() == EngineConstant::BloomParams; }, "BloomDownsample" },
        { "컴퓨트 구현의 상수를 적은 줄(적지 않은 줄은 비어 있다)", []( const RenderPassTypeInfo& info ) { return info.getComputeImplementationConstant().has_value(); }, "DepthOfField BloomDownsample" },
        { "ShadowDepthRole", []( const RenderPassTypeInfo& info ) { return info.hasRule( RenderPassRule::ShadowDepthRole ); }, "Shadow" },
        { "BlendableLocation", []( const RenderPassTypeInfo& info ) { return info.hasRule( RenderPassRule::BlendableLocation ); }, "PostProcessMaterial" },
        { "TemporalJitter", []( const RenderPassTypeInfo& info ) { return info.hasRule( RenderPassRule::TemporalJitter ); }, "TAA" },
        { "ShadowMomentInput", []( const RenderPassTypeInfo& info ) { return info.hasRule( RenderPassRule::ShadowMomentInput ); }, "ShadowMoment" },
        { "SortedTransparency", []( const RenderPassTypeInfo& info ) { return info.hasRule( RenderPassRule::SortedTransparency ); }, "Transparent" },
        { "WeightedTransparency", []( const RenderPassTypeInfo& info ) { return info.hasRule( RenderPassRule::WeightedTransparency ); }, "WeightedTransparent" },
        { "SwapchainLast", []( const RenderPassTypeInfo& info ) { return info.hasRule( RenderPassRule::SwapchainLast ); }, "Canvas" },
        { "DepthAttachment", []( const RenderPassTypeInfo& info ) { return info.hasRule( RenderPassRule::DepthAttachment ); }, "Sky" },
        { "FogVolumeOutput", []( const RenderPassTypeInfo& info ) { return info.hasRule( RenderPassRule::FogVolumeOutput ); }, "VolumetricFog VolumetricFogIntegrate" },
        { "FixedSizeLoadOutput", []( const RenderPassTypeInfo& info ) { return info.hasRule( RenderPassRule::FixedSizeLoadOutput ); }, "CloudFarBake" },
        { "DBufferOutputs", []( const RenderPassTypeInfo& info ) { return info.hasRule( RenderPassRule::DBufferOutputs ); }, "Decal" },
        { "AmbientOcclusionNormalSource", []( const RenderPassTypeInfo& info ) { return info.hasRule( RenderPassRule::AmbientOcclusionNormalSource ); }, "SSAO" },
    };

    struct BrokenPassTypeTable
    {
        const utf8* _pTypes; ///< `<_listType>` 의 안쪽
        const utf8* _pExpectedID;
        const utf8* _pExpectedCauseID{ nullptr }; ///< 같은 읽기가 앞서 내는 까닭 로그(모르는 열거자 경고 뒤에 고아 값 오류가 온다). 없으면 nullptr
    };

    const BrokenPassTypeTable kArrBrokenPassTypeTable[] = {
        // 빈 이름의 열쇠가 읽을 줄이 없다
        { R"(<RenderPassTypeInfo _name="K" _scope="Internal"/>)", "RenderPassTypeTable.InvalidTypeMissing" },
        // 필수 칸(범위)을 적지 않았다
        { R"(<RenderPassTypeInfo _name="Invalid" _scope="Internal"/><RenderPassTypeInfo _name="K"/>)", "RenderPassTypeTable.ColumnMissing" },
        // 이름은 대소문자를 가리지 않는다
        { R"(<RenderPassTypeInfo _name="Invalid" _scope="Internal"/><RenderPassTypeInfo _name="invalid" _scope="Internal"/>)", "RenderPassTypeTable.TypeNameDuplicated" },
        // 줄이 이름으로 가리킨 것이 등록돼 있지 않다 — 기본 셰이더 칸 · 컴퓨트 셰이더 형식
        { R"(<RenderPassTypeInfo _name="Invalid" _scope="Internal"/><RenderPassTypeInfo _name="K" _scope="Internal" _defaultShader="_shaderNoSuchColumn"/>)", "RenderPassTypeTable.NameUnknown" },
        { R"(<RenderPassTypeInfo _name="Invalid" _scope="Internal"/><RenderPassTypeInfo _name="K" _scope="Internal" _execution="EngineCompute" _defaultShader="_shaderGPUCull" _computeShader="NoSuchShader"/>)",
          "RenderPassTypeTable.NameUnknown" },
        // 줄 사이 규칙 — 파이프라인 패스가 실행 원형을 고를 길이 없다, 빠지는 방법이 둘이다
        { R"(<RenderPassTypeInfo _name="Invalid" _scope="Internal"/><RenderPassTypeInfo _name="K" _scope="View"/>)", "RenderPassTypeTable.RuleBroken" },
        { R"(<RenderPassTypeInfo _name="Invalid" _scope="Internal"/><RenderPassTypeInfo _name="K" _scope="Internal" _flags="BypassesToSource | OmittedWhenOff"/>)", "RenderPassTypeTable.RuleBroken" },
        // 새 칸의 규칙 — 규칙은 뷰 패스만 받는다, 이름으로 읽는 풀스크린은 역할 계약이 없다
        { R"(<RenderPassTypeInfo _name="Invalid" _scope="Internal"/><RenderPassTypeInfo _name="K" _scope="Internal"><_listRule><item>DepthAttachment</item></_listRule></RenderPassTypeInfo>)",
          "RenderPassTypeTable.RuleBroken" },
        { R"(<RenderPassTypeInfo _name="Invalid" _scope="Internal"/><RenderPassTypeInfo _name="K" _scope="Internal" _flags="BindsInputsByName | HasInputContract"/>)", "RenderPassTypeTable.RuleBroken" },
        // 파이프라인 XML 밖의 씬 메시 줄은 적지 않는다(대신 그리는 슬롯은 `_depthPrimedSlot` 이 만든다)
        { R"(<RenderPassTypeInfo _name="Invalid" _scope="Internal"/><RenderPassTypeInfo _name="K" _scope="Internal" _flags="DrawsSceneMeshes"/>)", "RenderPassTypeTable.RuleBroken" },
        // 깊이 프리패스 뒤의 슬롯 — 깊이를 쓰는 뷰 패스만 받고, 슬롯의 이름은 줄 · 다른 슬롯과 겹치지 않는다
        { R"(<RenderPassTypeInfo _name="Invalid" _scope="Internal"/><RenderPassTypeInfo _name="K" _scope="View" _executor="Geometry" _defaultShader="_shaderTonemap" _flags="DrawsSceneMeshes" _depthPrimedSlot="S"/>)",
          "RenderPassTypeTable.RuleBroken" },
        { R"(<RenderPassTypeInfo _name="Invalid" _scope="Internal"/><RenderPassTypeInfo _name="K" _scope="View" _executor="Geometry" _defaultShader="_shaderTonemap" _flags="DrawsSceneMeshes | DepthWrite" _depthPrimedSlot="invalid"/>)",
          "RenderPassTypeTable.TypeNameDuplicated" },
        { R"(<RenderPassTypeInfo _name="Invalid" _scope="Internal"/><RenderPassTypeInfo _name="A" _scope="View" _executor="Geometry" _defaultShader="_shaderTonemap" _flags="DrawsSceneMeshes | DepthWrite" _depthPrimedSlot="S"/>)"
          R"(<RenderPassTypeInfo _name="B" _scope="View" _executor="Geometry" _defaultShader="_shaderTonemap" _flags="DrawsSceneMeshes | DepthWrite" _depthPrimedSlot="S"/>)",
          "RenderPassTypeTable.RuleBroken" },
        // 컴퓨트 구현이 받는 엔진 상수는 그 실행의 줄만, 꼭 적는다(빠지면 셰이더가 0 을 읽는다)
        { R"(<RenderPassTypeInfo _name="Invalid" _scope="Internal"/><RenderPassTypeInfo _name="K" _scope="View" _execution="GraphicsOrCompute" _defaultShader="_shaderPostBloom" _flags="HasInputContract | GenericFullscreen"/>)",
          "RenderPassTypeTable.RuleBroken" },
        { R"(<RenderPassTypeInfo _name="Invalid" _scope="Internal"/><RenderPassTypeInfo _name="K" _scope="Internal" _computeImplementationConstant="BloomParams"/>)", "RenderPassTypeTable.RuleBroken" },
        // 깃발 · 칸 이름의 오타는 읽기가 거절한다
        { R"(<RenderPassTypeInfo _name="Invalid" _scope="Internal"/><RenderPassTypeInfo _name="K" _scope="Internal" _flags="DepthTset"/>)", "Serialization.OrphanValue", "Serialization.UnknownEnumerator" },
        { R"(<RenderPassTypeInfo _name="Invalid" _scope="Internal"/><RenderPassTypeInfo _name="K" _scope="Internal" _shader="_shaderTonemap"/>)", "Serialization.OrphanValue" },
    };
} // namespace

/**
 * @brief [RenderPassTypeInfoTest] 위에 섞는 패스는 블렌드가 켜져 있고(UI · 안개 · 반사 · HDR UI 합성은 미리 곱한 알파), 덮어쓰는 출력 패스는 블렌드가 없다.
 *        결함이면 HDR UI 합성이 장면 출력 RT 를 덮어써 HDR 모니터에 장면이 검고 UI 만 남는다(블렌드 깃발 없이 프리멀티플라이 깃발만 적었던 결함)
 */
SW_TEST_CASE( RenderPassTypeInfoTest, BlendMatchesHowThePassDraws )
{
    SW_EXPECT_TRUE( RenderPassTypeInfo::find( "DisplayCompositeUI" ).getBlend() == RenderPassBlend::Premultiplied );
    SW_EXPECT_TRUE( RenderPassTypeInfo::find( "Canvas" ).getBlend() == RenderPassBlend::Premultiplied );
    SW_EXPECT_TRUE( RenderPassTypeInfo::find( "Fog" ).getBlend() == RenderPassBlend::Premultiplied );
    SW_EXPECT_TRUE( RenderPassTypeInfo::find( "ScreenSpaceReflection" ).getBlend() == RenderPassBlend::Premultiplied );
    SW_EXPECT_TRUE( RenderPassTypeInfo::find( "Transparent" ).getBlend() == RenderPassBlend::Straight );
    SW_EXPECT_TRUE( RenderPassTypeInfo::find( "Decal" ).getBlend() == RenderPassBlend::Straight );
    SW_EXPECT_TRUE( RenderPassTypeInfo::find( "DisplayEncodeHDR10" ).getBlend() == RenderPassBlend::None );
    SW_EXPECT_TRUE( RenderPassTypeInfo::find( "DisplayEncodeScRGB" ).getBlend() == RenderPassBlend::None );
    SW_EXPECT_TRUE( RenderPassTypeInfo::find( "Present" ).getBlend() == RenderPassBlend::None );
}

/**
 * @brief [RenderPassTypeInfoTest] 패스 셰이더가 읽어도 되는 역할은 입력 계약(필수 · 선택)과 기록 칸이다 — 쿠커 · 런타임 PSO 검사가 이 값과 `g_<Role>Index` 해석 하나를 본다
 * @details 변이: 표의 기본 기록 칸(`_defaultHistoryRole`, TAA 의 GBufferAlbedo)을 빼면 TAA 셰이더가 계약 밖을 읽는다고 쿠킹이 멈춰 둘째 단언이 진다. 이름 해석이 앞뒤 꼴을 보지 않으면 마지막 두 단언이 진다.
 */
SW_TEST_CASE( RenderPassTypeInfoTest, ReadableRolesComeFromTheContract )
{
    const auto hasRole = []( uint64 mask, EngineTextureRole role )
    { return ( ( mask >> static_cast<uint32>( role ) ) & 1u ) != 0; };
    const uint64 taa = RenderPassTypeInfo::find( "TAA" ).getReadableRoleMask();
    SW_EXPECT_TRUE( hasRole( taa, EngineTextureRole::SourceColor ) );
    SW_EXPECT_TRUE( hasRole( taa, EngineTextureRole::GBufferAlbedo ) );
    SW_EXPECT_FALSE( hasRole( taa, EngineTextureRole::Distortion ) );
    SW_EXPECT_EQUAL( RenderPassTypeInfo::kAnyRoleMask, RenderPassTypeInfo::find( "Shadow" ).getReadableRoleMask() ); // 계약 없는 메시 패스는 보지 않는다

    EngineTextureRole role = EngineTextureRole::Invalid;
    SW_EXPECT_TRUE( RenderPassInputSignature::tryParseRoleIndexVariable( "g_SceneDepthIndex", role ) );
    SW_EXPECT_TRUE( role == EngineTextureRole::SceneDepth );
    SW_EXPECT_FALSE( RenderPassInputSignature::tryParseRoleIndexVariable( "g_PlasmaIndex", role ) );
    SW_EXPECT_FALSE( RenderPassInputSignature::tryParseRoleIndexVariable( "SceneDepthIndex", role ) );
    // 프레임이 스스로 거는 칸(노출 · 그레이딩 LUT)은 첨부 역할이 아니다. 받으면 톤맵 셰이더의 g_AutoExposureIndex 가 계약 밖 읽기로 쿠킹 오류가 된다.
    SW_EXPECT_FALSE( RenderPassInputSignature::tryParseRoleIndexVariable( "g_AutoExposureIndex", role ) );
    SW_EXPECT_FALSE( RenderPassInputSignature::tryParseAttachmentRole( "ColorGradingLUT", role ) );
    SW_EXPECT_FALSE( RenderPassInputSignature::tryParseAttachmentRole( "Invalid", role ) );
    SW_EXPECT_TRUE( string_view{ RenderPassInputSignature::getEngineTextureRoleName( EngineTextureRole::Invalid ) } == "Invalid" );
}

/**
 * @brief [RenderPassTypeInfoTest] 깊이 프리패스는 모양을 바꾸는 머티리얼(정점 변형 · 컷오프 · 변위)을 머티리얼 셰이더로 그리고, 그림자를 끈 머티리얼도 빼지 않는다(그림자 패스만 뺀다)
 * @details 프리패스가 돈 프레임의 불투명 패스는 깊이를 쓰지 않아 프리패스에서 빠진 배치는 장면 깊이에 없다 — 정점 변형(지형)을 빼자 그 아래 물이 지형을 덮었다.
 *          변이: 정점 변형을 그림자 패스만으로 되돌리면 첫 단언이, 표의 그림자 줄에서 `excludedMaterialDefine` 을 빼면 그림자를 끈 머티리얼의 거르기 단언이, 등장 디더의 픽셀 스테이지를 빼면 마지막 단언이 진다.
 */
SW_TEST_CASE( RenderPassTypeInfoTest, DepthPrepassDrawsShapeChangingMaterialsWithTheirShader )
{
    const RenderPassTypeInfo& prepass = RenderPassTypeInfo::find( "DepthPrepass" );
    const RenderPassTypeInfo& shadow  = RenderPassTypeInfo::find( "Shadow" );
    const vector<string>      listDeform{ string( kMaterialVertexDeformDefine ) };
    const vector<string>      listDeformNoShadow{ string( kMaterialVertexDeformDefine ), string( kMaterialShadowCastOffDefine ) };
    const vector<string>      listDeformDither{ string( kMaterialVertexDeformDefine ), string( kAppearanceDitherDefine ) };
    const vector<string>      listPlain{};
    SW_EXPECT_TRUE( prepass.usesMaterialShaderForDepth( &listDeform ) );
    SW_EXPECT_TRUE( shadow.usesMaterialShaderForDepth( &listDeform ) );
    SW_EXPECT_TRUE( prepass.usesMaterialShaderForDepth( &listDeformNoShadow ) );
    SW_EXPECT_TRUE( prepass.getDefaultMaterialFilter().shouldDraw( &listDeformNoShadow ) );
    SW_EXPECT_FALSE( shadow.getDefaultMaterialFilter().shouldDraw( &listDeformNoShadow ) );
    SW_EXPECT_TRUE( shadow.getDefaultMaterialFilter().shouldDraw( &listDeform ) );
    SW_EXPECT_TRUE( shadow.getDefaultMaterialFilter().shouldDraw( nullptr ) ); // 머티리얼 없는 배치는 그림자를 드리운다
    SW_EXPECT_FALSE( prepass.usesMaterialShaderForDepth( &listPlain ) );
    SW_EXPECT_FALSE( prepass.hasMaterialDepthPixelStage( &listDeform ) );
    SW_EXPECT_TRUE( prepass.hasMaterialDepthPixelStage( &listDeformDither ) );
}

/**
 * @brief [RenderPassTypeInfoTest] 어느 메시 패스도 후처리 영역 머티리얼을 그리지 않고, 투명에는 디더 변형이 없다
 * @details 고정한 머티리얼의 PSO 미리 만들기가 쿠커와 다르게 답해 아무도 그리지 않고 굽지도 않는 변형을 찾았다(배포에서는 셰이더 없음 오류).
 *          변이: `MaterialPassFilter::shouldDraw` 의 후처리 줄을 빼면 패스 단언이, `RenderState::supportsFadeDither` 가 늘 참이면 끝 단언이 진다.
 */
SW_TEST_CASE( RenderPassTypeInfoTest, NoMeshPassDrawsPostProcessMaterials )
{
    const vector<string> listPostProcess{ string( kMaterialDomainPostProcessDefine ) };
    for ( const RenderPassTypeInfo& info : RenderPassTypeInfoTestInternal::getTypes() )
    {
        SW_EXPECT_FALSE( info.getDefaultMaterialFilter().shouldDraw( &listPostProcess ) );
    }
    SW_EXPECT_TRUE( RenderState::supportsFadeDither( BlendMode::Opaque ) );
    SW_EXPECT_FALSE( RenderState::supportsFadeDither( BlendMode::Transparent ) );
}

/**
 * @brief [RenderPassTypeInfoTest] 종류의 정체는 줄의 이름이다 — 리터럴 열쇠와 데이터에서 온 이름(대소문자 무시)이 같은 줄을 찾고, 빈 이름은 Invalid 줄이고, 표에 없는 이름은 줄이 없다
 * @details 변이: 이름 색인(`RenderPassTypeTable::postLoad`)의 정렬이 틀리면 줄마다 도는 첫 단언이, `RenderPassTypeKey` 가 빈 이름을 Invalid 로 보내지 않으면 다섯째 단언이 진다.
 */
SW_TEST_CASE( RenderPassTypeInfoTest, TypesAreFoundByNameKey )
{
    const vector<RenderPassTypeInfo>& listType = RenderPassTypeInfoTestInternal::getTypes();
    SW_EXPECT_TRUE( listType.size() > 80u ); // 배포 표를 못 읽어 하나도 안 본 채 지나가지 않게
    for ( const RenderPassTypeInfo& info : listType )
    {
        SW_EXPECT_TRUE( RenderPassTypeInfo::tryGet( hashed_string{ info.getName() } ) == &info );
        SW_EXPECT_TRUE( &listType[info.getIndex()] == &info );
        SW_EXPECT_TRUE( info.getNameKey() == hashed_string{ info.getName() } ); // PSO 저장소를 이 값으로 찾는다(`FramePSOManager::getEnginePSO`)
    }
    SW_EXPECT_TRUE( RenderPassTypeInfo::find( "GPUCull" ).isFramePass() );                                               // 리터럴 이름은 컴파일 때 해시가 된다
    SW_EXPECT_TRUE( &RenderPassTypeInfo::find( "GPUCull" ) == &RenderPassTypeInfo::find( hashed_string{ "gpucull" } ) ); // XML 의 철자는 대소문자를 가리지 않는다
    SW_EXPECT_TRUE( string_view{ RenderPassTypeInfo::find( hashed_string{} ).getName() } == "Invalid" );
    SW_EXPECT_TRUE( RenderPassTypeInfo::tryGet( hashed_string{ "NoSuchPassType" } ) == nullptr );
}

/**
 * @brief [RenderPassTypeInfoTest] 종류를 더할 때 고치는 곳은 표 XML 의 줄 하나다 — 코드에 없는 이름의 줄이 있는 원형(일반 풀스크린)과 등록된 이름(엔진 기본 에셋의 셰이더 칸)으로 선다
 * @details 변이: `RenderPassTypeTable::postLoad` 가 입력 계약 · 줄 번호 · 색인을 풀지 않으면 그 줄의 단언이 진다. 표를 코드의 목록과 맞대는 검사가 남아 있으면 모르는 이름 "Sepia" 에서 읽기가 진다.
 */
SW_TEST_CASE( RenderPassTypeInfoTest, TypeAddedInDataNeedsNoCode )
{
    RenderPassTypeTable table;
    SW_REQUIRE_TRUE( RenderPassTypeInfoTestInternal::loadTable(
        R"(<RenderPassTypeInfo _name="Invalid" _scope="Internal"/>
           <RenderPassTypeInfo _name="Sepia" _scope="View" _defaultShader="_shaderTonemap" _flags="HasInputContract | GenericFullscreen | BypassesToSource | PostChain">
               <_listRequiredInput><item>SourceColor</item></_listRequiredInput>
               <_listRule><item>DepthAttachment</item></_listRule>
           </RenderPassTypeInfo>)",
        table ) );
    const RenderPassTypeInfo* const pAdded = table.tryGet( "Sepia" );
    SW_REQUIRE_NOT_NULL( pAdded );
    SW_EXPECT_TRUE( pAdded == table.tryGet( hashed_string{ "sepia" } ) );
    SW_EXPECT_EQUAL( 1u, pAdded->getIndex() );
    SW_EXPECT_TRUE( pAdded->isViewPass() && pAdded->isGenericFullscreen() && pAdded->shouldBypassToSource() );
    SW_EXPECT_TRUE( pAdded->getInputContract().isRequired( EngineTextureRole::SourceColor ) );
    SW_EXPECT_FALSE( pAdded->getInputContract().hasRole( EngineTextureRole::SceneDepth ) );
    SW_EXPECT_EQUAL( 1u, pAdded->getColorTargetCount() );
    const EngineDefaultAssets& assets = engine::EngineScopeUtil::getSubsystem<EngineDefaultAssets>();
    SW_EXPECT_TRUE( pAdded->findDefaultShader( assets ) == &assets._shaderTonemap ); // 줄이 적은 이름이 그 칸을 가리킨다
    SW_EXPECT_TRUE( table.tryGet( "Tonemap" ) == nullptr );                          // 읽은 표에는 적은 줄만 있다(내장 줄이 없다)
    // 코드가 종류 이름으로 가르던 일도 줄이 고른다 — 새 이름이 톤맵 자리가 되고 파이프라인 규칙을 받는다
    SW_EXPECT_TRUE( pAdded->isTonemapStage() && pAdded->isPostChainOutput() == false );
    SW_EXPECT_TRUE( pAdded->hasRule( RenderPassRule::DepthAttachment ) );
    SW_EXPECT_FALSE( pAdded->hasRule( RenderPassRule::SwapchainLast ) );
}

/**
 * @brief [RenderPassTypeInfoTest] 코드가 종류 이름으로 가르던 일(`pass._type == "Sky"`)은 표의 칸이 고른다 — 배포 표에서 그 칸이 참인 종류가 전에 이름으로 견주던 종류와 같다
 * @details 변이: 표의 줄에서 깃발 · 규칙을 빼거나 다른 줄에 붙이면 그 줄의 단언이 진다(이름 비교를 칸으로 옮기며 받는 종류가 달라진 것을 잡는다).
 */
SW_TEST_CASE_EACH( RenderPassTypeInfoTest, TypesOnceComparedByNameAreColumns, kArrPassTypeBranchCase )
{
    uint32 trueCount{ 0 };
    for ( const RenderPassTypeInfo& info : RenderPassTypeInfoTestInternal::getTypes() )
    {
        const bool bExpected = RenderPassTypeInfoTestInternal::containsToken( param._pTypes, info.getName() );
        SW_EXPECT_TRUE_MSG( param._pQuery( info ) == bExpected, info.getName() );
        trueCount += bExpected ? 1u : 0u;
    }
    SW_EXPECT_TRUE_MSG( trueCount > 0u, param._pWhat ); // 기대 목록의 이름이 표에 없어 하나도 안 본 채 지나가지 않게
    SW_EXPECT_TRUE( string_view{ RenderPassTypeInfo::find( "ForwardOpaque" ).getDepthPrimedSlot().c_str() } == "ForwardOpaqueNoDepthWrite" );
}

/**
 * @brief [RenderPassTypeInfoTest] 깊이 프리패스 뒤의 슬롯 줄은 받는 줄의 칸 `_depthPrimedSlot` 하나가 만든다 — 칸은 받는 줄의 것이고 깊이 쓰기만 없다
 * @details 결함이면 손으로 적은 슬롯 줄이 받는 줄과 어긋난다(계약 · 가닥 머리카락 깃발 · 패스 define 이 빠진다).
 *          변이: `RenderPassTypeTable::postLoad` 가 줄을 만들지 않으면 첫 단언이, `DepthWrite` 를 끄지 않으면 깊이 단언이, 줄을 새로 지어 옮기면 define · 거르기 · 계약 단언이 진다.
 */
SW_TEST_CASE( RenderPassTypeInfoTest, DepthPrimedSlotRowComesFromItsSource )
{
    RenderPassTypeTable table;
    SW_REQUIRE_TRUE( RenderPassTypeInfoTestInternal::loadTable(
        R"(<RenderPassTypeInfo _name="Invalid" _scope="Internal"/>
           <RenderPassTypeInfo _name="Sepia" _scope="View" _executor="Geometry" _defaultShader="_shaderTonemap" _passDefine="SW_PASS_SEPIA=1" _excludedMaterialDefine="MATERIAL_FORWARD_ONLY"
                               _flags="HasInputContract | DepthTest | DepthWrite | DrawsSceneMeshes" _depthPrimedSlot="SepiaPrimed">
               <_listOptionalInput><item>ShadowMap</item></_listOptionalInput>
           </RenderPassTypeInfo>)",
        table ) );
    const RenderPassTypeInfo* const pSource = table.tryGet( "Sepia" );
    const RenderPassTypeInfo* const pSlot   = table.tryGet( "SepiaPrimed" );
    SW_REQUIRE_NOT_NULL( pSource );
    SW_REQUIRE_NOT_NULL( pSlot );
    SW_EXPECT_TRUE( pSlot->getTargetSourceType() == hashed_string{ "Sepia" } );
    SW_EXPECT_TRUE( pSlot->isViewPass() == false && pSlot->getDepthPrimedSlot().empty() );
    SW_EXPECT_TRUE( pSlot->usesDepthTest() && pSlot->writesDepth() == false );
    SW_EXPECT_TRUE( RenderPassTypeInfoTestAccess::getPassDefine( *pSlot ) == RenderPassTypeInfoTestAccess::getPassDefine( *pSource ) );
    SW_EXPECT_TRUE( pSlot->getDefaultMaterialFilter() == pSource->getDefaultMaterialFilter() );
    SW_EXPECT_TRUE( pSlot->getInputContract().hasRole( EngineTextureRole::ShadowMap ) );
}

/**
 * @brief [RenderPassTypeInfoTest] 틀린 표는 로드 시점에 오류다 — 빠진 칸, 겹친 이름, 등록되지 않은 이름, 줄 사이 규칙, 모르는 깃발 · 칸. 실패하면 표가 비어 코드 폴백이 없다
 * @details 표가 코드였을 때 static_assert 가 보던 규칙이다. 변이: `RenderPassTypeTable::validate` 에서 그 규칙을 빼면 그 줄의 읽기가 통과한다.
 */
SW_TEST_CASE_EACH( RenderPassTypeInfoTest, BrokenTableIsRejectedAtLoad, kArrBrokenPassTypeTable )
{
    SW_EXPECT_LOG( param._pExpectedID );
    if ( param._pExpectedCauseID != nullptr )
        SW_EXPECT_LOG( param._pExpectedCauseID );
    RenderPassTypeTable table;
    SW_EXPECT_FALSE_MSG( RenderPassTypeInfoTestInternal::loadTable( param._pTypes, table ), param._pTypes );
    SW_EXPECT_TRUE( table._listType.empty() );
}

/**
 * @brief [RenderPassTypeInfoTest] 외곽선 깊이 패스는 늘 머티리얼 셰이더로 껍질을 그리고, 픽셀을 버리는 변형(컷오프 · 등장 디더)만 픽셀 스테이지가 있다
 * @details 변이: 모양을 바꾸는 머티리얼만 갈아타게 하면 평범한 툰 머티리얼의 첫 단언이 진다 — 껍질이 밀리지 않아 외곽선 자리에 깊이가 없다.
 */
SW_TEST_CASE( RenderPassTypeInfoTest, MeshOutlineDepthDrawsTheShellWithTheMaterialShader )
{
    const RenderPassTypeInfo& outlineDepth = RenderPassTypeInfo::find( "MeshOutlineDepth" );
    const vector<string>      listOutline{ string( kMaterialOutlineDefine ) };
    const vector<string>      listCutoff{ string( kMaterialOutlineDefine ), string( kMaterialAlphaCutoffDefine ) };
    const vector<string>      listDither{ string( kMaterialOutlineDefine ), string( kAppearanceDitherDefine ) };
    SW_EXPECT_TRUE( outlineDepth.usesMaterialShaderForDepth( &listOutline ) );
    SW_EXPECT_FALSE( outlineDepth.hasMaterialDepthPixelStage( &listOutline ) );
    SW_EXPECT_TRUE( outlineDepth.hasMaterialDepthPixelStage( &listCutoff ) );
    SW_EXPECT_TRUE( outlineDepth.hasMaterialDepthPixelStage( &listDither ) );
    SW_EXPECT_TRUE( outlineDepth.getDefaultMaterialFilter().shouldDraw( &listOutline ) );
}

/**
 * @brief [RenderPassTypeInfoTest] 패스 표의 define 은 그 패스 기본 셰이더(와 include)의 `#if` 가 읽고, 보기 모드 define 은 binding_output.hlsli(와 include)의 `#if` 가 읽는다
 * @details 셰이더에 없는 이름도 오류 없이 컴파일된다. 패스 define 이 빠지면 같은 파일의 `#else` 커널(Present 가지 · EASU · 단일 정렬)이 구워지고, 보기 모드는 그림만 그대로다.
 *          변이: 표 XML 의 BloomUpsample 줄 `_passDefine` 을 "SW_PASS_BLOOM_UPSMPLE=1" 로, 보기 모드 LODFadeCode 를 "SW_VIEW_MODE_LOD_FADE_CODE=1" 로 바꾸면 각각 그 줄의 단언이 진다.
 */
SW_TEST_CASE( RenderPassTypeInfoTest, PassAndViewModeDefinesAreReadByTheirShaders )
{
    using Internal                                = RenderPassTypeInfoTestInternal;
    const unique_ptr<EngineDefaultAssets> pAssets = EngineDefaultAssets::load();
    SW_REQUIRE_NOT_NULL( pAssets.get() );
    uint32 passDefineCount = 0;
    for ( const RenderPassTypeInfo& info : Internal::getTypes() )
    {
        if ( RenderPassTypeInfoTestAccess::getPassDefine( info ).empty() )
            continue;
        SW_REQUIRE_TRUE( info.hasDefaultShader() ); // 패스 define 은 표의 셰이더에 붙는다 — 아래 역참조의 전제다
        ++passDefineCount;
        Internal::expectDefineUsed( info.findDefaultShader( *pAssets )->get(), RenderPassTypeInfoTestAccess::getPassDefine( info ), "pass type" );
    }
    SW_EXPECT_TRUE( passDefineCount > 20u ); // 표를 못 읽어 하나도 안 본 채 지나가지 않게

    uint32 viewModeDefineCount = 0;
    for ( const RenderViewMode renderViewMode : EnumRange<RenderViewMode>{} )
    {
        const RenderViewModeInfo& info = RenderViewModeInfo::find( renderViewMode );
        if ( info._pShaderDefine == nullptr )
            continue;
        ++viewModeDefineCount;
        Internal::expectDefineUsed( "engine/shaders/binding/binding_output.hlsli", info._pShaderDefine, EnumNameCache::getEnumName( renderViewMode ) );
    }
    SW_EXPECT_TRUE( viewModeDefineCount > 10u );
}

/**
 * @brief [RenderPassTypeInfoTest] 파이프라인 패스가 적은 define(`_listPermutation`)은 모두 어느 셰이더 원본에 낱말로 있는 이름이다
 * @details 아무 셰이더도 읽지 않는 define 은 그림을 바꾸지 않으면서 그 패스가 그리는 머티리얼 변형(요청 · 바이너리 · PSO)을 한 벌 더 만든다. 포워드 계열의 불투명 · 반투명 패스가
 *          그런 표지 define 을 하나씩 적어 배포 열거 97,465 개 가운데 42,432 개가 같은 글의 다른 해시였다. 유니티가 셰이더에 선언(`#pragma multi_compile`)이 없는 키워드로는 변형을 만들지 않는 자리다.
 *          값 define(가중 누적의 무게 상한)은 `#if` 가 아닌 식에서 읽으므로 위 케이스와 달리 글 전체에서 찾고, 머티리얼 셰이더가 읽는 이름도 있어 패스 셰이더만 보지 않는다.
 *          변이: 파이프라인 패스의 `_listPermutation` 에 `<item>SW_FORWARD=1</item>` 을 더하면 진다.
 */
SW_TEST_CASE( RenderPassTypeInfoTest, PipelinePassDefinesAreReadBySomeShader )
{
    using Internal                  = RenderPassTypeInfoTestInternal;
    const AbsolutePath& contentRoot = engine::EngineScopeUtil::getSubsystem<AssetPaths>().getRootFolderPath();
    vector<string>      listShaderText;
    for ( const utf8* pExtension : { ".hlsl", ".hlsli" } )
    {
        vector<AbsolutePath> listShaderFile;
        SW_REQUIRE_TRUE( AssetPaths::collectContentFiles( contentRoot, pExtension, listShaderFile ) );
        for ( const AbsolutePath& shaderFile : listShaderFile )
        {
            string text;
            SW_REQUIRE_TRUE_MSG( FileUtil::readTextFile( shaderFile, text ).has_value(), shaderFile.str().c_str() );
            listShaderText.push_back( std::move( text ) );
        }
    }
    SW_REQUIRE_TRUE( listShaderText.size() > 50u ); // 원본을 못 모은 채 모든 define 이 "읽지 않는다" 로 지지 않게

    unordered_set<string> uniqueCheckedName; // 물려받은 패스가 파이프라인마다 같은 이름을 되풀이한다 — 이름마다 한 번만 찾는다
    for ( const string& id : test::RenderPipelineTestUtil::collectPipelineIDs( true ) )
    {
        RenderPipelineAsset asset;
        SW_REQUIRE_TRUE_MSG( asset.load( AssetID{ string_view( id ) }, SerializeFormat::XML ), id.c_str() );
        for ( const vector<RenderGraphPassDesc>* pListPass : { &asset.getDesc()._listPass, &asset.getDesc()._listFramePass } )
        {
            for ( const RenderGraphPassDesc& pass : *pListPass )
            {
                for ( const string& define : pass._listPermutation )
                {
                    const string_view name = Internal::getDefineName( define );
                    if ( uniqueCheckedName.insert( string( name ) ).second == false )
                        continue;
                    bool bRead = false;
                    for ( const string& text : listShaderText )
                    {
                        bRead = bRead || Internal::containsToken( text, name );
                    }
                    fixed_string<constant::buffer::kMax512> message;
                    formatstring( message, "%# pass '%#': no shader source reads the define '%#' - it only duplicates the variants this pass draws", id, pass._name.c_str(), name );
                    SW_EXPECT_TRUE_MSG( bRead, message );
                }
            }
        }
    }
    SW_EXPECT_TRUE( uniqueCheckedName.size() > 10u ); // 파이프라인을 못 읽어 하나도 안 본 채 지나가지 않게
}

/**
 * @brief [RenderPassTypeInfoTest] 반투명 목록을 그리는 패스는 반투명 머티리얼(`MATERIAL_BLEND_TRANSLUCENT`)만, 나머지 메시 패스는 그 밖의 머티리얼만 만난다
 * @details 쿠커가 이 판정 없이 모든 메시 패스에 모든 머티리얼을 곱해 런타임이 만들지 않는 변형(유리의 G버퍼 · 그림자, 불투명 머티리얼의 가중 누적)을 구웠다.
 *          런타임은 배치 목록이 달라 그 곱을 만나지 않는다(`MaterialPSOVariantManager::ensureMaterialPSOs`). 변이: `shouldDrawBatchListOf` 가 늘 참이면 거짓 단언이 모두 진다.
 */
SW_TEST_CASE( RenderPassTypeInfoTest, MeshPassDrawsOnlyItsBatchList )
{
    const vector<string> listTranslucent{ string( kMaterialTranslucentDefine ) };
    const vector<string> listCutoff{ string( kMaterialAlphaCutoffDefine ) };
    for ( const hashed_string transparentType : std::initializer_list<hashed_string>{ "Transparent", "WeightedTransparent", "Distortion" } )
    {
        const RenderPassTypeInfo& info = RenderPassTypeInfo::find( transparentType );
        SW_EXPECT_TRUE( info.shouldDrawBatchListOf( &listTranslucent ) );
        SW_EXPECT_FALSE( info.shouldDrawBatchListOf( &listCutoff ) );
        SW_EXPECT_FALSE( info.shouldDrawBatchListOf( nullptr ) ); // 머티리얼 없는 배치는 불투명 목록이다
    }
    for ( const hashed_string opaqueType : std::initializer_list<hashed_string>{ "Shadow", "DepthPrepass", "ForwardOpaque", "GBuffer", "MeshOutline" } )
    {
        const RenderPassTypeInfo& info = RenderPassTypeInfo::find( opaqueType );
        SW_EXPECT_FALSE( info.shouldDrawBatchListOf( &listTranslucent ) );
        SW_EXPECT_TRUE( info.shouldDrawBatchListOf( &listCutoff ) );
        SW_EXPECT_TRUE( info.shouldDrawBatchListOf( nullptr ) );
    }
}

/**
 * @brief [RenderPassTypeInfoTest] 패스 자신의 셰이더로 그리는 배치는 머티리얼 define 가운데 깊이 패스의 등장 디더만 받고, 머티리얼 셰이더로 그리는 배치는 모두 받는다
 * @details 패스 셰이더(shadow_depth.hlsl · highlight_outline.hlsl)는 머티리얼 코드를 품지 않아 나머지 define 은 글을 바꾸지 않는다. 모두 얹던 때는 같은 바이트코드를 머티리얼 변형마다
 *          다른 해시로 구웠다(형식마다 2,916 요청 가운데 1,168). 런타임 PSO 변형과 쿠커가 `mergeMaterialDefines` 하나로 합친다.
 *          변이: `mergeMaterialDefines` 가 늘 모두 얹으면 그림자 · 강조의 거짓 단언이, 등장 디더를 받지 않으면 깊이 패스의 디더 단언이 진다.
 */
SW_TEST_CASE( RenderPassTypeInfoTest, PassShaderBatchesTakeOnlyTheFadeDither )
{
    const string         materialCount = MaterialPermutation::makeTextureCountDefine( 4 );
    const vector<string> listPass{ "SW_PASS_TEST=1", MaterialPermutation::makeTextureCountDefine( 0 ) };
    const vector<string> listPassDither{ "SW_PASS_TEST=1", MaterialPermutation::makeTextureCountDefine( 0 ), string( kAppearanceDitherDefine ) };
    const vector<string> listPlain{ materialCount, "MATERIAL_PATTERN_WOOD=1" };
    const vector<string> listDither{ materialCount, "MATERIAL_PATTERN_WOOD=1", string( kAppearanceDitherDefine ) };
    const vector<string> listCutoff{ materialCount, string( kMaterialAlphaCutoffDefine ) };
    for ( const hashed_string depthType : std::initializer_list<hashed_string>{ "Shadow", "DepthPrepass" } )
    {
        const RenderPassTypeInfo& info       = RenderPassTypeInfo::find( depthType );
        vector<string>            listDefine = listPass;
        SW_EXPECT_FALSE( info.mergeMaterialDefines( listPlain, listDefine ) );
        SW_EXPECT_TRUE( listDefine == listPass );
        SW_EXPECT_TRUE( info.mergeMaterialDefines( listDither, listDefine ) );
        SW_EXPECT_TRUE( listDefine == listPassDither ); // 칸 수는 패스의 0 그대로다 — 패스 셰이더는 머티리얼 칸을 읽지 않는다
        // 컷오프는 머티리얼 셰이더로 그리므로 모두 받는다(칸 수가 머티리얼 값으로 바뀐다).
        const vector<string> listCutoffMerged{ "SW_PASS_TEST=1", materialCount, string( kMaterialAlphaCutoffDefine ) };
        listDefine = listPass;
        SW_EXPECT_TRUE( info.mergeMaterialDefines( listCutoff, listDefine ) );
        SW_EXPECT_TRUE( listDefine == listCutoffMerged );
    }
    // 인스턴스 강조는 깊이만 쓰는 패스가 아니라 디더도 받지 않는다(셰이더가 늘 켠다 — highlight_outline.hlsl).
    for ( const hashed_string highlightType : std::initializer_list<hashed_string>{ "HighlightOutline", "HighlightSense", "HighlightOccludedMask", "HighlightOccluded" } )
    {
        vector<string> listDefine = listPass;
        SW_EXPECT_FALSE( RenderPassTypeInfo::find( highlightType ).mergeMaterialDefines( listDither, listDefine ) );
        SW_EXPECT_TRUE( listDefine == listPass );
    }
    const vector<string> listForwardMerged{ "SW_PASS_TEST=1", materialCount, "MATERIAL_PATTERN_WOOD=1", string( kAppearanceDitherDefine ) };
    vector<string>       listForward = listPass;
    SW_EXPECT_TRUE( RenderPassTypeInfo::find( "ForwardOpaque" ).mergeMaterialDefines( listDither, listForward ) );
    SW_EXPECT_TRUE( listForward == listForwardMerged );
}

/**
 * @brief [RenderPassTypeInfoTest] 표만으로 PSO 를 만드는 엔진 슬롯은 내부 슬롯 · 프레임 패스뿐이다 — 뷰 패스 종류(여러 번 두는 그림자 포함)는 선언한 파이프라인의 패스로만 돈다
 * @details 런타임(`FramePSOManager::createPassPSOs`)과 쿠커의 표 단계가 이 판정을 함께 본다. 그림자 · G버퍼 · 깊이 프리패스가 참이면 그 패스가 없는 파이프라인이 PSO 와 머티리얼 변형을 그리지 않으면서 만든다.
 *          변이: `hasEngineGraphicsSlot` 이 `View` 범위만 보면 그림자 단언이, 범위를 보지 않으면 G버퍼 · 깊이 프리패스 단언이, 포맷 근거를 보지 않으면 불투명 · 내부 슬롯의 거짓 단언이 진다.
 */
SW_TEST_CASE( RenderPassTypeInfoTest, OnlyEngineSlotsHavePSOsWithoutAPass )
{
    for ( const hashed_string passOnlyType : std::initializer_list<hashed_string>{ "Shadow", "GBuffer", "DepthPrepass","ForwardOpaque", "Transparent", "MeshOutline", "MeshOutlineDepth", "Distortion", "Lighting", "Present" } )
    {
        SW_EXPECT_FALSE( RenderPassTypeInfo::find( passOnlyType ).hasEngineGraphicsSlot( true ) );
    }
    for ( const hashed_string slotType : std::initializer_list<hashed_string>{ "ShadowCacheRestore", "AutoExposure", "DepthHistory" } )
    {
        SW_EXPECT_TRUE( RenderPassTypeInfo::find( slotType ).hasEngineGraphicsSlot( false ) );
    }
    // 깊이 프리패스 뒤의 불투명 슬롯은 컬러 포맷을 대신 그리는 패스의 선언에서 받는다 — 선언이 없는 파이프라인에는 없다.
    SW_EXPECT_TRUE( RenderPassTypeInfo::find( "ForwardOpaqueNoDepthWrite" ).hasEngineGraphicsSlot( true ) );
    SW_EXPECT_FALSE( RenderPassTypeInfo::find( "ForwardOpaqueNoDepthWrite" ).hasEngineGraphicsSlot( false ) );
    SW_EXPECT_FALSE( RenderPassTypeInfo::find( "GPUCull" ).hasEngineGraphicsSlot( true ) ); // 컴퓨트 PSO 는 이 판정 밖이다
}

/**
 * @brief [RenderPassTypeInfoTest] 머티리얼 표지(`MATERIAL_TAG_…`)는 셰이더 컴파일 define 에 들지 않는다 — 표지만 다른 머티리얼이 같은 목록을 내고, 셰이더 원본의 `#if` 는 표지를 묻지 않는다
 * @details 표지는 패스 거르기와 렌더러만 읽는다(외곽선 · 그림자 끔 · 순서 무관 · meshlet 컬링). 얹던 때는 표지만 다른 머티리얼이 같은 바이트코드를 다른 해시로 요청했다(형식마다 1,498 요청 가운데 128).
 *          셰이더는 표지를 받지 못해 `#if defined( MATERIAL_TAG_… )` 는 늘 거짓이다 — 원본에 그런 줄이 있으면 진다(읽어야 하는 값은 그 머리 없이 적는다).
 *          변이: `mergeMaterialDefines` 가 `MaterialPermutation::isMaterialTag` 를 보지 않으면 첫 묶음이, 셰이더에 `#if defined( MATERIAL_TAG_OUTLINE )` 을 적으면 끝 묶음이 진다.
 */
SW_TEST_CASE( RenderPassTypeInfoTest, MaterialTagsNeverReachTheShader )
{
    SW_EXPECT_TRUE( MaterialPermutation::isMaterialTag( kMaterialOutlineDefine ) );
    SW_EXPECT_TRUE( MaterialPermutation::isMaterialTag( kMaterialShadowCastOffDefine ) );
    SW_EXPECT_TRUE( MaterialPermutation::isMaterialTag( kMaterialOrderIndependentDefine ) );
    SW_EXPECT_TRUE( MaterialPermutation::isMaterialTag( kMaterialMeshletCullingDefine ) );
    SW_EXPECT_FALSE( MaterialPermutation::isMaterialTag( kMaterialAlphaCutoffDefine ) );
    SW_EXPECT_FALSE( MaterialPermutation::isMaterialTag( kAppearanceDitherDefine ) );

    const string         materialCount = MaterialPermutation::makeTextureCountDefine( 2 );
    const vector<string> listPass{ "SW_PASS_TEST=1", MaterialPermutation::makeTextureCountDefine( 0 ) };
    const vector<string> listPlain{ materialCount, "MATERIAL_PATTERN_WOOD=1" };
    const vector<string> listTagged{ materialCount, "MATERIAL_PATTERN_WOOD=1", string( kMaterialOutlineDefine ), string( kMaterialShadowCastOffDefine ) };
    const vector<string> listMerged{ "SW_PASS_TEST=1", materialCount, "MATERIAL_PATTERN_WOOD=1" };
    for ( const hashed_string materialType : std::initializer_list<hashed_string>{ "ForwardOpaque", "GBuffer", "MeshOutline" } )
    {
        const RenderPassTypeInfo& info       = RenderPassTypeInfo::find( materialType );
        vector<string>            listDefine = listPass;
        SW_EXPECT_TRUE( info.mergeMaterialDefines( listTagged, listDefine ) );
        SW_EXPECT_TRUE( listDefine == listMerged );
        vector<string> listPlainDefine = listPass;
        SW_EXPECT_TRUE( info.mergeMaterialDefines( listPlain, listPlainDefine ) );
        SW_EXPECT_TRUE( listPlainDefine == listDefine );
    }
    // 표지만 다른 머티리얼은 패스의 define 을 바꾸지 않는다(칸 수가 패스와 같은 0 — 셰이더가 같으면 변형을 만들 것이 없다).
    const vector<string> listOnlyTag{ MaterialPermutation::makeTextureCountDefine( 0 ), string( kMaterialMeshletCullingDefine ) };
    vector<string>       listUnchanged = listPass;
    SW_EXPECT_FALSE( RenderPassTypeInfo::find( "ForwardOpaque" ).mergeMaterialDefines( listOnlyTag, listUnchanged ) );
    SW_EXPECT_TRUE( listUnchanged == listPass );
    SW_EXPECT_TRUE( MaterialPermutation::makeShaderDefines( listTagged ) == listPlain );
    // 거르기는 표지를 그대로 읽는다.
    SW_EXPECT_FALSE( RenderPassTypeInfo::find( "Shadow" ).getDefaultMaterialFilter().shouldDraw( &listTagged ) );
    SW_EXPECT_TRUE( RenderPassTypeInfo::find( "DepthPrepass" ).getDefaultMaterialFilter().shouldDraw( &listTagged ) );
    SW_EXPECT_TRUE( RenderPassTypeInfo::find( "MeshOutline" ).getDefaultMaterialFilter().shouldDraw( &listTagged ) );
    SW_EXPECT_FALSE( RenderPassTypeInfo::find( "MeshOutline" ).getDefaultMaterialFilter().shouldDraw( &listPlain ) );

    const AbsolutePath& contentRoot     = engine::EngineScopeUtil::getSubsystem<AssetPaths>().getRootFolderPath();
    uint32              shaderFileCount = 0;
    for ( const utf8* pExtension : { ".hlsl", ".hlsli" } )
    {
        vector<AbsolutePath> listShaderFile;
        SW_REQUIRE_TRUE( AssetPaths::collectContentFiles( contentRoot, pExtension, listShaderFile ) );
        for ( const AbsolutePath& shaderFile : listShaderFile )
        {
            string text;
            SW_REQUIRE_TRUE_MSG( FileUtil::readTextFile( shaderFile, text ).has_value(), shaderFile.str().c_str() );
            ++shaderFileCount;
            size_t begin = 0;
            while ( begin < text.size() )
            {
                const size_t      newline = text.find( '\n', begin );
                const size_t      end     = newline == string::npos ? text.size() : newline;
                const string_view line( text.data() + begin, end - begin );
                begin                     = end + 1;
                const size_t      first   = line.find_first_not_of( " \t" );
                const string_view trimmed = first == string_view::npos ? string_view{} : line.substr( first );
                const bool        bCondition = trimmed.substr( 0, 3 ) == "#if" || trimmed.substr( 0, 5 ) == "#elif"; // #if · #ifdef · #ifndef · #elif
                if ( bCondition && trimmed.find( kMaterialTagPrefix ) != string_view::npos )
                {
                    fixed_string<constant::buffer::kMax512> message;
                    formatstring( message, "%# tests a material tag in '%#' - tags never reach the shader, name a define the shader reads without the %# prefix", shaderFile.str(), trimmed,
                                     kMaterialTagPrefix );
                    SW_EXPECT_TRUE_MSG( false, message );
                }
            }
        }
    }
    SW_EXPECT_TRUE( shaderFileCount > 50u ); // 원본을 못 모은 채 지나가지 않게
}

SW_TEST_FILE_END()
