// MaterialStandardPropertyTest — 표준 머티리얼 칸 이름 표가 겹치지 않고, 코드가 그 이름으로 쓰는 엔진 견본 머티리얼이 칸을 선언하는지(nogpu).
#include "pch.h"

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
                message.appendFormat( "%# lacks the standard property %#", assetPath, MaterialStandardPropertyInfo::getName( property ) );
                SW_EXPECT_TRUE_MSG( material->findProperty( MaterialStandardPropertyInfo::makeName( property ) ) != nullptr, message.c_str() );
            }
        }
    };
} // namespace

/** @brief [MaterialStandardPropertyTest] 표준 칸마다 이름이 하나이고(겹치지 않는다) 셰이더 칸 꼴(`_` 머리)이다 */
SW_TEST_CASE( MaterialStandardPropertyTest, NamesAreUniqueShaderProperties )
{
    constexpr size_t kCount = static_cast<size_t>( MaterialStandardProperty::Count );
    for ( size_t index = 0; index < kCount; ++index )
    {
        const string_view name = MaterialStandardPropertyInfo::getName( static_cast<MaterialStandardProperty>( index ) );
        SW_EXPECT_TRUE( name.size() > 1 && name.front() == '_' );
        for ( size_t other = index + 1; other < kCount; ++other )
        {
            SW_EXPECT_TRUE( name != MaterialStandardPropertyInfo::getName( static_cast<MaterialStandardProperty>( other ) ) );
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
                          { MaterialStandardProperty::Color, MaterialStandardProperty::Roughness, MaterialStandardProperty::Metallic, MaterialStandardProperty::NormalScale,
                            MaterialStandardProperty::OcclusionStrength, MaterialStandardProperty::AlphaCutoff, MaterialStandardProperty::AlbedoMap, MaterialStandardProperty::NormalMap,
                            MaterialStandardProperty::OrmMap, MaterialStandardProperty::EmissiveColor, MaterialStandardProperty::EmissiveStrength, MaterialStandardProperty::EmissiveMap } );
    Util::expectDeclares( pDefaults->_toonMaterialTemplate.get(),
                          { MaterialStandardProperty::BaseColor, MaterialStandardProperty::BaseColorMap, MaterialStandardProperty::EmissiveColor, MaterialStandardProperty::EmissiveStrength, MaterialStandardProperty::AlphaCutoff,
                            MaterialStandardProperty::NormalScale, MaterialStandardProperty::NormalMap, MaterialStandardProperty::EmissiveMap } );
    Util::expectDeclares( pDefaults->_impostorMaterial.get(), { MaterialStandardProperty::AlbedoMap, MaterialStandardProperty::NormalMap, MaterialStandardProperty::Tint } );
    Util::expectDeclares( pDefaults->_spriteMaterial.get(), { MaterialStandardProperty::AlbedoMap } );
    Util::expectDeclares( pDefaults->_defaultMaterial.get(), { MaterialStandardProperty::Color, MaterialStandardProperty::AlbedoMap, MaterialStandardProperty::Roughness } );
}

SW_TEST_FILE_END()
