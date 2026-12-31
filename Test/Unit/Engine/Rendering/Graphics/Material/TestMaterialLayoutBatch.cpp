#include "pch.h"

#include "Core/Base/AsyncLoadState.h"
#include "Core/Base/atomic.h"
#include "Core/File/FileUtil.h"
#include "Core/String/Name/hashed_string.h"

#include "Engine/Base/Frame/FrameTimeBudget.h"
#include "Engine/Data/Content/ScopedGameplayFrame.h"
#include "Engine/Rendering/Graphics/Material/Material.h"
#include "Engine/Rendering/Graphics/Material/MaterialCache.h"
#include "Engine/Rendering/Graphics/Material/MaterialRenderVersion.h"
#include "Engine/Rendering/Graphics/Shader/Binding/ShaderBindingSlots.h"
#include "Engine/Rendering/Graphics/Shader/Compile/IShaderBytecodeProvider.h"
#include "Engine/Rendering/Graphics/Shader/Compile/ShaderCacheSubsystem.h"
#include "Engine/Rendering/Graphics/Shader/Reflection/ShaderReflectionData.h"

#include "Framework/TestCaseRegistration.h"
#include "Framework/TestWait.h"
#include "Unit/Engine/Base/Subsystem/ScopedDeterministicRunPolicy.h"
#include "Unit/Engine/Data/Content/ScopedScratchDomain.h"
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
        // 같은 머티리얼의 다음 판이다(`_roughness` 만 다르다).
        static constexpr const utf8* kEditedMaterial = R"(<?xml version="1.0" encoding="utf-8"?>
<MaterialDef formatVersion="0" name="LayoutBatch" shaderPath="engine/shaders/surface/pbr_lit.hlsl" surfaceModel="Lit" alphaMode="Opaque">
 <_properties>
  <item name="_color" type="Color" defaultValue="0.25 0.5 0.75 1"/>
  <item name="_roughness" type="Range" defaultValue="0.75" min="0.0" max="1.0"/>
 </_properties>
</MaterialDef>
)";
        static constexpr uint32      kSchemaSize     = 32;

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

        /** @brief 픽셀 스테이지에 머티리얼 원소 스키마(`_roughness` float, `_color` float4)를 답하는 공급자입니다. 바뀌는 상태가 없어 작업자가 함께 불러도 된다. */
        class SchemaProvider final : public IShaderBytecodeProvider
        {
        public:
            /** @brief @p pOpen 이 있으면 그것이 참이 될 때까지 리플렉션을 붙듭니다(느린 컴파일을 흉내 낸다). 공급자보다 오래 살아야 한다. */
            explicit SchemaProvider( const atomic<bool>* pOpen = nullptr )
                : _pOpen{ pOpen }
            {
            }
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
                (void)test::TestRunner::waitUntil( [this]()
                { return _pOpen == nullptr || _pOpen->load(); } ); // 시한은 멈춘 실행의 안전 그물이다 — 판정은 닫힌 동안의 단언이 한다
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

        private:
            const atomic<bool>* _pOpen;
        };

        /** @brief 읽고 @p pDevice 를 빌린(텍스처가 없어 장치만 적는다) 머티리얼입니다. @p pDevice 가 nullptr 이면 장치 없는 머티리얼이다. */
        static shared_ptr<Material> makeMaterial( IRHIDevice* pDevice )
        {
            shared_ptr<Material> material = Material::create();
            if ( material->loadFromDetachedText( kMaterial ) == false || MaterialTestAccess::resolveTextureAssets( *material, pDevice ) == false )
                return nullptr;
            return material;
        }

        /** @brief @p material 의 지금 `_roughness` 입니다. 없으면 0 입니다. */
        static float32 readRoughness( const Material& material )
        {
            float32 roughness{ 0.0f };
            (void)MaterialTestAccess::tryGetScalarParameter( material, hashed_string( "_roughness" ), roughness );
            return roughness;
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

/**
 * @brief [MaterialLayoutBatchTest] 프레임의 초기화(상한 있음)와 다시 로드 요청은 셰이더를 기다리지 않는다 — 그동안 머티리얼은 `Pending`(첫 로드) · 이전 판(다시 로드)이고, 셰이더가 오면 올라간다
 * @details 변이: 게임 스레드가 레이아웃을 그 자리에서 구하면(예전) 첫 호출이 래치를 기다린 뒤 `Ready` 로 돌아와 첫 단언이 진다. `requestReload` 가 곧바로 `reload` 를 부르면 래치가 닫힌 동안의 값이 새 값이라 진다.
 */
SW_TEST_CASE( MaterialLayoutBatchTest, FrameDoesNotWaitForSlowShader )
{
    using Util = MaterialLayoutBatchTestUtil;
    const test::ScopedDeterministicRunPolicy policy{ false }; // 결정적 실행은 프레임마다 끝까지 기다린다
    const test::ScopedScratchDomain          domain;
    const AssetID                            id = test::ScopedScratchDomain::makeID( "slow.material" );
    SW_REQUIRE_TRUE( FileUtil::writeFile( domain.makeDiskPath( "slow.material" ), Util::kMaterial ).has_value() );

    atomic<bool>                         bOpen{ false };
    test::FakeBindlessFactory            device;
    const test::ScopedFakeShaderBytecode shaders{ make_unique<Util::SchemaProvider>( &bOpen ) };
    const FrameCountLimit                limit = FrameCountLimit::fromCount( MaterialCache::kMaxInitsPerFrame );
    MaterialCache                        cache;
    cache.linkDevice( &device );
    MaterialCache::Handle handle = cache.acquire( id.view(), MaterialCache::AcquireMode::Initialize );
    SW_REQUIRE_NOT_NULL( handle.get() );
    const Material& material = *handle.get();

    // 래치가 닫힌 동안에는 케이스를 끊지 않는다(`SW_EXPECT_*`) — 공급자를 되돌리기 전에 래치를 열고 워커를 끝내야 한다.
    cache.initializePending( &device, limit );
    SW_EXPECT_TRUE( material.getInitState() == AsyncLoadState::Pending );
    bOpen.store( true );
    cache.initializePending( &device ); // 상한이 없으면 모두 올린 뒤 돌아온다
    SW_EXPECT_TRUE( material.getInitState() == AsyncLoadState::Ready );
    SW_EXPECT_EQUAL( Util::kSchemaSize, material.getElementStride() );
    SW_EXPECT_NEAR( 0.125f, Util::readRoughness( material ), 1.0e-6f );

    SW_EXPECT_TRUE( FileUtil::writeFile( domain.makeDiskPath( "slow.material" ), Util::kEditedMaterial ).has_value() );
    bOpen.store( false );
    cache.requestReload( id );
    cache.initializePending( &device, limit );
    SW_EXPECT_TRUE( material.getInitState() == AsyncLoadState::Ready );
    SW_EXPECT_NEAR( 0.125f, Util::readRoughness( material ), 1.0e-6f );
    bOpen.store( true );
    SW_EXPECT_TRUE( test::TestRunner::waitUntil( [&cache, &device, &material, limit]()
    {
        cache.initializePending( &device, limit );
        return Util::readRoughness( material ) > 0.5f;
    } ) );
    SW_EXPECT_TRUE( material.getInitState() == AsyncLoadState::Ready );
    SW_EXPECT_EQUAL( Util::kSchemaSize, material.getElementStride() );

    handle.reset();
    cache.linkDevice( nullptr ); // 놓인 머티리얼을 장치가 살아 있을 때 내린다
}

/**
 * @brief [MaterialLayoutBatchTest] 플레이 프레임의 초기화는 머티리얼 파일도 그 부모(`_base`) 파일도 게임 스레드에서 읽지 않는다
 * @details 변이: `initializePending` 이 글을 이 스레드에서(`parallelFor` 는 부른 스레드도 거든다) 읽으면 경고(`AssetLoad.SyncReadInGameplay`)가 나 케이스가 진다.
 */
SW_TEST_CASE( MaterialLayoutBatchTest, GameplayFrameReadsNoMaterialFile )
{
    using Util = MaterialLayoutBatchTestUtil;
    const test::ScopedDeterministicRunPolicy policy{ false }; // 결정적 실행은 그 자리에서 읽는다
    const test::ScopedScratchDomain          domain;
    const AssetID                            parentID = test::ScopedScratchDomain::makeID( "parent.material" );
    const AssetID                            childID  = test::ScopedScratchDomain::makeID( "child.material" );
    string                                   childText{ R"(<?xml version="1.0" encoding="utf-8"?>
<MaterialDef formatVersion="0" name="Child" _base=")" };
    childText += parentID.view();
    childText += "\" />\n";
    SW_REQUIRE_TRUE( FileUtil::writeFile( domain.makeDiskPath( "parent.material" ), Util::kMaterial ).has_value() );
    SW_REQUIRE_TRUE( FileUtil::writeFile( domain.makeDiskPath( "child.material" ), childText ).has_value() );

    test::FakeBindlessFactory            device;
    const test::ScopedFakeShaderBytecode shaders{ make_unique<Util::SchemaProvider>() };
    MaterialCache                        cache;
    cache.linkDevice( &device );
    MaterialCache::Handle handle = cache.acquire( childID.view(), MaterialCache::AcquireMode::Initialize );
    SW_REQUIRE_NOT_NULL( handle.get() );
    const Material& material = *handle.get();
    {
        const ScopedGameplayFrame gameplayFrame{ true };
        SW_EXPECT_TRUE( test::TestRunner::waitUntil( [&cache, &device, &material]()
        {
            cache.initializePending( &device, FrameCountLimit::fromCount( MaterialCache::kMaxInitsPerFrame ) );
            return material.getInitState() != AsyncLoadState::Pending;
        } ) );
    }
    SW_EXPECT_TRUE( material.getInitState() == AsyncLoadState::Ready );
    SW_EXPECT_NEAR( 0.125f, Util::readRoughness( material ), 1.0e-6f ); // 부모의 값이다

    handle.reset();
    cache.linkDevice( nullptr );
}

SW_TEST_FILE_END()
