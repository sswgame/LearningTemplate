#include "pch.h"

#include "Core/Memory/Memory.h"

#include "Engine/Data/Asset/AssetManager.h"
#include "Engine/Base/Subsystem/EngineSubsystems.h"
#include "Engine/Base/Frame/FrameTimeBudget.h"
#include "Engine/System/Config/EngineDefaultAssets.h"
#include "Engine/Data/Content/AssetIO.h"
#include "Engine/Rendering/Graphics/Material/Material.h"
#include "Engine/Rendering/Graphics/Material/MaterialCache.h"
#include "Engine/Rendering/Graphics/Material/MaterialChangeLog.h"
#include "Engine/Rendering/Graphics/Material/MaterialDef.h"
#include "Engine/Rendering/Graphics/Material/MaterialInstance.h"
#include "Engine/Rendering/Graphics/Material/MaterialRenderProxy.h"
#include "Engine/Rendering/Graphics/Material/MaterialRenderVersion.h"
#include "Engine/Rendering/Graphics/Shader/Binding/ShaderBindingSlots.h"
#include "Engine/Rendering/Graphics/Texture/Texture2D.h"
#include "Engine/Rendering/Graphics/Texture/TextureCache.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Engine/Rendering/Graphics/Material/MaterialTestAccess.h"
#include "Unit/Engine/Rendering/Graphics/Texture/FakeBindlessFactory.h"
#include "Unit/Engine/Rendering/Graphics/Texture/TextureCacheTestAccess.h"

SW_TEST_FILE_BEGIN( TestMaterialLateColorSpace )

// 부모 머티리얼이 렌더 타깃을 색 공간 알림보다 먼저 빌렸을 때의 늦은 알림 길(nogpu, 가짜 bindless 장치).

using namespace sw;

namespace
{
    struct MaterialLateColorSpaceTestUtil
    {
        static constexpr string_view kTargetPath = "rendertarget/test_late_parent";
        static constexpr uint32      kExtent     = 8;

        // 셰이더 경로를 적지 않는다. 레이아웃 맞추기(`ensureShaderLayout`)가 리플렉션을 찾지 않고 XML 순서 바이트가 남는다.
        static constexpr const utf8* kMaterial = R"(<?xml version="1.0" encoding="utf-8"?>
<MaterialDef formatVersion="0" name="LateParent" surfaceModel="Lit" alphaMode="Opaque">
 <_properties>
  <item name="_albedoMap" type="Texture2D" assetPath="rendertarget/test_late_parent"/>
 </_properties>
</MaterialDef>
)";

        /** @brief 변경 기록 @p log 의 세대 @p since 뒤에 @p pOwner 가 적혔으면 true 입니다. */
        static bool wasRecordedSince( const MaterialChangeLog& log, uint64 since, const void* pOwner )
        {
            vector<const void*> listOwner;
            if ( log.collectChangedOwners( since, log.getGeneration(), listOwner ) == false )
                return false;
            for ( const void* pChanged : listOwner )
            {
                if ( pChanged == pOwner )
                    return true;
            }
            return false;
        }

        /**
         * @brief 전역 텍스처 캐시에 가짜 장치를 걸고, 끝날 때(단언이 중간에 져도) 앞서 붙어 있던 장치로 되돌립니다.
         * @details 캐시를 통째로 비우지 않는다. 같은 프로세스의 다른 테스트가 넣은 항목이 남아야 한다. 이 테스트의 렌더 타깃은 핸들 · 머티리얼이 놓아 내려가고,
         *          머티리얼의 워커 요청이 이 장치로 올린 자리 텍스처(`TextureCache::ensurePlaceholderTextures`)만 장치를 떼기 전에 놓는다.
         *          테스트가 한 렌더 타깃 선언도 지운다. 남으면 같은 프로세스의 다음 실행에서 텍스처가 처음부터 색 공간을 알아 "알림 대기" 단언이 진다.
         */
        struct ScopedCacheDevice
        {
            TextureCache& _textures;
            IRHIDevice*   _pPreviousDevice;

            ScopedCacheDevice( TextureCache& textures, IRHIDevice& device )
                : _textures{ textures }
                , _pPreviousDevice{ TextureCacheTestAccess::getBoundDevice( textures ) }
            {
                _textures.linkDevice( &device );
            }
            ~ScopedCacheDevice()
            {
                _textures.removeRenderTargetDeclaration( kTargetPath );
                TextureCacheTestAccess::releasePlaceholderTextures( _textures );
                _textures.linkDevice( _pPreviousDevice );
            }
            ScopedCacheDevice( const ScopedCacheDevice& )            = delete;
            ScopedCacheDevice& operator=( const ScopedCacheDevice& ) = delete;
        };

        /** @brief 사본 @p binding 의 @p offset 자리 uint32 입니다(바이트가 모자라면 0). */
        static uint32 readPacked( const MaterialRenderBinding& binding, uint32 offset )
        {
            uint32 value{ 0 };
            if ( binding._data != nullptr && offset + sizeof( value ) <= binding._data->_bytes.size() )
                Memory::copy( &value, binding._data->_bytes.data() + offset, sizeof( value ) );
            return value;
        }
    };
} // namespace

/**
 * @brief [MaterialLateColorSpaceTest] 부모가 렌더 타깃을 알림 전에 빌리면 완료 감시에 오르고, 표시 신호로 알린 뒤 감시가 부모를 변경 기록에 적어 부모 번호와 인스턴스 사본에 표지가 실린다
 * @details 위젯 · 카메라보다 머티리얼이 먼저 렌더 타깃을 빌린 경우다(`Material::resolveTextureAssets` → `MaterialPendingLoadTracker` → `syncTextureDisplaySignals`).
 *          변이: 알림을 기다리는 부모를 감시에 올리지 않으면 알린 뒤 기록 단언이, `syncRenderState` 가 표지를 다시 담지 않으면 부모 번호 단언이,
 *          표지를 담고 버퍼 세대를 올리지 않으면 인스턴스 사본 단언이 진다. 알리기 전에 감시가 끝나면 첫 기록 단언이 진다.
 */
SW_TEST_CASE( MaterialLateColorSpaceTest, LateDeclarationRetagsParentAndInstance )
{
    using Util = MaterialLateColorSpaceTestUtil;
    // 머티리얼 요청이 엔진 자리 텍스처를 올린다. 서버 단위 실행은 임포트 단계(`Import.assets`) 없이 돌아 그 .dds 산출물이 없다.
    const EngineDefaultAssets& defaults = engine::EngineScopeUtil::getSubsystem<EngineDefaultAssets>();
    if ( AssetIO::hasAsset( AssetID{ defaults._loadingTexture.get() } ) == false || AssetIO::hasAsset( AssetID{ defaults._missingTexture.get() } ) == false )
        SW_TEST_SKIP( "engine stand-in textures are not imported in this configuration (server unit runs without Import.assets)" );
    test::FakeBindlessFactory device;
    TextureCache&             textures = engine::EngineScopeUtil::getSubsystem<AssetManager>().getAssetCache<TextureCache>();
    MaterialCache* const      pCache   = AssetManager::findAssetCache<MaterialCache>( engine::EngineScopeUtil::findSubsystem<AssetManager>() );
    SW_REQUIRE_NOT_NULL( pCache );
    const Util::ScopedCacheDevice bound{ textures, device }; // 아래 핸들 · 머티리얼보다 먼저 만들어 나중에 정리한다

    // 렌더 타깃을 먼저 올려 둔다. 머티리얼의 요청은 캐시 적중이라 워커 로드가 없다.
    TextureHandle target = textures.request( Util::kTargetPath, TaskExecutionThread::CallingThread, TextureStreamingGroup::NeverStream );
    (void)textures.completePendingLoads( &device, FrameCountLimit::fromCount( 1 ) ); // 렌더 타깃을 만들어 낸다
    (void)textures.completePendingLoads( &device, FrameCountLimit::fromCount( 1 ) ); // 끝남을 보고 번호를 등록한다
    SW_REQUIRE_TRUE( target.isReady() );

    {
        shared_ptr<Material> material = Material::create();
        SW_REQUIRE_TRUE( material->loadFromDetachedText( Util::kMaterial ) );
        SW_REQUIRE_TRUE( MaterialTestAccess::resolveTextureAssets( *material, &device ) );
        shared_ptr<MaterialInstance> instance = MaterialInstance::create( material.get() );
        const hashed_string          albedoName( "_albedoMap" );
        const MaterialProperty*      pAlbedo = material->findProperty( albedoName );
        SW_REQUIRE_NOT_NULL( pAlbedo );
        const uint32 plainIndex = pAlbedo->_textureIndex;
        SW_REQUIRE_TRUE( plainIndex != static_cast<uint32>( kInvalidDescriptorIndex ) );
        SW_EXPECT_EQUAL( 0u, plainIndex & shaderslot::kMaterialTextureDisplaySignalBit );
        SW_EXPECT_TRUE( MaterialTestAccess::hasTextureAwaitingColorSpace( *material ) );
        const MaterialRenderBinding before = instance->updateRenderBinding( MaterialRenderInputs::capture() );
        SW_REQUIRE_TRUE( before._data != nullptr );

        // 알리기 전에는 감시가 기다린다.
        MaterialChangeLog& log          = pCache->getRenderValueLog();
        const uint64       pendingSince = log.getGeneration();
        (void)pCache->getCompletionWatch().pollAll( log );
        SW_EXPECT_FALSE( Util::wasRecordedSince( log, pendingSince, material.get() ) );

        textures.getRenderTargetDeclarationSink().declareRenderTarget( Util::kTargetPath, Util::kExtent, Util::kExtent, RenderTargetColorSpace::DisplaySignal );
        SW_EXPECT_FALSE( MaterialTestAccess::hasTextureAwaitingColorSpace( *material ) );
        const uint64 declaredSince = log.getGeneration();
        (void)pCache->getCompletionWatch().pollAll( log );
        SW_EXPECT_TRUE( Util::wasRecordedSince( log, declaredSince, material.get() ) ); // 장면 빌더가 이 부모와 그 인스턴스 원소를 다시 맞춘다

        const uint32                taggedIndex = plainIndex | shaderslot::kMaterialTextureDisplaySignalBit;
        const MaterialRenderBinding after       = instance->updateRenderBinding( MaterialRenderInputs::capture() );
        SW_REQUIRE_TRUE( after._data != nullptr );
        SW_EXPECT_EQUAL( taggedIndex, material->findProperty( albedoName )->_textureIndex );
        SW_EXPECT_TRUE( before._data != after._data );
        SW_EXPECT_EQUAL( plainIndex, Util::readPacked( before, pAlbedo->_offset ) );
        SW_EXPECT_EQUAL( taggedIndex, Util::readPacked( after, pAlbedo->_offset ) );
    }
}

SW_TEST_FILE_END()
