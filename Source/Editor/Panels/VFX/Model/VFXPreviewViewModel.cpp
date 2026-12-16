#include "pch.h"

#include "Editor/Panels/VFX/Model/VFXPreviewViewModel.h"

#include "Core/File/FileUtil.h"
#include "Core/Log/Logger.h"
#include "Core/Math/MathUtil.h"
#include "Core/Memory/Memory.h"
#include "Core/Path/AbsolutePath.h"
#include "Core/String/Name/hashed_string.h"
#include "Core/String/StringBuilder.h"

#include "Editor/Common/Asset/AssetWriter.h"
#include "Editor/Common/Workspace/EditorSubsystems.h"
#include "Editor/Common/Workspace/HotReload/AssetHotReloadSubsystem.h"
#include "Editor/Panels/Catalog/Model/ReflectedXMLDocument.h"

#include "Engine/Asset/AssetManager.h"
#include "Engine/Asset/Cache/SharedAssetCache.h"
#include "Engine/Asset/Cache/SharedAssetRef.h"
#include "Engine/Content/AssetID.h"
#include "Engine/Content/AssetPaths.h"
#include "Engine/Content/ContentHash.h"
#include "Engine/Object/Component/SceneComponent.h"
#include "Engine/Object/GameObject/GameObject.h"
#include "Engine/Object/GameObject/GameObjectManager.h"
#include "Engine/Object/GameObject/Subsystem/ScenePreviewPolicy.h"
#include "Engine/Object/Prefab/PrefabCache.h"
#include "Engine/Scene/Scene.h"
#include "Engine/Scene/SceneSubsystem.h"
#include "Engine/VFX/VFXComponent.h"
#include "Engine/VFX/VFXEffectDef.h"

namespace sw::editor
{
    namespace
    {
        struct VFXPreviewViewModelInternal
        {
            /// @brief 미리보기 씬에 스폰하는 효과 오브젝트 이름입니다.
            static constexpr const utf8* kPreviewSubjectName = "PreviewSubject";
            /// @brief 효과 문서의 방출기 목록 칸과 방출기의 열쇠 칸입니다(`VFXEffectDef::_listEmitter` · `VFXEmitterDef::_name`).
            static constexpr string_view kEmitterList = "_listEmitter";
            static constexpr string_view kEmitterKey  = "_name";

            static void fillRows( const VFXEffectDef& effect, vector<VFXPreviewEmitterRow>& outListRow )
            {
                outListRow.clear();
                for ( const VFXEmitterDef& emitter : effect._listEmitter )
                {
                    VFXPreviewEmitterRow& row = outListRow.emplace_back();
                    row._name                 = emitter._name;
                    row._texturePath          = emitter._texturePath.path();
                    row._maxParticles         = emitter._maxParticles;
                    row._bAdditive            = emitter._blendMode == VFXBlendMode::Additive;
                    row._loopMode             = emitter._loopMode;
                }
            }
        };
    } // namespace
} // namespace sw::editor

namespace sw::editor
{
    VFXPreviewViewModel::VFXPreviewViewModel()
        : _pDocument{ make_unique<ReflectedXMLDocument>() }
        , _selectedEmitter{}
        , _listEmitterRow{}
        , _previewEffectPath{}
        , _loadedDiskPath{}
        , _targetPrefabPath{}
        , _activeTargetPath{}
        , _loadedContentHash{ 0 }
        , _seenContentSerial{ 0 }
        , _subject{}
        , _target{}
        , _orbitAngle{ 0.0f }
        , _soloEmitter{ kNoSolo }
        , _bTargetAttached{ SW_FALSE }
        , _bTargetPending{ SW_FALSE }
        , _bPreviewStale{ SW_FALSE }
        , _reserved{ 0 }
    {
    }

    VFXPreviewViewModel::~VFXPreviewViewModel() = default;

    void VFXPreviewViewModel::registerDocumentEditRecorder( const DocumentEditRecorder& recorder )
    {
        _pDocument->registerDocumentEditRecorder( recorder );
    }

    string VFXPreviewViewModel::captureText() const
    {
        return _pDocument->getText();
    }

    bool VFXPreviewViewModel::applyText( string_view text )
    {
        if ( _pDocument->applyText( text ) == false )
            return false;
        _bPreviewStale = SW_TRUE;
        refreshEmitterRows();
        return true;
    }

    bool VFXPreviewViewModel::saveDocument( AssetWriter& writer )
    {
        // 편집 사본을 열지 못하면 원문이 빈 글이다. 그대로 쓰면 효과 파일이 빈 글로 덮인다.
        if ( isEditable() == false )
        {
            _status = "The effect has no editable copy - it is not saved";
            return false;
        }
        if ( _loadedDiskPath.empty() || writer.writeText( _loadedDiskPath, _pDocument->getText() ) != AssetWriteResult::Written )
        {
            _status = "The effect could not be saved - see the log";
            return false;
        }
        (void)updateContentHash( _loadedDiskPath, _loadedContentHash ); // 내가 쓴 글이다 — 자동 갱신이 문서를 다시 읽어 되돌리기를 비우지 않게
        requestResync();                                                // 저장 뒤 공유 캐시가 다시 읽은 효과를 미리보기에 다시 건다
        _status = "Saved";
        return true;
    }

    bool VFXPreviewViewModel::isEditable() const
    {
        return _pDocument->isEditable();
    }

    const string& VFXPreviewViewModel::getBaseID() const
    {
        return _pDocument->getBaseID();
    }

    vector<hashed_string> VFXPreviewViewModel::collectHiddenProperties() const
    {
        const optional<uint32> selected = getSelectedEmitter();
        vector<hashed_string>  listHidden;
        if ( selected.has_value() && _pDocument->isInheritedItem( VFXPreviewViewModelInternal::kEmitterList, *selected ) )
            listHidden.push_back( hashed_string( VFXPreviewViewModelInternal::kEmitterKey ) );
        return listHidden;
    }

    optional<uint32> VFXPreviewViewModel::getSelectedEmitter() const
    {
        return _selectedEmitter.has_value() && *_selectedEmitter < _listEmitterRow.size() ? _selectedEmitter : nullopt;
    }

    void* VFXPreviewViewModel::editSelectedEmitter()
    {
        const optional<uint32> selected = getSelectedEmitter();
        VFXEffectDef*          pEffect  = static_cast<VFXEffectDef*>( _pDocument->getInstance() );
        return pEffect != nullptr && selected.has_value() && *selected < pEffect->_listEmitter.size() ? &pEffect->_listEmitter[*selected] : nullptr;
    }

    const TypeInfo* VFXPreviewViewModel::getEmitterType()
    {
        return VFXEmitterDef::StaticType();
    }

    void VFXPreviewViewModel::commitEmitterProperty( const PropertyInfo& property )
    {
        const void* pEmitter = editSelectedEmitter();
        if ( pEmitter == nullptr )
            return;
        if ( _pDocument->commitItemProperty( VFXPreviewViewModelInternal::kEmitterList, *getSelectedEmitter(), pEmitter, *getEmitterType(), property ) ) // 같은 글이면 바뀐 것이 없다
            _bPreviewStale = SW_TRUE;
        refreshEmitterRows();
    }

    void VFXPreviewViewModel::duplicateSelectedEmitter()
    {
        const optional<uint32> selected = getSelectedEmitter();
        if ( selected.has_value() == false || _pDocument->duplicateItem( VFXPreviewViewModelInternal::kEmitterList, *selected, VFXPreviewViewModelInternal::kEmitterKey ) == false )
            return;
        _selectedEmitter = *selected + 1;
        _bPreviewStale   = SW_TRUE;
        refreshEmitterRows();
    }

    void VFXPreviewViewModel::removeSelectedEmitter()
    {
        const optional<uint32> selected = getSelectedEmitter();
        if ( selected.has_value() == false || _listEmitterRow.size() < 2 )
            return;
        if ( _pDocument->removeItem( VFXPreviewViewModelInternal::kEmitterList, *selected ) == false )
            return;
        _selectedEmitter = nullopt;
        _bPreviewStale   = SW_TRUE;
        refreshEmitterRows();
    }

    void VFXPreviewViewModel::refreshEmitterRows()
    {
        const VFXEffectDef* pEffect = static_cast<const VFXEffectDef*>( _pDocument->getInstance() );
        if ( pEffect != nullptr )
            VFXPreviewViewModelInternal::fillRows( *pEffect, _listEmitterRow );
    }

    void VFXPreviewViewModel::toggleSolo( int32 emitterIndex )
    {
        _soloEmitter = ( emitterIndex < 0 || emitterIndex == _soloEmitter ) ? kNoSolo : emitterIndex;
    }

    bool VFXPreviewViewModel::computeEmitterEnabled( int32 soloEmitter, uint32 emitterIndex )
    {
        return soloEmitter < 0 || static_cast<uint32>( soloEmitter ) == emitterIndex;
    }

    float3 VFXPreviewViewModel::computeOrbitPosition( float32 angle )
    {
        return float3{ MathUtil::cos( angle ) * kTargetOrbitRadius, 0.0f, MathUtil::sin( angle ) * kTargetOrbitRadius };
    }

    void VFXPreviewViewModel::commitTargetPrefabPath()
    {
        _activeTargetPath = _targetPrefabPath;
        _bTargetPending   = SW_TRUE; // 다음 `syncPlayback` 이 몸을 다시 놓는다(같은 경로를 다시 눌러도 새로 놓는다, 빈 경로면 치운다)
        _orbitAngle       = 0.0f;
    }

    bool VFXPreviewViewModel::hasTarget( Scene* pScene ) const
    {
        GameObjectManager* pManager = pScene != nullptr ? pScene->getObjectManager() : nullptr;
        return pManager != nullptr && pManager->resolveGameObject( _target ) != nullptr;
    }

    void VFXPreviewViewModel::syncPlayback( Scene* pScene, float32 frameDeltaSeconds )
    {
        VFXComponent* pSubject = findSubject( pScene );
        if ( pSubject == nullptr )
            return;
        // 격리는 보기 상태다 — 효과 파일(방출기 표)은 그대로이고, 다시 읽어도(자동 갱신) 이 자리가 다시 건다.
        for ( uint32 emitterIndex = 0; emitterIndex < pSubject->getEmitterCount(); ++emitterIndex )
        {
            const bool bEnabled = computeEmitterEnabled( _soloEmitter, emitterIndex );
            if ( pSubject->isEmitterEnabled( emitterIndex ) != bEnabled )
                (void)pSubject->setEmitterEnabled( emitterIndex, bEnabled );
        }
        syncTarget( *pScene, *pSubject );
        // 몸은 씬 시간(재생 막대의 멈춤 · 한 프레임 · 속도)으로 돈다 — 멈추면 트레일과 몸이 함께 선다.
        const SceneSubsystem*     pSceneManager = editor::findSubsystem<SceneSubsystem>();
        const ScenePreviewPolicy* pPolicy       = pSceneManager != nullptr ? pSceneManager->findPreviewPolicy( pScene ) : nullptr;
        _orbitAngle += frameDeltaSeconds * ( pPolicy != nullptr ? pPolicy->_timeScale : 1.0f ) * kTargetOrbitSpeed;
        GameObjectManager* pManager = pScene->getObjectManager();
        GameObject*        pTarget  = pManager != nullptr ? pManager->resolveGameObject( _target ) : nullptr;
        SceneComponent*    pRoot    = pTarget != nullptr ? pTarget->getPrimarySceneComponent() : nullptr;
        if ( pRoot != nullptr )
            pRoot->setLocalPosition( computeOrbitPosition( _orbitAngle ) );
    }

    void VFXPreviewViewModel::syncTarget( Scene& scene, VFXComponent& subject )
    {
        GameObjectManager* pManager = scene.getObjectManager();
        GameObject*        pEffect  = subject.getOwner();
        if ( pManager == nullptr || pEffect == nullptr )
            return;
        if ( _bTargetPending == SW_TRUE )
        {
            // 효과를 먼저 떼어 원점에 둔다 — 몸을 지우면 붙은 효과도 함께 사라진다.
            pEffect->detachFromParent( AttachRule::KeepRelative );
            SceneComponent* pEffectRoot = pEffect->getPrimarySceneComponent();
            if ( pEffectRoot != nullptr )
                pEffectRoot->setLocalPosition( float3{} );
            _bTargetAttached = SW_FALSE;
            pManager->destroyGameObject( _target );
            _target         = GameObjectHandle{};
            _bTargetPending = SW_FALSE; // 실패해도 같은 경로로 매 프레임 다시 놓지 않는다(경로를 고치고 Spawn 을 다시 누른다)
            if ( _activeTargetPath.empty() )
            {
                _status = "Target cleared";
                return;
            }
            AssetManager* pAssets  = pManager->findAssetManager();
            GameObject*   pSpawned = pAssets != nullptr ? pAssets->getAssetCache<PrefabCache>().spawn( pManager, _activeTargetPath, SpawnLifetime::Persistent ) : nullptr;
            if ( pSpawned == nullptr )
            {
                StringBuilder<constant::buffer::kMax256> statusBuilder;
                statusBuilder.appendFormat( "Target prefab '%#' could not be spawned - see the log", _activeTargetPath );
                _status = string( statusBuilder.view() );
                return;
            }
            _target = pSpawned->getHandle();
            _status = "Target spawned";
        }
        GameObject* pTarget = pManager->resolveGameObject( _target );
        if ( pTarget == nullptr || _bTargetAttached == SW_TRUE )
            return;
        // 몸을 따라 움직이는 효과(트레일 · 리본)가 보이게 몸의 자식으로 가슴께에 붙인다.
        if ( pEffect->attachToParent( pTarget, AttachRule::KeepRelative ) == false )
        {
            _status = "The effect could not be attached to the target";
            return;
        }
        SceneComponent* pEffectRoot = pEffect->getPrimarySceneComponent();
        if ( pEffectRoot != nullptr )
            pEffectRoot->setLocalPosition( float3{ 0.0f, kTargetAttachHeight, 0.0f } );
        _bTargetAttached = SW_TRUE;
        SW_LOG_INFO_ID( "VFXPreview.TargetAttached", "VFX Preview attached the effect to target '%#'", _activeTargetPath );
    }

    ToolAssetLoadResult VFXPreviewViewModel::readDocument( string_view path, VFXPreviewDocument& outStaged, string& outStatus ) const
    {
        // 자동 갱신이 볼 내용 해시다. 에셋 id 면 디스크 경로로 푼다(시나리오의 임시 문서는 이미 디스크 경로다).
        const optional<DiskPath> diskPath = AbsolutePath::isStrictAbsolute( path ) ? optional<DiskPath>{ FileUtil::toDiskPath( path ) }
                                                                                   : editor::getSubsystem<AssetPaths>().toDiskPath( path );
        outStaged._diskPath               = diskPath.has_value() ? *diskPath : DiskPath{};
        outStaged._contentSerial          = editor::getSubsystem<AssetHotReloadSubsystem>().getContentChangeSerial();
        if ( outStaged._diskPath.empty() == false )
            (void)updateContentHash( outStaged._diskPath, outStaged._contentHash );
        outStaged._pEffect = SharedAssetCache<VFXEffectDef>::acquire( path ).snapshot();
        if ( outStaged._pEffect == nullptr )
        {
            outStatus = "The effect could not be read - see the log";
            return ToolAssetLoadResult::Malformed;
        }
        outStaged._bTextRead = outStaged._diskPath.empty() == false && FileUtil::readTextFile( outStaged._diskPath, outStaged._text ).has_value() ? SW_TRUE : SW_FALSE;
        return ToolAssetLoadResult::Loaded;
    }

    void VFXPreviewViewModel::applyDocument( string_view path, VFXPreviewDocument&& staged, ToolAssetLoadResult /*result*/ ) noexcept
    {
        _loadedDiskPath    = std::move( staged._diskPath );
        _loadedContentHash = staged._contentHash;
        _seenContentSerial = staged._contentSerial;
        VFXPreviewViewModelInternal::fillRows( *staged._pEffect, _listEmitterRow );
        _previewEffectPath.clear(); // 다음 `syncEffect` 가 새 효과를 건다
        // 편집 사본은 원문을 못 읽거나 열지 못하면 비운다. 앞 효과의 사본이 새 경로에 저장되지 않게 한다.
        if ( staged._bTextRead == SW_FALSE )
        {
            _pDocument->clear();
        }
        else
        {
            const expected<void> opened = _pDocument->load( *VFXEffectDef::StaticType(), staged._text, path );
            if ( opened.has_value() == false )
            {
                _pDocument->clear();
                SW_LOG_WARNING_ID( "VFXPreview.EditCopyNotRead", "VFX Preview cannot edit '%#': %#", path, opened.error() );
            }
        }
        _status = "Loaded";
    }

    bool VFXPreviewViewModel::pollFileChanged()
    {
        if ( _loadedDiskPath.empty() )
            return false;
        return pollContentChange( _loadedDiskPath, editor::getSubsystem<AssetHotReloadSubsystem>().getContentChangeSerial(), _seenContentSerial, _loadedContentHash );
    }

    bool VFXPreviewViewModel::pollContentChange( const DiskPath& diskPath, uint64 serial, uint64& inoutSeenSerial, uint64& inoutHash )
    {
        if ( serial == inoutSeenSerial )
            return false; // 감시가 아무 변경도 알리지 않았다
        const expected<uint64> hash = ContentHash::computeFile( diskPath );
        if ( hash.has_value() == false )
            return false; // 쓰는 중이라 못 읽었다. 번호를 남겨 두어야 다음 틱이 다시 본다
        inoutSeenSerial = serial;
        if ( *hash == inoutHash )
            return false;
        inoutHash = *hash;
        return true;
    }

    bool VFXPreviewViewModel::updateContentHash( const DiskPath& diskPath, uint64& inoutHash )
    {
        const expected<uint64> hash = ContentHash::computeFile( diskPath );
        if ( hash.has_value() == false || *hash == inoutHash ) // 읽지 못하면(쓰는 중) 다음 틱에 다시 본다
            return false;
        inoutHash = *hash;
        return true;
    }

    void VFXPreviewViewModel::populateScene( Scene& scene )
    {
        GameObjectManager* pManager = scene.getObjectManager();
        GameObject*        pSubject = pManager != nullptr ? pManager->createGameObject( hashed_string( VFXPreviewViewModelInternal::kPreviewSubjectName ) ) : nullptr;
        if ( pSubject != nullptr )
            (void)pSubject->addComponent<VFXComponent>(); // 효과 파일은 문서를 읽은 뒤 건다(syncEffect)
        _subject = pSubject != nullptr ? pSubject->getHandle() : GameObjectHandle{};
        _previewEffectPath.clear();                                        // 새 씬의 효과에는 아직 효과 파일이 없다
        _bTargetPending  = _activeTargetPath.empty() ? SW_FALSE : SW_TRUE; // 새 씬에는 타깃 몸이 없다 — 확정한 타깃이 있으면 다음 `syncPlayback` 이 다시 놓는다
        _target          = GameObjectHandle{};
        _bTargetAttached = SW_FALSE;
    }

    VFXComponent* VFXPreviewViewModel::findSubject( Scene* pScene ) const
    {
        GameObjectManager* pManager = pScene != nullptr ? pScene->getObjectManager() : nullptr;
        GameObject*        pSubject = pManager != nullptr ? pManager->resolveGameObject( _subject ) : nullptr;
        return pSubject != nullptr ? pSubject->getComponent<VFXComponent>() : nullptr;
    }

    bool VFXPreviewViewModel::findSubjectStats( Scene* pScene, VFXPreviewSubjectStats& outStats ) const
    {
        const VFXComponent* pSubject = findSubject( pScene );
        if ( pSubject == nullptr )
            return false;
        outStats._spawnedCount        = pSubject->getSpawnedParticleCount();
        outStats._cpuAliveCount       = pSubject->getCPUAliveParticleCount();
        outStats._enabledEmitterCount = 0;
        for ( uint32 emitterIndex = 0; emitterIndex < pSubject->getEmitterCount(); ++emitterIndex )
        {
            if ( pSubject->isEmitterEnabled( emitterIndex ) )
                ++outStats._enabledEmitterCount;
        }
        return true;
    }

    void VFXPreviewViewModel::restartSubject( Scene* pScene ) const
    {
        if ( VFXComponent* pSubject = findSubject( pScene ) )
            pSubject->play();
    }

    void VFXPreviewViewModel::stopSubject( Scene* pScene ) const
    {
        if ( VFXComponent* pSubject = findSubject( pScene ) )
            pSubject->stop();
    }

    void VFXPreviewViewModel::syncEffect( Scene* pScene, string_view assetPath, EditInteraction interaction, bool bUnsaved )
    {
        // 글을 견주지 않는다 — 원문이 바뀐 때(`_bPreviewStale`)와 문서 스택의 미저장(`bUnsaved`)만 본다. 되돌려 저장한 글로 돌아오면 스택 판이 미저장을 내린다.
        const bool bSame        = string_view{ _previewEffectPath } == assetPath;
        const bool bPreviewKept = interaction == EditInteraction::Continuous || _bPreviewStale == SW_FALSE;
        if ( bSame && bPreviewKept )
            return;
        VFXComponent* pVFX = findSubject( pScene );
        if ( pVFX == nullptr )
            return;
        _previewEffectPath = assetPath;
        _bPreviewStale     = SW_FALSE; // 틀린 글이어도 내린다 — 고칠 때까지 프레임마다 다시 읽지 않는다
        // 미리보기 씬은 플레이하지 않는다(틱만) — 재생은 이 창이 시작한다.
        if ( bUnsaved && _pDocument->isEditable() )
        {
            const shared_ptr<const VFXEffectDef> pEdited = VFXEffectDef::makeFromXMLText( _pDocument->getText(), assetPath );
            if ( pEdited == nullptr )
            {
                _status = "The edited effect has an invalid value - the preview keeps the last valid one (see the log)";
                return;
            }
            pVFX->setEffect( pEdited );
            pVFX->play();
            SW_LOG_INFO_ID( "VFXPreview.PlayingEdit", "VFX Preview playing the unsaved edit of '%#' (%# emitters)", _previewEffectPath, pVFX->getEmitterCount() );
            return;
        }
        pVFX->setEffectPath( assetPath );
        pVFX->play();
        SW_LOG_INFO_ID( "VFXPreview.Playing", "VFX Preview playing '%#' (%# emitters)", _previewEffectPath, pVFX->getEmitterCount() );
    }

    void VFXPreviewViewModel::applySavedAsset( string_view assetPath )
    {
        editor::getSubsystem<AssetHotReloadSubsystem>().applySavedAsset( assetPath );
    }
} // namespace sw::editor
