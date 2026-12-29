#include "pch.h"

#include "Core/File/FileUtil.h"
#include "Core/File/ProcessRoots.h"

#include "Engine/Base/Subsystem/EngineSubsystems.h"
#include "Engine/System/Config/EngineDefaultAssets.h"
#include "Engine/Data/Serialization/Format/AssetXMLFormat.h"
#include "Engine/Rendering/Graphics/Material/Material.h"
#include "Engine/Rendering/Graphics/Material/MaterialDef.h"
#include "Engine/Rendering/Graphics/Material/MaterialPermutation.h"
#include "Engine/Rendering/Graphics/Shader/Compile/ShaderCooker.h"
#include "Engine/Data/Serialization/XML/XMLDocument.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Engine/Data/Content/ScopedScratchDomain.h"
#include "Unit/Engine/Rendering/Graphics/Material/MaterialXMLTestAccess.h"

SW_TEST_FILE_BEGIN( TestMaterialXML )

// MaterialXMLTest — 저장소의 실제 .material 을 읽어 프로퍼티 깃발(bSrgb · bHdr)이 데이터대로인지(nogpu).
// 약어 일괄 변경(1dafbae0c9)이 읽기 철자를 bSRGB · bHDR 로 바꿔 데이터의 bSrgb="0" 이 조용히 기본값(true)이 되었다 — 스플랫 · 노멀 맵이 sRGB 로 읽혔다.

namespace
{
    bool findProperty( const sw::string& relativePath, const utf8* pName, sw::MaterialProperty& outProp )
    {
        sw::string                                       text;
        sw::StringBuilder<sw::constant::buffer::kMax256> path;
        path.appendFormat( "%#/%#", sw::ProcessRoots::get()._project.str(), relativePath );
        if ( sw::FileUtil::readTextFile( sw::FileUtil::toDiskPath( path.view() ), text ).has_value() == false )
            return false;
        sw::XMLDocument doc;
        if ( doc.parse( text ) == false )
            return false;
        for ( const sw::XMLNode item : doc.getRoot( "MaterialDef" ).findChild( "_properties" ).children( "item" ) )
        {
            sw::MaterialProperty prop{};
            if ( sw::MaterialXMLTestAccess::parsePropertyNode( item, prop ) == false )
                return false;
            if ( prop._name == pName )
            {
                outProp = prop;
                return true;
            }
        }
        return false;
    }

    // 부모 상속 테스트의 부모 — 프로퍼티 둘(색 · 거칠기)과 퍼뮤테이션 하나.
    constexpr const utf8* kParentMaterial = R"(<?xml version="1.0" encoding="utf-8"?>
<MaterialDef formatVersion="0" name="ParentMat" shaderPath="engine/shaders/surface/forward_lit.hlsl" surfaceModel="Lit" alphaMode="Opaque">
 <_properties>
  <item name="_color" type="Color" defaultValue="1 1 1 1" displayName="Base Color" group="Surface" bSrgb="1" />
  <item name="_roughness" type="Range" defaultValue="0.5" min="0.0" max="1.0" group="Surface" />
 </_properties>
 <_permutations quality="High" shaderLOD="300" usage="StaticMesh">
  <_alwaysDefines>
   <item>MATERIAL_DOMAIN_SURFACE</item>
  </_alwaysDefines>
 </_permutations>
</MaterialDef>
)";
} // namespace

/**
 * @brief [MaterialXMLTest] 실제 머티리얼의 bSrgb="0" · bHdr="1" 이 그대로 읽힌다
 */
SW_TEST_CASE( MaterialXMLTest, ReadsSrgbAndHDRFlagsOfRealMaterials )
{
    sw::MaterialProperty splat{};
    SW_REQUIRE_TRUE( findProperty( "Content/engine/resource/materials/nature/terrain.material", "_splatMap", splat ) );
    SW_EXPECT_TRUE( splat._bSRGB == 0 );

    sw::MaterialProperty emissive{};
    SW_REQUIRE_TRUE( findProperty( "Content/engine/resource/materials/effects/toon.material", "_emissiveColor", emissive ) );
    SW_EXPECT_TRUE( emissive._bHDR == 1 );
    SW_EXPECT_TRUE( emissive._bSRGB == 1 );
}

/**
 * @brief [MaterialXMLTest] 모르는 속성(글자가 뒤바뀐 bSrbg)은 기본값이 되지 않고 읽기 실패다. 대소문자만 다른 이름(bSRGB)은 이름 규칙상 같은 칸이다
 */
SW_TEST_CASE( MaterialXMLTest, RejectsMisspelledPropertyAttribute )
{
    sw::XMLDocument doc;
    SW_REQUIRE_TRUE( doc.parse( "<item name=\"_albedoMap\" type=\"Texture2D\" bSrbg=\"0\"/>" ) );
    sw::MaterialProperty prop{};
    SW_EXPECT_LOG( "XMLFields.UnknownField" );
    SW_EXPECT_FALSE( sw::MaterialXMLTestAccess::parsePropertyNode( doc.getRoot( "item" ), prop ) );
}

/**
 * @brief [MaterialXMLTest] 칸 형식(`shaderType`)은 파일에 적지 않는다 — 셰이더 리플렉션이 정하므로 적으면 읽기 실패이고, 읽기 전에는 CPU 형식의 기본 형식이다
 */
SW_TEST_CASE( MaterialXMLTest, ShaderTypeIsNotAFileField )
{
    sw::XMLDocument written;
    SW_REQUIRE_TRUE( written.parse( "<item name=\"_color\" type=\"Color\" shaderType=\"Float4\" defaultValue=\"1 1 1 1\"/>" ) );
    sw::MaterialProperty prop{};
    SW_EXPECT_LOG( "XMLFields.UnknownField" );
    SW_EXPECT_FALSE( sw::MaterialXMLTestAccess::parsePropertyNode( written.getRoot( "item" ), prop ) );

    sw::XMLDocument plain;
    SW_REQUIRE_TRUE( plain.parse( "<item name=\"_color\" type=\"Color\" defaultValue=\"1 1 1 1\"/>" ) );
    SW_REQUIRE_TRUE( sw::MaterialXMLTestAccess::parsePropertyNode( plain.getRoot( "item" ), prop ) );
    SW_EXPECT_TRUE( prop._shaderType == sw::MaterialPropertyType::Unknown ); // 패킹 · 리플렉션이 채운다(`getDefaultShaderTypeFor` · `matchPropertiesToSchema`)
}

/**
 * @brief [MaterialXMLTest] 현재 판(formatVersion=0)의 XML 을 에셋 id 로 읽는다 — 이름 · 셰이더 경로가 그대로다
 */
SW_TEST_CASE( MaterialXMLTest, AssetFormatAcceptsCurrentMaterialXML )
{
    const sw::string                                 shaderPath = sw::engine::EngineScopeUtil::getSubsystem<sw::EngineDefaultAssets>()._shaderForwardLit.get();
    sw::StringBuilder<sw::constant::buffer::kMax512> currentBuilder;
    currentBuilder.appendFormat( R"(<?xml version="1.0" encoding="utf-8"?>
<MaterialDef formatVersion="0" name="CurrentMat" shaderPath="%#" surfaceModel="Lit" alphaMode="Opaque">
 <_properties>
  <item name="_color" type="Color" defaultValue="1 0 0 1"/>
 </_properties>
</MaterialDef>
)",
                                 shaderPath );
    const sw::string_view current = currentBuilder.view();

    sw::XMLDocument doc;
    SW_REQUIRE_TRUE( doc.parse( current ) );
    const sw::XMLNode root = doc.getRoot( "MaterialDef" );
    SW_REQUIRE_TRUE( root.isValid() );
    SW_EXPECT_TRUE( sw::AssetXMLFormat::upgradeToCurrentXMLVersion( sw::Material::kAssetType, root ) );
    SW_EXPECT_TRUE( sw::AssetXMLFormat::readXMLVersion( root ) == sw::Material::kAssetType._formatVersion );

    const sw::test::ScopedScratchDomain domain;
    SW_REQUIRE_TRUE( sw::FileUtil::writeFile( domain.makeDiskPath( "current.material" ), current ).has_value() );
    sw::shared_ptr<sw::Material> material = sw::Material::create();
    SW_EXPECT_TRUE( material->loadFromAsset( sw::test::ScopedScratchDomain::makeID( "current.material" ) ) );
    SW_EXPECT_EQUAL( sw::string( "CurrentMat" ), material->getName() );
    SW_EXPECT_EQUAL( shaderPath, material->getShaderPath() );
}

/**
 * @brief [MaterialXMLTest] 부모를 가리키는 머티리얼은 부모 칸 위에 자식이 적은 값만 덮는다 — 셰이더 · 다른 프로퍼티 · 퍼뮤테이션은 부모 것이다(언리얼 Material Instance)
 */
SW_TEST_CASE( MaterialXMLTest, ChildInheritsParentAndOverridesOnlyWrittenValues )
{
    const sw::test::ScopedScratchDomain domain;
    SW_REQUIRE_TRUE( sw::FileUtil::writeFile( domain.makeDiskPath( "parent.material" ), kParentMaterial ).has_value() );
    sw::StringBuilder<sw::constant::buffer::kMax512> child;
    child.appendFormat( R"(<?xml version="1.0" encoding="utf-8"?>
<MaterialDef formatVersion="0" name="ChildMat" _base="%#">
 <_properties>
  <item name="_color" defaultValue="0.2 0.4 0.6 1" />
 </_properties>
</MaterialDef>
)",
                        sw::test::ScopedScratchDomain::makeID( "parent.material" ).str() );
    SW_REQUIRE_TRUE( sw::FileUtil::writeFile( domain.makeDiskPath( "child.material" ), child.view() ).has_value() );

    sw::shared_ptr<sw::Material> material = sw::Material::create();
    SW_REQUIRE_TRUE( material->loadFromAsset( sw::test::ScopedScratchDomain::makeID( "child.material" ) ) );
    SW_EXPECT_EQUAL( sw::string( "ChildMat" ), material->getName() );
    SW_EXPECT_EQUAL( sw::string( "engine/shaders/surface/forward_lit.hlsl" ), material->getShaderPath() );
    const sw::MaterialProperty* pColor     = material->findProperty( sw::hashed_string( "_color" ) );
    const sw::MaterialProperty* pRoughness = material->findProperty( sw::hashed_string( "_roughness" ) );
    SW_REQUIRE_TRUE( pColor != nullptr && pRoughness != nullptr );
    SW_EXPECT_EQUAL( sw::string( "0.2 0.4 0.6 1" ), pColor->_defaultValue );
    SW_EXPECT_EQUAL( sw::string( "Base Color" ), pColor->_displayName ); // 자식이 적지 않은 속성은 부모 것
    SW_EXPECT_TRUE( pColor->_bSRGB == 1 );
    SW_EXPECT_EQUAL( sw::string( "0.5" ), pRoughness->_defaultValue );
    SW_REQUIRE_EQUAL( size_t{ 1 }, material->getPermutations()._listAlwaysDefine.size() );
    SW_EXPECT_EQUAL( sw::string( "MATERIAL_DOMAIN_SURFACE" ), material->getPermutations()._listAlwaysDefine[0] );

    // 저장은 부모와 다른 칸만 적는다 — 다시 읽으면 같은 값이다.
    const sw::string saved = material->saveToString();
    SW_EXPECT_TRUE( saved.find( "_base=" ) != sw::string::npos );
    SW_EXPECT_TRUE( saved.find( "_roughness" ) == sw::string::npos );
    SW_EXPECT_TRUE( saved.find( "_permutations" ) == sw::string::npos );
    sw::shared_ptr<sw::Material> reread = sw::Material::create();
    SW_REQUIRE_TRUE( reread->loadFromDetachedText( saved ) );
    const sw::MaterialProperty* pRereadColor = reread->findProperty( sw::hashed_string( "_color" ) );
    SW_REQUIRE_TRUE( pRereadColor != nullptr );
    SW_EXPECT_EQUAL( sw::string( "0.2 0.4 0.6 1" ), pRereadColor->_defaultValue );
}

/**
 * @brief [MaterialXMLTest] 자식의 `_permutations` 는 부모 것과 이름으로 합친다 — 더할 define 한 줄 · 바꿀 스위치 칸만 적고, 지울 것은 `_op="Remove"` 다
 * @details 변이: 통째로 바꾸면(예전) 부모의 define · 스위치 키워드 · 멀티 컴파일이 사라진다. 저장이 기본값 칸을 생략하면 부모가 켠 스위치를 끈 자식이 저장 뒤 다시 켜진다.
 */
SW_TEST_CASE( MaterialXMLTest, ChildPermutationsMergeByName )
{
    static constexpr const utf8*        kPermutationParent = R"(<?xml version="1.0" encoding="utf-8"?>
<MaterialDef formatVersion="0" name="PermutationParent" shaderPath="engine/shaders/surface/forward_lit.hlsl" surfaceModel="Lit" alphaMode="Opaque">
 <_permutations quality="Low" shaderLOD="200" usage="StaticMesh">
  <_alwaysDefines>
   <item>MATERIAL_DOMAIN_SURFACE</item>
   <item>MATERIAL_PARENT_ONLY</item>
  </_alwaysDefines>
  <_staticSwitches>
   <item name="Detail" keyword="MATERIAL_DETAIL" keywordOff="MATERIAL_PLAIN" bEnabled="1" bShaderFeature="0"/>
  </_staticSwitches>
  <_multiCompiles>
   <item name="FogMode" selected="FOG_OFF"><_listChoice><item>FOG_OFF</item><item>FOG_EXP</item></_listChoice></item>
  </_multiCompiles>
 </_permutations>
</MaterialDef>
)";
    const sw::test::ScopedScratchDomain domain;
    SW_REQUIRE_TRUE( sw::FileUtil::writeFile( domain.makeDiskPath( "permparent.material" ), kPermutationParent ).has_value() );
    sw::StringBuilder<sw::constant::buffer::kMax1024> child;
    child.appendFormat( R"(<?xml version="1.0" encoding="utf-8"?>
<MaterialDef formatVersion="0" name="PermutationChild" _base="%#">
 <_permutations quality="Epic">
  <_alwaysDefines>
   <item _op="Remove">MATERIAL_PARENT_ONLY</item>
   <item>MATERIAL_CHILD</item>
  </_alwaysDefines>
  <_staticSwitches>
   <item name="Detail" bEnabled="0"/>
  </_staticSwitches>
  <_multiCompiles>
   <item name="FogMode" selected="FOG_EXP"/>
  </_multiCompiles>
 </_permutations>
</MaterialDef>
)",
                        sw::test::ScopedScratchDomain::makeID( "permparent.material" ).str() );
    SW_REQUIRE_TRUE( sw::FileUtil::writeFile( domain.makeDiskPath( "permchild.material" ), child.view() ).has_value() );

    const auto expectMerged = []( const sw::Material& material )
    {
        const sw::MaterialPermutationDef& permutations = material.getPermutations();
        SW_EXPECT_TRUE( permutations._quality == sw::MaterialQualityLevel::Epic );
        SW_EXPECT_EQUAL( 200u, permutations._shaderLOD );
        SW_EXPECT_TRUE( permutations.hasAlwaysDefine( "MATERIAL_DOMAIN_SURFACE" ) );
        SW_EXPECT_TRUE( permutations.hasAlwaysDefine( "MATERIAL_CHILD" ) );
        SW_EXPECT_FALSE( permutations.hasAlwaysDefine( "MATERIAL_PARENT_ONLY" ) );
        SW_REQUIRE_EQUAL( size_t{ 1 }, permutations._listStaticSwitch.size() );
        SW_EXPECT_EQUAL( sw::string( "MATERIAL_DETAIL" ), permutations._listStaticSwitch[0]._keyword );
        SW_EXPECT_EQUAL( sw::string( "MATERIAL_PLAIN" ), permutations._listStaticSwitch[0]._keywordOff );
        SW_EXPECT_TRUE( permutations._listStaticSwitch[0]._bEnabled == 0 );
        SW_EXPECT_TRUE( permutations._listStaticSwitch[0]._bShaderFeature == 0 );
        SW_REQUIRE_EQUAL( size_t{ 1 }, permutations._listMultiCompile.size() );
        SW_EXPECT_EQUAL( sw::string( "FOG_EXP" ), permutations._listMultiCompile[0]._selected );
        SW_EXPECT_EQUAL( size_t{ 2 }, permutations._listMultiCompile[0]._listChoice.size() );
    };
    sw::shared_ptr<sw::Material> material = sw::Material::create();
    SW_REQUIRE_TRUE( material->loadFromAsset( sw::test::ScopedScratchDomain::makeID( "permchild.material" ) ) );
    expectMerged( *material );

    sw::shared_ptr<sw::Material> reread = sw::Material::create();
    SW_REQUIRE_TRUE( reread->loadFromDetachedText( material->saveToString() ) );
    expectMerged( *reread );
}

/**
 * @brief [MaterialXMLTest] 프로퍼티의 열거 항목(`_enumEntries`)은 루트의 칸 읽기 하나로 읽히고, 저장한 글을 다시 읽어도 같다. 모르는 자식 원소는 로드 오류다
 * @details 결함이면 자식 원소 목록이 손 읽기로 돌아가거나, 철자가 틀린 원소가 조용히 빈 목록이 된다.
 */
SW_TEST_CASE( MaterialXMLTest, EnumEntriesRoundTripThroughRootRead )
{
    static constexpr const utf8* kEnumMaterial = R"(<MaterialDef formatVersion="0" name="EnumMat" shaderPath="engine/shaders/surface/forward_lit.hlsl" surfaceModel="Lit" alphaMode="Opaque">
 <_properties>
  <item name="_mode" type="Enum" defaultValue="1" enumType="Mode">
   <_enumEntries><item name="Off" value="0"/><item name="On" value="1"/></_enumEntries>
  </item>
 </_properties>
</MaterialDef>
)";
    const auto expectEntries = []( const sw::Material& material )
    {
        const sw::MaterialProperty* pMode = material.findProperty( sw::hashed_string( "_mode" ) );
        SW_REQUIRE_TRUE( pMode != nullptr );
        SW_REQUIRE_EQUAL( size_t{ 2 }, pMode->_listEnumEntry.size() );
        SW_EXPECT_TRUE( pMode->_listEnumEntry[1]._name == "On" && pMode->_listEnumEntry[1]._value == 1u );
    };
    sw::shared_ptr<sw::Material> material = sw::Material::create();
    SW_REQUIRE_TRUE( material->loadFromDetachedText( kEnumMaterial ) );
    expectEntries( *material );
    sw::shared_ptr<sw::Material> reread = sw::Material::create();
    SW_REQUIRE_TRUE( reread->loadFromDetachedText( material->saveToString() ) );
    expectEntries( *reread );

    SW_EXPECT_LOG( "Xml.UnknownElement" );
    sw::shared_ptr<sw::Material> typo = sw::Material::create();
    SW_EXPECT_FALSE( typo->loadFromDetachedText( R"(<MaterialDef formatVersion="0" name="Typo" shaderPath="engine/shaders/surface/forward_lit.hlsl" surfaceModel="Lit"><_propertys/></MaterialDef>)" ) );
}

/**
 * @brief [MaterialXMLTest] 없는 부모 · 돌고 도는 부모 사슬은 자식 칸만으로 읽지 않고 로드 실패다
 */
SW_TEST_CASE( MaterialXMLTest, MissingOrCyclicParentFailsToLoad )
{
    const sw::test::ScopedScratchDomain              domain;
    const sw::string                                 idA = sw::test::ScopedScratchDomain::makeID( "a.material" ).str();
    const sw::string                                 idB = sw::test::ScopedScratchDomain::makeID( "b.material" ).str();
    sw::StringBuilder<sw::constant::buffer::kMax256> xml;
    xml.appendFormat( "<MaterialDef formatVersion=\"0\" name=\"A\" _base=\"%#\"/>", idB );
    SW_REQUIRE_TRUE( sw::FileUtil::writeFile( domain.makeDiskPath( "a.material" ), xml.view() ).has_value() );
    xml.clear();
    xml.appendFormat( "<MaterialDef formatVersion=\"0\" name=\"B\" _base=\"%#\"/>", idA );
    SW_REQUIRE_TRUE( sw::FileUtil::writeFile( domain.makeDiskPath( "b.material" ), xml.view() ).has_value() );
    sw::shared_ptr<sw::Material> cyclic = sw::Material::create();
    SW_EXPECT_LOG( "DataInheritance.Cycle" );
    SW_EXPECT_FALSE( cyclic->loadFromAsset( sw::test::ScopedScratchDomain::makeID( "a.material" ) ) );

    xml.clear();
    xml.appendFormat( "<MaterialDef formatVersion=\"0\" name=\"Orphan\" _base=\"%#\"/>", sw::test::ScopedScratchDomain::makeID( "missing.material" ).str() );
    SW_REQUIRE_TRUE( sw::FileUtil::writeFile( domain.makeDiskPath( "orphan.material" ), xml.view() ).has_value() );
    sw::shared_ptr<sw::Material> orphan = sw::Material::create();
    SW_EXPECT_LOG( "DataInheritance.BaseNotFound" );
    SW_EXPECT_FALSE( orphan->loadFromAsset( sw::test::ScopedScratchDomain::makeID( "orphan.material" ) ) );
}

/**
 * @brief [MaterialXMLTest] formatVersion 없는 옛 Material 루트는 자동 변환하지 않고 거부한다
 */
SW_TEST_CASE( MaterialXMLTest, AssetFormatRejectsLegacyMaterialXML )
{
    const sw::test::ScopedScratchDomain domain;
    SW_REQUIRE_TRUE( sw::FileUtil::writeFile( domain.makeDiskPath( "legacy.material" ), R"(<?xml version="1.0" encoding="utf-8"?>
<Material>
 <_name>LegacyMat</_name>
 <_shader>engine/shaders/surface/forward_lit.hlsl</_shader>
</Material>
)" )
                         .has_value() );
    sw::shared_ptr<sw::Material> material = sw::Material::create();
    SW_EXPECT_FALSE( material->loadFromAsset( sw::test::ScopedScratchDomain::makeID( "legacy.material" ) ) );
}

/**
 * @brief [MaterialXMLTest] 런타임 스위치 조합은 `setStaticSwitch` 가 낼 define · 해시와 같고(쿠커 · 미리 만들기가 같은 함수를 쓴다), 바꾼 뒤 직전 해시가 남는다
 * @details 직전 해시는 새 변형 PSO 를 만드는 동안 배치를 직전 변형으로 그리는 열쇠다(`GPUShaderPermutation::_fallbackPSOHash` 를 이 해시의 변형에서 읽는다) — 0 이면 물체가 몇 프레임 사라진다.
 */
SW_TEST_CASE( MaterialXMLTest, RuntimeSwitchVariantsMatchSetStaticSwitch )
{
    const sw::shared_ptr<sw::Material>               pMaterial = sw::Material::create();
    sw::Material&                                    material  = *pMaterial;
    sw::StringBuilder<sw::constant::buffer::kMax256> toonPath;
    toonPath.appendFormat( "%#/Content/engine/resource/materials/effects/toon.material", sw::ProcessRoots::get()._project.str() );
    SW_REQUIRE_TRUE( material.loadFromFile( sw::FileUtil::toDiskPath( toonPath.view() ) ) );
    sw::vector<sw::vector<sw::string>> listDefine;
    sw::vector<uint64>                 listHash;
    material.collectRuntimeSwitchVariants( listDefine, listHash );
    SW_REQUIRE_EQUAL( size_t( 2 ), listDefine.size() ); // 에셋 상태(끔) + 켬
    SW_REQUIRE_EQUAL( listDefine.size(), listHash.size() );
    SW_EXPECT_TRUE( listDefine[0] == material.getCachedShaderDefines() );
    const uint64 assetHash = material.getPermutationHash();
    SW_EXPECT_EQUAL( assetHash, listHash[0] );

    SW_REQUIRE_TRUE( material.setStaticSwitch( sw::hashed_string( "Outline" ), true ) );
    SW_EXPECT_TRUE( listDefine[1] == material.getCachedShaderDefines() );
    SW_EXPECT_EQUAL( listHash[1], material.getPermutationHash() );
    SW_EXPECT_EQUAL( assetHash, material.getPreviousPermutationHash() );
}

/**
 * @brief [MaterialXMLTest] 머티리얼 퍼뮤테이션 해시의 define 부분은 쿠커의 해시와 같은 규칙이다(`FOO` 와 `FOO=1` 이 한 변형, 차례 무관)
 * @details 규칙이 갈리면 같은 바이너리를 쓰는 두 머티리얼이 PSO 변형을 두 벌 만든다.
 */
SW_TEST_CASE( MaterialXMLTest, PermutationHashUsesCookerDefineRule )
{
    const sw::shared_ptr<sw::Material> pMaterial = sw::Material::create(); // 렌더 칸을 덮지 않아 섞을 값이 없다
    const sw::vector<sw::string>       listBare{ "B", "A" };
    const sw::vector<sw::string>       listValued{ "A=1", "B=1" };
    SW_EXPECT_EQUAL( pMaterial->computePermutationHash( listBare ), pMaterial->computePermutationHash( listValued ) );
    SW_EXPECT_EQUAL( sw::ShaderCooker::computePermutationHash( listValued ), pMaterial->computePermutationHash( listBare ) );
}

/**
 * @brief [MaterialXMLTest] 런타임에 바꾼 스위치는 파일 상태로 되돌아간다 — 캐시의 머티리얼은 게임 인스턴스보다 오래 살아, 남으면 다음 인스턴스가 바뀐 변형으로 시작한다
 */
SW_TEST_CASE( MaterialXMLTest, RestoreFileValuesUndoesRuntimeSwitch )
{
    const sw::shared_ptr<sw::Material>               pMaterial = sw::Material::create();
    sw::Material&                                    material  = *pMaterial;
    sw::StringBuilder<sw::constant::buffer::kMax256> toonPath;
    toonPath.appendFormat( "%#/Content/engine/resource/materials/effects/toon.material", sw::ProcessRoots::get()._project.str() );
    SW_REQUIRE_TRUE( material.loadFromFile( sw::FileUtil::toDiskPath( toonPath.view() ) ) );
    const uint64            assetHash = material.getPermutationHash();
    const sw::hashed_string outline{ "Outline" };
    SW_EXPECT_EQUAL( 0u, material.restoreFileValues() );

    SW_REQUIRE_TRUE( material.setStaticSwitch( outline, true ) );
    SW_EXPECT_TRUE( material.getPermutationHash() != assetHash );
    SW_EXPECT_EQUAL( 1u, material.restoreFileValues() );
    SW_EXPECT_EQUAL( assetHash, material.getPermutationHash() );
    SW_EXPECT_EQUAL( 0u, material.restoreFileValues() );

    // 손으로 되돌린 스위치는 남은 변경이 아니다.
    SW_REQUIRE_TRUE( material.setStaticSwitch( outline, true ) );
    SW_REQUIRE_TRUE( material.setStaticSwitch( outline, false ) );
    SW_EXPECT_EQUAL( 0u, material.restoreFileValues() );
    SW_EXPECT_EQUAL( assetHash, material.getPermutationHash() );
}

/**
 * @brief [MaterialXMLTest] 선언하지 않은 스위치는 모든 빌드에서 거절한다 — 받으면 Shipping 에서만 바이너리가 없어 물체가 사라진다
 */
SW_TEST_CASE( MaterialXMLTest, SetStaticSwitchRejectsUndeclaredSwitch )
{
    const sw::shared_ptr<sw::Material>               pMaterial = sw::Material::create();
    sw::Material&                                    material  = *pMaterial;
    sw::StringBuilder<sw::constant::buffer::kMax256> toonPath;
    toonPath.appendFormat( "%#/Content/engine/resource/materials/effects/toon.material", sw::ProcessRoots::get()._project.str() );
    SW_REQUIRE_TRUE( material.loadFromFile( sw::FileUtil::toDiskPath( toonPath.view() ) ) );
    const uint64 assetHash = material.getPermutationHash();
    SW_EXPECT_LOG( "Material.StaticSwitchUnknown" );
    SW_EXPECT_FALSE( material.setStaticSwitch( sw::hashed_string( "NoSuchSwitch" ), true ) );
    SW_EXPECT_EQUAL( assetHash, material.getPermutationHash() );
}

SW_TEST_FILE_END()
