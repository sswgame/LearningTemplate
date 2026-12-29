// MaterialStandardPropertyTest — 표준 머티리얼 칸 이름 표가 겹치지 않고, 코드가 그 이름으로 쓰는 엔진 견본 머티리얼이 칸을 선언하는지(nogpu).
#include "pch.h"

#include "Core/Container/StructRows.h"

#include "Engine/System/Config/EngineDefaultAssets.h"
#include "Engine/Data/Content/AssetID.h"
#include "Engine/Rendering/Graphics/Material/Material.h"
#include "Engine/Rendering/Graphics/Material/MaterialDef.h"
#include "Engine/Rendering/Graphics/Material/MaterialStandardProperty.h"

#include "Framework/TestCaseRegistration.h"

SW_TEST_FILE_BEGIN( TestMaterialStandardProperty )

using namespace sw;

namespace
{
    struct MaterialStandardPropertyTestUtil
    {
        /** @brief 머티리얼 @p assetPath 가 표준 칸을 모두 선언하는지 봅니다(`_base` 를 펼친 결과). 빠진 칸은 머티리얼 · 칸 이름으로 알린다. */
        static void expectDeclares( string_view assetPath, std::initializer_list<MaterialStandardProperty> listProperty )
        {
            const shared_ptr<Material> material = Material::create();
            SW_REQUIRE_TRUE_MSG( material->loadFromAsset( AssetID{ assetPath } ), string( assetPath ).c_str() );
            for ( const MaterialStandardProperty property : listProperty )
            {
                StringBuilder<constant::buffer::kMax256> message;
                message.appendFormat( "%# lacks the standard property %#", assetPath, property._name );
                SW_EXPECT_TRUE_MSG( material->findProperty( property.makeName() ) != nullptr, message.c_str() );
            }
        }
    };
} // namespace

/** @brief [MaterialStandardPropertyTest] 표준 칸마다 이름이 하나이고(겹치지 않는다) 셰이더 칸 꼴(`_` 머리)이다 */
SW_TEST_CASE( MaterialStandardPropertyTest, NamesAreUniqueShaderProperties )
{
    const span<const MaterialStandardProperty> listProperty = StructRows<MaterialStandardProperties, MaterialStandardProperty>::view( kMaterialStandardProperties );
    for ( size_t index = 0; index < listProperty.size(); ++index )
    {
        const string_view name = listProperty[index]._name;
        SW_EXPECT_TRUE( name.size() > 1 && name.front() == '_' );
        for ( size_t other = index + 1; other < listProperty.size(); ++other )
        {
            SW_EXPECT_TRUE( name != listProperty[other]._name );
        }
    }
}

/**
 * @brief [MaterialStandardPropertyTest] 코드가 표준 칸 이름으로 값을 쓰는 엔진 머티리얼이 그 칸을 선언한다 — 셰이더 · 머티리얼에서 이름을 바꾸면 여기서 진다
 * @details PBR · 툰 견본은 모델 임포트가 채우고, 임포스터는 식생이 아틀라스를 싣고, 스프라이트는 위젯 · 스프라이트가 텍스처를 싣고, 씬 기본은 벤치가 색 · 알베도 · 거칠기를 바꾼다.
 */
SW_TEST_CASE( MaterialStandardPropertyTest, EngineMaterialsDeclareThePropertiesCodeWrites )
{
    using Util                                      = MaterialStandardPropertyTestUtil;
    const unique_ptr<EngineDefaultAssets> pDefaults = EngineDefaultAssets::load();
    SW_REQUIRE_NOT_NULL( pDefaults.get() );
    Util::expectDeclares( pDefaults->_pbrMaterialTemplate.get(),
                          { kMaterialStandardProperties._color, kMaterialStandardProperties._roughness, kMaterialStandardProperties._metallic, kMaterialStandardProperties._normalScale,
                            kMaterialStandardProperties._occlusionStrength, kMaterialStandardProperties._alphaCutoff, kMaterialStandardProperties._albedoMap, kMaterialStandardProperties._normalMap,
                            kMaterialStandardProperties._ormMap, kMaterialStandardProperties._emissiveColor, kMaterialStandardProperties._emissiveStrength, kMaterialStandardProperties._emissiveMap } );
    Util::expectDeclares( pDefaults->_toonMaterialTemplate.get(),
                          { kMaterialStandardProperties._baseColor, kMaterialStandardProperties._baseColorMap, kMaterialStandardProperties._emissiveColor, kMaterialStandardProperties._emissiveStrength, kMaterialStandardProperties._alphaCutoff,
                            kMaterialStandardProperties._normalScale, kMaterialStandardProperties._normalMap, kMaterialStandardProperties._emissiveMap } );
    Util::expectDeclares( pDefaults->_impostorMaterial.get(), { kMaterialStandardProperties._albedoMap, kMaterialStandardProperties._normalMap, kMaterialStandardProperties._tint } );
    Util::expectDeclares( pDefaults->_spriteMaterial.get(), { kMaterialStandardProperties._albedoMap } );
    Util::expectDeclares( pDefaults->_defaultMaterial.get(), { kMaterialStandardProperties._color, kMaterialStandardProperties._albedoMap, kMaterialStandardProperties._roughness } );
}

SW_TEST_FILE_END()
