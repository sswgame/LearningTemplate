#include "pch.h"

#include "Engine/Rendering/Graphics/Material/Material.h"
#include "Engine/Rendering/Graphics/Material/MaterialRenderVersion.h"
#include "Engine/Rendering/Graphics/Shader/Binding/ShaderBindingSlots.h"
#include "Engine/Rendering/Graphics/Shader/Compile/IShaderBytecodeProvider.h"
#include "Engine/Rendering/Graphics/Shader/Compile/ShaderCacheSubsystem.h"
#include "Engine/Rendering/Graphics/Shader/Reflection/ShaderReflectionData.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Engine/Rendering/Graphics/Material/MaterialTestAccess.h"
#include "Unit/Engine/Rendering/Graphics/Shader/Compile/ScopedFakeShaderBytecode.h"
#include "Unit/Engine/Rendering/Graphics/Texture/FakeBindlessFactory.h"

SW_TEST_FILE_BEGIN( TestMaterialLayoutBatch )

// Material::ensureShaderLayouts — 리플렉션을 나눠 구하고 차례대로 맞추는 일괄 길이 하나씩 맞추는 길과 같은 결과를 내는지(nogpu, 가짜 장치 · 가짜 셰이더 공급자).

using namespace sw;

namespace
{
    struct MaterialLayoutBatchTestUtil
    {
        // XML 순서(_color, _roughness)와 스키마 순서(_roughness, _color)가 다르다. 맞추지 않은 바이트는 XML 순서라 맞춘 바이트와 갈린다.
        static constexpr const utf8* kMaterial = R"(<?xml version="1.0" encoding="utf-8"?>
<MaterialDef formatVersion="0" name="LayoutBatch" shaderPath="engine/shaders/surface/pbr_lit.hlsl" surfaceModel="Lit" alphaMode="Opaque">
 <_properties>
  <item name="_color" type="Color" defaultValue="0.25 0.5 0.75 1"/>
  <item name="_roughness" type="Range" defaultValue="0.125" min="0.0" max="1.0"/>
 </_properties>
</MaterialDef>
)";
        static constexpr uint32 kSchemaSize = 32;

        static ShaderVariableInfo makeMember( const utf8* pName, uint32 offset, uint32 size, uint8 columns )
        {
            ShaderVariableInfo member{};
            member._name    = pName;
            member._scalar  = ShaderScalarType::Float;
            member._offset  = offset;
            member._size    = size;
            member._columns = columns;
            return member;
        }

        /** @brief 픽셀 스테이지에 머티리얼 원소 스키마(`_roughness` float, `_color` float4)를 답하는 공급자입니다. 상태가 없어 작업자가 함께 불러도 된다. */
        class SchemaProvider final : public IShaderBytecodeProvider
        {
        public:
            [[nodiscard]] ShaderCompileResult load( const ShaderCompileDesc& ) const override
            {
                ShaderCompileResult result;
                result._bytecode = { 0x03, 0x02, 0x23, 0x07 };
                result._bSuccess = true;
                return result;
            }
            [[nodiscard]] bool                                   isCurrent( const ShaderCompileResult&, const ShaderCompileDesc& ) const override { return true; }
            [[nodiscard]] shared_ptr<const ShaderReflectionData> loadReflection( ShaderCacheSubsystem&, const ShaderCompileDesc& desc ) const override
            {
                if ( desc._stage != ShaderStage::Pixel )
                    return nullptr;
                ShaderBufferInfo element{};
                element._name      = shaderslot::kArrEngineStructuredBufferName[EngineStructuredBuffer::Materials];
                element._totalSize = kSchemaSize;
                element._listVariable.push_back( makeMember( "_roughness", 0, 4, 1 ) );
                element._listVariable.push_back( makeMember( "_color", 16, 16, 4 ) );
                shared_ptr<ShaderReflectionData> pReflection = sw::make_shared<ShaderReflectionData>();
                pReflection->_listStructuredElement.push_back( std::move( element ) );
                return pReflection;
            }
        };

        /** @brief 읽고 @p pDevice 를 빌린(텍스처가 없어 장치만 적는다) 머티리얼입니다. @p pDevice 가 nullptr 이면 장치 없는 머티리얼이다. */
        static shared_ptr<Material> makeMaterial( IRHIDevice* pDevice )
        {
            shared_ptr<Material> material = Material::create();
            if ( material->loadFromDetachedText( kMaterial ) == false || MaterialTestAccess::resolveTextureAssets( *material, pDevice ) == false )
                return nullptr;
            return material;
        }
    };
} // namespace

/**
 * @brief [MaterialLayoutBatchTest] 일괄 맞추기는 하나씩 맞춘 머티리얼과 같은 stride · 바이트를 내고, 겹친 머티리얼 · nullptr 를 견디며 장치 없는 머티리얼은 건드리지 않는다
 * @details 변이: 리플렉션 뒤 맞추기(`applyShaderLayout`)를 빼면 "맞췄다" · stride 단언이 지고, nullptr · 장치 없는 칸을 거르지 않으면 죽거나 장치 없는 단언이 진다.
 */
SW_TEST_CASE( MaterialLayoutBatchTest, BatchMatchesOneByOne )
{
    using Util = MaterialLayoutBatchTestUtil;
    test::FakeBindlessFactory        device;
    const test::ScopedFakeShaderBytecode shaders{ make_unique<Util::SchemaProvider>() };
    const MaterialRenderInputs       inputs  = MaterialRenderInputs::capture(); // 공급자를 바꾼 뒤 읽는다(바꾸기가 캐시를 비운다)
    const RHIBackend                 backend = device.getBackendType();

    shared_ptr<Material> single = Util::makeMaterial( &device );
    shared_ptr<Material> first  = Util::makeMaterial( &device );
    shared_ptr<Material> second = Util::makeMaterial( &device );
    shared_ptr<Material> loose  = Util::makeMaterial( nullptr );
    SW_REQUIRE_TRUE( single != nullptr && first != nullptr && second != nullptr && loose != nullptr );

    SW_REQUIRE_TRUE( MaterialTestAccess::ensureShaderLayout( *single, backend, inputs ) );
    SW_REQUIRE_EQUAL( Util::kSchemaSize, single->getElementStride() );

    Material::ensureShaderLayouts( vector<Material*>{ first.get(), nullptr, first.get(), loose.get(), second.get() }, inputs );
    for ( const Material* pBatched : { first.get(), second.get() } )
    {
        SW_EXPECT_TRUE( MaterialTestAccess::isShaderLayoutSynced( *pBatched, backend, inputs ) );
        SW_EXPECT_EQUAL( single->getElementStride(), pBatched->getElementStride() );
        SW_EXPECT_TRUE( single->getBuffer() == pBatched->getBuffer() );
    }
    SW_EXPECT_FALSE( MaterialTestAccess::isShaderLayoutSynced( *loose, backend, inputs ) );
    SW_EXPECT_EQUAL( 0u, loose->getElementStride() );
}

SW_TEST_FILE_END()
