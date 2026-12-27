// RenderPassKindInfo — 패스 표의 PSO 기본 블렌드 · 입력 계약 · 셰이더 define 이 그 패스가 그리는 방식과 셰이더 철자에 맞는다(nogpu).
#include "pch.h"
#include "Core/Base/CharUtil.h"
#include "Core/Container/EnumArray.h"
#include "Core/Container/unordered_set.h"
#include "Core/String/fixed_string.h"

#include "Engine/System/Config/EngineDefaultAssets.h"
#include "Engine/Data/Content/AssetIO.h"
#include "Engine/Rendering/Graphics/View/RenderViewMode.h"
#include "Engine/Rendering/Renderer/Pipeline/RenderPassKindInfo.h"

#include "Foundation/Reflection/EnumNameCache.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Engine/Rendering/Renderer/Pipeline/RenderPipelineTestUtil.h"

SW_TEST_FILE_BEGIN( TestRenderPassKindInfo )

using namespace sw;

namespace
{
    /** @brief 셰이더 전처리 줄에서 define 이름을 찾는 도우미입니다. 이름이 C++ 문자열과 HLSL 두 곳에 있고 "정의되지 않음" 도 합법이라 철자가 어긋나도 컴파일된다. */
    struct RenderPassKindInfoTestInternal
    {
        /** @brief "SW_PASS_X=1" 의 이름 부분입니다. */
        static string_view getDefineName( string_view define ) { return define.substr( 0, define.find( '=' ) ); }

        /** @brief @p text 에 @p name 이 낱말 하나로 있는지 봅니다. SW_VIEWMODE_LODFADE 가 더 긴 이름 안에서 맞으면 안 된다. */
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
            formatTruncated( message, "%# define '%#' is not tested by any #if in %# or its includes", owner, name, assetPath );
            SW_EXPECT_TRUE_MSG( containsToken( preprocessorText, name ), message );
        }
    };
} // namespace

/**
 * @brief [RenderPassKindInfoTest] 위에 섞는 패스는 블렌드가 켜져 있고(UI · 안개 · 반사 · HDR UI 합성은 미리 곱한 알파), 덮어쓰는 출력 패스는 블렌드가 없다.
 *        결함이면 HDR UI 합성이 장면 출력 RT 를 덮어써 HDR 모니터에 장면이 검고 UI 만 남는다(블렌드 깃발 없이 프리멀티플라이 깃발만 적었던 결함)
 */
SW_TEST_CASE( RenderPassKindInfoTest, BlendMatchesHowThePassDraws )
{
    SW_EXPECT_TRUE( RenderPassKindInfo::find( "DisplayCompositeUI" ).getBlend() == RenderPassBlend::Premultiplied );
    SW_EXPECT_TRUE( RenderPassKindInfo::find( "Canvas" ).getBlend() == RenderPassBlend::Premultiplied );
    SW_EXPECT_TRUE( RenderPassKindInfo::find( "Fog" ).getBlend() == RenderPassBlend::Premultiplied );
    SW_EXPECT_TRUE( RenderPassKindInfo::find( "ScreenSpaceReflection" ).getBlend() == RenderPassBlend::Premultiplied );
    SW_EXPECT_TRUE( RenderPassKindInfo::find( "Transparent" ).getBlend() == RenderPassBlend::Straight );
    SW_EXPECT_TRUE( RenderPassKindInfo::find( "Decal" ).getBlend() == RenderPassBlend::Straight );
    SW_EXPECT_TRUE( RenderPassKindInfo::find( "DisplayEncodeHDR10" ).getBlend() == RenderPassBlend::None );
    SW_EXPECT_TRUE( RenderPassKindInfo::find( "DisplayEncodeScRGB" ).getBlend() == RenderPassBlend::None );
    SW_EXPECT_TRUE( RenderPassKindInfo::find( "Present" ).getBlend() == RenderPassBlend::None );
}

/**
 * @brief [RenderPassKindInfoTest] 패스 셰이더가 읽어도 되는 역할은 입력 계약(필수 · 선택)과 기록 칸이다 — 쿠커 · 런타임 PSO 검사가 이 값과 `g_<Role>Index` 해석 하나를 본다
 * @details 변이: 표의 기본 기록 칸(`_defaultHistoryRole`, TAA 의 GBufferAlbedo)을 빼면 TAA 셰이더가 계약 밖을 읽는다고 쿠킹이 멈춰 둘째 단언이 진다. 이름 해석이 앞뒤 꼴을 보지 않으면 마지막 두 단언이 진다.
 */
SW_TEST_CASE( RenderPassKindInfoTest, ReadableRolesComeFromTheContract )
{
    const auto hasRole = []( uint64 mask, EngineTextureRole role )
    { return ( ( mask >> static_cast<uint32>( role ) ) & 1u ) != 0; };
    const uint64 taa = RenderPassKindInfo::find( "TAA" ).getReadableRoleMask();
    SW_EXPECT_TRUE( hasRole( taa, EngineTextureRole::SourceColor ) );
    SW_EXPECT_TRUE( hasRole( taa, EngineTextureRole::GBufferAlbedo ) );
    SW_EXPECT_FALSE( hasRole( taa, EngineTextureRole::Distortion ) );
    SW_EXPECT_EQUAL( RenderPassKindInfo::kAnyRoleMask, RenderPassKindInfo::find( "Shadow" ).getReadableRoleMask() ); // 계약 없는 메시 패스는 보지 않는다

    EngineTextureRole role = EngineTextureRole::Invalid;
    SW_EXPECT_TRUE( tryParseRoleIndexVariable( "g_SceneDepthIndex", role ) );
    SW_EXPECT_TRUE( role == EngineTextureRole::SceneDepth );
    SW_EXPECT_FALSE( tryParseRoleIndexVariable( "g_PlasmaIndex", role ) );
    SW_EXPECT_FALSE( tryParseRoleIndexVariable( "SceneDepthIndex", role ) );
    // 프레임이 스스로 거는 칸(노출 · 그레이딩 LUT)은 첨부 역할이 아니다. 받으면 톤맵 셰이더의 g_AutoExposureIndex 가 계약 밖 읽기로 쿠킹 오류가 된다.
    SW_EXPECT_FALSE( tryParseRoleIndexVariable( "g_AutoExposureIndex", role ) );
    SW_EXPECT_FALSE( tryParseAttachmentRole( "ColorGradingLUT", role ) );
    SW_EXPECT_FALSE( tryParseAttachmentRole( "Invalid", role ) );
    SW_EXPECT_TRUE( string_view{ getEngineTextureRoleName( EngineTextureRole::Invalid ) } == "Invalid" );
}

/**
 * @brief [RenderPassKindInfoTest] 깊이 프리패스는 모양을 바꾸는 머티리얼(정점 변형 · 컷오프 · 변위)을 머티리얼 셰이더로 그리고, 그림자를 끈 머티리얼도 빼지 않는다(그림자 패스만 뺀다)
 * @details 프리패스가 돈 프레임의 불투명 패스는 깊이를 쓰지 않아 프리패스에서 빠진 배치는 장면 깊이에 없다 — 정점 변형(지형)을 빼자 그 아래 물이 지형을 덮었다.
 *          변이: 정점 변형을 그림자 패스만으로 되돌리면 첫 단언이, 표의 그림자 줄에서 `excludedMaterialDefine` 을 빼면 그림자를 끈 머티리얼의 거르기 단언이, 등장 디더의 픽셀 스테이지를 빼면 마지막 단언이 진다.
 */
SW_TEST_CASE( RenderPassKindInfoTest, DepthPrepassDrawsShapeChangingMaterialsWithTheirShader )
{
    const RenderPassKindInfo& prepass = RenderPassKindInfo::find( "DepthPrepass" );
    const RenderPassKindInfo& shadow  = RenderPassKindInfo::find( "Shadow" );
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
 * @brief [RenderPassKindInfoTest] 어느 메시 패스도 후처리 영역 머티리얼을 그리지 않고, 투명에는 디더 변형이 없다
 * @details 고정한 머티리얼의 PSO 미리 만들기가 쿠커와 다르게 답해 아무도 그리지 않고 굽지도 않는 변형을 찾았다(배포에서는 셰이더 없음 오류).
 *          변이: `MaterialPassFilter::shouldDraw` 의 후처리 줄을 빼면 패스 단언이, `supportsFadeDither` 가 늘 참이면 끝 단언이 진다.
 */
SW_TEST_CASE( RenderPassKindInfoTest, NoMeshPassDrawsPostProcessMaterials )
{
    const vector<string> listPostProcess{ string( kMaterialDomainPostProcessDefine ) };
    for ( const RenderPassKindInfo& info : kRenderPassKindTable._arrRow )
    {
        SW_EXPECT_FALSE( info.getDefaultMaterialFilter().shouldDraw( &listPostProcess ) );
    }
    SW_EXPECT_TRUE( supportsFadeDither( BlendMode::Opaque ) );
    SW_EXPECT_FALSE( supportsFadeDither( BlendMode::Transparent ) );
}

/**
 * @brief [RenderPassKindInfoTest] 종류의 정체는 줄의 이름이다 — 리터럴 열쇠와 데이터에서 온 이름(대소문자 무시)이 같은 줄을 찾고, 빈 이름은 Invalid 줄이고, 표에 없는 이름은 줄이 없다
 * @details 변이: 이름 색인(`RenderPassKindTable::makeNameIndex`)의 정렬이 틀리면 줄마다 도는 첫 단언이, `RenderPassKindKey` 가 빈 이름을 Invalid 로 보내지 않으면 넷째 단언이 진다.
 */
SW_TEST_CASE( RenderPassKindInfoTest, KindsAreFoundByNameKey )
{
    for ( const RenderPassKindInfo& info : kRenderPassKindTable._arrRow )
    {
        SW_EXPECT_TRUE( RenderPassKindInfo::tryGet( hashed_string{ info.getName() } ) == &info );
        SW_EXPECT_TRUE( &kRenderPassKindTable._arrRow[info.getIndex()] == &info );
    }
    static_assert( RenderPassKindInfo::find( "GPUCull" ).isFramePass(), "리터럴 이름은 컴파일 때 줄을 찾는다" );
    SW_EXPECT_TRUE( &RenderPassKindInfo::find( "GPUCull" ) == &RenderPassKindInfo::find( hashed_string{ "gpucull" } ) ); // XML 의 철자는 대소문자를 가리지 않는다
    SW_EXPECT_TRUE( &RenderPassKindInfo::find( hashed_string{} ) == &kRenderPassKindTable._arrRow[0] );
    SW_EXPECT_TRUE( RenderPassKindInfo::tryGet( hashed_string{ "NoSuchPassKind" } ) == nullptr );
}

/**
 * @brief [RenderPassKindInfoTest] 외곽선 깊이 패스는 늘 머티리얼 셰이더로 껍질을 그리고, 픽셀을 버리는 변형(컷오프 · 등장 디더)만 픽셀 스테이지가 있다
 * @details 변이: 모양을 바꾸는 머티리얼만 갈아타게 하면 평범한 툰 머티리얼의 첫 단언이 진다 — 껍질이 밀리지 않아 외곽선 자리에 깊이가 없다.
 */
SW_TEST_CASE( RenderPassKindInfoTest, MeshOutlineDepthDrawsTheShellWithTheMaterialShader )
{
    const RenderPassKindInfo& outlineDepth = RenderPassKindInfo::find( "MeshOutlineDepth" );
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
 * @brief [RenderPassKindInfoTest] 패스 표의 define 은 그 패스 기본 셰이더(와 include)의 `#if` 가 읽고, 보기 모드 define 은 binding_output.hlsli(와 include)의 `#if` 가 읽는다
 * @details 셰이더에 없는 이름도 오류 없이 컴파일된다. 패스 define 이 빠지면 같은 파일의 `#else` 커널(Present 가지 · EASU · 단일 정렬)이 구워지고, 보기 모드는 그림만 그대로다.
 *          변이: kPassBloomUpsampleDefine 을 "SW_PASS_BLOOM_UPSMPLE=1" 로, 보기 모드 LODFadeCode 를 "SW_VIEWMODE_LODFADECODE=1" 로 바꾸면 각각 그 줄의 단언이 진다.
 */
SW_TEST_CASE( RenderPassKindInfoTest, PassAndViewModeDefinesAreReadByTheirShaders )
{
    using Internal                                = RenderPassKindInfoTestInternal;
    const unique_ptr<EngineDefaultAssets> pAssets = EngineDefaultAssets::load();
    SW_REQUIRE_NOT_NULL( pAssets.get() );
    uint32 passDefineCount = 0;
    for ( const RenderPassKindInfo& info : kRenderPassKindTable._arrRow )
    {
        if ( info.getPassDefine() == nullptr )
            continue;
        SW_REQUIRE_TRUE( info.getDefaultShader() != nullptr ); // 표 검사가 이미 막지만 아래 역참조의 전제다
        ++passDefineCount;
        Internal::expectDefineUsed( ( pAssets.get()->*info.getDefaultShader() ).get(), info.getPassDefine(), "pass kind" );
    }
    SW_EXPECT_TRUE( passDefineCount > 20u ); // 표를 못 읽어 하나도 안 본 채 지나가지 않게

    uint32 viewModeDefineCount = 0;
    for ( const RenderViewMode renderViewMode : EnumRange<RenderViewMode>{} )
    {
        const RenderViewModeInfo& info = RenderViewModeInfo::find( renderViewMode );
        if ( info._pShaderDefine == nullptr )
            continue;
        ++viewModeDefineCount;
        Internal::expectDefineUsed( "engine/shaders/binding/binding_output.hlsli", info._pShaderDefine, getEnumName( renderViewMode ) );
    }
    SW_EXPECT_TRUE( viewModeDefineCount > 10u );
}

/**
 * @brief [RenderPassKindInfoTest] 파이프라인 패스가 적은 define(`_listPermutation`)은 모두 어느 셰이더 원본에 낱말로 있는 이름이다
 * @details 아무 셰이더도 읽지 않는 define 은 그림을 바꾸지 않으면서 그 패스가 그리는 머티리얼 변형(요청 · 바이너리 · PSO)을 한 벌 더 만든다. 포워드 계열의 불투명 · 반투명 패스가
 *          그런 표지 define 을 하나씩 적어 배포 열거 97,465 개 가운데 42,432 개가 같은 글의 다른 해시였다. 유니티가 셰이더에 선언(`#pragma multi_compile`)이 없는 키워드로는 변형을 만들지 않는 자리다.
 *          값 define(가중 누적의 무게 상한)은 `#if` 가 아닌 식에서 읽으므로 위 케이스와 달리 글 전체에서 찾고, 머티리얼 셰이더가 읽는 이름도 있어 패스 셰이더만 보지 않는다.
 *          변이: 파이프라인 패스의 `_listPermutation` 에 `<item>SW_FORWARD=1</item>` 을 더하면 진다.
 */
SW_TEST_CASE( RenderPassKindInfoTest, PipelinePassDefinesAreReadBySomeShader )
{
    using Internal                  = RenderPassKindInfoTestInternal;
    const AbsolutePath& contentRoot = engine::getSubsystem<AssetPaths>().getRootFolderPath();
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
                    formatTruncated( message, "%# pass '%#': no shader source reads the define '%#' - it only duplicates the variants this pass draws", id, pass._name.c_str(), name );
                    SW_EXPECT_TRUE_MSG( bRead, message );
                }
            }
        }
    }
    SW_EXPECT_TRUE( uniqueCheckedName.size() > 10u ); // 파이프라인을 못 읽어 하나도 안 본 채 지나가지 않게
}

/**
 * @brief [RenderPassKindInfoTest] 반투명 목록을 그리는 패스는 반투명 머티리얼(`MATERIAL_BLEND_TRANSLUCENT`)만, 나머지 메시 패스는 그 밖의 머티리얼만 만난다
 * @details 쿠커가 이 판정 없이 모든 메시 패스에 모든 머티리얼을 곱해 런타임이 만들지 않는 변형(유리의 G버퍼 · 그림자, 불투명 머티리얼의 가중 누적)을 구웠다.
 *          런타임은 배치 목록이 달라 그 곱을 만나지 않는다(`MaterialPSOVariantManager::ensureMaterialPSOs`). 변이: `shouldDrawBatchListOf` 가 늘 참이면 거짓 단언이 모두 진다.
 */
SW_TEST_CASE( RenderPassKindInfoTest, MeshPassDrawsOnlyItsBatchList )
{
    const vector<string> listTranslucent{ string( kMaterialTranslucentDefine ) };
    const vector<string> listCutoff{ string( kMaterialAlphaCutoffDefine ) };
    for ( const hashed_string transparentKind : std::initializer_list<hashed_string>{ "Transparent", "WeightedTransparent", "Distortion" } )
    {
        const RenderPassKindInfo& info = RenderPassKindInfo::find( transparentKind );
        SW_EXPECT_TRUE( info.shouldDrawBatchListOf( &listTranslucent ) );
        SW_EXPECT_FALSE( info.shouldDrawBatchListOf( &listCutoff ) );
        SW_EXPECT_FALSE( info.shouldDrawBatchListOf( nullptr ) ); // 머티리얼 없는 배치는 불투명 목록이다
    }
    for ( const hashed_string opaqueKind : std::initializer_list<hashed_string>{ "Shadow", "DepthPrepass", "ForwardOpaque", "GBuffer", "MeshOutline" } )
    {
        const RenderPassKindInfo& info = RenderPassKindInfo::find( opaqueKind );
        SW_EXPECT_FALSE( info.shouldDrawBatchListOf( &listTranslucent ) );
        SW_EXPECT_TRUE( info.shouldDrawBatchListOf( &listCutoff ) );
        SW_EXPECT_TRUE( info.shouldDrawBatchListOf( nullptr ) );
    }
}

SW_TEST_FILE_END()
