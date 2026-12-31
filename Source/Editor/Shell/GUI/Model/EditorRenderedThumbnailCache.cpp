#include "pch.h"

#include "Editor/Shell/GUI/Model/EditorRenderedThumbnailCache.h"

#include "Core/GlobalVariable/GlobalVariableManager.h"
#include "Core/Log/Logger.h"
#include "Core/Math/AABB.h"

#include "Dev/Tools/Client/Capture/SceneCapture.h"
#include "Dev/Tools/Client/Shader/ShaderHotReloadSubsystem.h"
#include "Dev/Tools/Client/Shader/ShaderRecompiler.h"

#include "Editor/Base/Asset/EditorAssetIndex.h"
#include "Editor/Base/Config/EditorToolDefaults.h"
#include "Editor/Base/ScopedEditorProfile.h"
#include "Editor/Base/Workspace/Asset/IEditorAssetTypeActions.h"
#include "Editor/Base/Workspace/EditorSubsystems.h"
#include "Editor/Base/Workspace/Scene/EditorObjectRemoval.h"
#include "Editor/Base/Workspace/Undo/EditorUICommandQueueSubsystem.h"
#include "Editor/Base/Workspace/View/EditorRenderViewSubsystem.h"

#include "Engine/Base/Module/ModuleRegistrationHostSubsystem.h"
#include "Engine/Rendering/Graphics/Material/Material.h"
#include "Engine/Rendering/Graphics/Material/MaterialPermutation.h"
#include "Engine/Rendering/Graphics/Mesh/MeshAssetFormat.h"
#include "Engine/Rendering/Renderer/Capture/CaptureReadiness.h"
#include "Engine/Rendering/Renderer/RenderThread.h"
#include "Engine/Rendering/Visual/Component/MeshComponent.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Object/GameObject/Subsystem/ScenePreviewPolicy.h"
#include "Engine/World/Object/Prefab/PrefabCache.h"
#include "Engine/World/Object/Prefab/SpawnLifetime.h"
#include "Engine/World/Scene/Scene.h"

namespace sw::editor
{
    namespace
    {
        struct EditorRenderedThumbnailCacheInternal
        {
            static constexpr const utf8* kSceneName = "AssetThumbnail";

            /** @brief 바닥 없는 스튜디오입니다 — 대상만 남아야 작은 카드에서 읽힌다. 블룸은 에디터 설정(`_bThumbnailBloom`)이 정한다. */
            static EditorPreviewEnvironment makeEnvironment()
            {
                EditorPreviewEnvironment environment;
                environment._bFloor = false;
                environment._bBloom = editor::EditorSubsystem::getSubsystem<EditorToolDefaults>()._bThumbnailBloom;
                return environment;
            }

            /** @brief 끝난 셰이더 재컴파일 묶음 수입니다. 셰이더 파일을 저장해도 이 묶음(Ctrl+F8)이 돌기 전까지는 옛 셰이더로 그린다. 재컴파일기가 없는 실행은 0 이다. */
            static uint32 getShaderPassCount()
            {
                const ShaderHotReloadSubsystem* const pShaderHotReload = editor::EditorSubsystem::findSubsystem<ShaderHotReloadSubsystem>();
                const ShaderRecompiler* const         pRecompiler      = pShaderHotReload != nullptr ? pShaderHotReload->findShaderRecompiler() : nullptr;
                return pRecompiler != nullptr ? pRecompiler->getCompletedPassCount() : 0;
            }

            /** @brief 씬 @p manager 에 아직 읽지 못한 메시가 있는지입니다. 텍스처 읽기 수는 엔진 전체의 값이라 뺀다 — 먼저 따로 세어 두면 그 사이 끝난 읽기가 이 씬의 일로 보이지 않는다. */
            static bool hasUnloadedMesh( const GameObjectManager& manager )
            {
                const uint32 sharedJobCount = CaptureReadiness::countPendingSceneJobs( nullptr );
                return CaptureReadiness::countPendingSceneJobs( &manager ) > sharedJobCount;
            }

            /** @brief 렌더 스레드가 지난 프레임에 씬 키 @p sceneKey 를 그린 결과입니다. 그리지 않았으면(미리보기 예산이 다른 뷰를 골랐거나 갱신 상한에 걸렸다) 없음입니다. */
            static optional<RenderThread::SceneReadiness> findReadiness( SceneKey sceneKey )
            {
                const RenderThread* const pRenderThread = editor::EditorSubsystem::findSubsystem<RenderThread>();
                return pRenderThread != nullptr ? pRenderThread->findSceneReadiness( sceneKey ) : nullopt;
            }
        };
    } // namespace

    // 미리보기 씬 · 렌더러 수를 세는 시나리오는 앞 단계가 남긴 폴더의 카드가 씬 하나를 더하지 않게 끈다.
    SW_TEST_GLOBAL_VARIABLE( bool, gv_editorRenderedThumbnails, true, "콘텐츠 브라우저가 머티리얼 · 메시 · 프리팹을 렌더해 썸네일로 쓴다 (끄면 이미지 미리보기 · 종류 그림만)" );

    EditorRenderedThumbnailCache::EditorRenderedThumbnailCache()
        : _viewport{}
        , _mapEntry{}
        , _job{}
        , _sourceRevision{ 0 }
        , _shaderPassCount{ 0 }
        , _attemptCount{ 0 }
        , _moduleUnloadingSubscription{}
        , _moduleTypesRegisteredSubscription{}
    {
    }

    EditorRenderedThumbnailCache::~EditorRenderedThumbnailCache()
    {
        clear();
    }

    void EditorRenderedThumbnailCache::releaseTarget( Entry& entry )
    {
        if ( entry._targetID != 0 )
            EditorUICommandQueueSubsystem::postToEditor( EditorUICommand::makeFreePreviewTarget( entry._targetID ) );
        entry._targetID = 0;
    }

    void EditorRenderedThumbnailCache::releaseScene()
    {
        finishJob( AsyncLoadState::Pending );
        _viewport.shutdown();
    }

    void EditorRenderedThumbnailCache::clear()
    {
        _moduleUnloadingSubscription.reset();
        _moduleTypesRegisteredSubscription.reset();
        releaseScene();
        for ( auto it = _mapEntry.begin(); it != _mapEntry.end(); ++it )
        {
            releaseTarget( _mapEntry.valueAt( it ) );
        }
        _mapEntry.clear();
    }

    void EditorRenderedThumbnailCache::subscribeModulePhases()
    {
        if ( _moduleUnloadingSubscription.isActive() )
            return;
        using PhaseDelegate                   = ModuleRegistrationHostSubsystem::ModulePhaseDelegate;
        ModuleRegistrationHostSubsystem& host = editor::EditorSubsystem::getSubsystem<ModuleRegistrationHostSubsystem>();
        _moduleUnloadingSubscription          = host.subscribeModulePhase( ModulePhase::Unloading, SW_DELEGATE_METHOD( PhaseDelegate, &EditorRenderedThumbnailCache::onModuleUnloading, this ) );
        _moduleTypesRegisteredSubscription    = host.subscribeModulePhase( ModulePhase::TypesRegistered, SW_DELEGATE_METHOD( PhaseDelegate, &EditorRenderedThumbnailCache::onModuleTypesRegistered, this ) );
    }

    void EditorRenderedThumbnailCache::onModuleUnloading( string_view /*moduleName*/ )
    {
        releaseScene();
    }

    void EditorRenderedThumbnailCache::onModuleTypesRegistered( string_view /*moduleName*/ )
    {
        restartEntries( EditorThumbnailSubject::Prefab ); // 내려간 사이에 시작한 그림도 컴포넌트가 빠져 있다
    }

    void EditorRenderedThumbnailCache::restartEntries( optional<EditorThumbnailSubject> subject )
    {
        releaseScene();
        for ( auto it = _mapEntry.begin(); it != _mapEntry.end(); ++it )
        {
            Entry& entry = _mapEntry.valueAt( it );
            if ( subject.has_value() == false || entry._subject == *subject )
                entry._state = AsyncLoadState::Pending;
        }
    }

    bool EditorRenderedThumbnailCache::hasPendingJobs() const
    {
        if ( _job.has_value() )
            return true;
        for ( auto it = _mapEntry.begin(); it != _mapEntry.end(); ++it )
        {
            const bool bUnchecked = it->_value._state == AsyncLoadState::Pending || it->_value._revision != _sourceRevision; // 번호가 오른 것은 다음 `update` 가 다이제스트를 잰다
            if ( bUnchecked && _mapEntry.isVisible( it->_value ) )
                return true;
        }
        return false;
    }

    void* EditorRenderedThumbnailCache::findTexture( string_view assetID, EditorThumbnailSubject subject )
    {
        const bool bRendered = gv_editorRenderedThumbnails && subject != EditorThumbnailSubject::None;
        if ( assetID.empty() || bRendered == false )
            return nullptr;
        Entry* pEntry = _mapEntry.findVisible( assetID );
        if ( pEntry == nullptr )
        {
            Entry entry;
            entry._assetID = assetID;
            entry._subject = subject;
            _mapEntry.insertVisible( _mapEntry.getLookupKey(), std::move( entry ) );
            return nullptr;
        }
        if ( pEntry->_targetID == 0 )
            return nullptr;
        const EditorRenderViewSubsystem::PreviewTargetState* pTarget = editor::EditorSubsystem::getSubsystem<EditorRenderViewSubsystem>().findUIPreviewTargetState( pEntry->_targetID );
        if ( pTarget != nullptr && pTarget->_state._pTextureID != nullptr )
            return pTarget->_state._pTextureID;
        // 에디터가 뷰 타깃을 모두 놓았다(시나리오 단계 사이 · 디바이스 교체) — 다시 그린다.
        releaseTarget( *pEntry );
        pEntry->_state = AsyncLoadState::Pending;
        return nullptr;
    }

    void EditorRenderedThumbnailCache::update( uint64 sourceRevision, const EditorAssetIndex& index, MonotonicNanoseconds now )
    {
        SW_EDITOR_PROFILE_SCOPE( "GT.Editor.thumbnail.rendered" );
        subscribeModulePhases();
        _mapEntry.beginFrame();
        _sourceRevision              = sourceRevision;
        const uint32 shaderPassCount = EditorRenderedThumbnailCacheInternal::getShaderPassCount();
        if ( _shaderPassCount != shaderPassCount )
        {
            _shaderPassCount = shaderPassCount;
            restartEntries( nullopt );
        }
        if ( _job.has_value() )
        {
            const Entry* pEntry = _mapEntry.find( _job->_key );
            if ( pEntry == nullptr || _mapEntry.isVisible( *pEntry ) == false )
                finishJob( AsyncLoadState::Pending );
        }
        if ( _sourceRevision != 0 )
        {
            refreshChangedEntries( index );
            if ( _job.has_value() == false )
                startNextJob( index, now );
        }
        if ( _job.has_value() )
            stepJob();
        if ( _job.has_value() )
            expireJob( now ); // 이번 걸음에 끝난 것은 시한을 넘겼어도 받는다
        if ( hasPendingJobs() == false )
            _viewport.shutdown(); // 씬마다 렌더러가 하나 선다 — 그릴 것이 없으면 들지 않는다
        _mapEntry.evictOverCapacity( &EditorRenderedThumbnailCache::releaseTarget );
    }

    void EditorRenderedThumbnailCache::refreshChangedEntries( const EditorAssetIndex& index )
    {
        for ( auto it = _mapEntry.begin(); it != _mapEntry.end(); ++it )
        {
            Entry&     entry      = _mapEntry.valueAt( it );
            const bool bUnchecked = entry._state != AsyncLoadState::Pending && entry._revision != _sourceRevision && _mapEntry.isVisible( entry );
            if ( bUnchecked == false )
                continue;
            entry._revision = _sourceRevision;
            if ( entry._drawnDigest != index.computeDependencyDigest( entry._assetID ) )
                entry._state = AsyncLoadState::Pending; // 다시 그리는 동안 옛 그림을 보인다
        }
    }

    void EditorRenderedThumbnailCache::startNextJob( const EditorAssetIndex& index, MonotonicNanoseconds now )
    {
        Entry* pNext = nullptr;
        Job    job;
        for ( auto it = _mapEntry.begin(); it != _mapEntry.end(); ++it )
        {
            Entry&     entry     = _mapEntry.valueAt( it );
            const bool bWaiting  = entry._state == AsyncLoadState::Pending && _mapEntry.isVisible( entry );
            const bool bEarliest = pNext == nullptr || entry._attemptOrder < pNext->_attemptOrder;
            if ( bWaiting == false || bEarliest == false )
                continue;
            pNext    = &entry;
            job._key = it->_key;
        }
        if ( pNext == nullptr )
            return;
        pNext->_attemptOrder = ++_attemptCount;
        job._revision        = _sourceRevision;
        job._drawnDigest     = index.computeDependencyDigest( pNext->_assetID );
        job._deadline        = now + CaptureReadiness::kReadyWait;
        job._subject         = spawnSubject( pNext->_assetID, pNext->_subject );
        _job                 = std::move( job );
        if ( _job->_subject.isValid() == false )
            finishJob( AsyncLoadState::Failed );
    }

    GameObjectHandle EditorRenderedThumbnailCache::spawnSubject( const string& assetID, EditorThumbnailSubject subject )
    {
        using Internal = EditorRenderedThumbnailCacheInternal;
        if ( _viewport.initialize( Internal::kSceneName, ScenePreviewPolicy{}, Internal::makeEnvironment() ) == false )
            return GameObjectHandle{};
        Scene&             scene    = *_viewport.getScene();
        GameObjectManager* pManager = scene.getObjectManager();
        if ( pManager == nullptr )
            return GameObjectHandle{};
        if ( subject == EditorThumbnailSubject::Prefab )
        {
            const GameObject* pInstance = PrefabCache::spawnInScene( *pManager, assetID, SpawnLifetime::Persistent );
            return pInstance != nullptr ? pInstance->getHandle() : GameObjectHandle{};
        }
        GameObject*    pSubject = editor::EditorSceneUtil::spawnPreviewSubject( scene );
        MeshComponent* pMesh    = pSubject != nullptr ? pSubject->addComponent<MeshComponent>() : nullptr;
        if ( pMesh == nullptr )
            return GameObjectHandle{};
        const bool bMaterial = subject == EditorThumbnailSubject::Material;
        pMesh->setMeshID( bMaterial ? MeshAssetFormat::kBuiltinSphere : string_view( assetID ) );
        if ( bMaterial )
            pMesh->setMaterialPath( assetID );
        return pSubject->getHandle();
    }

    void EditorRenderedThumbnailCache::stepJob()
    {
        const GameObject* pSubject = EditorSceneUtil::findObjectInScene( _viewport.getScene(), _job->_subject );
        if ( pSubject == nullptr )
        {
            finishJob( AsyncLoadState::Failed ); // 프리팹이 스스로 사라졌다
            return;
        }
        if ( _mapEntry.find( _job->_key )->_subject == EditorThumbnailSubject::Material )
        {
            // 머티리얼은 씬과 따로 읽힌다 — 읽기 전에는 배치가 없어 빈 그림이 다 그린 것으로 보인다. 후처리 머티리얼의 셰이더는 메시를 그리지 못한다.
            const Material*      pMaterial = pSubject->getComponent<MeshComponent>()->getMaterial();
            const AsyncLoadState state     = pMaterial != nullptr ? pMaterial->getInitState() : AsyncLoadState::Failed;
            _job->_bMaterialLoading        = state == AsyncLoadState::Idle || state == AsyncLoadState::Pending;
            if ( _job->_bMaterialLoading )
                return;
            if ( state == AsyncLoadState::Failed || pMaterial->getPermutations().hasAlwaysDefine( kMaterialDomainPostProcessDefine ) )
            {
                finishJob( AsyncLoadState::Failed );
                return;
            }
        }

        const float32 side = static_cast<float32>( kImageSide );
        (void)_viewport.beginImage( float2{}, float2{ side, side } ); // 타깃 크기만 청한다 — 그리는 중인 그림은 보이지 않는다
        if ( _job->_bFramed == false )
        {
            const GameObjectManager& manager       = *_viewport.getScene()->getObjectManager();
            const bool               bUnloadedMesh = EditorRenderedThumbnailCacheInternal::hasUnloadedMesh( manager );
            AABB                     bounds;
            if ( bUnloadedMesh == false && SceneCapture::tryComputeVisibleBounds( manager, bounds ) == false )
            {
                finishJob( AsyncLoadState::Failed ); // 그릴 메시가 없다 — 다른 씬의 텍스처 읽기를 기다리지 않는다
                return;
            }
            if ( bUnloadedMesh || CaptureReadiness::countPendingSceneJobs( nullptr ) != 0 )
            {
                _viewport.submitView(); // 미리보기 씬은 그린 프레임에만 틱한다 — 틱이 있어야 읽은 에셋을 받는다
                return;
            }
            _viewport.frameSphere( bounds.getCenter(), bounds.getExtents().getLength() );
            _job->_bFramed = true;
        }

        // 타깃은 청한 다음 프레임에 생긴다 — 그 전에는 낸 뷰가 없다.
        const bool bImageDrawn = _viewport.getRenderTarget() != 0 && _viewport.getSubmittedFrameCount() > 0 && _viewport.isImageReady() && CaptureReadiness::isCompilingShaders( *_viewport.getSceneKey() ) == false;
        // 그리지 않은 프레임은 세지도, 처음으로 되돌리지도 않는다 — 다른 미리보기와 번갈아 그리는 동안에는 이어진 프레임이 없다.
        const optional<RenderThread::SceneReadiness> readiness = EditorRenderedThumbnailCacheInternal::findReadiness( *_viewport.getSceneKey() );
        if ( readiness.has_value() && _job->_drawnFrames.record( bImageDrawn, readiness->_failedCount != 0 ) )
        {
            finishJob( _job->_drawnFrames._bFailed ? AsyncLoadState::Failed : AsyncLoadState::Ready ); // 버린 배치의 까닭(셰이더 · PSO)은 렌더러가 오류로 남겼다
            return;
        }
        _viewport.submitView();
    }

    void EditorRenderedThumbnailCache::expireJob( MonotonicNanoseconds now )
    {
        // 셰이더 컴파일은 끝나거나 실패로 끝난다. `isImageReady` 로 보면 버려진 뷰도 남은 일이라 시한이 영영 다시 세어진다.
        if ( CaptureReadiness::isCompilingShaders( *_viewport.getSceneKey() ) )
            _job->_deadline = now + CaptureReadiness::kReadyWait;
        if ( now < _job->_deadline )
            return;
        const bool bAssetStuck = _job->_bMaterialLoading || EditorRenderedThumbnailCacheInternal::hasUnloadedMesh( *_viewport.getScene()->getObjectManager() );
        if ( bAssetStuck )
            SW_LOG_ERROR_ID( "EditorRenderedThumbnailCache.AssetNotLoaded", "'%#' 의 썸네일을 그리지 못했다 - 에셋 읽기가 %#초 안에 끝나지 않았다", _job->_key, CaptureReadiness::kReadyWait.toSeconds() );
        finishJob( bAssetStuck ? AsyncLoadState::Failed : AsyncLoadState::Pending );
    }

    void EditorRenderedThumbnailCache::finishJob( AsyncLoadState state )
    {
        if ( _job.has_value() == false )
            return;
        Entry* pEntry = _mapEntry.find( _job->_key );
        if ( pEntry != nullptr && state != AsyncLoadState::Pending )
        {
            releaseTarget( *pEntry );
            if ( state == AsyncLoadState::Ready )
                pEntry->_targetID = _viewport.takeRenderTarget();
            pEntry->_state       = state;
            pEntry->_revision    = _job->_revision;
            pEntry->_drawnDigest = _job->_drawnDigest;
        }
        GameObjectManager* pManager = Scene::findObjectManager( _viewport.getScene() );
        GameObject*        pSubject = EditorSceneUtil::findObjectInScene( _viewport.getScene(), _job->_subject );
        if ( pManager != nullptr && pSubject != nullptr )
            EditorObjectRemoval::remove( *pManager, pSubject );
        _job = nullopt;
    }
} // namespace sw::editor
