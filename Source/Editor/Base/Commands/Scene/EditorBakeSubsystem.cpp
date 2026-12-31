#include "pch.h"

#include "Editor/Base/Commands/Scene/EditorBakeSubsystem.h"

#include "Core/Base/CharUtil.h"
#include "Core/String/FormatString.h"
#include "Core/String/StringBuilder.h"
#include "Core/String/StringUtil.h"

#include "Editor/Base/Asset/AssetWriter.h"
#include "Editor/Base/Workspace/EditorSubsystems.h"
#include "Editor/Base/Workspace/Notification/EditorNotificationSubsystem.h"
#include "Editor/Base/Workspace/Scene/EditorSceneSessionSubsystem.h"
#include "Editor/Base/Workspace/Selection/EditorSelectionSubsystem.h"

#include "Engine/Data/Asset/Cache/SharedAssetCache.h"
#include "Engine/Data/Content/AssetPaths.h"
#include "Engine/Rendering/Graphics/Lighting/LightProbeGrid.h"
#include "Engine/Rendering/Graphics/Lighting/ReflectionProbeAsset.h"
#include "Engine/Rendering/Visual/Component/LightProbeVolumeComponent.h"
#include "Engine/Rendering/Visual/Component/ReflectionProbeComponent.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Object/GameObject/Registry/ComponentRegistry.h"
#include "Engine/World/Scene/Scene.h"
#include "Engine/World/Scene/SceneDocument.h"
#include "Engine/World/Scene/SceneSubsystem.h"

namespace sw::editor
{
    namespace
    {
        /**
         * @brief 오브젝트 하나의 베이크 결과 에셋 id 입니다 — `<씬 id 에서 .scene.xml 을 뗀 것>.<오브젝트 이름 소문자><extension>`. 디스크 자리는 부르는 쪽이 `AssetPaths::toDiskPath` 로 푼다.
         * @details 씬 id 와 이름만 보는 순수 함수다. 에셋 경로는 소문자만 받는다. 이름의 영숫자 밖 글자는 `_` 로 바꾼다.
         * @return @p sceneAssetID 가 `.scene.xml` 로 끝나지 않거나 @p ownerName 이 비었으면 빈 문자열입니다 — 다른 글을 씬 id 로 보고 옆에 붙이지 않는다.
         */
        string makeSceneBakeAssetPath( string_view sceneAssetID, string_view ownerName, string_view extension )
        {
            // 씬 저작본의 접미사를 떼고 오브젝트 이름을 붙인다.
            const string_view stem = SceneDocument::kAssetType.findStem( sceneAssetID, { AssetSuffixRole::CookSource } );
            if ( ownerName.empty() || stem.empty() )
                return {};
            string path{ stem };
            string name = StringUtil::toLower( ownerName );
            for ( utf8& character : name )
            {
                const bool bAllowed = CharUtil::isLower( character ) || CharUtil::isDigit( character );
                if ( bAllowed == false )
                    character = '_';
            }
            path += '.';
            path += name;
            path += extension;
            return path;
        }
    } // namespace

    EditorBakeSubsystem::EditorBakeSubsystem( const BakeText& text )
        : _text{ text }
        , _listObjectID{}
        , _lastError{}
        , _sceneGeneration{ 0 }
        , _finishedRunSceneGeneration{ 0 }
        , _heldEditCount{ 0 }
        , _finishedRunCount{ 0 }
        , _nextTargetIndex{ 0 }
        , _bakedCount{ 0 }
        , _hold{}
        , _startRequested{ false }
        , _bRunning{ SW_FALSE }
        , _bDeferFirstSlice{ SW_FALSE }
    {
    }

    EditorBakeSubsystem::~EditorBakeSubsystem() = default; // 돌던 중이면 `_hold` 가 사라지며 막기를 푼다

    bool EditorBakeSubsystem::isCommandEnabled()
    {
        return editor::EditorSceneUtil::getActiveObjectManager() != nullptr;
    }

    uint32 EditorBakeSubsystem::getActiveSceneFinishedRunCount() const
    {
        return getFinishedRunCount( editor::EditorSubsystem::getSubsystem<SceneSubsystem>().getSceneGeneration() );
    }

    void EditorBakeSubsystem::start( const EditorPlaySessionWriteKey& key )
    {
        GameObjectManager* pManager = editor::EditorSceneUtil::getActiveObjectManager();
        if ( editor::EditorSceneUtil::getActiveScene() == nullptr || pManager == nullptr )
        {
            SW_LOG_WARNING_ID( "EditorBake.BakeRefusedNoScene", "%# refused: there is no active scene", _text._pTitle );
            return;
        }
        if ( isRunning() )
            return; // 이미 도는 중 - 명령이 꺼져 있어야 하는 경우라 조용히 둔다
        const utf8* pBlocker = findStartBlocker();
        if ( pBlocker != nullptr )
        {
            SW_LOG_WARNING_ID( "EditorBake.BakeRefusedBusy", "%# refused: %#", _text._pTitle, pBlocker );
            return;
        }
        collectTargets( *pManager, _listObjectID );
        _nextTargetIndex = 0;
        _bakedCount      = 0;
        _lastError.clear();
        _bDeferFirstSlice                   = SW_TRUE;
        _sceneGeneration                    = editor::EditorSubsystem::getSubsystem<SceneSubsystem>().getSceneGeneration();
        EditorPlaySessionSubsystem& session = editor::EditorSubsystem::getSubsystem<EditorPlaySessionSubsystem>();
        _heldEditCount                      = session.getHeldSceneEditCount();
        _bRunning                           = SW_TRUE;
        _hold                               = session.lockSceneEdits( key );
        if ( _listObjectID.empty() )
            finish( false );
    }

    void EditorBakeSubsystem::cancel( const utf8* pReason )
    {
        if ( isRunning() == false )
            return;
        _lastError = pReason;
        finish( true );
    }

    void EditorBakeSubsystem::resetToFreshEditor()
    {
        _startRequested.store( false, std::memory_order_release );
        cancel( "the editor was reset" );
        _lastError.clear();
    }

    void EditorBakeSubsystem::update( const EditorPlaySessionWriteKey& key )
    {
        if ( _startRequested.exchange( false, std::memory_order_acq_rel ) )
            start( key ); // UI 명령이 남긴 시작 요청 — 씬을 읽고 편집을 막는 일은 게임 스레드가 한다
        if ( isRunning() == false )
            return;
        const utf8* pStopReason = findStopReason();
        if ( pStopReason != nullptr )
        {
            cancel( pStopReason );
            return;
        }
        if ( _bDeferFirstSlice )
        {
            _bDeferFirstSlice = SW_FALSE;
            return;
        }
        bakeSlice( *editor::EditorSceneUtil::getActiveScene() ); // 멈출 이유가 없으면 활성 씬이 있다
    }

    const utf8* EditorBakeSubsystem::findStopReason() const
    {
        const SceneSubsystem* pSceneManager = editor::EditorSubsystem::findSubsystem<SceneSubsystem>();
        const Scene*          pScene        = editor::EditorSceneUtil::getActiveScene();
        const bool            bSceneGone    = pSceneManager == nullptr || pScene == nullptr || pSceneManager->getSceneGeneration() != _sceneGeneration;
        if ( bSceneGone )
            return "the active scene changed during the bake";
        if ( EditorPlaySessionSubsystem::getLiveState().isStopped() == false )
            return "play started during the bake";
        if ( editor::EditorSubsystem::getSubsystem<EditorPlaySessionSubsystem>().getHeldSceneEditCount() != _heldEditCount )
            return "the scene was edited during the bake";
        return nullptr;
    }

    void EditorBakeSubsystem::reportFailure( const string& error )
    {
        SW_LOG_ERROR_ID( "EditorBake.BakeFailed", "%# failed: %#", _text._pTitle, error.c_str() );
        _lastError = error;
    }

    string EditorBakeSubsystem::resolveOutputPath( const Scene& scene, const GameObject* pOwner, string_view extension )
    {
        const string& sceneAssetID = scene.getSourcePath(); // 씬의 소스는 늘 에셋 id 다(`SceneSubsystem::saveActiveSceneAs`)
        if ( sceneAssetID.empty() )
        {
            reportFailure( "the scene has never been saved - save it before baking" );
            return {};
        }
        string assetPath = pOwner != nullptr ? makeSceneBakeAssetPath( sceneAssetID, pOwner->getName().view(), extension ) : string{};
        string failure; // 갈래마다 한 번만 쓰고 바로 돌아온다
        if ( assetPath.empty() )
        {
            StringBuilder<>::appendFormatTo( failure, "no bake output for scene '%#' - it must be a .scene.xml resource and the target needs a named owner", sceneAssetID );
            reportFailure( failure );
            return {};
        }
        if ( editor::EditorSubsystem::getSubsystem<AssetPaths>().toDiskPath( assetPath ).has_value() == false )
        {
            StringBuilder<>::appendFormatTo( failure, "could not write %#", assetPath );
            reportFailure( failure ); // 쓸 자리가 없으면 굽지 않는다
            return {};
        }
        return assetPath;
    }

    template <class TData>
    bool EditorBakeSubsystem::writeBaked( const string& assetPath, const TData& data )
    {
        const optional<DiskPath> diskPath = editor::EditorSubsystem::getSubsystem<AssetPaths>().toDiskPath( assetPath );
        AssetWriter              writer{ AssetWriteBaseline::None };
        const AssetWriteResult   written = diskPath.has_value() ? writer.saveAsset( *diskPath, data ) : AssetWriteResult::Failed;
        if ( written == AssetWriteResult::Written )
        {
            (void)SharedAssetCache<TData>::reloadShared( assetPath ); // 씬 미리 읽기가 옛 판을 붙들고 있으면 다음 플레이가 그것을 받는다. 쥔 쪽이 없으면 할 일이 없다
            return true;
        }
        string failure;
        StringBuilder<>::appendFormatTo( failure, "could not write %#", assetPath );
        if ( written == AssetWriteResult::Refused )
            _lastError = std::move( failure ); // 문이 이미 경고로 알렸다 — 끝 알림에만 싣는다
        else
            reportFailure( failure );
        return false;
    }

    void EditorBakeSubsystem::finish( bool bCanceled )
    {
        onFinish();
        _bRunning = SW_FALSE;
        if ( _finishedRunSceneGeneration != _sceneGeneration )
        {
            _finishedRunSceneGeneration = _sceneGeneration;
            _finishedRunCount           = 0;
        }
        ++_finishedRunCount;
        _hold.release();
        if ( _bakedCount > 0 )
            editor::EditorSubsystem::getSubsystem<EditorSceneSessionSubsystem>().markSceneUnsaved(); // 대상의 결과 경로가 바뀌었다 — 저장해야 남는다
        EditorNotificationSubsystem& notification = editor::EditorSubsystem::getSubsystem<EditorNotificationSubsystem>();
        const uint32                 targetCount  = getTargetCount();
        utf8                         arrMessage[constant::buffer::kMax512];
        if ( targetCount == 0 )
        {
            notification.push( { _text._pTitle, _text._pNothingToBake, NotificationType::Warning } );
        }
        else if ( bCanceled || _bakedCount < targetCount )
        {
            formatstring( arrMessage, constant::buffer::kMax512, "Baked %# of %# %# - %#", _bakedCount, targetCount, _text._pTargetLabel, _lastError.c_str() );
            notification.push( { _text._pTitle, arrMessage, bCanceled ? NotificationType::Warning : NotificationType::Error } );
        }
        else
        {
            formatstring( arrMessage, constant::buffer::kMax512, "Baked %# %# - save the scene to keep the paths", _bakedCount, _text._pTargetLabel );
            notification.push( { _text._pTitle, arrMessage, NotificationType::Success } );
        }
    }

    template <class TComponent>
    void EditorBakeSubsystem::collectTargetsOf( GameObjectManager& manager, vector<uint64>& outListObjectID )
    {
        outListObjectID.clear();
        vector<GameObject*> listSelected;
        editor::EditorFocusUtil::getMainSceneSelection().getSelectedObjects( listSelected );
        for ( GameObject* pObject : listSelected )
        {
            if ( pObject != nullptr && pObject->getComponent<TComponent>() != nullptr )
                outListObjectID.push_back( pObject->getObjectID() );
        }
        if ( outListObjectID.empty() == false )
            return;
        for ( const TComponent* pComponent : manager.getComponentRegistry().getAll<TComponent>() )
        {
            if ( pComponent != nullptr )
                outListObjectID.push_back( pComponent->getOwner().getObjectID() );
        }
    }

    template <class TComponent>
    TComponent* EditorBakeSubsystem::findTargetOf( uint64 objectID )
    {
        GameObjectManager* pManager = editor::EditorSceneUtil::getActiveObjectManager();
        GameObject*        pObject  = pManager != nullptr ? pManager->findGameObjectByID( objectID ) : nullptr;
        return pObject != nullptr ? pObject->getComponent<TComponent>() : nullptr;
    }

    template <class TComponent>
    bool EditorBakeSubsystem::tryGetBakedTargetCount( const GameObjectManager* /*pManager*/, float64& outValue )
    {
        GameObjectManager* pManager = editor::EditorSceneUtil::getActiveObjectManager();
        uint32             count{ 0 };
        if ( pManager != nullptr )
        {
            for ( const TComponent* pComponent : pManager->getComponentRegistry().getAll<TComponent>() )
            {
                if ( pComponent != nullptr && pComponent->findProbeData() != nullptr )
                    ++count;
            }
        }
        outValue = static_cast<float64>( count );
        return true;
    }

    // 굽는 대상 컴포넌트마다 한 줄씩이다 — 빠지면 링크가 진다.
    template void                       EditorBakeSubsystem::collectTargetsOf<LightProbeVolumeComponent>( GameObjectManager&, vector<uint64>& );
    template LightProbeVolumeComponent* EditorBakeSubsystem::findTargetOf<LightProbeVolumeComponent>( uint64 );
    template bool                       EditorBakeSubsystem::tryGetBakedTargetCount<LightProbeVolumeComponent>( const GameObjectManager*, float64& );
    template void                       EditorBakeSubsystem::collectTargetsOf<ReflectionProbeComponent>( GameObjectManager&, vector<uint64>& );
    template ReflectionProbeComponent*  EditorBakeSubsystem::findTargetOf<ReflectionProbeComponent>( uint64 );
    template bool                       EditorBakeSubsystem::tryGetBakedTargetCount<ReflectionProbeComponent>( const GameObjectManager*, float64& );
    template bool                       EditorBakeSubsystem::writeBaked<LightProbeGrid>( const string&, const LightProbeGrid& );
    template bool                       EditorBakeSubsystem::writeBaked<ReflectionProbeAsset>( const string&, const ReflectionProbeAsset& );
} // namespace sw::editor
