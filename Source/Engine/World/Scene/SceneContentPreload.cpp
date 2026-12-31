#include "pch.h"

#include "Engine/World/Scene/SceneContentPreload.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/GlobalVariable/GlobalVariableManager.h"
#include "Core/Math/MathUtil.h"

#include "Engine/Base/Subsystem/DeterministicRunSubsystem.h"
#include "Engine/Base/Subsystem/EngineSubsystems.h"
#include "Engine/Data/Asset/AssetManager.h"
#include "Engine/Data/Asset/AssetStreamingQueueSubsystem.h"
#include "Engine/Data/Asset/PreloadJob.h"
#include "Engine/Data/Content/AssetID.h"
#include "Engine/Data/Content/AssetIO.h"
#include "Engine/System/Config/EngineDefaultAssets.h"
#include "Engine/World/Object/Prefab/PrefabAsset.h"
#include "Engine/World/Object/Prefab/PrefabCache.h"
#include "Engine/World/Scene/Scene.h"

namespace sw
{
    SW_GLOBAL_VARIABLE( bool, gv_scenePreload, true, "씬 · 셀 · 하위 레벨 · 카탈로그가 쓸 파일을 짓기 앞에 미리 읽는다 (끄면 에셋을 잡을 때 읽는다)" );
    SW_GLOBAL_VARIABLE_RANGE( int32, gv_scenePreloadInFlight, 8, "씬 프리로드가 한 번에 걸어 두는 읽기 요청 수 (프레임에 IO 를 몰지 않는 예산)", 1, MathUtil::kMaxInt32 );
    SW_GLOBAL_VARIABLE_RANGE( int32, gv_scenePreloadPinMegabytes, 256, "씬 프리로드가 캐시에 붙드는 에셋 바이트 합의 상한 (MB, 넘으면 오래 안 쓴 것부터 놓는다)", 0, MathUtil::kMaxInt32 );

    SceneContentPreload::SceneContentPreload()
        : _pJob{}
        , _bStarted{ SW_FALSE }
    {
    }

    SceneContentPreload::~SceneContentPreload() = default;

    bool SceneContentPreload::isEnabled()
    {
        return gv_scenePreload;
    }

    unique_ptr<PreloadJob> SceneContentPreload::createJob( AssetManager* pAssetManager, vector<string> listAsset )
    {
        if ( listAsset.empty() || isEnabled() == false )
            return nullptr;
        unique_ptr<PreloadJob> pJob = make_unique<PreloadJob>( std::move( listAsset ), Priority::Normal, static_cast<uint32>( static_cast<int32>( gv_scenePreloadInFlight ) ) );
        if ( pAssetManager != nullptr )
            pJob->enablePinning( *pAssetManager, static_cast<uint64>( static_cast<int32>( gv_scenePreloadPinMegabytes ) ) * constant::memory::kBytesPerMegabyte );
        return pJob;
    }

    void SceneContentPreload::collectNodeAssetPaths( const vector<SceneDocument::GameObjectNode>& listNode, vector<string>& outListAsset )
    {
        outListAsset.clear();
        for ( const SceneDocument::GameObjectNode& node : listNode )
        {
            if ( node._prefab.empty() == false )
                outListAsset.push_back( node._prefab );
            PrefabAsset::appendStateAssetPaths( node._embeddedXML, outListAsset );
            PrefabAsset::appendStateAssetPaths( node._prefabOverrideXML, outListAsset );
            for ( const string& overrideXML : node._listInstanceOverrideXML )
            {
                PrefabAsset::appendStateAssetPaths( overrideXML, outListAsset );
            }
        }
        VectorUtil::sortUnique( outListAsset );
        // 글에는 경로 모양의 문장도 있다 — 파일이 있는 것만 읽는다.
        VectorUtil::removeIf( outListAsset, []( const string& path )
        { return AssetIO::hasAsset( AssetID{ path } ) == false; } );
    }

    bool SceneContentPreload::update( const vector<SceneDocument::GameObjectNode>& listNode, const vector<string>& listAsset )
    {
        AssetStreamingQueueSubsystem* const pQueue = engine::EngineScopeUtil::findSubsystem<AssetStreamingQueueSubsystem>();
        const bool                          bStart = _bStarted == SW_FALSE;
        _bStarted                                  = SW_TRUE;
        if ( pQueue == nullptr )
            return true; // 읽을 큐가 없다(도구 · 큐 없는 테스트) — 예전처럼 지을 때 읽는다
        if ( bStart )
        {
            AssetManager* const pAssetManager = engine::EngineScopeUtil::findSubsystem<AssetManager>();
            vector<string>      listPath      = listAsset;
            if ( pAssetManager != nullptr )
            {
                const PrefabCache& prefabs = pAssetManager->getAssetCache<PrefabCache>();
                for ( const SceneDocument::GameObjectNode& node : listNode )
                {
                    const bool bToRead = node._prefab.empty() == false && prefabs.isCached( node._prefab ) == false;
                    if ( bToRead )
                        listPath.push_back( node._prefab );
                }
            }
            VectorUtil::sortUnique( listPath );
            _pJob = createJob( pAssetManager, std::move( listPath ) );
        }
        const bool bReading = _pJob != nullptr && _pJob->isComplete() == false;
        if ( bReading )
            _pJob->update( *pQueue );
        return isReady();
    }

    bool SceneContentPreload::updateForPlay( const Scene& scene )
    {
        vector<string> listAsset;
        if ( _bStarted == SW_FALSE )
        {
            scene.collectPreloadAssetPaths( listAsset );
            if ( listAsset.empty() == false )
                appendDefaultAssetPaths( listAsset );
        }
        const bool bAllRead = update( {}, listAsset );
        return bAllRead || DeterministicRunUtil::getRunPolicy().shouldFinishAssetJobsEachFrame();
    }

    void SceneContentPreload::appendDefaultAssetPaths( vector<string>& inoutListAsset )
    {
        // 씬 데이터가 가리키지 않는 경로다 — 없으면 첫 발걸음 · 첫 충돌의 프레임이 표면 표와 반응 효과를(31 ms), 첫 말하기가 립싱크 표를, 첫 포토 모드 · 컷씬이 입력 맵을 읽었다.
        const EngineDefaultAssets* const pDefaultAssets = engine::EngineScopeUtil::findSubsystem<EngineDefaultAssets>();
        if ( pDefaultAssets == nullptr )
            return;
        for ( const DataPath* pPath : { &pDefaultAssets->_surfaceTypes, &pDefaultAssets->_lipSyncSettings, &pDefaultAssets->_photoModeInputMap, &pDefaultAssets->_cutsceneInputMap } )
        {
            if ( pPath->isSet() )
                inoutListAsset.push_back( pPath->get() );
        }
    }

    bool SceneContentPreload::isReady() const
    {
        return _bStarted == SW_TRUE && ( _pJob == nullptr || _pJob->isComplete() );
    }

    void SceneContentPreload::release()
    {
        _pJob.reset();
        _bStarted = SW_FALSE;
    }
} // namespace sw
