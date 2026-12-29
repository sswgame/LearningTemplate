// MaterialLibraryTest — 외형 머티리얼 라이브러리(Content/engine/resource/materials/library/substance)의 모든 프리셋이 읽히고, 갈래 규칙(정렬 · 블렌드 · 엽 조합)을 지키는지, 환경 표면 프리셋의 셰이딩 모델 define 이 값과 짝인지(nogpu).
#include "pch.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/File/FileUtil.h"
#include "Core/File/ProcessRoots.h"
#include "Core/String/StringUtil.h"

#include "Engine/Data/Content/AssetID.h"
#include "Engine/Data/Content/AssetPaths.h"
#include "Engine/Rendering/Graphics/Material/Material.h"
#include "Engine/Rendering/Graphics/Material/MaterialDef.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Engine/Rendering/Graphics/Material/MaterialTestAccess.h"

SW_TEST_FILE_BEGIN( TestMaterialLibrary )

using namespace sw;

namespace
{
    struct MaterialLibraryTestUtil
    {
        static constexpr const utf8* kLibraryFolder  = "Content/engine/resource/materials/library/substance";
        static constexpr const utf8* kImportedFolder = "Content/common/resource/materials/quaternius"; // UBC 몸 · 옷 모델의 임포트 머티리얼(모델마다 폴더 하나)
        static constexpr const utf8* kRootID         = "engine/materials/library/base/appearance.material";

        struct LoadedMaterial
        {
            string               _id;
            shared_ptr<Material> _material;
        };

        [[nodiscard]] static bool hasDefine( const Material& material, string_view define )
        {
            return VectorUtil::contains( material.getPermutations()._listAlwaysDefine, string( define ) );
        }

        /**
         * @brief 엽이 겹쳐 G버퍼 칸(셰이딩 모델 번호 하나 + 사용자 칸 넷)에 들지 않는 갈래인지 — appearance_lit.hlsl 의 G버퍼 #error 와 같은 조건이다.
         * @details 박막(F0 색) · 털(가닥 방향 + 흡수 색 + 기울기) · 그물 아래층(BRDF 둘) · 시엔 + 비등방/산란(엽 둘).
         */
        [[nodiscard]] static bool needsForwardShading( const Material& material )
        {
            const bool bSheen = hasDefine( material, "MATERIAL_LOBE_SHEEN" );
            return hasDefine( material, "MATERIAL_LOBE_THIN_FILM" ) || hasDefine( material, "MATERIAL_LOBE_STRAND" ) || hasDefine( material, "MATERIAL_NET_UNDERLAYER" ) ||
                   ( bSheen && ( hasDefine( material, "MATERIAL_LOBE_ANISOTROPY" ) || hasDefine( material, "MATERIAL_LOBE_SUBSURFACE" ) ) );
        }

        /** @brief @p pFolder (프로젝트 기준) 의 .material 을 모두 에셋 id 로 읽습니다(`_base` 를 펼친 결과). 하나라도 못 읽으면 실패를 남긴다. */
        [[nodiscard]] static vector<LoadedMaterial> loadAll( const utf8* pFolder )
        {
            vector<LoadedMaterial>                   listLoaded;
            vector<AbsolutePath>                     listPath;
            StringBuilder<constant::buffer::kMax256> folder;
            folder.appendFormat( "%#/%#", ProcessRoots::get()._project.str(), pFolder );
            SW_EXPECT_TRUE( FileUtil::collectFiles( FileUtil::toDiskPath( folder.view() ), ".material", listPath, ScanDepth::Recursive ) );
            for ( const AbsolutePath& path : listPath )
            {
                LoadedMaterial loaded{ AssetPaths::toContentAssetID( ProcessRoots::get()._content, path.str() ), Material::create() };
                SW_EXPECT_TRUE_MSG( loaded._material->loadFromAsset( AssetID{ loaded._id } ), loaded._id.c_str() );
                listLoaded.push_back( std::move( loaded ) );
            }
            return listLoaded;
        }

        /** @brief 머티리얼 텍스처 칸 @p pName 의 에셋 id 입니다. 칸이 없거나 비었으면 빈 글입니다. */
        [[nodiscard]] static string findTexture( const Material& material, const utf8* pName )
        {
            const MaterialProperty* const pProperty = material.findProperty( hashed_string( pName ) );
            return pProperty != nullptr ? string{ pProperty->_assetPath } : string{};
        }
    };
} // namespace

/** @brief [MaterialLibraryTest] 모든 프리셋이 읽히고 뿌리와 같은 셰이더 · 같은 프로퍼티 순서다(셰이더 구조체와 1:1 — 프리셋이 칸을 더하거나 빼지 않는다) */
SW_TEST_CASE( MaterialLibraryTest, EveryPresetLoadsWithTheRootLayout )
{
    const vector<MaterialLibraryTestUtil::LoadedMaterial> listLoaded = MaterialLibraryTestUtil::loadAll( MaterialLibraryTestUtil::kLibraryFolder );
    SW_REQUIRE_TRUE( listLoaded.size() > 40 );
    const shared_ptr<Material> root = Material::create();
    SW_REQUIRE_TRUE( root->loadFromAsset( AssetID{ MaterialLibraryTestUtil::kRootID } ) );
    for ( const MaterialLibraryTestUtil::LoadedMaterial& loaded : listLoaded )
    {
        const Material& material = *loaded._material;
        SW_EXPECT_TRUE_MSG( material.getShaderPath() == root->getShaderPath(), loaded._id.c_str() );
        // 디퍼드는 엽 하나를 셰이딩 모델 번호로 싣는다 — 겹치는 갈래만 포워드 전용이고, 나머지가 포워드 전용이면 디퍼드에서 쓸데없이 포워드로 그린다.
        SW_EXPECT_TRUE_MSG( MaterialLibraryTestUtil::needsForwardShading( material ) == MaterialLibraryTestUtil::hasDefine( material, "MATERIAL_FORWARD_ONLY" ), loaded._id.c_str() );
        SW_EXPECT_EQUAL( root->getProperties().size(), material.getProperties().size() );
        for ( size_t index = 0; index < root->getProperties().size() && index < material.getProperties().size(); ++index )
        {
            SW_EXPECT_TRUE_MSG( root->getProperties()[index]._name == material.getProperties()[index]._name, loaded._id.c_str() );
        }
    }
}

/** @brief [MaterialLibraryTest] 엽 · 기능 조합 — 털 껍질은 정점 이동 + 알파 컷, 오려 내는 그물은 알파 컷 · 양면, 피부 위 그물은 불투명 */
SW_TEST_CASE( MaterialLibraryTest, FeatureCombinationsMatchTheirRenderState )
{
    for ( const MaterialLibraryTestUtil::LoadedMaterial& loaded : MaterialLibraryTestUtil::loadAll( MaterialLibraryTestUtil::kLibraryFolder ) )
    {
        const Material& material = *loaded._material;
        if ( MaterialLibraryTestUtil::hasDefine( material, "MATERIAL_FUR_SHELL" ) )
        {
            SW_EXPECT_TRUE_MSG( MaterialLibraryTestUtil::hasDefine( material, "MATERIAL_VERTEX_DEFORM" ), loaded._id.c_str() );
            SW_EXPECT_TRUE_MSG( MaterialTestAccess::getAlphaMode( material ) == MaterialAlphaMode::Mask, loaded._id.c_str() );
        }
        if ( MaterialLibraryTestUtil::hasDefine( material, "MATERIAL_PATTERN_NET" ) )
        {
            const bool bUnderlayer = MaterialLibraryTestUtil::hasDefine( material, "MATERIAL_NET_UNDERLAYER" );
            SW_EXPECT_TRUE_MSG( ( MaterialTestAccess::getAlphaMode( material ) == MaterialAlphaMode::Mask ) != bUnderlayer, loaded._id.c_str() );
        }
        // 무늬 define 은 하나만 — 둘이면 셰이더의 #elif 가 첫째만 고른다.
        int32 patternCount = 0;
        for ( const string& define : material.getPermutations()._listAlwaysDefine )
        {
            patternCount += StringUtil::startsWith( define, "MATERIAL_PATTERN_" ) ? 1 : 0;
        }
        SW_EXPECT_TRUE_MSG( patternCount <= 1, loaded._id.c_str() );
    }
}

/**
 * @brief [MaterialLibraryTest] terrain.hlsl 을 쓰는 엔진 머티리얼은 모두 정점 변형(MATERIAL_VERTEX_DEFORM)을 켠다
 * @details 셰이더 경로는 `_base` 로 물려받을 수 있어(terrain_geomorph) 글이 아니라 읽은 머티리얼로 가른다.
 *          terrain.hlsl 은 표면 변형 층으로 정점을 내린다 — 정의가 빠진 지형 머티리얼은 깊이 프리패스에 남아 내린 정점과 프리패스 깊이가 어긋난다.
 *          셰이더의 #error 로는 막지 않는다: 머티리얼 상수 레이아웃 리플렉션(`Material::reflectMaterialSchema`)은 텍스처 칸 수와 `_alwaysDefines` 만 정의해 컴파일하므로(`getShaderLayoutDefines`) 그 컴파일이 실패하면
 *          머티리얼 바이트가 비워진다. 그래서 데이터(.material)에서 본다.
 */
SW_TEST_CASE( MaterialLibraryTest, TerrainMaterialsDeformVertices )
{
    static constexpr const utf8*             kTerrainShader = "engine/shaders/surface/terrain.hlsl";
    vector<AbsolutePath>                     listPath;
    StringBuilder<constant::buffer::kMax256> folder;
    folder.appendFormat( "%#/Content/engine/resource/materials", ProcessRoots::get()._project.str() );
    SW_REQUIRE_TRUE( FileUtil::collectFiles( FileUtil::toDiskPath( folder.view() ), ".material", listPath, ScanDepth::Recursive ) );
    uint32 terrainCount = 0;
    for ( const AbsolutePath& path : listPath )
    {
        const string               id       = AssetPaths::toContentAssetID( ProcessRoots::get()._content, path.str() );
        const shared_ptr<Material> material = Material::create();
        SW_REQUIRE_TRUE_MSG( material->loadFromAsset( AssetID{ id } ), id.c_str() );
        if ( material->getShaderPath() != kTerrainShader )
            continue;
        ++terrainCount;
        SW_EXPECT_TRUE_MSG( MaterialLibraryTestUtil::hasDefine( *material, "MATERIAL_VERTEX_DEFORM" ), id.c_str() );
    }
    SW_EXPECT_TRUE( terrainCount >= 2 ); // terrain · terrain_geomorph — 하나도 못 찾으면 이 테스트는 아무것도 보지 않는다
}

/** @brief [MaterialLibraryTest] 외형 뿌리가 피부 층 표면 덮어쓰기 칸(`SkinLayerBakeBinding::kSurfaceParameter`)을 텍스처로 선언한다 — 선언이 없으면 굽기가 건 텍스처를 몸 머티리얼이 읽지 않는다 */
SW_TEST_CASE( MaterialLibraryTest, RootDeclaresSkinLayerSurfaceMap )
{
    const shared_ptr<Material> root = Material::create();
    SW_REQUIRE_TRUE( root->loadFromAsset( AssetID{ MaterialLibraryTestUtil::kRootID } ) );
    bool bDeclared = false;
    for ( const MaterialProperty& property : root->getProperties() )
    {
        bDeclared = bDeclared || ( property._name == "_skinLayerSurfaceMap" && property._type == MaterialPropertyType::Texture2D ); // GameFramework 의 이름 — Engine 테스트라 글로 적는다
    }
    SW_EXPECT_TRUE( bDeclared );
}

/** @brief [MaterialLibraryTest] UBC 외형 머티리얼은 임포트 머티리얼의 표면(ORM 맵 · 거칠기 · 금속도 · 차폐 무게)을 그대로 옮긴다 — 빠지면 몸 · 옷이 단색 거칠기의 플라스틱으로 보인다 */
SW_TEST_CASE( MaterialLibraryTest, UbcAppearanceKeepsTheImportedSurface )
{
    // 옷 하나를 부위 모델 여럿이 나눠 쓴다 — 짝은 이름이 아니라 같은 색 맵으로 찾아 부위마다 다 본다.
    const vector<MaterialLibraryTestUtil::LoadedMaterial> listImported = MaterialLibraryTestUtil::loadAll( MaterialLibraryTestUtil::kImportedFolder );
    for ( const utf8* pAppearanceName : { "ubc_peasant", "ubc_ranger", "ubc_male_skin", "ubc_female_skin", "ubc_regular_female_skin", "ubc_regular_male_skin" } )
    {
        StringBuilder<constant::buffer::kMax256> appearancePath;
        appearancePath.appendFormat( "common/materials/appearance/%#.material", pAppearanceName );
        const shared_ptr<Material> appearance = Material::create();
        SW_REQUIRE_TRUE_MSG( appearance->loadFromAsset( AssetID{ appearancePath.view() } ), pAppearanceName );
        const string albedoMap = MaterialLibraryTestUtil::findTexture( *appearance, "_albedoMap" );
        SW_REQUIRE_FALSE( albedoMap.empty() );
        uint32 pairCount = 0;
        for ( const MaterialLibraryTestUtil::LoadedMaterial& imported : listImported )
        {
            if ( MaterialLibraryTestUtil::findTexture( *imported._material, "_albedoMap" ) != albedoMap )
                continue;
            ++pairCount;
            const string importedOrmMap = MaterialLibraryTestUtil::findTexture( *imported._material, "_ormMap" );
            SW_EXPECT_TRUE_MSG( importedOrmMap.empty() == false && MaterialLibraryTestUtil::findTexture( *appearance, "_ormMap" ) == importedOrmMap, pAppearanceName );
            for ( const utf8* pName : { "_roughness", "_metallic", "_occlusionStrength" } )
            {
                float32 value         = -1.0f;
                float32 importedValue = -2.0f;
                SW_EXPECT_TRUE_MSG( MaterialTestAccess::tryGetScalarParameter( *appearance, hashed_string( pName ), value ), pAppearanceName );
                SW_EXPECT_TRUE_MSG( MaterialTestAccess::tryGetScalarParameter( *imported._material, hashed_string( pName ), importedValue ), imported._id.c_str() );
                SW_EXPECT_TRUE_MSG( value == importedValue, pAppearanceName );
            }
        }
        SW_EXPECT_TRUE_MSG( pairCount > 0, pAppearanceName );
    }
}

/**
 * @brief [MaterialLibraryTest] 환경 표면의 셰이딩 모델 선택 — 코트 값이 있으면 Clear Coat(MATERIAL_LOBE_COAT), 비등방 값이 있으면 Anisotropic(MATERIAL_LOBE_ANISOTROPY), 둘 다면 포워드 전용
 * @details 셰이더는 define 만 보고 값은 보지 못한다 — define 없이 값만 넣은 프리셋은 엽이 꺼진 채 기본 PBR 로 조용히 그려진다. 코트 + 비등방은 G버퍼 번호 하나에 들지 않아
 *          environment_surface.hlsl 의 G버퍼 #error 가 쿠킹을 멈추는데, 리플렉션 컴파일(텍스처 칸 수 define 만)은 그 #error 에 닿지 않아(TerrainMaterialsDeformVertices 머리말) 데이터에서도 본다.
 *          외형(appearance_lit.hlsl)은 코트를 늘 켜므로 비등방 짝만 본다.
 */
SW_TEST_CASE( MaterialLibraryTest, LayeredShadingModelMatchesLobeValues )
{
    static constexpr const utf8*             kEnvironmentShader = "engine/shaders/surface/environment_surface.hlsl";
    static constexpr const utf8*             kAppearanceShader  = "engine/shaders/appearance/appearance_lit.hlsl";
    vector<AbsolutePath>                     listPath;
    StringBuilder<constant::buffer::kMax256> folder;
    folder.appendFormat( "%#/Content/engine/resource/materials", ProcessRoots::get()._project.str() );
    SW_REQUIRE_TRUE( FileUtil::collectFiles( FileUtil::toDiskPath( folder.view() ), ".material", listPath, ScanDepth::Recursive ) );
    uint32 coatCount        = 0;
    uint32 anisotropicCount = 0;
    for ( const AbsolutePath& path : listPath )
    {
        const string               id       = AssetPaths::toContentAssetID( ProcessRoots::get()._content, path.str() );
        const shared_ptr<Material> material = Material::create();
        SW_REQUIRE_TRUE_MSG( material->loadFromAsset( AssetID{ id } ), id.c_str() );
        const bool bEnvironment = material->getShaderPath() == kEnvironmentShader;
        if ( bEnvironment == false && material->getShaderPath() != kAppearanceShader )
            continue;
        float32 anisotropy = 0.0f;
        SW_EXPECT_TRUE_MSG( MaterialTestAccess::tryGetScalarParameter( *material, hashed_string( "_anisotropy" ), anisotropy ), id.c_str() );
        const bool bAnisotropic = MaterialLibraryTestUtil::hasDefine( *material, "MATERIAL_LOBE_ANISOTROPY" );
        SW_EXPECT_TRUE_MSG( anisotropy == 0.0f || bAnisotropic, id.c_str() );
        anisotropicCount += ( bEnvironment && bAnisotropic ) ? 1u : 0u;
        if ( bEnvironment == false )
            continue;
        float32 coat = 0.0f;
        SW_EXPECT_TRUE_MSG( MaterialTestAccess::tryGetScalarParameter( *material, hashed_string( "_clearCoat" ), coat ), id.c_str() );
        const bool bCoat = MaterialLibraryTestUtil::hasDefine( *material, "MATERIAL_LOBE_COAT" );
        SW_EXPECT_TRUE_MSG( coat == 0.0f || bCoat, id.c_str() );
        SW_EXPECT_TRUE_MSG( ( bCoat && bAnisotropic ) == MaterialLibraryTestUtil::hasDefine( *material, "MATERIAL_FORWARD_ONLY" ), id.c_str() );
        coatCount += bCoat ? 1u : 0u;
    }
    // 찻잔 · 대리석 · 마루 … 는 Clear Coat, 헤어라인 · 포크는 Anisotropic — 하나도 못 찾으면 이 테스트는 아무것도 보지 않는다.
    SW_EXPECT_TRUE( coatCount >= 5 );
    SW_EXPECT_TRUE( anisotropicCount >= 2 );
}

SW_TEST_FILE_END()
