#include "pch.h"

#include "Engine/Rendering/Renderer/SceneRHISubsystem.h"

#include "Engine/Base/Frame/FrameTimeBudget.h"
#include "Engine/Base/SceneIterationKey.h"
#include "Engine/Base/Subsystem/EngineScopeUtil.h"
#include "Engine/Base/Subsystem/EngineSubsystemRegistration.h"
#include "Engine/Base/Subsystem/EngineSubsystems.h"
#include "Engine/Data/Asset/AssetManager.h"
#include "Engine/Data/Asset/EngineDefaultAssetsSubsystem.h"
#include "Engine/Rendering/Graphics/Material/MaterialCache.h"
#include "Engine/Rendering/Graphics/Mesh/Mesh.h"
#include "Engine/Rendering/Graphics/Mesh/MeshCache.h"
#include "Engine/Rendering/Graphics/Mesh/PrimitiveMeshBuilder.h"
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
        , _listBuiltinMesh{}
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
        AssetManager& assetManager = engine::EngineScopeUtil::getSubsystem<AssetManager>();
        assetManager.getAssetCache<TextureCache>().ensurePlaceholderTextures(); // 렌더 스레드의 첫 요청이 디스크를 읽지 않게(TextureCache::ensurePlaceholderTextures)
        // 내장 도형의 캐시는 약한 참조라 월드가 바뀌면 사라지고, 다음 월드의 게임 스레드가 다시 지어 올렸다. 워커가 한 번 짓고 올려 여기서 쥔다.
        assetManager.getLoadJobGroup().launchLoadJob( "BuiltinMeshes", SW_DELEGATE_LAMBDA( TaskDelegate, [this]()
        {
            PrimitiveMeshBuilder::collectSharedPrimitives( _listBuiltinMesh );
        } ) );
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
        engine::EngineScopeUtil::getSubsystem<AssetManager>().getLoadJobGroup().waitLoadTasks( "SceneRHISubsystem::shutdownSubsystem" ); // 내장 도형을 짓는 태스크가 이 객체를 쥔다
        _listBuiltinMesh = vector<shared_ptr<Mesh>>{};
        linkAssetCaches( nullptr );
    }

    void SceneRHISubsystem::SceneRenderBinding::flushRenderThread()
    {
        _pDevice->flushRenderThread();
    }

    bool SceneRHISubsystem::SceneRenderBinding::applySceneDefaults( Scene& scene, SceneDefaultsProgress& progress, const FrameTimeBudget& budget )
    {
        GameObjectManager* const pObjectManager = scene.getObjectManager();
        if ( pObjectManager == nullptr )
            return true;
        if ( progress._bCollected == false )
        {
            // 모든 오브젝트에 메시 컴포넌트를 묻지 않고 메시 컴포넌트의 타입 버킷만 돈다. 오브젝트의 첫 메시 컴포넌트만 받는 것은 전과 같다(총 메시 · 물 메시처럼 여럿 붙은 오브젝트의 나머지는 자기 시작에서 푼다).
            pObjectManager->forEachComponentOfType<MeshComponent>( SceneIterationKey{}, [&progress]( MeshComponent* pMeshComp )
            {
                if ( pMeshComp->getOwner().getComponent<MeshComponent>() == pMeshComp )
                    progress._listMesh.push_back( pMeshComp->getHandle() );
            } );
            progress._bCollected = true;
        }
        Material* const pDefaultMaterial = scene.getMaterial();
        while ( progress._meshCursor < progress._listMesh.size() )
        {
            MeshComponent* const pMeshComp = static_cast<MeshComponent*>( pObjectManager->resolveComponent( progress._listMesh[progress._meshCursor] ) ); // 메시 버킷에서 모은 핸들이다
            ++progress._meshCursor;
            if ( pMeshComp != nullptr )
            {
                pMeshComp->resolveRenderAssets();
                // 인스턴스가 붙은 메시는 건너뛴다. 그 메시의 머티리얼은 인스턴스의 부모이고, GPUSceneBuilder 가 그렇게 고른다.
                // 여기서 씬 기본을 넣으면 배치가 기본 머티리얼(그룹, 텍스처)과 인스턴스(원소 바이트, 퍼뮤테이션)로 섞인다.
                const bool bNeedsDefaultMaterial = pMeshComp->getMaterial() == nullptr && pMeshComp->getRawMaterialInstance() == nullptr && pDefaultMaterial != nullptr;
                if ( bNeedsDefaultMaterial )
                    pMeshComp->setMaterial( pDefaultMaterial );
            }
            if ( budget.isExhausted() )
                return false;
        }
        MaterialCache& materialCache = engine::EngineScopeUtil::getSubsystem<AssetManager>().getAssetCache<MaterialCache>();
        // 예산이 무제한이어도 하나만 올린다 — 상한 없이 부르면 캐시에 든 모든 셰이더 레이아웃을 게임 스레드가 기다린다. 나머지는 렌더러가 프레임마다 이어 올린다. 결정적 실행은 `fromCount` 가 모두 올린다.
        materialCache.initializePending( _pDevice, FrameCountLimit::fromCount( 1 ) );
        if ( budget.isUnlimited() == false && materialCache.hasPendingInitialize() )
            return false; // 덜 올린 머티리얼의 메시는 그려지지 않는다 — 그 채로 씬을 드러내지 않는다
        pObjectManager->flushSceneTransforms();
        return true;
    }

    span<const utf8* const> SceneRHISubsystem::getSubsystemDependencies() const
    {
        // RHI 는 공장이 받아 의존이 적힌다. 엔진 기본 에셋은 받지 않고 초기화에서 읽는다(자리 텍스처 경로 — `ensurePlaceholderTextures`) — 만드는 순서가 아니라 초기화 순서가 필요하다.
        static constexpr const utf8* kArrDependency[] = { EngineDefaultAssetsSubsystem::kSubsystemName, SceneSubsystem::kSubsystemName };
        return kArrDependency;
    }

    SW_ENGINE_SUBSYSTEM( SceneRHISubsystem, Startup, []( engine::ScopedEngineSubsystemFactory& scope, engine::EngineSubsystemFactoryContext& /*build*/ )
    {
        (void)scope.emplaceSubsystem<SceneRHISubsystem>( scope.get<RHISubsystem>() );
    } );
} // namespace sw
