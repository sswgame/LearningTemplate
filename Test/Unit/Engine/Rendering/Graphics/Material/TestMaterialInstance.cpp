#include "pch.h"
#include "Core/String/fixed_string.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Math/Color.h"
#include "Core/Math/VectorMath.h"
#include "Core/Memory/Memory.h"
#include "Core/String/Name/hashed_string.h"
#include "Core/String/StringBuilder.h"

#include "Engine/Rendering/Graphics/Material/IMaterialChangeListener.h"
#include "Engine/Rendering/Graphics/Material/Material.h"
#include "Engine/Rendering/Graphics/Material/MaterialDef.h"
#include "Engine/Rendering/Graphics/Material/MaterialInstance.h"
#include "Engine/Rendering/Graphics/Material/MaterialPermutation.h"
#include "Engine/Rendering/Graphics/Material/MaterialRenderProxy.h"
#include "Engine/Rendering/Graphics/Shader/Binding/ShaderBindingSlots.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Engine/Rendering/Graphics/Material/MaterialTestAccess.h"
#include "Unit/Foundation/Reflection/ReflectedFieldRead.h"
#include "Unit/Foundation/Reflection/ReflectedMethod.h"

SW_TEST_FILE_BEGIN( TestMaterialInstance )

// MaterialInstance — 값 덮어쓰기의 사본 재사용과 조회 글, 런타임 스위치 검사와 정적 종류 거절(nogpu).

using namespace sw;

namespace
{
    /** @struct MaterialInstanceTestAccess @brief `MaterialInstance` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct MaterialInstanceTestAccess
    {
        static constexpr const utf8* kGetParentName = "getParentName";
        static constexpr const utf8* kListValueOverrideField = "_listValueOverride";
        static constexpr const utf8* kListKeywordOverrideField = "_listKeywordOverride";
        static constexpr const utf8* kListTextureOverrideField = "_listTextureOverride";
        static constexpr const utf8* kRebuildAllField = "_bRebuildAll";
        static constexpr const utf8* kDefineCacheField = "_defineCache";
        static constexpr const utf8* kMarkRenderDirty = "markRenderDirty";

        static void clearOverrides( MaterialInstance& self )
        {
            // 지운 값은 하나씩 적지 않고 덮어쓰기 수로 적는다.
            const ScopedMaterialChange change( MaterialChangeType::Parameter, &self, test::ReflectedMethod<string_view()>::call( self, kGetParentName ), hashed_string( "(all overrides)" ), [&self]
            {
                StringBuilder<constant::buffer::kMax32> text;
                text.appendFormat( "%# overrides", static_cast<uint32>( test::ReflectedFieldRead::edit<vector<MaterialInstance::ValueOverride>>( self, kListValueOverrideField ).size() + test::ReflectedFieldRead::edit<vector<pair<hashed_string, bool>>>( self, kListKeywordOverrideField ).size() ) );
                return text.toString();
            } );
            test::ReflectedFieldRead::edit<vector<MaterialInstance::ValueOverride>>( self, kListValueOverrideField ).clear();
            // 텍스처는 돌려준 뒤 뺀다(syncTextureOverrides) — 여기서 지우면 빌린 참조를 잃는다.
            for ( MaterialInstance::TextureOverride& texture : test::ReflectedFieldRead::edit<vector<MaterialInstance::TextureOverride>>( self, kListTextureOverrideField ) )
            {
                texture._assetPath.clear();
            }
            test::ReflectedFieldRead::edit<vector<pair<hashed_string, bool>>>( self, kListKeywordOverrideField ).clear();
            test::ReflectedFieldRead::write<bool>( self, kRebuildAllField, true );
            test::ReflectedFieldRead::edit<MaterialDefineCache>( self, kDefineCacheField ).markChanged( &self );
            test::ReflectedMethod<void()>::call( self, kMarkRenderDirty );
        }
    };

    struct MaterialInstanceTestUtil
    {
        /** @brief define 목록 @p listDefine 에 @p text 가 있는지 봅니다(글 형식이 달라도 내용으로 견준다 — `sw::string` 과 표준 글의 `==` 는 모호하다). */
        template <typename DefineList>
        static bool hasDefine( const DefineList& listDefine, string_view text )
        {
            for ( const auto& define : listDefine )
            {
                if ( string_view( define.c_str() ) == text )
                    return true;
            }
            return false;
        }

        static constexpr const utf8* kMaterial = R"(<?xml version="1.0" encoding="utf-8"?>
<MaterialDef formatVersion="0" name="Sample" shaderPath="engine/shaders/surface/pbr_lit.hlsl" surfaceModel="Lit" alphaMode="Opaque">
 <_properties>
  <item name="_color" type="Color" defaultValue="1 1 1 1"/>
  <item name="_roughness" type="Range" defaultValue="1" min="0.0" max="1.0"/>
 </_properties>
</MaterialDef>
)";

        static constexpr const utf8* kTexturedMaterial = R"(<?xml version="1.0" encoding="utf-8"?>
<MaterialDef formatVersion="0" name="Textured" shaderPath="engine/shaders/surface/pbr_lit.hlsl" surfaceModel="Lit" alphaMode="Opaque">
 <_properties>
  <item name="_color" type="Color" defaultValue="1 1 1 1"/>
  <item name="_albedoMap" type="Texture2D"/>
  <item name="_normalMap" type="Texture2D"/>
  <item name="_ormMap" type="Texture2D"/>
 </_properties>
</MaterialDef>
)";

        /** @brief 알파를 적지 않은 색, CB 에 없는 키워드 칸, 값을 적은 늘 켜는 define 을 선언한 머티리얼입니다. */
        static constexpr const utf8* kValueRuleMaterial = R"(<?xml version="1.0" encoding="utf-8"?>
<MaterialDef formatVersion="0" name="ValueRules" shaderPath="engine/shaders/surface/pbr_lit.hlsl" surfaceModel="Lit" alphaMode="Opaque">
 <_properties>
  <item name="_tint" type="Color" defaultValue="0.5 0 0"/>
  <item name="_useDetail" type="Keyword" defaultValue="0" shaderKeyword="MATERIAL_DETAIL"/>
 </_properties>
 <_permutations quality="High" shaderLOD="300" usage="StaticMesh">
  <_alwaysDefines>
   <item>MATERIAL_TAG_OUTLINE=1</item>
  </_alwaysDefines>
 </_permutations>
</MaterialDef>
)";
    };

    struct MaterialInstanceSwitchTestUtil
    {
        /** @brief 런타임 스위치(Detail, 끔 키워드 있음) · 에셋 전용 스위치(Wet)를 선언하고 품질을 읽는다고 적은 부모입니다. */
        static constexpr const utf8* kSwitchMaterial = R"(<?xml version="1.0" encoding="utf-8"?>
<MaterialDef formatVersion="0" name="Switches" shaderPath="engine/shaders/surface/pbr_lit.hlsl" surfaceModel="Lit" alphaMode="Opaque">
 <_properties>
  <item name="_color" type="Color" defaultValue="1 1 1 1"/>
 </_properties>
 <_permutations quality="High" shaderLOD="300" usage="StaticMesh">
  <_alwaysDefines>
   <item>MATERIAL_QUALITY_SWITCH</item>
  </_alwaysDefines>
  <_staticSwitches>
   <item name="Detail" keyword="MATERIAL_DETAIL" keywordOff="MATERIAL_PLAIN" bEnabled="0" bShaderFeature="0"/>
   <item name="Wet" keyword="MATERIAL_WET" bEnabled="0" bShaderFeature="1"/>
  </_staticSwitches>
 </_permutations>
</MaterialDef>
)";
    };

    struct MaterialInstanceKeywordValueTestUtil
    {
        /** @brief 키워드를 내는 Bool 칸(`_detailMask` → `MATERIAL_DETAIL_MASK`, 기본 끔)을 선언한 부모입니다. */
        static constexpr const utf8* kKeywordValueMaterial = R"(<?xml version="1.0" encoding="utf-8"?>
<MaterialDef formatVersion="0" name="KeywordValue" shaderPath="engine/shaders/surface/pbr_lit.hlsl" surfaceModel="Lit" alphaMode="Opaque">
 <_properties>
  <item name="_color" type="Color" defaultValue="1 1 1 1"/>
  <item name="_detailMask" type="Bool" defaultValue="0" shaderKeyword="MATERIAL_DETAIL_MASK"/>
 </_properties>
</MaterialDef>
)";
    };

    struct MaterialInstanceReloadTestUtil
    {
        /** @brief 런타임 스위치(Detail, 끔 · 끔 키워드 없음)와 값 칸을 선언한 부모입니다. %# 는 스위치 키워드 · 색 기본값입니다. */
        static string makeParent( const utf8* pKeyword, const utf8* pColor )
        {
            StringBuilder text;
            text.appendFormat( R"(<MaterialDef formatVersion="0" name="Reload" shaderPath="engine/shaders/surface/pbr_lit.hlsl" surfaceModel="Lit" alphaMode="Opaque">
 <_properties>
  <item name="_color" type="Color" defaultValue="%#"/>
  <item name="_roughness" type="Range" defaultValue="1" min="0.0" max="1.0"/>
 </_properties>
 <_permutations quality="High" shaderLOD="300" usage="StaticMesh">
  <_staticSwitches>
   <item name="Detail" keyword="%#" bEnabled="0" bShaderFeature="0"/>
  </_staticSwitches>
 </_permutations>
</MaterialDef>
)",
                               pColor, pKeyword );
            return text.toString();
        }
    };
} // namespace

/**
 * @brief [MaterialInstanceTest] 같은 값을 다시 써도 사본을 새로 만들지 않고, 값이 바뀌면 새 사본에 그 값이 실린다
 */
SW_TEST_CASE( MaterialInstanceTest, SameValueKeepsRenderCopy )
{
    shared_ptr<Material> material = Material::create();
    SW_REQUIRE_TRUE( material->loadFromDetachedText( MaterialInstanceTestUtil::kMaterial ) );
    shared_ptr<MaterialInstance> instance = MaterialInstance::create( material.get() );

    const hashed_string colorName( "_color" );
    const hashed_string valueName( "_roughness" );
    instance->setVectorParameter( colorName, float4{ 0.25f, 0.5f, 0.75f, 1.0f } );
    instance->setScalarParameter( valueName, 0.125f );
    const MaterialRenderBinding first = instance->updateRenderBinding( MaterialRenderInputs::capture() );
    SW_REQUIRE_TRUE( first._data != nullptr );

    instance->setVectorParameter( colorName, float4{ 0.25f, 0.5f, 0.75f, 1.0f } );
    instance->setScalarParameter( valueName, 0.125f );
    const MaterialRenderBinding unchanged = instance->updateRenderBinding( MaterialRenderInputs::capture() );
    SW_EXPECT_TRUE( first._data == unchanged._data );

    instance->setScalarParameter( valueName, 0.5f );
    const MaterialRenderBinding changed = instance->updateRenderBinding( MaterialRenderInputs::capture() );
    SW_EXPECT_TRUE( unchanged._data != changed._data );
    const MaterialProperty* pRoughness = material->findProperty( valueName );
    SW_REQUIRE_TRUE( pRoughness != nullptr );
    float32 roughness{ 0.0f };
    Memory::copy( &roughness, changed._data->_bytes.data() + pRoughness->_offset, sizeof( roughness ) );
    SW_EXPECT_NEAR( 0.5f, roughness, 1e-6f );
}

/**
 * @brief [MaterialInstanceTest] 값 하나만 바뀐 사본은 그 칸만 다시 쓴다 — 다른 덮어쓰기 · 부모 칸은 앞 사본 그대로이고, 거절된 값의 칸은 앞 값이 아니라 부모 값이다
 * @details 변이: 바뀐 칸만 쓰는 길이 칸을 부모 값으로 되돌리지 않으면 모양이 어긋나 버린 `_color` 가 앞 사본의 값(0.25)으로 남는다. 부모 값이 바뀐 뒤에도 앞 사본을 베끼면 새 부모 값 줄이 진다.
 */
SW_TEST_CASE( MaterialInstanceTest, ChangedValuePatchesOnlyItsProperty )
{
    shared_ptr<Material> material = Material::create();
    SW_REQUIRE_TRUE( material->loadFromDetachedText( MaterialInstanceTestUtil::kMaterial ) );
    shared_ptr<MaterialInstance> instance = MaterialInstance::create( material.get() );
    const hashed_string          colorName( "_color" );
    const hashed_string          roughnessName( "_roughness" );
    const MaterialProperty*      pColor     = material->findProperty( colorName );
    const MaterialProperty*      pRoughness = material->findProperty( roughnessName );
    SW_REQUIRE_TRUE( pColor != nullptr && pRoughness != nullptr );
    const auto readFloat = []( const MaterialRenderBinding& binding, uint32 offset )
    {
        float32 value{ -1.0f };
        if ( offset + sizeof( value ) <= binding._data->_bytes.size() )
            Memory::copy( &value, binding._data->_bytes.data() + offset, sizeof( value ) );
        return value;
    };
    // 색 칸은 sRGB 로 적어 선형으로 풀려 묶인다(MaterialPacking `isSRGBColor`).
    const auto toPacked = []( float32 srgb )
    { return Color::decodeSRGB( float3{ srgb, srgb, srgb } )._x; };

    instance->setVectorParameter( colorName, float4{ 0.25f, 0.5f, 0.75f, 1.0f } );
    instance->setScalarParameter( roughnessName, 0.125f );
    const MaterialRenderBinding first = instance->updateRenderBinding( MaterialRenderInputs::capture() );
    SW_REQUIRE_TRUE( first._data != nullptr );

    instance->setScalarParameter( roughnessName, 0.5f );
    const MaterialRenderBinding second = instance->updateRenderBinding( MaterialRenderInputs::capture() );
    SW_REQUIRE_TRUE( second._data != nullptr );
    SW_EXPECT_NEAR( toPacked( 0.25f ), readFloat( second, pColor->_offset ), 1e-6f );
    SW_EXPECT_NEAR( 0.5f, readFloat( second, pRoughness->_offset ), 1e-6f );
    SW_EXPECT_NEAR( 0.125f, readFloat( first, pRoughness->_offset ), 1e-6f ); // 건넨 사본은 불변이다

    // 부모의 값이 바뀌면 덮지 않은 칸이 따라온다(앞 사본을 베끼지 않는다).
    MaterialInstanceTestAccess::clearOverrides( *instance );
    instance->setScalarParameter( roughnessName, 0.5f );
    SW_REQUIRE_TRUE( MaterialTestAccess::setParameter( *material, colorName, "0.125 0.5 0.75 1" ) );
    const MaterialRenderBinding third = instance->updateRenderBinding( MaterialRenderInputs::capture() );
    SW_REQUIRE_TRUE( third._data != nullptr );
    SW_EXPECT_NEAR( toPacked( 0.125f ), readFloat( third, pColor->_offset ), 1e-6f );
    SW_EXPECT_NEAR( 0.5f, readFloat( third, pRoughness->_offset ), 1e-6f );

    // 모양이 어긋난 값은 알리고 버린다 — 칸은 앞 덮어쓰기가 아니라 부모 값이다.
    instance->setVectorParameter( colorName, float4{ 0.75f, 0.75f, 0.75f, 1.0f } );
    (void)instance->updateRenderBinding( MaterialRenderInputs::capture() );
    SW_EXPECT_LOG( "Material.ParameterShapeMismatch" );
    instance->setScalarParameter( colorName, 0.5f );
    const MaterialRenderBinding dropped = instance->updateRenderBinding( MaterialRenderInputs::capture() );
    SW_REQUIRE_TRUE( dropped._data != nullptr );
    SW_EXPECT_NEAR( toPacked( 0.125f ), readFloat( dropped, pColor->_offset ), 1e-6f );
    SW_EXPECT_FALSE( instance->isParameterOverridden( colorName ) );
    SW_EXPECT_NEAR( 0.5f, readFloat( dropped, pRoughness->_offset ), 1e-6f );
}

/**
 * @brief [MaterialInstanceTest] 프로퍼티의 자리(`MaterialParameterHandle`)는 값이 바뀌는 동안 그대로이고, 다시 읽어 배치가 바뀌면 낡아 아무것도 내지 않는다(다시 찾으면 새 번호다)
 */
SW_TEST_CASE( MaterialInstanceTest, ParameterHandleFollowsTheLayoutGeneration )
{
    shared_ptr<Material> material = Material::create();
    SW_REQUIRE_TRUE( material->loadFromDetachedText( MaterialInstanceTestUtil::kMaterial ) );
    const hashed_string           roughnessName( "_roughness" );
    const MaterialParameterHandle handle = MaterialTestAccess::findParameter( *material, roughnessName );
    SW_REQUIRE_TRUE( MaterialTestAccess::findProperty( *material, handle ) != nullptr );
    SW_EXPECT_EQUAL( string( "_roughness" ), MaterialTestAccess::findProperty( *material, handle )->_name );
    SW_EXPECT_TRUE( MaterialTestAccess::findProperty( *material, MaterialTestAccess::findParameter( *material, hashed_string( "_missing" ) ) ) == nullptr );
    SW_EXPECT_TRUE( MaterialTestAccess::findProperty( *material, MaterialParameterHandle{} ) == nullptr );

    SW_REQUIRE_TRUE( MaterialTestAccess::setParameter( *material, roughnessName, "0.25" ) );
    SW_EXPECT_TRUE( MaterialTestAccess::findProperty( *material, handle ) != nullptr );

    SW_REQUIRE_TRUE( material->loadFromDetachedText( MaterialInstanceTestUtil::kTexturedMaterial ) );
    SW_EXPECT_TRUE( MaterialTestAccess::findProperty( *material, handle ) == nullptr );
    MaterialParameterHandle renewed = handle;
    const MaterialProperty* pColor  = material->resolveProperty( hashed_string( "_color" ), renewed );
    SW_REQUIRE_TRUE( pColor != nullptr );
    SW_EXPECT_EQUAL( string( "_color" ), pColor->_name );
}

/**
 * @brief [MaterialInstanceTest] 이진으로 든 값도 조회의 글은 공백으로 나눈 최단 왕복 표현이다
 */
SW_TEST_CASE( MaterialInstanceTest, FloatOverridesKeepTextForm )
{
    shared_ptr<Material> material = Material::create();
    SW_REQUIRE_TRUE( material->loadFromDetachedText( MaterialInstanceTestUtil::kMaterial ) );
    shared_ptr<MaterialInstance> instance = MaterialInstance::create( material.get() );

    instance->setVectorParameter( hashed_string( "_color" ), float4{ 0.25f, 0.5f, 0.75f, 1.5f } );
    instance->setScalarParameter( hashed_string( "_roughness" ), 0.125f );

    string text;
    SW_REQUIRE_TRUE( instance->tryGetParameter( hashed_string( "_color" ), text ) );
    SW_EXPECT_EQUAL( string( "0.25 0.5 0.75 1.5" ), text );
    SW_REQUIRE_TRUE( instance->tryGetParameter( hashed_string( "_roughness" ), text ) );
    SW_EXPECT_EQUAL( string( "0.125" ), text );
    SW_EXPECT_TRUE( instance->isParameterOverridden( hashed_string( "_color" ) ) );

    // 모양이 다른 값은 패킹 때 알리고 버린다.
    instance->setScalarParameter( hashed_string( "_color" ), 0.5f );
    SW_EXPECT_LOG( "Material.ParameterShapeMismatch" );
    (void)instance->updateRenderBinding( MaterialRenderInputs::capture() );
    SW_EXPECT_FALSE( instance->isParameterOverridden( hashed_string( "_color" ) ) );
}

/**
 * @brief [MaterialInstanceTest] 텍스처 칸 수(빈 칸 포함)가 셰이더 define MATERIAL_TEXTURE_COUNT 로 가고 인스턴스도 같은 값이다 — 에뮬 셰이더 변형이 그 칸만 읽는다
 * @details 칸 셋 머티리얼의 웹 변형은 머티리얼 칸 t16..t18 만 남긴다(binding_texture.hlsli SW_MATERIAL_TEXTURE_SLOT_LIMIT). 텍스처 없는 머티리얼은 0 칸이다. */
SW_TEST_CASE( MaterialInstanceTest, TextureSlotCountReachesShaderDefine )
{
    shared_ptr<Material> textured = Material::create();
    SW_REQUIRE_TRUE( textured->loadFromDetachedText( MaterialInstanceTestUtil::kTexturedMaterial ) );
    SW_EXPECT_EQUAL( 3u, MaterialTestAccess::getTextureSlotCount( *textured ) );
    fixed_string<constant::buffer::kMax64> expected;
    formatstring( expected, "%#=3", kMaterialTextureCountDefine );
    SW_EXPECT_TRUE( MaterialInstanceTestUtil::hasDefine( textured->getCachedShaderDefines(), expected ) );
    shared_ptr<MaterialInstance> instance = MaterialInstance::create( textured.get() );
    SW_EXPECT_TRUE( MaterialInstanceTestUtil::hasDefine( instance->getCachedShaderDefines(), expected ) );
    // 레이아웃 리플렉션도 같은 칸 수로 컴파일한다(웹 머티리얼 셰이더는 칸 수가 없으면 #error 다).
    SW_EXPECT_EQUAL( size_t( 1 ), textured->getShaderLayoutDefines().size() );
    SW_EXPECT_TRUE( MaterialInstanceTestUtil::hasDefine( textured->getShaderLayoutDefines(), expected ) );
    // 늘 붙는 define 은 원소 구조체의 칸을 바꾸므로(팀 색 마스크 · UV 이동) 레이아웃 리플렉션도 같이 정의한다. 빠지면 선언한 프로퍼티가 셰이더에 없다고 나온다.
    textured->getPermutations()._listAlwaysDefine.push_back( "MATERIAL_TEAM_MASK" );
    SW_EXPECT_TRUE( MaterialInstanceTestUtil::hasDefine( textured->getShaderLayoutDefines(), "MATERIAL_TEAM_MASK" ) );

    shared_ptr<Material> plain = Material::create();
    SW_REQUIRE_TRUE( plain->loadFromDetachedText( MaterialInstanceTestUtil::kMaterial ) );
    SW_EXPECT_EQUAL( 0u, MaterialTestAccess::getTextureSlotCount( *plain ) );
    fixed_string<constant::buffer::kMax64> expectedPlain;
    formatstring( expectedPlain, "%#=0", kMaterialTextureCountDefine );
    SW_EXPECT_TRUE( MaterialInstanceTestUtil::hasDefine( plain->getCachedShaderDefines(), expectedPlain ) );
    SW_EXPECT_TRUE( plain->getPermutationHash() != textured->getPermutationHash() );
}

/**
 * @brief [MaterialInstanceTest] 패스 PSO 의 칸 0(머티리얼 없는 배치) 위에 머티리얼 변형의 칸 수를 얹으면 같은 자리의 값이 바뀐다 — 같은 이름 define 이 둘이 되지 않는다
 * @details 런타임 PSO 변형과 쿠커가 같은 함수(MaterialPermutation::mergeDefine)로 합쳐 같은 목록 · 같은 차례다.
 */
SW_TEST_CASE( MaterialInstanceTest, TextureCountDefineReplacesPassValue )
{
    vector<string> listDefine{ "SW_PASS_FORWARD", MaterialPermutation::makeTextureCountDefine( 0 ), "SW_PASS_VELOCITY" };
    MaterialPermutation::mergeDefine( listDefine, MaterialPermutation::makeTextureCountDefine( 3 ) );
    MaterialPermutation::mergeDefine( listDefine, "MATERIAL_ALPHA_CUTOFF" );
    SW_REQUIRE_EQUAL( size_t( 4 ), listDefine.size() );
    SW_EXPECT_EQUAL( MaterialPermutation::makeTextureCountDefine( 3 ), listDefine[1] );
    SW_EXPECT_EQUAL( string( "MATERIAL_ALPHA_CUTOFF" ), listDefine[3] );
}

/**
 * @brief [MaterialInstanceTest] 키워드는 부모가 선언한 런타임 스위치만 받는다 — 모르는 이름 · 에셋 전용 스위치는 오류이고 퍼뮤테이션이 그대로다
 * @details 변이: 이름 검사를 지우면 `MATERIAL_TAG_BENCH_CHURN` 같은 쿠킹하지 않은 define 이 퍼뮤테이션에 섞여(배포에서 대체 해시) 해시 줄이 진다.
 */
SW_TEST_CASE( MaterialInstanceTest, KeywordsMustBeDeclaredByParent )
{
    SW_EXPECT_LOG( "MaterialInstance.KeywordUnknown" );
    SW_EXPECT_LOG( "MaterialInstance.KeywordNotRuntime" );
    shared_ptr<Material> material = Material::create();
    SW_REQUIRE_TRUE( material->loadFromDetachedText( MaterialInstanceSwitchTestUtil::kSwitchMaterial ) );
    shared_ptr<MaterialInstance> instance = MaterialInstance::create( material.get() );
    const uint64                 baseHash = instance->getPermutationHash();
    SW_EXPECT_EQUAL( material->getPermutationHash(), baseHash );

    SW_EXPECT_FALSE( instance->setKeywordEnabled( hashed_string( "MATERIAL_TAG_BENCH_CHURN" ), true ) );
    SW_EXPECT_FALSE( instance->setKeywordEnabled( hashed_string( "Wet" ), true ) );
    SW_EXPECT_EQUAL( baseHash, instance->getPermutationHash() );

    shared_ptr<MaterialInstance> orphan = MaterialInstance::create( nullptr );
    SW_EXPECT_FALSE( orphan->setKeywordEnabled( hashed_string( "Detail" ), true ) );

    // 이름으로 켜도 키워드로 켜도 같은 스위치 한 칸이고, 부모가 그 스위치를 켠 것과 같은 define · 해시다(쿠커가 굽는 조합).
    SW_EXPECT_TRUE( instance->setKeywordEnabled( hashed_string( "MATERIAL_DETAIL" ), true ) );
    SW_EXPECT_TRUE( MaterialInstanceTestUtil::hasDefine( instance->getCachedShaderDefines(), "MATERIAL_DETAIL" ) );
    SW_EXPECT_FALSE( MaterialInstanceTestUtil::hasDefine( instance->getCachedShaderDefines(), "MATERIAL_PLAIN" ) ); // 덮어쓰기는 define 글이 아니라 부모 칸의 값이다
    SW_REQUIRE_TRUE( material->setStaticSwitch( hashed_string( "Detail" ), true ) );
    shared_ptr<MaterialInstance> plain = MaterialInstance::create( material.get() );
    SW_EXPECT_EQUAL( plain->getPermutationHash(), instance->getPermutationHash() );
    SW_EXPECT_TRUE( instance->setKeywordEnabled( hashed_string( "Detail" ), false ) );
    SW_EXPECT_FALSE( MaterialInstanceTestUtil::hasDefine( instance->getCachedShaderDefines(), "MATERIAL_DETAIL" ) );
}

/**
 * @brief [MaterialInstanceTest] 질의 API 는 변형의 define 으로 답한다 — 켜진 키워드(유니티 `IsKeywordEnabled`)와 패스가 이 머티리얼을 그리는지(`FindPass` 자리, 드로우 · 쿠커와 같은 판정)
 * @details 변이: 인스턴스 질의가 부모 define 을 보면 런타임으로 켠 `MATERIAL_DETAIL` 이 꺼짐으로 나와 둘째 묶음이 진다. 거르기 판정이 제외 define 을 보지 않으면 셋째 묶음이 진다.
 *          이름 규칙이 앞부분 일치면 마지막 단언이 진다.
 */
SW_TEST_CASE( MaterialInstanceTest, QueriesAnswerFromTheVariantDefines )
{
    shared_ptr<Material> material = Material::create();
    SW_REQUIRE_TRUE( material->loadFromDetachedText( MaterialInstanceSwitchTestUtil::kSwitchMaterial ) );
    SW_EXPECT_FALSE( material->isKeywordEnabled( "MATERIAL_DETAIL" ) );
    SW_EXPECT_FALSE( material->isKeywordEnabled( "Detail" ) ); // 스위치 이름은 키워드가 아니다

    shared_ptr<MaterialInstance> instance = MaterialInstance::create( material.get() );
    SW_REQUIRE_TRUE( instance->setKeywordEnabled( hashed_string( "Detail" ), true ) );
    SW_EXPECT_FALSE( material->isKeywordEnabled( "MATERIAL_DETAIL" ) ); // 부모는 그대로다

    const vector<string> listDefine{ "MATERIAL_TEXTURE_COUNT=3", "MATERIAL_X" };
    SW_EXPECT_TRUE( MaterialPermutation::hasDefineName( listDefine, kMaterialTextureCountDefine ) ); // NAME=VALUE 는 이름으로 본다
    SW_EXPECT_FALSE( MaterialPermutation::hasDefineName( listDefine, "MATERIAL_TEXTURE" ) );         // 앞부분만 같은 이름은 다른 키워드다
}

/**
 * @brief [MaterialInstanceTest] 품질 define 은 에셋 품질과 품질 상한 중 낮은 쪽이고, 상한을 바꾸면 해시가 바뀌며 인스턴스 · 런타임 스위치 조합 · 기본 변형도 따른다
 * @details 언리얼 r.MaterialQualityLevel 처럼 플랫폼(Android = Medium)과 품질 단계가 상한을 낮춘다. 변이: 상한을 무시하면 둘째 묶음이, 상한으로 에셋 품질을 올리면 넷째 묶음이,
 *          품질 define 을 모든 머티리얼에 얹으면 다섯째 묶음이 진다.
 */
SW_TEST_CASE( MaterialInstanceTest, QualityDefineFollowsTheLowerOfAssetAndPlatform )
{
    shared_ptr<Material> material = Material::create();
    SW_REQUIRE_TRUE( material->loadFromDetachedText( MaterialInstanceSwitchTestUtil::kSwitchMaterial ) ); // quality="High"
    shared_ptr<MaterialInstance> instance = MaterialInstance::create( material.get() );

    // 1) 캐시 밖 머티리얼은 상한이 없다(Epic) — 에셋 품질 그대로다.
    SW_EXPECT_TRUE( material->getQualityLevel() == MaterialQualityLevel::Epic );
    SW_EXPECT_TRUE( MaterialInstanceTestUtil::hasDefine( material->getCachedShaderDefines(), "MATERIAL_QUALITY=2" ) );
    SW_EXPECT_TRUE( MaterialInstanceTestUtil::hasDefine( material->getCachedShaderDefines(), "MATERIAL_QUALITY_HIGH" ) );
    const uint64 highHash = material->getPermutationHash();

    // 2) 상한을 낮추면 define · 해시가 바뀌고 인스턴스도 부모의 상한을 따른다.
    material->setQualityCap( MaterialQualityLevel::Medium, MaterialPermutation::kNoShaderLODCap );
    SW_EXPECT_TRUE( MaterialInstanceTestUtil::hasDefine( material->getCachedShaderDefines(), "MATERIAL_QUALITY=1" ) );
    SW_EXPECT_TRUE( MaterialInstanceTestUtil::hasDefine( material->getCachedShaderDefines(), "MATERIAL_QUALITY_MEDIUM" ) );
    SW_EXPECT_FALSE( MaterialInstanceTestUtil::hasDefine( material->getCachedShaderDefines(), "MATERIAL_QUALITY=2" ) );
    SW_EXPECT_TRUE( material->getPermutationHash() != highHash );
    SW_EXPECT_TRUE( MaterialInstanceTestUtil::hasDefine( instance->getCachedShaderDefines(), "MATERIAL_QUALITY=1" ) );

    // 3) 런타임 스위치 조합(쿠커 · PSO 미리 만들기)과 기본 변형도 같은 상한이다.
    vector<vector<string>> listVariant;
    vector<uint64>         listHash;
    material->collectRuntimeSwitchVariants( listVariant, listHash );
    SW_REQUIRE_TRUE( listVariant.size() == 2 );
    for ( const vector<string>& listDefine : listVariant )
    {
        SW_EXPECT_TRUE( MaterialInstanceTestUtil::hasDefine( listDefine, "MATERIAL_QUALITY=1" ) );
    }
    vector<string> listBaseDefine;
    material->computeBaseShaderDefines( listBaseDefine );
    SW_EXPECT_TRUE( MaterialInstanceTestUtil::hasDefine( listBaseDefine, "MATERIAL_QUALITY=1" ) );

    // 4) 상한이 에셋 품질보다 높아도 올리지 않는다.
    material->getPermutations()._quality = MaterialQualityLevel::Low;
    material->setQualityCap( MaterialQualityLevel::Low, MaterialPermutation::kNoShaderLODCap );
    material->setQualityCap( MaterialQualityLevel::Epic, MaterialPermutation::kNoShaderLODCap );
    SW_EXPECT_TRUE( MaterialInstanceTestUtil::hasDefine( material->getCachedShaderDefines(), "MATERIAL_QUALITY=0" ) );
    SW_EXPECT_TRUE( MaterialInstanceTestUtil::hasDefine( material->getCachedShaderDefines(), "MATERIAL_QUALITY_LOW" ) );

    // 5) 품질을 읽는다고 적지 않은 머티리얼(`MATERIAL_QUALITY_SWITCH` 없음)은 품질 define 이 없고 상한을 바꿔도 해시가 같다 — 단계마다 변형을 가르지 않는다.
    shared_ptr<Material> plain = Material::create();
    SW_REQUIRE_TRUE( plain->loadFromDetachedText( MaterialInstanceTestUtil::kMaterial ) );
    const uint64 plainHash = plain->getPermutationHash();
    plain->setQualityCap( MaterialQualityLevel::Low, MaterialPermutation::kNoShaderLODCap );
    SW_EXPECT_FALSE( MaterialPermutation::hasDefineName( plain->getCachedShaderDefines(), "MATERIAL_QUALITY" ) );
    SW_EXPECT_FALSE( MaterialPermutation::hasDefineName( plain->getCachedShaderDefines(), "MATERIAL_QUALITY_LOW" ) );
    SW_EXPECT_TRUE( plain->getPermutationHash() == plainHash );
}

/**
 * @brief [MaterialInstanceTest] `SHADER_LOD` 는 에셋 값과 셰이더 LOD 상한 중 낮은 쪽이고, 상한을 바꾸면 해시가 바뀌며 인스턴스 · 런타임 스위치 조합 · 기본 변형도 따른다
 * @details 유니티 Shader.globalMaximumLOD 처럼 플랫폼 · 품질 단계가 상한(`RenderSettings::_maxShaderLOD`)을 낮춘다. 변이: 상한을 무시하면 둘째 묶음이, 상한으로 에셋 값을 올리면 넷째 묶음이 진다.
 */
SW_TEST_CASE( MaterialInstanceTest, ShaderLODDefineFollowsTheLowerOfAssetAndPlatform )
{
    shared_ptr<Material> material = Material::create();
    SW_REQUIRE_TRUE( material->loadFromDetachedText( MaterialInstanceSwitchTestUtil::kSwitchMaterial ) ); // shaderLOD="300"
    shared_ptr<MaterialInstance> instance = MaterialInstance::create( material.get() );

    // 1) 캐시 밖 머티리얼은 상한이 없다 — 에셋 값 그대로다.
    SW_EXPECT_TRUE( material->getMaxShaderLOD() == MaterialPermutation::kNoShaderLODCap );
    SW_EXPECT_TRUE( MaterialInstanceTestUtil::hasDefine( material->getCachedShaderDefines(), "SHADER_LOD=300" ) );
    const uint64 noCapHash = material->getPermutationHash();

    // 2) 상한을 낮추면 define · 해시가 바뀌고 인스턴스도 부모의 상한을 따른다. 품질 상한은 그대로다.
    material->setQualityCap( MaterialQualityLevel::Epic, 200 );
    SW_EXPECT_TRUE( MaterialInstanceTestUtil::hasDefine( material->getCachedShaderDefines(), "SHADER_LOD=200" ) );
    SW_EXPECT_FALSE( MaterialInstanceTestUtil::hasDefine( material->getCachedShaderDefines(), "SHADER_LOD=300" ) );
    SW_EXPECT_TRUE( MaterialInstanceTestUtil::hasDefine( material->getCachedShaderDefines(), "MATERIAL_QUALITY=2" ) );
    SW_EXPECT_TRUE( material->getPermutationHash() != noCapHash );
    SW_EXPECT_TRUE( MaterialInstanceTestUtil::hasDefine( instance->getCachedShaderDefines(), "SHADER_LOD=200" ) );

    // 3) 런타임 스위치 조합(쿠커 · PSO 미리 만들기)과 기본 변형도 같은 상한이다.
    vector<vector<string>> listVariant;
    vector<uint64>         listHash;
    material->collectRuntimeSwitchVariants( listVariant, listHash );
    SW_REQUIRE_TRUE( listVariant.size() == 2 );
    for ( const vector<string>& listDefine : listVariant )
    {
        SW_EXPECT_TRUE( MaterialInstanceTestUtil::hasDefine( listDefine, "SHADER_LOD=200" ) );
    }
    vector<string> listBaseDefine;
    material->computeBaseShaderDefines( listBaseDefine );
    SW_EXPECT_TRUE( MaterialInstanceTestUtil::hasDefine( listBaseDefine, "SHADER_LOD=200" ) );

    // 4) 상한이 에셋 값보다 높아도 올리지 않는다(바탕 설정 600).
    material->setQualityCap( MaterialQualityLevel::Epic, 600 );
    SW_EXPECT_TRUE( MaterialInstanceTestUtil::hasDefine( material->getCachedShaderDefines(), "SHADER_LOD=300" ) );
    SW_EXPECT_TRUE( material->getPermutationHash() == noCapHash );
}

/**
 * @brief [MaterialInstanceTest] 키워드를 내는 Bool 칸은 값 API 가 오류로 거절해 define · 해시가 그대로다. 런타임 전환은 부모가 선언한 런타임 스위치(`setKeywordEnabled`)로, 고정한 값은 자식 머티리얼로만 된다
 * @details 변이: 값 API 가 키워드 칸을 받으면(예전) 쿠킹하지 않은 `MATERIAL_DETAIL_MASK` 조합이 생겨 해시 줄이 진다.
 */
SW_TEST_CASE( MaterialInstanceTest, KeywordValueIsRejected )
{
    SW_EXPECT_LOG( "MaterialInstance.StaticValueRejected" );
    shared_ptr<Material> material = Material::create();
    SW_REQUIRE_TRUE( material->loadFromDetachedText( MaterialInstanceKeywordValueTestUtil::kKeywordValueMaterial ) );
    SW_EXPECT_FALSE( MaterialInstanceTestUtil::hasDefine( material->getCachedShaderDefines(), "MATERIAL_DETAIL_MASK" ) );

    shared_ptr<MaterialInstance> instance = MaterialInstance::create( material.get() );
    const uint64                 baseHash = instance->getPermutationHash();
    SW_EXPECT_FALSE( instance->setParameter( hashed_string( "_detailMask" ), "1" ) );
    instance->setScalarParameter( hashed_string( "_detailMask" ), 1.0f );
    SW_EXPECT_FALSE( instance->isParameterOverridden( hashed_string( "_detailMask" ) ) );
    SW_EXPECT_FALSE( MaterialInstanceTestUtil::hasDefine( instance->getCachedShaderDefines(), "MATERIAL_DETAIL_MASK" ) );
    SW_EXPECT_EQUAL( baseHash, instance->getPermutationHash() );
    SW_EXPECT_TRUE( instance->setParameter( hashed_string( "_color" ), "0.5 0.5 0.5 1" ) ); // 값 칸은 그대로 받는다

    // 런타임 스위치 길은 그대로다 — 부모가 선언한 `bShaderFeature="0"` 스위치는 런타임에 켜고 끈다.
    shared_ptr<Material> switches = Material::create();
    SW_REQUIRE_TRUE( switches->loadFromDetachedText( MaterialInstanceSwitchTestUtil::kSwitchMaterial ) );
    shared_ptr<MaterialInstance> runtime = MaterialInstance::create( switches.get() );
    SW_EXPECT_TRUE( runtime->setKeywordEnabled( hashed_string( "Detail" ), true ) );
    SW_EXPECT_TRUE( MaterialInstanceTestUtil::hasDefine( runtime->getCachedShaderDefines(), "MATERIAL_DETAIL" ) );
}

/**
 * @brief [MaterialInstanceTest] 부모를 다시 읽으면 인스턴스의 정의 · 렌더 사본이 새 부모를 따른다 — 부모 자신의 해시가 같아도(덮은 스위치의 키워드 이름만 바뀜) 옛 define 을 쥐지 않는다
 * @details 변이: 인스턴스가 부모 퍼뮤테이션 해시만 보면(예전) 끈 스위치의 키워드 이름 변경은 부모 define 을 바꾸지 않아 `MATERIAL_DETAIL_V2` 줄이 진다.
 *          덮지 않은 값 칸은 부모 바이트 세대로 다시 복사된다(`updateRenderBinding`).
 */
SW_TEST_CASE( MaterialInstanceTest, ParentReloadRefreshesInstanceCaches )
{
    shared_ptr<Material> material = Material::create();
    SW_REQUIRE_TRUE( material->loadFromDetachedText( MaterialInstanceReloadTestUtil::makeParent( "MATERIAL_DETAIL", "1 1 1 1" ) ) );
    shared_ptr<MaterialInstance> instance = MaterialInstance::create( material.get() );
    SW_REQUIRE_TRUE( instance->setKeywordEnabled( hashed_string( "Detail" ), true ) );
    instance->setScalarParameter( hashed_string( "_roughness" ), 0.25f );
    SW_EXPECT_TRUE( MaterialInstanceTestUtil::hasDefine( instance->getCachedShaderDefines(), "MATERIAL_DETAIL" ) );
    const MaterialRenderBinding before     = instance->updateRenderBinding( MaterialRenderInputs::capture() );
    const uint64                parentHash = material->getPermutationHash();
    SW_REQUIRE_TRUE( before._data != nullptr );

    SW_REQUIRE_TRUE( material->loadFromDetachedText( MaterialInstanceReloadTestUtil::makeParent( "MATERIAL_DETAIL_V2", "0.5 0.25 0.125 1" ) ) );
    SW_EXPECT_EQUAL( parentHash, material->getPermutationHash() ); // 부모 자신의 define 은 같다 — 해시만 보면 놓치는 경우다
    SW_EXPECT_TRUE( MaterialInstanceTestUtil::hasDefine( instance->getCachedShaderDefines(), "MATERIAL_DETAIL_V2" ) );
    SW_EXPECT_FALSE( MaterialInstanceTestUtil::hasDefine( instance->getCachedShaderDefines(), "MATERIAL_DETAIL" ) );

    const MaterialRenderBinding after = instance->updateRenderBinding( MaterialRenderInputs::capture() );
    SW_REQUIRE_TRUE( after._data != nullptr );
    SW_EXPECT_TRUE( before._data != after._data );
    const MaterialProperty* pColor     = material->findProperty( hashed_string( "_color" ) );
    const MaterialProperty* pRoughness = material->findProperty( hashed_string( "_roughness" ) );
    SW_REQUIRE_TRUE( pColor != nullptr && pRoughness != nullptr );
    float32 arrColor[4]{};
    float32 roughness{ 0.0f };
    Memory::copy( arrColor, after._data->_bytes.data() + pColor->_offset, sizeof( arrColor ) );
    Memory::copy( &roughness, after._data->_bytes.data() + pRoughness->_offset, sizeof( roughness ) );
    SW_EXPECT_NEAR( Color::decodeSRGB( float3{ 0.5f, 0.5f, 0.5f } )._x, arrColor[0], 1e-6f ); // 덮지 않은 칸은 새 부모 값(sRGB 색을 선형으로 푼 값)
    SW_EXPECT_NEAR( 0.25f, roughness, 1e-6f );                                                // 덮은 칸은 인스턴스 값
}

/** @brief [MaterialInstanceTest] 실수 파라미터는 덮어쓰기 전에는 부모 값이고, 덮어쓴 뒤 지우면 부모 값으로 돌아온다(시퀀서 `material.<이름>` 트랙의 읽기 · 되돌리기) */
SW_TEST_CASE( MaterialInstanceTest, FloatParameterReadsParentUntilOverridden )
{
    shared_ptr<Material> material = Material::create();
    SW_REQUIRE_TRUE( material->loadFromDetachedText( MaterialInstanceTestUtil::kMaterial ) );
    const hashed_string roughnessName( "_roughness" );

    float4 parentValue{};
    bool   bOverridden = true;
    SW_REQUIRE_EQUAL( 1u, MaterialInstance::readFloatParameter( *material, nullptr, roughnessName, parentValue, bOverridden ) );
    SW_EXPECT_FALSE( bOverridden );

    shared_ptr<MaterialInstance> instance = MaterialInstance::create( material.get() );
    instance->writeFloatParameter( roughnessName, float4{ 0.125f, 0.0f, 0.0f, 0.0f }, 1 );
    float4 value{};
    SW_REQUIRE_EQUAL( 1u, MaterialInstance::readFloatParameter( *material, instance.get(), roughnessName, value, bOverridden ) );
    SW_EXPECT_TRUE( bOverridden );
    SW_EXPECT_NEAR( 0.125f, value._x, 1e-6f );

    instance->clearParameter( roughnessName );
    SW_REQUIRE_EQUAL( 1u, MaterialInstance::readFloatParameter( *material, instance.get(), roughnessName, value, bOverridden ) );
    SW_EXPECT_FALSE( bOverridden );
    SW_EXPECT_NEAR( parentValue._x, value._x, 1e-6f );
    SW_EXPECT_EQUAL( 0u, MaterialInstance::readFloatParameter( *material, instance.get(), hashed_string( "_missing" ), value, bOverridden ) );
}

/** @brief [MaterialInstanceTest] 읽는 쪽은 패커 · 변형 규칙을 따른다 — 알파를 적지 않은 색의 알파는 1, CB 에 없는 칸은 바이트가 없고, `NAME=VALUE` define 은 이름으로 거른다 */
SW_TEST_CASE( MaterialInstanceTest, ReadersFollowThePackingAndDefineRules )
{
    shared_ptr<Material> material = Material::create();
    SW_REQUIRE_TRUE( material->loadFromDetachedText( MaterialInstanceTestUtil::kValueRuleMaterial ) );

    float4 tint{};
    bool   bOverridden = false;
    SW_REQUIRE_EQUAL( 4u, MaterialInstance::readFloatParameter( *material, nullptr, hashed_string( "_tint" ), tint, bOverridden ) );
    SW_EXPECT_NEAR( 1.0f, tint._w, 1e-6f );

    float32 scalar = -1.0f;
    SW_EXPECT_FALSE( MaterialTestAccess::tryGetScalarParameter( *material, hashed_string( "_useDetail" ), scalar ) ); // 오프셋 0 의 다른 칸을 읽지 않는다
}

SW_TEST_FILE_END()
