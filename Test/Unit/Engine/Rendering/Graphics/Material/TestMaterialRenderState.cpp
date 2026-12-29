// MaterialRenderStateTest — 패스 → 머티리얼 합치기, 머티리얼의 렌더 칸 읽기 · 잘못된 조합, 해시, 프리셋 데이터(nogpu).
#include "pch.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/File/FileUtil.h"

#include "Engine/Rendering/Graphics/Material/Material.h"
#include "Engine/Rendering/Graphics/Material/MaterialDef.h"
#include "Engine/Rendering/Graphics/Material/MaterialPermutation.h"
#include "Engine/Rendering/Graphics/Material/RenderBlendPreset.h"
#include "Engine/Rendering/Graphics/Shader/Binding/ShaderBindingSlots.h"
#include "Engine/Rendering/Graphics/Core/RenderState.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Engine/Data/Content/ScopedScratchDomain.h"
#include "Unit/Engine/Rendering/Graphics/Material/MaterialTestAccess.h"

SW_TEST_FILE_BEGIN( TestMaterialRenderState )

using namespace sw;

namespace
{
    struct RenderStateTestUtil
    {
        /** @brief 두 번 읽은 것처럼 칸 하나만 적은 덮어쓰기를 만듭니다 — @p pfnWrite 가 적은 칸만 표시된다. */
        template <typename TWrite>
        [[nodiscard]] static RenderStateOverride makeOverride( TWrite pfnWrite )
        {
            FixedRenderState overZeros = RenderStateOverride::makeFilledState( 0x00 );
            FixedRenderState overOnes  = RenderStateOverride::makeFilledState( 0xFF );
            pfnWrite( overZeros );
            pfnWrite( overOnes );
            return RenderStateOverride::makeFromReads( overZeros, overOnes );
        }

        /** @brief 표면 모델 Lit 머티리얼 XML 을 임시 리소스로 읽습니다. @p attributes 는 루트 속성, @p children 은 루트 자식입니다. */
        [[nodiscard]] static bool load( Material& material, string_view attributes, string_view children = "" )
        {
            StringBuilder<constant::buffer::kMax256> rootAttributes;
            rootAttributes.appendFormat( "surfaceModel=\"Lit\" %#", attributes );
            return loadRoot( material, rootAttributes.view(), children );
        }

        /** @brief 표면 모델(`surfaceModel`)까지 @p rootAttributes 에 스스로 적은 머티리얼 XML 을 임시 리소스로 읽습니다. 셰이더는 forward_lit 이다. */
        [[nodiscard]] static bool loadRoot( Material& material, string_view rootAttributes, string_view children = "" )
        {
            string xml = "<MaterialDef formatVersion=\"0\" name=\"StateMat\" shaderPath=\"engine/shaders/surface/forward_lit.hlsl\" ";
            xml.append( rootAttributes );
            xml += ">";
            xml.append( children );
            xml += "</MaterialDef>";
            const test::ScopedScratchDomain domain;
            SW_EXPECT_TRUE( FileUtil::writeFile( domain.makeDiskPath( "state.material" ), xml ).has_value() );
            return material.loadFromAsset( test::ScopedScratchDomain::makeID( "state.material" ) );
        }
    };
} // namespace

/** @brief [MaterialRenderStateTest] 적은 칸만 덮고 적지 않은 칸은 패스의 값이다. 비트필드 칸도 옆 칸을 건드리지 않는다 */
SW_TEST_CASE( MaterialRenderStateTest, OnlyWrittenPropertiesOverride )
{
    RenderState pass{};
    pass._bEnableDepthWrite = SW_TRUE;
    pass._depthCompare      = CompareOp::Less;

    const RenderStateOverride stencil = RenderStateTestUtil::makeOverride( []( FixedRenderState& state )
    {
        state._bEnableStencil = SW_TRUE;
        state._stencilRef     = 7;
    } );
    SW_EXPECT_TRUE( stencil.hasAny() );
    const RenderState merged = stencil.applyTo( pass, RenderStateOverride::Scope::FixedAndBlend );
    SW_EXPECT_EQUAL( 1, static_cast<int32>( merged._bEnableStencil ) );
    SW_EXPECT_EQUAL( 7, static_cast<int32>( merged._stencilRef ) );
    SW_EXPECT_EQUAL( 1, static_cast<int32>( merged._bEnableDepthWrite ) ); // 같은 바이트의 옆 칸
    SW_EXPECT_TRUE( merged._depthCompare == CompareOp::Less );
    SW_EXPECT_TRUE( merged._cullMode == CullMode::Back );
    SW_EXPECT_EQUAL( 255, static_cast<int32>( merged._stencilReadMask ) );

    const RenderStateOverride none{};
    SW_EXPECT_FALSE( none.hasAny() );
    SW_EXPECT_TRUE( none.applyTo( pass, RenderStateOverride::Scope::FixedAndBlend ) == pass );
}

/** @brief [MaterialRenderStateTest] 패스 종류의 범위 밖 칸과 패스가 정한 컬 · 깊이 테스트는 머티리얼이 덮지 못한다 */
SW_TEST_CASE( MaterialRenderStateTest, MergeFollowsThePassScope )
{
    RenderStateOverride material = RenderStateTestUtil::makeOverride( []( FixedRenderState& state )
    {
        state._cullMode     = CullMode::None;
        state._depthCompare = CompareOp::Always;
    } );
    material._arrBlendTarget[0]  = BlendTargetState::makePremultipliedAlpha();
    material._blendTargetCount   = 1;

    const RenderState pass{};
    using Scope = RenderStateOverride::Scope;

    // 깊이 패스는 컬만 받는다 — 머티리얼의 깊이 비교가 들어가면 깊이의 모양이 색 패스와 어긋난다.
    const RenderState depthOnly = material.applyTo( pass, Scope::CullOnly );
    SW_EXPECT_TRUE( depthOnly._cullMode == CullMode::None );
    SW_EXPECT_TRUE( depthOnly._depthCompare == CompareOp::LessEqual );
    SW_EXPECT_FALSE( depthOnly.isAnyBlendEnabled() );

    // G버퍼는 블렌드를 받지 않는다.
    const RenderState gbuffer = material.applyTo( pass, Scope::FixedState );
    SW_EXPECT_TRUE( gbuffer._depthCompare == CompareOp::Always );
    SW_EXPECT_FALSE( gbuffer.isAnyBlendEnabled() );

    // 포워드 · 반투명은 블렌드까지 받는다. 타깃 하나면 모든 타깃에 같은 값이다.
    const RenderState forward = material.applyTo( pass, Scope::FixedAndBlend );
    SW_EXPECT_TRUE( forward._arrBlendTarget[3] == BlendTargetState::makePremultipliedAlpha() );

    // 뒤집은 껍질(앞면 컬링)은 양면 머티리얼도 앞면을 자른다.
    RenderState hull{};
    hull._cullMode = CullMode::Front;
    SW_EXPECT_TRUE( material.applyTo( hull, Scope::CullOnly )._cullMode == CullMode::Front );

    // 깊이 첨부가 없는 패스는 깊이 · 스텐실 칸을 받지 않는다.
    RenderState noDepth{};
    noDepth._bEnableDepthTest               = SW_FALSE;
    noDepth._bEnableDepthWrite              = SW_FALSE;
    const RenderStateOverride stencil       = RenderStateTestUtil::makeOverride( []( FixedRenderState& state )
    {
        state._bEnableStencil    = SW_TRUE;
        state._bEnableDepthWrite = SW_TRUE;
        state._bEnableDepthTest  = SW_TRUE;
    } );
    const RenderState         mergedNoDepth = stencil.applyTo( noDepth, Scope::FixedAndBlend );
    SW_EXPECT_EQUAL( 0, static_cast<int32>( mergedNoDepth._bEnableStencil ) );
    SW_EXPECT_EQUAL( 0, static_cast<int32>( mergedNoDepth._bEnableDepthTest ) );
    SW_EXPECT_EQUAL( 0, static_cast<int32>( mergedNoDepth._bEnableDepthWrite ) );
    SW_EXPECT_TRUE( mergedNoDepth.findInvalidReason() == nullptr );
}

/** @brief [MaterialRenderStateTest] 해시와 비교가 칸을 따라온다 — 값이 하나 달라도 다르고, 같은 값은 같다 */
SW_TEST_CASE( MaterialRenderStateTest, HashFollowsEveryField )
{
    const RenderState base{};
    RenderState       same{};
    SW_EXPECT_TRUE( base == same );
    SW_EXPECT_EQUAL( base.computeHash(), same.computeHash() );

    const auto expectDifferent = [&base]( const RenderState& changed )
    {
        SW_EXPECT_TRUE( base != changed );
        SW_EXPECT_TRUE( base.computeHash() != changed.computeHash() );
    };
    RenderState changed{};
    changed._frontFace = FrontFace::CounterClockwise;
    expectDifferent( changed );
    changed                  = RenderState{};
    changed._stencilBackPass = StencilOp::Invert;
    expectDifferent( changed );
    changed                   = RenderState{};
    changed._bEnableDepthClip = SW_FALSE;
    expectDifferent( changed );
    changed                                    = RenderState{};
    changed._arrBlendTarget[3]._colorWriteMask = ColorWriteMask::RGB;
    expectDifferent( changed );

    const RenderStateOverride cullNone = RenderStateTestUtil::makeOverride( []( FixedRenderState& state )
    { state._cullMode = CullMode::None; } );
    const RenderStateOverride cullBack = RenderStateTestUtil::makeOverride( []( FixedRenderState& state )
    { state._cullMode = CullMode::Back; } );
    SW_EXPECT_TRUE( cullNone.computeHash() != cullBack.computeHash() );
    SW_EXPECT_TRUE( cullBack.computeHash() != RenderStateOverride{}.computeHash() ); // 패스와 같은 값이어도 "적은 칸" 은 다르다
}

/** @brief [MaterialRenderStateTest] 받아 줄 수 없는 조합의 이유를 값 형식이 답한다 */
SW_TEST_CASE( MaterialRenderStateTest, InvalidCombinationsHaveReasons )
{
    FixedRenderState state{};
    SW_EXPECT_TRUE( state.findInvalidReason() == nullptr );
    state._bEnableDepthTest = SW_FALSE;
    SW_EXPECT_TRUE( state.findInvalidReason() != nullptr ); // 테스트 없는 깊이 쓰기
    state._bEnableDepthWrite = SW_FALSE;
    SW_EXPECT_TRUE( state.findInvalidReason() == nullptr );
    state._bEnableStencil = SW_TRUE;
    SW_EXPECT_TRUE( state.findInvalidReason() != nullptr ); // 첨부 없는 스텐실
    state._bEnableStencil = SW_FALSE;
    state._depthBias      = 1;
    SW_EXPECT_TRUE( state.findInvalidReason() != nullptr );

    BlendTargetState target{};
    SW_EXPECT_TRUE( target.findInvalidReason() == nullptr );
    target._destinationAlpha = BlendFactor::DstColor;
    SW_EXPECT_TRUE( target.findInvalidReason() != nullptr );
}

/** @brief [MaterialRenderStateTest] 프리셋 데이터가 코드가 짓는 PSO 의 값과 같다. 없는 이름은 찾지 못한다 */
SW_TEST_CASE( MaterialRenderStateTest, PresetsMatchTheCodeValues )
{
    const RenderBlendPreset* const pTransparent   = RenderBlendPresetTable::find( "Transparent" );
    const RenderBlendPreset* const pPremultiplied = RenderBlendPresetTable::find( "Premultiplied" );
    const RenderBlendPreset* const pOpaque        = RenderBlendPresetTable::find( "Opaque" );
    SW_REQUIRE_NOT_NULL( pTransparent );
    SW_REQUIRE_NOT_NULL( pPremultiplied );
    SW_REQUIRE_NOT_NULL( pOpaque );
    SW_EXPECT_TRUE( static_cast<const BlendTargetState&>( *pTransparent ) == BlendTargetState::makeStraightAlpha() );
    SW_EXPECT_TRUE( static_cast<const BlendTargetState&>( *pPremultiplied ) == BlendTargetState::makePremultipliedAlpha() );
    SW_EXPECT_TRUE( static_cast<const BlendTargetState&>( *pOpaque ) == BlendTargetState{} );
    SW_REQUIRE_NOT_NULL( RenderBlendPresetTable::find( "Additive" ) );
    SW_REQUIRE_NOT_NULL( RenderBlendPresetTable::find( "Multiply" ) );
    SW_EXPECT_TRUE( RenderBlendPresetTable::find( "Plasma" ) == nullptr );
}

/** @brief [MaterialRenderStateTest] 칸이 배치 분류 · define · 덮어쓰기 · 해시까지 간다. 적지 않으면 해시가 define 만의 값이다 */
SW_TEST_CASE( MaterialRenderStateTest, PropertiesReachBatchAndDefines )
{
    shared_ptr<Material> plain = Material::create();
    SW_REQUIRE_TRUE( RenderStateTestUtil::load( *plain, "alphaMode=\"Opaque\"" ) );
    SW_EXPECT_TRUE( plain->getBlendMode() == BlendMode::Opaque );
    SW_EXPECT_TRUE( MaterialTestAccess::getRenderPropertiesHash( *plain ) == 0 );

    shared_ptr<Material> blended = Material::create();
    SW_REQUIRE_TRUE( RenderStateTestUtil::load( *blended, "alphaMode=\"Blend\" blendPreset=\"Additive\" renderQueue=\"5\" enableDepthWrite=\"false\"", "<_permutations><_alwaysDefines><item>MATERIAL_BLEND_TRANSLUCENT</item></_alwaysDefines></_permutations>" ) );
    SW_EXPECT_TRUE( blended->getBlendMode() == BlendMode::Transparent );
    SW_EXPECT_EQUAL( 5, blended->getRenderQueue() );
    SW_EXPECT_EQUAL( 1, static_cast<int32>( blended->getRenderStateOverride()._blendTargetCount ) );
    SW_EXPECT_TRUE( blended->getRenderStateOverride()._arrBlendTarget[0]._destinationColor == BlendFactor::One );
    SW_EXPECT_TRUE( blended->getPermutationHash() != plain->getPermutationHash() );

    shared_ptr<Material> queued = Material::create();
    SW_REQUIRE_TRUE( RenderStateTestUtil::load( *queued, "alphaMode=\"Opaque\" renderQueue=\"1\"" ) );
    SW_EXPECT_TRUE( queued->getPermutationHash() != plain->getPermutationHash() ); // 순서가 다르면 다른 배치다

    shared_ptr<Material> masked = Material::create();
    SW_REQUIRE_TRUE( RenderStateTestUtil::load( *masked, "alphaMode=\"Mask\" cullMode=\"None\" twoSidedLighting=\"true\"" ) );
    const vector<string>& listDefine = masked->getCachedShaderDefines();
    SW_EXPECT_TRUE( VectorUtil::contains( listDefine, string( kMaterialAlphaCutoffDefine ) ) );
    SW_EXPECT_TRUE( VectorUtil::contains( listDefine, string( kMaterialTwoSidedDefine ) ) );
    SW_EXPECT_TRUE( masked->getBlendMode() == BlendMode::Opaque );
}

/** @brief [MaterialRenderStateTest] 저장한 글을 다시 읽으면 같은 칸이다 — 적지 않은 칸은 적히지 않아 패스의 값으로 남는다 */
SW_TEST_CASE( MaterialRenderStateTest, PropertiesSurviveSaving )
{
    shared_ptr<Material> material = Material::create();
    SW_REQUIRE_TRUE( RenderStateTestUtil::load( *material, "alphaMode=\"Blend\" blendPreset=\"Multiply\" depthCompare=\"Greater\" stencilRef=\"9\" enableStencil=\"true\" renderQueue=\"-2\"", "<_permutations><_alwaysDefines><item>MATERIAL_BLEND_TRANSLUCENT</item></_alwaysDefines></_permutations>" ) );
    const string saved = material->saveToString();
    SW_EXPECT_TRUE( saved.find( "cullMode" ) == string::npos ); // 적지 않은 칸
    SW_EXPECT_TRUE( saved.find( "stencilRef=\"9\"" ) != string::npos );

    shared_ptr<Material> reloaded = Material::create();
    SW_REQUIRE_TRUE( reloaded->loadFromDetachedText( saved ) );
    SW_EXPECT_EQUAL( -2, reloaded->getRenderQueue() );
    SW_EXPECT_EQUAL( material->getRenderStateOverride().computeHash(), reloaded->getRenderStateOverride().computeHash() );
    SW_EXPECT_EQUAL( material->getPermutationHash(), reloaded->getPermutationHash() );
    SW_EXPECT_TRUE( saved.find( "_listBlendTarget" ) == string::npos ); // 프리셋의 블렌드는 프리셋 이름으로만 쓴다
}

/** @brief [MaterialRenderStateTest] 타깃마다 적은 블렌드는 덮어쓰기의 칸에서 다시 쓰여 저장 뒤에도 같다 */
SW_TEST_CASE( MaterialRenderStateTest, BlendTargetListSurvivesSaving )
{
    shared_ptr<Material> material = Material::create();
    SW_REQUIRE_TRUE( RenderStateTestUtil::load( *material, "alphaMode=\"Opaque\"",
                                                "<_listBlendTarget><BlendTargetState colorWriteMask=\"RGB\"/><BlendTargetState colorWriteMask=\"R\"/></_listBlendTarget>" ) );
    SW_EXPECT_EQUAL( 2, static_cast<int32>( material->getRenderStateOverride()._blendTargetCount ) );
    const string saved = material->saveToString();
    SW_EXPECT_TRUE( saved.find( "_listBlendTarget" ) != string::npos );

    shared_ptr<Material> reloaded = Material::create();
    SW_REQUIRE_TRUE( reloaded->loadFromDetachedText( saved ) );
    SW_EXPECT_EQUAL( 2, static_cast<int32>( reloaded->getRenderStateOverride()._blendTargetCount ) );
    SW_EXPECT_EQUAL( material->getRenderStateOverride().computeHash(), reloaded->getRenderStateOverride().computeHash() );
}

/** @brief [MaterialRenderStateTest] 받아 줄 수 없는 머티리얼 조합은 읽기 오류다 */
SW_TEST_CASE( MaterialRenderStateTest, ImpossibleCombinationsAreLoadErrors )
{
    SW_EXPECT_LOG( "Material.DepthTestNotOverridable" );
    SW_EXPECT_LOG( "Material.BlendWithoutAlphaModeBlend" );
    SW_EXPECT_LOG( "Material.BlendPresetUnknown" );
    SW_EXPECT_LOG( "Material.BlendPresetAndTargets" );
    SW_EXPECT_LOG( "Material.BlendTargetInvalid" );
    SW_EXPECT_LOG( "Material.TwoSidedLightingNeedsNoCull" );
    SW_EXPECT_LOG( "Material.AlphaCutoffWithoutMask" );
    SW_EXPECT_LOG( "Material.DefineBelongsToField" );
    SW_EXPECT_LOG( "XMLFields.UnknownField" );
    SW_EXPECT_LOG( "XMLFields.ValueUnreadable" );
    SW_EXPECT_LOG( "Serialization.UnknownEnumerator" );
    const auto expectRejected = []( string_view attributes, string_view children = "" )
    {
        shared_ptr<Material> material = Material::create();
        SW_EXPECT_FALSE( RenderStateTestUtil::load( *material, attributes, children ) );
    };
    expectRejected( "enableDepthTest=\"false\"" );
    expectRejected( "alphaMode=\"Opaque\" blendPreset=\"Transparent\"" );
    expectRejected( "alphaMode=\"Blend\" blendPreset=\"Plasma\"" );
    expectRejected( "alphaMode=\"Blend\" blendPreset=\"Additive\"", "<_listBlendTarget><BlendTargetState enableBlend=\"true\"/></_listBlendTarget>" );
    expectRejected( "alphaMode=\"Blend\"", "<_listBlendTarget><BlendTargetState enableBlend=\"true\" sourceAlpha=\"SrcColor\"/></_listBlendTarget>" );
    expectRejected( "twoSidedLighting=\"true\"" );
    expectRejected( "alphaMode=\"Opaque\" alphaCutoff=\"0.25\"" );
    expectRejected( "alphaMode=\"Opaque\"", "<_permutations><_alwaysDefines><item>MATERIAL_TWO_SIDED</item></_alwaysDefines></_permutations>" );
    expectRejected( "blendMode=\"Opaque\"" ); // 옛 칸은 모르는 칸이다
    expectRejected( "alphaMode=\"Opaqe\"" );  // 값 이름 표는 enum 하나다
    expectRejected( "alphaMode=\"Opaque\" cullMode=\"Sideways\"" );

    // 쓰기 마스크만 바꾸는 것은 불투명도 받는다.
    shared_ptr<Material> writeMask = Material::create();
    SW_EXPECT_TRUE( RenderStateTestUtil::load( *writeMask, "alphaMode=\"Opaque\"", "<_listBlendTarget><BlendTargetState colorWriteMask=\"RGB\"/></_listBlendTarget>" ) );
}

/**
 * @brief [MaterialRenderStateTest] 실루엣 패스가 예약한 스텐실 비트 128 을 참조 값 · 마스크에 적은 머티리얼은 읽기 오류이고, 마스크를 적지 않은 스텐실 머티리얼은 그 비트를 뺀 마스크를 받는다
 * @details 패스 기본 마스크(0xFF)를 그대로 쓰면 Replace 가 실루엣 비트를 덮고 Equal 비교가 그 비트까지 본다. 변이: 마스크 채우기를 빼면 마지막 두 단언이 진다.
 */
SW_TEST_CASE( MaterialRenderStateTest, ReservedSilhouetteStencilBitIsRejected )
{
    SW_EXPECT_LOG( "Material.StencilReservedBit" );
    const auto expectRejected = []( string_view attributes )
    {
        shared_ptr<Material> material = Material::create();
        SW_EXPECT_FALSE( RenderStateTestUtil::load( *material, attributes ) );
    };
    expectRejected( "enableStencil=\"true\" stencilRef=\"129\"" );
    expectRejected( "enableStencil=\"true\" stencilRef=\"1\" stencilWriteMask=\"255\"" );
    expectRejected( "enableStencil=\"true\" stencilRef=\"1\" stencilReadMask=\"128\"" );

    shared_ptr<Material> mask = Material::create();
    SW_REQUIRE_TRUE( RenderStateTestUtil::load( *mask, "enableStencil=\"true\" stencilRef=\"1\" stencilFrontPass=\"Replace\" stencilBackPass=\"Replace\"" ) );
    const RenderState merged = mask->getRenderStateOverride().applyTo( RenderState{}, RenderStateOverride::Scope::FixedAndBlend );
    SW_EXPECT_EQUAL( 0x7Fu, static_cast<uint32>( merged._stencilWriteMask ) );
    SW_EXPECT_EQUAL( 0x7Fu, static_cast<uint32>( merged._stencilReadMask ) );
}

/** @brief [MaterialRenderStateTest] 불투명 그리기 띠는 덮은 렌더 상태가 정한다 — 그려진 것에 기대는 머티리얼은 차례를 적지 않아도 뒤 띠, 스텐실 마스크는 그 앞이다 */
SW_TEST_CASE( MaterialRenderStateTest, OrderDependentStatesDrawInALaterBand )
{
    struct BandCase
    {
        const utf8*    _pAttributes;
        const utf8*    _pChildren;
        OpaqueDrawOrder _expected;
    };
    const BandCase arrCase[] = {
        {                                                                                                                           "","",     OpaqueDrawOrder::Ordinary                                                                                                                                       },
        {                                                                                                          "cullMode=\"None\"",                                                                                "",     OpaqueDrawOrder::Ordinary},
        {                                                                                                                           "", "<_listBlendTarget><BlendTargetState colorWriteMask=\"RGB\"/></_listBlendTarget>",     OpaqueDrawOrder::Ordinary}, // 알파만 빼는 것은 덮어쓰기다
        {                                                                                                                           "",   "<_listBlendTarget><BlendTargetState colorWriteMask=\"R\"/></_listBlendTarget>",  OpaqueDrawOrder::ReadsTarget}, // 초록 · 파랑은 뒤의 색이 남는다
        {                                                                                                    "depthCompare=\"Always\"",                                                                                "",  OpaqueDrawOrder::ReadsTarget},
        {                                                                                                 "enableDepthWrite=\"false\"",                                                                                "",  OpaqueDrawOrder::ReadsTarget},
        {"enableDepthWrite=\"false\" enableStencil=\"true\" stencilRef=\"1\" stencilFrontPass=\"Replace\" stencilBackPass=\"Replace\"",
         "<_listBlendTarget><BlendTargetState colorWriteMask=\"None\"/></_listBlendTarget>", OpaqueDrawOrder::StencilWrite                                                                                                                              },
        {                         "enableStencil=\"true\" stencilRef=\"1\" stencilFrontCompare=\"Equal\" stencilBackCompare=\"Equal\"",                                                                                "",  OpaqueDrawOrder::ReadsTarget},
    };
    for ( const BandCase& bandCase : arrCase )
    {
        shared_ptr<Material> material = Material::create();
        SW_REQUIRE_TRUE( RenderStateTestUtil::load( *material, bandCase._pAttributes, bandCase._pChildren ) );
        SW_EXPECT_EQUAL( static_cast<int32>( bandCase._expected ), static_cast<int32>( material->getOpaqueDrawOrder() ) );
    }
}

/** @brief [MaterialRenderStateTest] 그리기 목록과 셰이더가 어긋난 머티리얼은 로드 오류다 — 불투명의 굴절(사본이 없는 패스), 블렌드 define 과 알파 모드의 어긋남 */
SW_TEST_CASE( MaterialRenderStateTest, DrawListMustMatchTheShader )
{
    SW_EXPECT_LOG( "Material.DrawListMismatch" );
    SW_EXPECT_LOG( "Material.UnsupportedFeature" );
    const utf8* const kRefraction  = "<_permutations><_alwaysDefines><item>MATERIAL_REFRACTION</item></_alwaysDefines></_permutations>";
    const utf8* const kTranslucent = "<_permutations><_alwaysDefines><item>MATERIAL_BLEND_TRANSLUCENT</item></_alwaysDefines></_permutations>";
    const utf8* const kGlass       = "<_permutations><_alwaysDefines><item>MATERIAL_BLEND_TRANSLUCENT</item><item>MATERIAL_REFRACTION</item></_alwaysDefines></_permutations>";
    SW_EXPECT_FALSE( RenderStateTestUtil::load( *Material::create(), "", kRefraction ) );       // 불투명 목록의 굴절
    SW_EXPECT_FALSE( RenderStateTestUtil::load( *Material::create(), "", kTranslucent ) );      // 블렌드 define 인데 불투명
    SW_EXPECT_FALSE( RenderStateTestUtil::load( *Material::create(), "alphaMode=\"Blend\"" ) ); // 블렌드인데 define 이 없다
    shared_ptr<Material> glass = Material::create();
    SW_REQUIRE_TRUE( RenderStateTestUtil::load( *glass, "alphaMode=\"Blend\"", kGlass ) );
    SW_EXPECT_TRUE( glass->usesSceneColorCopy() );
}

/**
 * @brief [MaterialRenderStateTest] 어느 패스도 그리지 않는 기능 조합은 읽기 오류다 — 불투명 왜곡, 반투명 외곽선(런타임에 켤 수 있는 스위치도), 높이 프로퍼티 없는 변위, 표면과 섞인 후처리 영역
 * @details 변이: 에셋 상태만 보면 꺼 둔 런타임 외곽선 스위치의 반투명 머티리얼이 읽혀, 배포에서 켠 뒤 외곽선이 조용히 없다.
 */
SW_TEST_CASE( MaterialRenderStateTest, UnsupportedFeatureCombinationsAreLoadErrors )
{
    SW_EXPECT_LOG( "Material.UnsupportedFeature" );
    const utf8* const kDistortion        = "<_permutations><_alwaysDefines><item>MATERIAL_DISTORTION</item></_alwaysDefines></_permutations>";
    const utf8* const kBlendedDistortion = "<_permutations><_alwaysDefines><item>MATERIAL_BLEND_TRANSLUCENT</item><item>MATERIAL_DISTORTION</item></_alwaysDefines></_permutations>";
    const utf8* const kRuntimeOutline    = "<_permutations><_staticSwitches><item name=\"Outline\" keyword=\"MATERIAL_TAG_OUTLINE\" bShaderFeature=\"0\"/></_staticSwitches></_permutations>";
    const utf8* const kBlendedOutline    = "<_permutations><_alwaysDefines><item>MATERIAL_BLEND_TRANSLUCENT</item></_alwaysDefines><_staticSwitches>"
                                           "<item name=\"Outline\" keyword=\"MATERIAL_TAG_OUTLINE\" bShaderFeature=\"0\"/></_staticSwitches></_permutations>";
    const utf8* const kDisplacement      = "<_permutations><_alwaysDefines><item>MATERIAL_DISPLACEMENT</item></_alwaysDefines></_permutations>";
    const utf8* const kDisplacementMap   = "<_properties><item name=\"_displacementMap\" type=\"Texture2D\"/></_properties>"
                                           "<_permutations><_alwaysDefines><item>MATERIAL_DISPLACEMENT</item></_alwaysDefines></_permutations>";
    const utf8* const kPostProcess       = "<_permutations><_alwaysDefines><item>MATERIAL_DOMAIN_POST_PROCESS</item></_alwaysDefines></_permutations>";
    const utf8* const kMixedDomain       = "<_permutations><_alwaysDefines><item>MATERIAL_DOMAIN_POST_PROCESS</item><item>MATERIAL_DOMAIN_SURFACE</item></_alwaysDefines></_permutations>";
    SW_EXPECT_FALSE( RenderStateTestUtil::load( *Material::create(), "", kDistortion ) );
    SW_EXPECT_TRUE( RenderStateTestUtil::load( *Material::create(), "alphaMode=\"Blend\"", kBlendedDistortion ) );
    SW_EXPECT_TRUE( RenderStateTestUtil::load( *Material::create(), "", kRuntimeOutline ) );
    SW_EXPECT_FALSE( RenderStateTestUtil::load( *Material::create(), "alphaMode=\"Blend\"", kBlendedOutline ) );
    SW_EXPECT_FALSE( RenderStateTestUtil::load( *Material::create(), "", kDisplacement ) );
    SW_EXPECT_TRUE( RenderStateTestUtil::load( *Material::create(), "", kDisplacementMap ) );
    SW_EXPECT_TRUE( RenderStateTestUtil::load( *Material::create(), "", kPostProcess ) );
    SW_EXPECT_FALSE( RenderStateTestUtil::load( *Material::create(), "alphaMode=\"Mask\"", kPostProcess ) );
    SW_EXPECT_FALSE( RenderStateTestUtil::load( *Material::create(), "", kMixedDomain ) );

    // meshlet 컬링은 뒷면 컬링 불투명 · 마스크만 받는다(변이: 표의 _bNeedsBackCull 을 빼면 두 cullMode 단언이 진다).
    const utf8* const kMeshlet      = "<_permutations><_alwaysDefines><item>MATERIAL_TAG_MESHLET_CULLING</item></_alwaysDefines></_permutations>";
    const utf8* const kBlendMeshlet = "<_permutations><_alwaysDefines><item>MATERIAL_BLEND_TRANSLUCENT</item><item>MATERIAL_TAG_MESHLET_CULLING</item></_alwaysDefines></_permutations>";
    SW_EXPECT_TRUE( RenderStateTestUtil::load( *Material::create(), "", kMeshlet ) );
    SW_EXPECT_TRUE( RenderStateTestUtil::load( *Material::create(), "cullMode=\"Back\"", kMeshlet ) );
    SW_EXPECT_FALSE( RenderStateTestUtil::load( *Material::create(), "cullMode=\"None\"", kMeshlet ) );
    SW_EXPECT_FALSE( RenderStateTestUtil::load( *Material::create(), "cullMode=\"Front\"", kMeshlet ) );
    SW_EXPECT_FALSE( RenderStateTestUtil::load( *Material::create(), "alphaMode=\"Blend\"", kBlendMeshlet ) );

    // 순서 무관 반투명은 누적식이 곧 블렌드라 반투명 · 패스 블렌드만 받는다(변이: 표의 _bNeedsPassBlend 를 빼면 가산 프리셋 단언이 진다).
    const utf8* const kOrderIndependent       = "<_permutations><_alwaysDefines><item>MATERIAL_BLEND_TRANSLUCENT</item><item>MATERIAL_TAG_ORDER_INDEPENDENT</item></_alwaysDefines></_permutations>";
    const utf8* const kOpaqueOrderIndependent = "<_permutations><_alwaysDefines><item>MATERIAL_TAG_ORDER_INDEPENDENT</item></_alwaysDefines></_permutations>";
    const utf8* const kIndependentRefraction   = "<_permutations><_alwaysDefines><item>MATERIAL_BLEND_TRANSLUCENT</item><item>MATERIAL_REFRACTION</item><item>MATERIAL_TAG_ORDER_INDEPENDENT</item></_alwaysDefines></_permutations>";
    SW_EXPECT_TRUE( RenderStateTestUtil::load( *Material::create(), "alphaMode=\"Blend\"", kOrderIndependent ) );
    SW_EXPECT_FALSE( RenderStateTestUtil::load( *Material::create(), "", kOpaqueOrderIndependent ) );
    SW_EXPECT_FALSE( RenderStateTestUtil::load( *Material::create(), "alphaMode=\"Blend\" blendPreset=\"Additive\"", kOrderIndependent ) );
    SW_EXPECT_FALSE( RenderStateTestUtil::load( *Material::create(), "alphaMode=\"Blend\"", kIndependentRefraction ) );

    // 판정은 옮기기 전에 돈다. 진 다시 읽기 뒤에도 쓰던 정의 · 프로퍼티 · 세대가 그대로다(변이: 적용 뒤 판정이면 왜곡 define 이 남고 변위 맵이 빠진다).
    shared_ptr<Material> material = Material::create();
    SW_REQUIRE_TRUE( RenderStateTestUtil::load( *material, "", kDisplacementMap ) );
    const uint32 loadGeneration = material->getLoadGeneration();
    SW_EXPECT_FALSE( RenderStateTestUtil::load( *material, "", kDistortion ) );
    SW_EXPECT_EQUAL( loadGeneration, material->getLoadGeneration() );
    SW_EXPECT_TRUE( material->getPermutations().hasAlwaysDefine( "MATERIAL_DISPLACEMENT" ) );
    SW_EXPECT_FALSE( material->getPermutations().hasAlwaysDefine( "MATERIAL_DISTORTION" ) );
    SW_EXPECT_EQUAL( size_t{ 1 }, material->getProperties().size() );
}

/**
 * @brief [MaterialRenderStateTest] 표지 머리(`MATERIAL_TAG_`)를 붙이기 전의 표지 이름은 적은 칸이 어디든 읽기 오류다
 * @details 옛 이름은 아무 패스도 거르지 않는 define 이 되어, 그림자를 끄려던 머티리얼이 오류 없이 그림자를 드리운다. 변이: `validateTagNames` 를 부르지 않으면 모든 거절 단언이,
 *          한 칸(스위치 · 멀티 컴파일 · 프로퍼티 키워드)을 빼면 그 칸의 단언이 진다.
 */
SW_TEST_CASE( MaterialRenderStateTest, RenamedTagNamesAreLoadErrors )
{
    SW_EXPECT_LOG( "Material.RenamedTag" );
    const utf8* const kAlways       = "<_permutations><_alwaysDefines><item>MATERIAL_SHADOW_CAST_OFF</item></_alwaysDefines></_permutations>";
    const utf8* const kValued       = "<_permutations><_alwaysDefines><item>MATERIAL_MESHLET_CULLING=1</item></_alwaysDefines></_permutations>";
    const utf8* const kKeyword      = "<_permutations><_staticSwitches><item name=\"Outline\" keyword=\"MATERIAL_OUTLINE\"/></_staticSwitches></_permutations>";
    const utf8* const kKeywordOff   = "<_permutations><_staticSwitches><item name=\"Outline\" keywordOff=\"MATERIAL_OUTLINE\"/></_staticSwitches></_permutations>";
    const utf8* const kMultiCompile = "<_permutations><_multiCompiles><item name=\"Order\"><_listChoice><item>MATERIAL_ORDER_INDEPENDENT</item></_listChoice></item></_multiCompiles></_permutations>";
    const utf8* const kProperty     = "<_properties><item name=\"_outline\" type=\"Bool\" defaultValue=\"0\" shaderKeyword=\"MATERIAL_OUTLINE\"/></_properties>";
    for ( const utf8* const pChildren : { kAlways, kValued, kKeyword, kKeywordOff, kMultiCompile, kProperty } )
    {
        SW_EXPECT_FALSE_MSG( RenderStateTestUtil::load( *Material::create(), "", pChildren ), pChildren );
    }
    // 표지가 아닌 콘텐츠 define 은 그대로 읽는다.
    SW_EXPECT_TRUE( RenderStateTestUtil::load( *Material::create(), "", "<_permutations><_alwaysDefines><item>MATERIAL_PATTERN_WOOD</item></_alwaysDefines></_permutations>" ) );
}

/**
 * @brief [MaterialRenderStateTest] 머티리얼 텍스처는 에뮬 백엔드의 고정 칸 수까지다. 넘으면 백엔드와 무관하게 로드 오류다(DX11 · GL · WebGPU 에서 흰색으로 그리지 않는다).
 * @details 변이: 읽기의 칸 수 검사를 지우면 열일곱 칸 머티리얼이 읽혀 둘째 단언이 진다.
 */
SW_TEST_CASE( MaterialRenderStateTest, TextureCountAboveEmulatedSlotsIsLoadError )
{
    SW_EXPECT_LOG( "Material.TooManyTextures" );
    const auto makeTextures = []( uint32 count )
    {
        StringBuilder<constant::buffer::kMax4096> body;
        body.append( "<_properties>" );
        for ( uint32 index = 0; index < count; ++index )
        {
            body.appendFormat( "<item name=\"_map%#\" type=\"Texture2D\"/>", index );
        }
        body.append( "</_properties>" );
        return body.toString();
    };
    SW_EXPECT_TRUE( RenderStateTestUtil::load( *Material::create(), "", makeTextures( shaderslot::kMaterialTextureCount ) ) );
    SW_EXPECT_FALSE( RenderStateTestUtil::load( *Material::create(), "", makeTextures( shaderslot::kMaterialTextureCount + 1 ) ) );
}

/**
 * @brief [MaterialRenderStateTest] 실행 중에 담은 텍스처 번호는 저장한 글에 들지 않는다 — 저작 값 칸(`value`)은 파일의 값 그대로다.
 * @details 변이: setTextureParameter 가 번호를 `_value` 에도 적으면 저장한 글에 value="777" 이 들어 단언이 진다.
 */
SW_TEST_CASE( MaterialRenderStateTest, RuntimeTextureIndexStaysOutOfSavedText )
{
    shared_ptr<Material> material = Material::create();
    SW_REQUIRE_TRUE( RenderStateTestUtil::load( *material, "", "<_properties><item name=\"_albedoMap\" type=\"Texture2D\"/></_properties>" ) );
    SW_REQUIRE_TRUE( MaterialTestAccess::setTextureParameter( *material, hashed_string( "_albedoMap" ), 777u ) );
    const string saved = material->saveToString();
    SW_EXPECT_TRUE( saved.find( "777" ) == string::npos );
}

/**
 * @brief [MaterialRenderStateTest] 표면 모델은 셰이더 define 을 낸다 — 포워드 전용 모델(툰 · 머리카락 · 자체 조명)은 `MATERIAL_FORWARD_ONLY` 도 모델이 낸다(G버퍼 패스가 뺀다).
 *        저장한 글을 다시 읽어도 같은 모델 · 같은 변형이다.
 */
SW_TEST_CASE( MaterialRenderStateTest, SurfaceModelEmitsItsDefines )
{
    struct ModelCase
    {
        const utf8* _pModel;
        const utf8* _pDefine;
        bool        _bForwardOnly; ///< NOLINT(sw-bool-flag): 집합체다 — 표의 한 줄
    };
    const ModelCase arrCase[] = {
        {      "Lit",       "MATERIAL_SURFACE_MODEL_LIT", false},
        {    "Unlit",     "MATERIAL_SURFACE_MODEL_UNLIT", false},
        { "Emissive",  "MATERIAL_SURFACE_MODEL_EMISSIVE", false},
        {     "Toon",      "MATERIAL_SURFACE_MODEL_TOON",  true},
        {     "Hair",      "MATERIAL_SURFACE_MODEL_HAIR",  true},
        {"CustomLit", "MATERIAL_SURFACE_MODEL_CUSTOMLIT",  true},
    };
    for ( const ModelCase& modelCase : arrCase )
    {
        shared_ptr<Material>                    material = Material::create();
        StringBuilder<constant::buffer::kMax64> rootAttributes;
        rootAttributes.appendFormat( "surfaceModel=\"%#\"", modelCase._pModel );
        SW_REQUIRE_TRUE_MSG( RenderStateTestUtil::loadRoot( *material, rootAttributes.view() ), modelCase._pModel );
        const vector<string>& listDefine = material->getCachedShaderDefines();
        SW_EXPECT_TRUE_MSG( VectorUtil::contains( listDefine, string( modelCase._pDefine ) ), modelCase._pModel );
        SW_EXPECT_TRUE_MSG( VectorUtil::contains( listDefine, string( kMaterialForwardOnlyDefine ) ) == modelCase._bForwardOnly, modelCase._pModel );

        shared_ptr<Material> reloaded = Material::create();
        SW_REQUIRE_TRUE_MSG( reloaded->loadFromDetachedText( material->saveToString() ), modelCase._pModel );
        SW_EXPECT_TRUE_MSG( reloaded->getDesc()._surfaceModel == material->getDesc()._surfaceModel, modelCase._pModel );
        SW_EXPECT_EQUAL( material->getPermutationHash(), reloaded->getPermutationHash() );
    }
}

/**
 * @brief [MaterialRenderStateTest] 표면 모델이 없거나 모르는 이름, 포워드 전용 모델에 직접 적은 `MATERIAL_FORWARD_ONLY`(define · 스위치)는 읽기 오류다.
 *        G버퍼에 담길 수 있는 모델이 칸이 모자라 포워드 전용을 고르는 것(겹친 엽 — appearance_lit.hlsl · 장치 표면)은 받는다.
 */
SW_TEST_CASE( MaterialRenderStateTest, SurfaceModelCombinationsAreLoadErrors )
{
    SW_EXPECT_LOG( "XMLFields.RequiredFieldMissing" );
    SW_EXPECT_LOG( "Serialization.UnknownEnumerator" );
    SW_EXPECT_LOG( "XMLFields.ValueUnreadable" );
    SW_EXPECT_LOG( "Material.ForwardOnlyBelongsToSurfaceModel" );
    const utf8* const kForwardOnlyDefine = "<_permutations><_alwaysDefines><item>MATERIAL_FORWARD_ONLY</item></_alwaysDefines></_permutations>";
    const utf8* const kForwardOnlySwitch = "<_permutations><_staticSwitches><item name=\"Forward\" keyword=\"MATERIAL_FORWARD_ONLY\" bEnabled=\"1\"/></_staticSwitches></_permutations>";
    SW_EXPECT_FALSE( RenderStateTestUtil::loadRoot( *Material::create(), "alphaMode=\"Opaque\"" ) );                      // 표면 모델을 적지 않았다
    SW_EXPECT_FALSE( RenderStateTestUtil::loadRoot( *Material::create(), "surfaceModel=\"Cel\"" ) );                      // 값 이름 표는 enum 하나다
    SW_EXPECT_FALSE( RenderStateTestUtil::loadRoot( *Material::create(), "surfaceModel=\"Toon\"", kForwardOnlyDefine ) ); // 모델이 낸다
    SW_EXPECT_FALSE( RenderStateTestUtil::loadRoot( *Material::create(), "surfaceModel=\"Hair\"", kForwardOnlySwitch ) ); // 스위치로도 적지 않는다
    SW_EXPECT_TRUE( RenderStateTestUtil::loadRoot( *Material::create(), "surfaceModel=\"Lit\"", kForwardOnlyDefine ) );   // 겹친 엽의 포워드 전용
    SW_EXPECT_TRUE( RenderStateTestUtil::loadRoot( *Material::create(), "surfaceModel=\"Emissive\"", kForwardOnlyDefine ) );
}

SW_TEST_FILE_END()
