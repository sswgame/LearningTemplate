#include "pch.h"

#include "Engine/Rendering/Renderer/SceneRHISubsystem.h"

#include "Engine/Base/SceneIterationKey.h"
#include "Engine/Base/Subsystem/EngineSubsystemHost.h"
#include "Engine/Base/Subsystem/EngineSubsystemRegistration.h"
#include "Engine/Base/Subsystem/EngineSubsystems.h"
#include "Engine/Data/Asset/AssetManager.h"
#include "Engine/Data/Asset/EngineDefaultAssetsSubsystem.h"
#include "Engine/Rendering/Graphics/Material/MaterialCache.h"
#include "Engine/Rendering/Graphics/Mesh/MeshCache.h"
#include "Engine/Rendering/Graphics/RHI/IRHIDevice.h"
#include "Engine/Rendering/Graphics/RHI/RHI.h"
#include "Engine/Rendering/Graphics/Texture/TextureCache.h"
#include "Engine/Rendering/Renderer/RHISubsystem.h"
#include "Engine/Rendering/Visual/Component/MeshComponent.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.inl"
#include "Engine/World/Scene/Scene.h"
#include "Engine/World/Scene/SceneSubsystem.h"

namespace sw
{
    SceneRHISubsystem::SceneRHISubsystem( const RHISubsystem& rhiSubsystem )
        : _rhiSubsystem{ rhiSubsystem }
        , _renderBinding{}
    {
    }

    SubsystemInitResult SceneRHISubsystem::initializeSubsystem()
    {
        RHI* const pRHI = _rhiSubsystem.findRHI();
        if ( pRHI == nullptr )
        {
            SW_LOG_ERROR_ID( "SceneRHI.NoRHIDevice", "SceneRHI needs a ready RHI device" );
            return SubsystemInitResult::Failed;
        }
        IRHIDevice* const pDevice = &pRHI->getDevice();
        _renderBinding.linkDevice( pDevice );
        engine::EngineScopeUtil::getSubsystem<SceneSubsystem>().setRenderBinding( &_renderBinding );
        linkAssetCaches( pDevice );
        engine::EngineScopeUtil::getSubsystem<AssetManager>().getAssetCache<TextureCache>().ensurePlaceholderTextures(); // 렌더 스레드의 첫 요청이 디스크를 읽지 않게(TextureCache::ensurePlaceholderTextures)
        return SubsystemInitResult::Succeeded;
    }

    void SceneRHISubsystem::linkAssetCaches( IRHIDevice* pDevice )
    {
        // GPU 자원을 가진 캐시가 쓸 디바이스 — 게임 스레드 요청(텍스처)과 다시 로드(텍스처 · 머티리얼 · 메시)는 디바이스를 인자로 받지 않는다
        AssetManager& assetManager = engine::EngineScopeUtil::getSubsystem<AssetManager>();
        // 장치가 바뀌면 캐시가 놓인 채 남은 항목을 비운다. 머티리얼이 먼저다 — 지운 머티리얼이 놓은 텍스처까지 텍스처 캐시가 옛 장치에서 내린다.
        assetManager.getAssetCache<MaterialCache>().linkDevice( pDevice );
        assetManager.getAssetCache<MeshCache>().linkDevice( pDevice );
        assetManager.getAssetCache<TextureCache>().linkDevice( pDevice );
    }

    void SceneRHISubsystem::shutdownSubsystem()
    {
        engine::EngineScopeUtil::getSubsystem<SceneSubsystem>().setRenderBinding( nullptr );
        _renderBinding.linkDevice( nullptr );
        linkAssetCaches( nullptr );
    }

    void SceneRHISubsystem::SceneRenderBinding::flushRenderThread()
    {
        _pDevice->flushRenderThread();
    }

    void SceneRHISubsystem::SceneRenderBinding::applySceneDefaults( Scene& scene )
    {
        GameObjectManager* const pObjectManager = scene.getObjectManager();
        if ( pObjectManager == nullptr )
            return;
        Material* const pDefaultMaterial = scene.getMaterial();
        // 모든 오브젝트에 메시 컴포넌트를 묻지 않고 메시 컴포넌트의 타입 버킷만 돈다. 오브젝트의 첫 메시 컴포넌트만 받는 것은 전과 같다(총 메시 · 물 메시처럼 여럿 붙은 오브젝트의 나머지는 자기 시작에서 푼다).
        pObjectManager->forEachComponentOfType<MeshComponent>( SceneIterationKey{}, [&]( MeshComponent* pMeshComp )
        {
            if ( pMeshComp->getOwner().getComponent<MeshComponent>() != pMeshComp )
                return;
            pMeshComp->resolveRenderAssets();
            // 인스턴스가 붙은 메시는 건너뛴다. 그 메시의 머티리얼은 인스턴스의 부모이고, GPUSceneBuilder 가 그렇게 고른다.
            // 여기서 씬 기본을 넣으면 배치가 기본 머티리얼(그룹, 텍스처)과 인스턴스(원소 바이트, 퍼뮤테이션)로 섞인다.
            const bool bNeedsDefaultMaterial = pMeshComp->getMaterial() == nullptr && pMeshComp->getRawMaterialInstance() == nullptr && pDefaultMaterial != nullptr;
            if ( bNeedsDefaultMaterial )
                pMeshComp->setMaterial( pDefaultMaterial );
        } );
        engine::EngineScopeUtil::getSubsystem<AssetManager>().getAssetCache<MaterialCache>().initializePending( _pDevice );
        pObjectManager->flushSceneTransforms();
    }

    span<const utf8* const> SceneRHISubsystem::getSubsystemDependencies() const
    {
        // RHI 는 공장이 받아 의존이 적힌다. 엔진 기본 에셋은 받지 않고 초기화에서 읽는다(자리 텍스처 경로 — `ensurePlaceholderTextures`) — 만드는 순서가 아니라 초기화 순서가 필요하다.
        static constexpr const utf8* kArrDependency[] = { EngineDefaultAssetsSubsystem::kSubsystemName, SceneSubsystem::kSubsystemName };
        return kArrDependency;
    }

    SubsystemHostMask SceneRHISubsystem::getSubsystemHost() const
    {
        return kSubsystemHost;
    }

    SW_ENGINE_SUBSYSTEM( SceneRHISubsystem, Startup, []( engine::ScopedEngineSubsystemFactory& scope, engine::EngineSubsystemFactoryContext& /*build*/ )
    {
        (void)scope.emplaceSubsystem<SceneRHISubsystem>( scope.get<RHISubsystem>() );
    } );
} // namespace sw
