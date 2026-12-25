#include "pch.h"

#include "Editor/Common/GUI/Model/EditorRenderedThumbnailCache.h"

#include "Core/File/FileUtil.h"
#include "Core/GlobalVariable/GlobalVariableManager.h"
#include "Core/Math/AABB.h"

#include "Editor/Common/Workspace/Asset/IEditorAssetTypeActions.h"
#include "Editor/Common/Workspace/EditorSubsystems.h"
#include "Editor/Common/Workspace/Scene/EditorObjectRemoval.h"
#include "Editor/Common/Workspace/Undo/EditorUICommandQueueSubsystem.h"
#include "Editor/Common/Workspace/View/EditorRenderViewSubsystem.h"

#include "Engine/Rendering/Graphics/Material/Material.h"
#include "Engine/Rendering/Graphics/Material/MaterialPermutation.h"
#include "Engine/Rendering/Renderer/Capture/CaptureReadiness.h"
#include "Engine/Rendering/Visual/Component/MeshComponent.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Object/GameObject/Registry/PrimitiveRegistry.h"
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

            /** @brief 바닥 없는 스튜디오입니다 — 대상만 남아야 작은 카드에서 읽힌다. */
            static EditorPreviewEnvironment makeEnvironment()
            {
                EditorPreviewEnvironment environment;
                environment._bFloor = false;
                return environment;
            }
        };
    } // namespace

    // 미리보기 씬 · 렌더러 수를 세는 시나리오는 앞 단계가 남긴 폴더의 카드가 씬 하나를 더하지 않게 끈다.
    SW_TEST_GLOBAL_VARIABLE( bool, gv_editorRenderedThumbnails, true, "콘텐츠 브라우저가 머티리얼 · 메시 · 프리팹을 렌더해 썸네일로 쓴다 (끄면 이미지 미리보기 · 종류 그림만)" );

    EditorRenderedThumbnailCache::EditorRenderedThumbnailCache()
        : _viewport{}
        , _mapEntry{}
        , _job{}
        , _lookupKey{}
        , _sourceRevision{ 0 }
        , _frame{ 0 }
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
        finishJob( EntryState::Pending );
        _viewport.shutdown();
    }

    void EditorRenderedThumbnailCache::clear()
    {
        releaseScene();
        for ( auto it = _mapEntry.begin(); it != _mapEntry.end(); ++it )
        {
            releaseTarget( _mapEntry.valueAt( it ) );
        }
        _mapEntry.clear();
    }

    bool EditorRenderedThumbnailCache::hasPendingJobs() const
    {
        if ( _job.has_value() )
            return true;
        for ( auto it = _mapEntry.begin(); it != _mapEntry.end(); ++it )
        {
            if ( it->_value._state == EntryState::Pending && isVisible( it->_value ) )
                return true;
        }
        return false;
    }

    void* EditorRenderedThumbnailCache::findTexture( string_view assetID, EditorThumbnailSubject subject )
    {
        const bool bRendered = gv_editorRenderedThumbnails && subject != EditorThumbnailSubject::None;
        if ( assetID.empty() || bRendered == false )
            return nullptr;
        PathText::normalizePathInto( assetID, _lookupKey );
        Entry* pEntry = _mapEntry.touch( _lookupKey );
        if ( pEntry == nullptr )
        {
            Entry entry;
            entry._assetID       = assetID;
            entry._lastUsedFrame = _frame;
            entry._subject       = subject;
            _mapEntry.insertOrAssign( _lookupKey, entry );
            return nullptr;
        }
        pEntry->_lastUsedFrame = _frame;
        if ( pEntry->_state != EntryState::Pending && pEntry->_revision != _sourceRevision )
            pEntry->_state = EntryState::Pending; // 다시 그리는 동안 옛 그림을 보인다
        if ( pEntry->_targetID == 0 )
            return nullptr;
        const EditorPreviewTargetState* pTarget = editor::getSubsystem<EditorRenderViewSubsystem>().findUIPreviewTargetState( pEntry->_targetID );
        if ( pTarget != nullptr && pTarget->_state._pTextureID != nullptr )
            return pTarget->_state._pTextureID;
        // 에디터가 뷰 타깃을 모두 놓았다(시나리오 단계 사이 · 디바이스 교체) — 다시 그린다.
        releaseTarget( *pEntry );
        pEntry->_state = EntryState::Pending;
        return nullptr;
    }

    void EditorRenderedThumbnailCache::update( uint64 sourceRevision )
    {
        ++_frame;
        _sourceRevision = sourceRevision;
        if ( _job.has_value() )
        {
            const Entry* pEntry = _mapEntry.find( _job->_key );
            if ( pEntry == nullptr || isVisible( *pEntry ) == false )
                finishJob( EntryState::Pending );
        }
        if ( _job.has_value() == false && _sourceRevision != 0 )
            startNextJob();
        if ( _job.has_value() )
            stepJob();
        if ( hasPendingJobs() == false )
            _viewport.shutdown(); // 씬마다 렌더러가 하나 선다 — 그릴 것이 없으면 들지 않는다
        evictOverCapacity();
    }

    void EditorRenderedThumbnailCache::startNextJob()
    {
        for ( auto it = _mapEntry.begin(); it != _mapEntry.end(); ++it )
        {
            Entry& entry = _mapEntry.valueAt( it );
            if ( entry._state != EntryState::Pending || isVisible( entry ) == false )
                continue;
            Job job;
            job._key      = it->_key;
            job._revision = _sourceRevision;
            job._subject  = spawnSubject( entry._assetID, entry._subject );
            _job          = std::move( job );
            if ( _job->_subject.isValid() == false )
                finishJob( EntryState::Failed );
            return;
        }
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
        GameObject*    pSubject = editor::spawnPreviewSubject( scene );
        MeshComponent* pMesh    = pSubject != nullptr ? pSubject->addComponent<MeshComponent>() : nullptr;
        if ( pMesh == nullptr )
            return GameObjectHandle{};
        const bool bMaterial = subject == EditorThumbnailSubject::Material;
        pMesh->setMeshID( bMaterial ? string_view( "Sphere" ) : string_view( assetID ) );
        if ( bMaterial )
            pMesh->setMaterialPath( assetID );
        return pSubject->getHandle();
    }

    void EditorRenderedThumbnailCache::stepJob()
    {
        const GameObject* pSubject = findObjectInScene( _viewport.getScene(), _job->_subject );
        if ( pSubject == nullptr )
        {
            finishJob( EntryState::Failed ); // 프리팹이 스스로 사라졌거나 모듈이 내려가며 지웠다
            return;
        }
        if ( _mapEntry.find( _job->_key )->_subject == EditorThumbnailSubject::Material )
        {
            // 머티리얼은 씬과 따로 읽힌다 — 읽기 전에는 배치가 없어 빈 그림이 다 그린 것으로 보인다. 후처리 머티리얼의 셰이더는 메시를 그리지 못한다.
            const Material*      pMaterial = pSubject->getComponent<MeshComponent>()->getMaterial();
            const AsyncLoadState state     = pMaterial != nullptr ? pMaterial->getInitState() : AsyncLoadState::Failed;
            if ( state == AsyncLoadState::Idle || state == AsyncLoadState::Pending )
                return;
            if ( state == AsyncLoadState::Failed || pMaterial->getPermutations().hasAlwaysDefine( kMaterialDomainPostProcessDefine ) )
            {
                finishJob( EntryState::Failed );
                return;
            }
        }

        const float32 side = static_cast<float32>( kImageSide );
        (void)_viewport.beginImage( float2{}, float2{ side, side } ); // 타깃 크기만 청한다 — 그리는 중인 그림은 보이지 않는다
        if ( _job->_bFramed == false )
        {
            const GameObjectManager* pManager = _viewport.getScene()->getObjectManager();
            if ( CaptureReadiness::countPendingSceneJobs( pManager ) != 0 )
            {
                _viewport.submitView(); // 미리보기 씬은 그린 프레임에만 틱한다 — 틱이 있어야 읽은 에셋을 받는다
                return;
            }
            AABB bounds;
            if ( tryComputeSubjectBounds( *pManager, bounds ) == false )
            {
                finishJob( EntryState::Failed );
                return;
            }
            _viewport.frameSphere( bounds.getCenter(), bounds.getExtents().getLength() );
            _job->_bFramed = true;
        }

        // 타깃은 청한 다음 프레임에 생긴다 — 그 전에는 낸 뷰가 없다.
        const bool bImageDrawn = _viewport.getRenderTarget() != 0 && _viewport.getSubmittedFrameCount() > 0 && _viewport.isImageReady();
        _job->_readyFrameCount = bImageDrawn ? _job->_readyFrameCount + 1 : 0;
        if ( _job->_readyFrameCount > kStableFrameCount )
        {
            finishJob( EntryState::Ready );
            return;
        }
        _viewport.submitView();
    }

    void EditorRenderedThumbnailCache::finishJob( EntryState state )
    {
        if ( _job.has_value() == false )
            return;
        Entry* pEntry = _mapEntry.find( _job->_key );
        if ( pEntry != nullptr && state != EntryState::Pending )
        {
            releaseTarget( *pEntry );
            if ( state == EntryState::Ready )
                pEntry->_targetID = _viewport.takeRenderTarget();
            pEntry->_state    = state;
            pEntry->_revision = _job->_revision;
        }
        GameObjectManager* pManager = Scene::findObjectManager( _viewport.getScene() );
        GameObject*        pSubject = findObjectInScene( _viewport.getScene(), _job->_subject );
        if ( pManager != nullptr && pSubject != nullptr )
            EditorObjectRemoval::remove( *pManager, pSubject );
        _job = nullopt;
    }

    void EditorRenderedThumbnailCache::evictOverCapacity()
    {
        while ( _mapEntry.size() > kCapacity )
        {
            const auto itOldest = _mapEntry.begin();
            if ( isVisible( itOldest->_value ) )
                return; // 화면에 보이는 수가 용량보다 많으면 잠시 넘친다
            releaseTarget( _mapEntry.valueAt( itOldest ) );
            (void)_mapEntry.erase( itOldest );
        }
    }

    bool EditorRenderedThumbnailCache::tryComputeSubjectBounds( const GameObjectManager& manager, AABB& outBounds )
    {
        outBounds = AABB::empty();
        for ( const MeshComponent* pMesh : manager.getPrimitiveRegistry().getAll() )
        {
            const bool bLive  = pMesh != nullptr && pMesh->isPendingDestroy() == false;
            const bool bShown = bLive && pMesh->isActiveInHierarchy() && pMesh->isVisible();
            if ( bShown == false )
                continue;
            AABB box;
            if ( pMesh->getRawMesh() != nullptr && pMesh->getWorldBox( box ) ) // 메시가 없으면 단위 상자를 돌려준다
                outBounds = outBounds.unionWith( box );
        }
        return outBounds.isValid();
    }
} // namespace sw::editor
