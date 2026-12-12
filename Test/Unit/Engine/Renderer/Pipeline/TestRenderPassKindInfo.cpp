// RenderPassKindInfo — 패스 표의 PSO 기본 블렌드 · 입력 계약 · 셰이더 define 이 그 패스가 그리는 방식과 셰이더 철자에 맞는다(nogpu).
#include "pch.h"
#include "Core/Container/EnumArray.h"
#include "Core/String/fixed_string.h"

#include "Engine/Config/EngineDefaultAssets.h"
#include "Engine/Content/AssetIO.h"
#include "Engine/Graphics/View/RenderViewMode.h"
#include "Engine/Renderer/Pipeline/RenderPassKindInfo.h"

#include "Framework/TestCaseRegistration.h"

using namespace sw;

namespace sw
{
    namespace
    {
        /** @brief 셰이더 전처리 줄에서 define 이름을 찾는 도우미입니다. 이름이 C++ 문자열과 HLSL 두 곳에 있고 "정의되지 않음" 도 합법이라 철자가 어긋나도 컴파일된다. */
        struct ShaderDefineSpellingTestInternal
        {
            /** @brief "SW_PASS_X=1" 의 이름 부분입니다. */
            static string_view getDefineName( string_view define ) { return define.substr( 0, define.find( '=' ) ); }

            static bool isIdentifierChar( char c ) { return ( 'A' <= c && c <= 'Z' ) || ( 'a' <= c && c <= 'z' ) || ( '0' <= c && c <= '9' ) || c == '_'; }

            /** @brief @p text 에 @p name 이 낱말 하나로 있는지 봅니다. SW_VIEWMODE_LODFADE 가 더 긴 이름 안에서 맞으면 안 된다. */
            static bool containsToken( string_view text, string_view name )
            {
                for ( size_t at = text.find( name ); at != string_view::npos; at = text.find( name, at + 1 ) )
                {
                    const size_t end = at + name.size();
                    const bool   bWordStart = at == 0 || isIdentifierChar( text[at - 1] ) == false;
                    const bool   bWordEnd   = end == text.size() || isIdentifierChar( text[end] ) == false;
                    if ( bWordStart && bWordEnd )
                        return true;
                }
                return false;
            }

            /**
             * @brief @p assetPath 와 그 파일이 include 하는 같은 폴더 셰이더의 전처리 줄(`#` 줄과 `\` 로 이은 줄)을 @p inoutPreprocessorText 에 모읍니다. 주석 속 이름은 세지 않는다.
             * @details 패스 define 은 include 한 헤더(binding.hlsli · material_shader_main.hlsli)에서 갈리기도 한다. 경로가 든 include(`Core/...h`)는 C++ 공유 헤더라 따라가지 않는다.
             */
            static bool collectPreprocessorText( const string& assetPath, vector<string>& inoutVisited, string& inoutPreprocessorText )
            {
                for ( const string& visited : inoutVisited )
                {
                    if ( visited == assetPath )
                        return true;
                }
                inoutVisited.push_back( assetPath );
                string text;
                if ( AssetIO::readTextAsset( AssetID{ assetPath }, text ) == false )
                    return false;
                const string_view folder     = string_view( assetPath ).substr( 0, assetPath.rfind( '/' ) + 1 );
                bool              bReadAll   = true;
                bool              bContinued = false;
                size_t            begin      = 0;
                while ( begin < text.size() )
                {
                    const size_t newline = text.find( '\n', begin );
                    const size_t end     = newline == string::npos ? text.size() : newline;
                    string_view  line( text.data() + begin, end - begin );
                    begin = end + 1;
                    const auto isBlank = []( utf8 character )
                    { return character == '\r' || character == ' ' || character == '\t'; };
                    while ( line.empty() == false && isBlank( line.back() ) )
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
                            const bool        bShader = name.find( '/' ) == string_view::npos && name.find( ".hlsl" ) != string_view::npos; // .hlsl · .hlsli
                            if ( bShader )
                            {
                                string includePath( folder.data(), folder.size() );
                                includePath.append( name.data(), name.size() );
                                bReadAll = collectPreprocessorText( includePath, inoutVisited, inoutPreprocessorText ) && bReadAll;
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
                message.assignFormatTruncated( "%# define '%#' is not tested by any #if in %# or its includes", owner, name, assetPath );
                SW_EXPECT_TRUE_MSG( containsToken( preprocessorText, name ), message );
            }
        };
    } // namespace
} // namespace sw

/**
 * @brief [RenderPassKindInfoTest] 위에 섞는 패스는 블렌드가 켜져 있고(UI · 안개 · 반사 · HDR UI 합성은 미리 곱한 알파), 덮어쓰는 출력 패스는 블렌드가 없다.
 *        결함이면 HDR UI 합성이 장면 출력 RT 를 덮어써 HDR 모니터에 장면이 검고 UI 만 남는다(블렌드 깃발 없이 프리멀티플라이 깃발만 적었던 결함)
 */
SW_TEST_CASE( RenderPassKindInfoTest, BlendMatchesHowThePassDraws )
{
    SW_EXPECT_TRUE( RenderPassKindInfo::find( RenderPassKind::DisplayCompositeUI ).getBlend() == RenderPassBlend::Premultiplied );
    SW_EXPECT_TRUE( RenderPassKindInfo::find( RenderPassKind::Canvas ).getBlend() == RenderPassBlend::Premultiplied );
    SW_EXPECT_TRUE( RenderPassKindInfo::find( RenderPassKind::Fog ).getBlend() == RenderPassBlend::Premultiplied );
    SW_EXPECT_TRUE( RenderPassKindInfo::find( RenderPassKind::ScreenSpaceReflection ).getBlend() == RenderPassBlend::Premultiplied );
    SW_EXPECT_TRUE( RenderPassKindInfo::find( RenderPassKind::Transparent ).getBlend() == RenderPassBlend::Straight );
    SW_EXPECT_TRUE( RenderPassKindInfo::find( RenderPassKind::Decal ).getBlend() == RenderPassBlend::Straight );
    SW_EXPECT_TRUE( RenderPassKindInfo::find( RenderPassKind::DisplayEncodeHDR10 ).getBlend() == RenderPassBlend::None );
    SW_EXPECT_TRUE( RenderPassKindInfo::find( RenderPassKind::DisplayEncodeScRGB ).getBlend() == RenderPassBlend::None );
    SW_EXPECT_TRUE( RenderPassKindInfo::find( RenderPassKind::Present ).getBlend() == RenderPassBlend::None );
}

/**
 * @brief [RenderPassKindInfoTest] 패스 셰이더가 읽어도 되는 역할은 입력 계약(필수 · 선택)과 기록 칸이다 — 쿠커 · 런타임 PSO 검사가 이 값과 `g_<Role>Index` 해석 하나를 본다
 * @details 변이: 표의 기본 기록 칸(`_defaultHistoryRole`, TAA 의 GBufferAlbedo)을 빼면 TAA 셰이더가 계약 밖을 읽는다고 쿠킹이 멈춰 둘째 단언이 진다. 이름 해석이 앞뒤 꼴을 보지 않으면 마지막 두 단언이 진다.
 */
SW_TEST_CASE( RenderPassKindInfoTest, ReadableRolesComeFromTheContract )
{
    const auto hasRole = []( uint64 mask, EngineTextureRole role )
    { return ( ( mask >> static_cast<uint32>( role ) ) & 1u ) != 0; };
    const uint64 taa = RenderPassKindInfo::find( RenderPassKind::TAA ).getReadableRoleMask();
    SW_EXPECT_TRUE( hasRole( taa, EngineTextureRole::SourceColor ) );
    SW_EXPECT_TRUE( hasRole( taa, EngineTextureRole::GBufferAlbedo ) );
    SW_EXPECT_FALSE( hasRole( taa, EngineTextureRole::Distortion ) );
    SW_EXPECT_EQUAL( RenderPassKindInfo::kAnyRoleMask, RenderPassKindInfo::find( RenderPassKind::Shadow ).getReadableRoleMask() ); // 계약 없는 메시 패스는 보지 않는다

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
 * @brief [RenderPassKindInfoTest] 깊이 프리패스는 모양을 바꾸는 머티리얼(정점 변형 · 컷오프 · 변위)을 머티리얼 셰이더로 그리고, 그림자를 끈 머티리얼도 빼지 않는다
 * @details 프리패스가 돈 프레임의 불투명 패스는 깊이를 쓰지 않아 프리패스에서 빠진 배치는 장면 깊이에 없다 — 정점 변형(지형)을 빼자 그 아래 물이 지형을 덮었다.
 *          변이: 정점 변형을 그림자 패스만으로 되돌리면 첫 단언이, 등장 디더의 픽셀 스테이지를 빼면 마지막 단언이 진다.
 */
SW_TEST_CASE( RenderPassKindInfoTest, DepthPrepassDrawsShapeChangingMaterialsWithTheirShader )
{
    const RenderPassKindInfo& prepass = RenderPassKindInfo::find( RenderPassKind::DepthPrepass );
    const RenderPassKindInfo& shadow  = RenderPassKindInfo::find( RenderPassKind::Shadow );
    const vector<string>      deform{ string( kMaterialVertexDeformDefine ) };
    const vector<string>      deformNoShadow{ string( kMaterialVertexDeformDefine ), string( kMaterialShadowCastOffDefine ) };
    const vector<string>      deformDither{ string( kMaterialVertexDeformDefine ), string( kAppearanceDitherDefine ) };
    const vector<string>      plain{};
    SW_EXPECT_TRUE( prepass.usesMaterialShaderForDepth( &deform ) );
    SW_EXPECT_TRUE( shadow.usesMaterialShaderForDepth( &deform ) );
    SW_EXPECT_TRUE( prepass.usesMaterialShaderForDepth( &deformNoShadow ) );
    SW_EXPECT_FALSE( shadow.usesMaterialShaderForDepth( &deformNoShadow ) );
    SW_EXPECT_FALSE( prepass.usesMaterialShaderForDepth( &plain ) );
    SW_EXPECT_FALSE( prepass.hasMaterialDepthPixelStage( &deform ) );
    SW_EXPECT_TRUE( prepass.hasMaterialDepthPixelStage( &deformDither ) );
}

/**
 * @brief [RenderPassKindInfoTest] 패스 표의 define 은 그 패스 기본 셰이더(와 include)의 `#if` 가 읽고, 보기 모드 define 은 binding_output.hlsli(와 include)의 `#if` 가 읽는다
 * @details 셰이더에 없는 이름도 오류 없이 컴파일된다. 패스 define 이 빠지면 같은 파일의 `#else` 커널(Present 가지 · EASU · 단일 정렬)이 구워지고, 보기 모드는 그림만 그대로다.
 *          변이: kPassBloomUpsampleDefine 을 "SW_PASS_BLOOM_UPSMPLE=1" 로, 보기 모드 LODFadeCode 를 "SW_VIEWMODE_LODFADECODE=1" 로 바꾸면 각각 그 줄의 단언이 진다.
 */
SW_TEST_CASE( RenderPassKindInfoTest, PassAndViewModeDefinesAreReadByTheirShaders )
{
    using Internal                                = ShaderDefineSpellingTestInternal;
    const unique_ptr<EngineDefaultAssets> pAssets = EngineDefaultAssets::load();
    SW_REQUIRE_NOT_NULL( pAssets.get() );
    uint32 passDefineCount = 0;
    for ( uint32 index = 0; index < kRenderPassKindCount; ++index )
    {
        const RenderPassKindInfo& info = RenderPassKindInfo::find( static_cast<RenderPassKind>( index ) );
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
        Internal::expectDefineUsed( "engine/shaders/binding_output.hlsli", info._pShaderDefine, info._pName );
    }
    SW_EXPECT_TRUE( viewModeDefineCount > 10u );
}
